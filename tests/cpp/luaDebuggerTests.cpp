// The Lua debugger, driven as VS Code does it: Debug Adapter Protocol messages over a connection to the running engine,
// from another thread, because the engine stands still while a script is paused.

#include <sol/sol.hpp>

#include "engine/engine.h"
#include "foundation/config.h"
#include "foundation/developerTools.h"
#include "mcp/localHttpServer.h"
#include "scripting/debugger/debugChannel.h"
#include "scripting/debugger/luaDebugger.h"
#include "scripting/debugger/luaLines.h"
#include "scripting/scriptSystem.h"
#include "testing.h"
#include <chrono>
#include <deque>
#include <fstream>
#include <future>
#include <memory>
#include <nlohmann/json.hpp>
#include <set>
#include <string>
#include <thread>
#include <vector>

using json = nlohmann::json;

namespace {
std::string fixture() { return EngineConfig::resolvePath("../tests/fixtures/scripts/debugged.lua"); }

// The line of the fixture that ends with --@name
int lineOf(const std::string &name) {
  std::ifstream file(fixture());
  int number = 0;
  for (std::string line; std::getline(file, line);) {
    ++number;
    const size_t at = line.find("--@" + name);
    if (at != std::string::npos && at + 3 + name.size() == line.size())
      return number;
  }
  return -1;
}

class Editor {
public:
  std::vector<std::string> problems; // told to the test at the end: it runs on another thread
  ~Editor() { leave(); }

  void expect(bool ok, const std::string &what) {
    if (!ok)
      problems.push_back(what);
  }
  template <typename T> void same(const T &got, const T &wanted, const std::string &what) {
    expect(got == wanted, what + ": got " + testing::show(got) + ", wanted " + testing::show(wanted));
  }

  bool connect(int port) {
    m_socket = LocalSocket::connect(port);
    if (m_socket == LocalSocket::kNone)
      return false;
    LocalSocket::setTimeout(m_socket, 2000);
    return true;
  }
  void leave() {
    if (m_socket != LocalSocket::kNone)
      LocalSocket::close(m_socket);
    m_socket = LocalSocket::kNone;
  }
  void sendRaw(const std::string &bytes) { LocalSocket::sendAll(m_socket, bytes); }

  json request(const std::string &command, const json &arguments = json::object()) {
    const int sequence = ++m_sequence;
    sendRaw(DebugChannel::frame(
        json{{"seq", sequence}, {"type", "request"}, {"command", command}, {"arguments", arguments}}.dump()));
    return find([&](const json &message) { return message.value("request_seq", 0) == sequence; },
                "answer to " + command);
  }
  json body(const std::string &command, const json &arguments = json::object()) {
    const json answer = request(command, arguments);
    expect(answer.value("success", false), command + " failed: " + answer.dump());
    return answer.value("body", json::object());
  }
  json event(const std::string &name) {
    return find([&](const json &message) { return message.value("event", "") == name; }, "event " + name)
        .value("body", json::object());
  }
  // Whether the engine says something like this in the debug console
  bool prints(const std::string &part) {
    const json said = find(
        [&](const json &message) {
          return message.value("event", "") == "output" &&
                 message["body"].value("output", std::string()).find(part) != std::string::npos;
        },
        "output " + part);
    return !said.empty();
  }
  bool closed() { // by the engine
    char byte;
    return LocalSocket::readable(m_socket, 3000) && LocalSocket::receive(m_socket, &byte, 1) <= 0;
  }

  // What VS Code does when a session begins
  void begin(int port, const json &breakpoints = json::array(), const char *how = "attach") {
    expect(connect(port), "no connection");
    body("initialize", {{"adapterID", "keep-lua"}});
    event("initialized");
    request(how);
    setBreakpoints(breakpoints);
    body("setExceptionBreakpoints", {{"filters", {"errors"}}});
    body("configurationDone");
  }
  json setBreakpoints(const json &breakpoints) {
    return body("setBreakpoints", {{"source", {{"path", fixture()}}}, {"breakpoints", breakpoints}})["breakpoints"];
  }

  // The next stop: the top function's line and its frame's id
  void stops(const std::string &reason, const std::string &line) {
    const json stopped = event("stopped");
    same(stopped.value("reason", std::string()), reason, "why it stopped at " + line);
    text = stopped.value("text", std::string());
    frames = body("stackTrace", {{"threadId", 1}})["stackFrames"];
    expect(!frames.empty(), "no stack at " + line);
    if (frames.empty())
      return;
    same(frames[0].value("line", 0), lineOf(line), "the line of " + line);
    same(frames[0]["source"].value("path", std::string()), fixture(), "the file of " + line);
  }
  void go(const char *command = "continue") { body(command, {{"threadId", 1}}); }

  json scope(const std::string &name, size_t frame = 0) {
    if (frame >= frames.size())
      return json::object();
    const json scopes = body("scopes", {{"frameId", frames[frame]["id"]}});
    for (const json &one : scopes.value("scopes", json::array()))
      if (one["name"] == name)
        return open(one);
    expect(false, "no scope " + name);
    return json::object();
  }
  // What is inside: by name, the variables
  json open(const json &variable) {
    json result = json::object();
    const json inside = body("variables", {{"variablesReference", variable.value("variablesReference", 0)}});
    for (const json &one : inside.value("variables", json::array()))
      result[one.value("name", "?")] = one;
    return result;
  }
  static std::string value(const json &variables, const std::string &name) {
    return variables.contains(name) ? variables[name].value("value", std::string()) : "(none)";
  }
  std::string evaluate(const std::string &expression, size_t frame = 0) {
    json arguments{{"expression", expression}, {"context", "repl"}};
    if (frame < frames.size())
      arguments["frameId"] = frames[frame]["id"];
    const json answer = request("evaluate", arguments);
    return answer.value("success", false) ? answer["body"].value("result", std::string())
                                          : "error: " + answer.value("message", std::string());
  }

  json frames = json::array();
  std::string text;

private:
  template <typename Matches> json find(const Matches &matches, const std::string &what) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    for (;;) {
      for (auto it = m_messages.begin(); it != m_messages.end(); ++it)
        if (matches(*it)) {
          json found = std::move(*it);
          m_messages.erase(it);
          return found;
        }
      std::string body;
      bool broken = false, more = false;
      while (DebugChannel::unframe(m_buffer, body, broken)) {
        m_messages.push_back(json::parse(body));
        more = true;
      }
      if (more)
        continue;
      char chunk[8192];
      const int n = LocalSocket::readable(m_socket, 100) ? LocalSocket::receive(m_socket, chunk, sizeof(chunk)) : 0;
      if (n > 0) {
        m_buffer.append(chunk, static_cast<size_t>(n));
      } else if (m_gaveUp || std::chrono::steady_clock::now() > end) {
        expect(false, "never came: " + what);
        m_gaveUp = true; // the rest would only wait as long again
        return json::object();
      }
    }
  }

  LocalSocket::Handle m_socket = LocalSocket::kNone;
  std::string m_buffer;
  std::deque<json> m_messages;
  int m_sequence = 0;
  bool m_gaveUp = false;
};

// Runs `drive` on a thread of its own while the game goes on, and then `after`. The editor is gone by then.
void drive(testing::Steps &steps, std::function<void(Editor &)> drive, std::function<void()> after = {}) {
  auto problems = std::make_shared<std::vector<std::string>>();
  auto running = std::make_shared<std::future<void>>();
  steps.step(1, [=] {
    *running = std::async(std::launch::async, [=] {
      Editor editor;
      try {
        drive(editor);
      } catch (const std::exception &error) {
        editor.problems.push_back(error.what());
      }
      *problems = editor.problems;
    });
  });
  if (testing::context().expectsEnd) // the engine leaves first: what the editor saw is told after it
    testing::context().afterEnd = [=] {
      if (!running->valid())
        return testing::fail(__FILE__, __LINE__, "the editor never ran");
      running->wait();
      for (const std::string &problem : *problems)
        testing::fail(__FILE__, __LINE__, problem);
    };
  steps.until([running] { return running->wait_for(std::chrono::seconds(0)) == std::future_status::ready; },
              "the editor to be done", 200000,
              [=] {
                for (const std::string &problem : *problems)
                  testing::fail(__FILE__, __LINE__, problem);
                if (after)
                  after();
              });
}

GameEntity debugged(Engine &engine) {
  engine.scripts().lua().script(
      "subject = engine.create('Subject', { script = '../tests/fixtures/scripts/debugged.lua' })");
  return engine.find("Subject");
}
json at(const char *line) { return {{"line", lineOf(line)}}; }
} // namespace

TEST_CASE(lua_debugger_stops_steps_and_shows_variables) {
  CHECK(engine.scripts().startDebugger(0, false));
  const int port = engine.scripts().debuggerPort();
  CHECK(port > 0);
  debugged(engine);
  drive(steps, [port](Editor &editor) {
    editor.begin(port, json::array({at("update")}));
    editor.stops("breakpoint", "update");
    editor.same(editor.frames[0].value("name", std::string()), std::string("onUpdate"), "the engine's call has a name");

    editor.go("next");
    editor.stops("step", "call");
    editor.go("stepIn");
    editor.stops("step", "add");
    editor.same(editor.frames.size(), size_t(2), "the depth inside add");
    editor.same(editor.frames[0].value("name", std::string()), std::string("add"), "a local function's name");
    editor.same(editor.value(editor.scope("Locals"), "b"), std::string("3"), "an argument");
    // It names no global: the script's variables are there all the same
    editor.expect(editor.scope("Script").empty() && editor.evaluate("onUpdate ~= nil") == "true",
                  "the script's variables from a function that uses none");
    // Its caller's variables, from the same stop
    editor.expect(editor.scope("Locals", 1).contains("self"), "the caller's self");
    editor.go("next"); // over the empty line
    editor.stops("step", "return");
    editor.go("stepOut");
    editor.stops("step", "after");
    editor.go("next");
    editor.stops("step", "last");

    const json locals = editor.scope("Locals");
    editor.expect(locals.contains("total") && locals.contains("count") && locals.contains("dt"), "the locals");
    editor.expect(!locals.contains("(temporary)"), "Lua's own temporaries are shown");
    // The entity: the fields scripts gave it, and its properties
    const json self = editor.open(locals["self"]);
    editor.same(editor.value(self, "name"), std::string("\"Subject\""), "a property");
    editor.expect(self.contains("frames") && self.contains("position"), "a field and a property");
    editor.expect(!self.contains("destroy"), "methods are shown");
    const json target = editor.open(self["target"]);
    editor.expect(editor.value(target, "y").rfind("2", 0) == 0, "a vec3's y: " + target.dump());
    const json captured = editor.scope("Captured");
    editor.same(editor.value(captured, "speed"), std::string("3"), "a variable from outside the function");
    const json guard = editor.open(captured["Guard"]);
    editor.same(editor.value(guard, "name"), std::string("\"Guard\""), "in a table");
    const json tags = editor.open(guard["tags"]);
    editor.same(editor.value(tags, "[2]"), std::string("\"slow\""), "in a list");
    editor.expect(guard.contains("(metatable)"), "the metatable");

    // A coroutine that waits is a thread, stopped where it waits
    const json threads = editor.body("threads")["threads"];
    editor.same(threads.size(), size_t(2), "the threads");
    if (threads.size() == 2) {
      const json waiting = editor.body("stackTrace", {{"threadId", threads[1]["id"]}})["stackFrames"];
      editor.expect(!waiting.empty() && waiting[0].value("line", 0) == lineOf("waiting"),
                    "where it waits: " + waiting.dump());
      if (!waiting.empty()) {
        editor.frames = waiting;
        editor.same(editor.value(editor.scope("Locals"), "patience"), std::string("1000"), "a waiting one's local");
        // Ended from the console, with its frames still told of
        const json scopes = editor.body("scopes", {{"frameId", waiting[0]["id"]}})["scopes"];
        editor.frames = json::array();
        editor.evaluate("engine.stop(subject.waits) collectgarbage() collectgarbage()");
        editor.body("variables", {{"variablesReference", scopes[0]["variablesReference"]}});
        editor.body("scopes", {{"frameId", waiting[0]["id"]}});
      }
    }

    // Off again: it runs, and the pause stops it wherever it is
    editor.setBreakpoints(json::array());
    editor.go();
    editor.same(editor.body("threads")["threads"].size(), size_t(1), "the threads while it runs");
    editor.body("pause", {{"threadId", 1}});
    editor.same(editor.event("stopped").value("reason", std::string()), std::string("pause"), "the pause");
    editor.go();
  });
}

// A function that names no global, called by the engine: nothing in it leads to its script's variables
TEST_CASE(lua_debugger_finds_the_script_of_a_plain_function) {
  CHECK(engine.scripts().startDebugger(0, false));
  const int port = engine.scripts().debuggerPort();
  engine.scripts().lua().script("other = engine.create('Other', { script = '../tests/fixtures/scripts/plain.lua' })\n"
                                "subject = engine.create('Plain', { script = '../tests/fixtures/scripts/plain.lua' })");
  drive(steps, [port](Editor &editor) {
    editor.begin(port);
    const std::string file = EngineConfig::resolvePath("../tests/fixtures/scripts/plain.lua");
    const json there{{"line", 6}, {"condition", "self.name == 'Plain' and factor == 4"}};
    editor.body("setBreakpoints", {{"source", {{"path", file}}}, {"breakpoints", json::array({there})}});
    editor.event("stopped");
    editor.frames = editor.body("stackTrace", {{"threadId", 1}})["stackFrames"];
    editor.expect(!editor.frames.empty(), "a stack");
    if (editor.frames.empty())
      return;
    editor.same(editor.frames[0].value("name", std::string()), std::string("onUpdate"), "its name");
    editor.same(editor.value(editor.scope("Script"), "factor"), std::string("4"), "the script's variable");
    editor.evaluate("factor = 5");
    editor.same(editor.evaluate("factor"), std::string("5"), "assigned");
    editor.body("setBreakpoints", {{"source", {{"path", file}}}, {"breakpoints", json::array()}});
    editor.go();
  });
  steps.step(1, [&engine] { CHECK(!engine.scripts().lua()["factor"].valid()); }); // and not a global of the game
}

TEST_CASE(lua_debugger_conditions_messages_and_expressions) {
  CHECK(engine.scripts().startDebugger(0, false));
  const int port = engine.scripts().debuggerPort();
  debugged(engine);
  drive(
      steps,
      [port](Editor &editor) {
        json conditional = at("after");
        conditional["condition"] = "count == 5 and self.frames == 5";
        editor.begin(port, json::array({conditional}));
        editor.stops("breakpoint", "after");
        editor.same(editor.evaluate("count"), std::string("5"), "it stopped when the condition held");
        editor.same(editor.evaluate("self.name .. speed"), std::string("\"Subject3\""), "an expression");
        editor.same(editor.evaluate("1, 'two'"), std::string("1, \"two\""), "two values");
        editor.same(editor.evaluate("Guard.legs"), std::string("2"), "through a metatable");
        editor.expect(editor.evaluate("nothing.at.all").rfind("error: ", 0) == 0, "an expression that fails");
        editor.expect(editor.evaluate("1 +").rfind("error: ", 0) == 0, "one that does not compile");
        editor.expect(editor.evaluate("wait(1)").rfind("error: ", 0) == 0, "one that cannot wait");
        editor.expect(editor.evaluate("(function() while true do end end)()").find("too long") != std::string::npos,
                      "one that never ends");
        // An assignment reaches the function: a local, one from outside, a field
        editor.evaluate("count = 41");
        editor.evaluate("speed = 7");
        editor.evaluate("self.mark = dt > 0");
        editor.same(editor.evaluate("count + speed"), std::string("48"), "what was assigned");

        // What a function it calls changes stays changed
        editor.same(editor.evaluate("bump() + bump()"), std::string("3"), "a function called");
        editor.same(editor.evaluate("calls"), std::string("2"), "what that function changed");
        editor.expect(!editor.request("evaluate", {{"expression", 5}}).value("success", true),
                      "an expression that is not a text");

        // On the empty line of add: moved to the next with code. A message, and no stop.
        json message{{"line", lineOf("add") + 1}, {"logMessage", "sum is {sum}, {oops.x}"}};
        json broken = at("last");
        broken["condition"] = "no.such.thing";
        const json told = editor.setBreakpoints(json::array({message, broken}));
        editor.same(told[0].value("line", 0), lineOf("return"), "the breakpoint of an empty line");
        editor.go();
        editor.stops("breakpoint", "last"); // its condition fails: it stops and says so
        const bool complained = editor.prints("condition failed");
        editor.go();
        editor.stops("breakpoint", "last");
        const bool logged = editor.prints("sum is ");
        editor.expect(complained, "a condition that fails says so");
        editor.expect(logged, "the message of a line");
        editor.setBreakpoints(json::array());
        editor.go();
      },
      [&engine] {
        sol::state &lua = engine.scripts().lua();
        CHECK(lua.script("return subject.mark == true").get<bool>());
        CHECK(lua.script("return subject.frames >= 42").get<bool>()); // from the local that was changed
      });
}

TEST_CASE(lua_debugger_stops_where_a_script_fails) {
  CHECK(engine.scripts().startDebugger(0, false));
  const int port = engine.scripts().debuggerPort();
  debugged(engine);
  drive(steps, [port](Editor &editor) {
    editor.begin(port, json::array({at("update")}));
    editor.stops("breakpoint", "update");
    editor.evaluate("self.failsLater = true");
    editor.setBreakpoints(json::array());
    editor.go();
    editor.stops("exception", "routine");
    editor.expect(editor.text.find("broken in a coroutine 5") != std::string::npos, "the error: " + editor.text);
    editor.same(editor.value(editor.scope("Locals"), "inside"), std::string("5"),
                "a local of the coroutine that failed");
    editor.same(editor.evaluate("inside * 2"), std::string("10"), "an expression there");
    editor.setBreakpoints(json::array({at("update")}));
    editor.go();
    editor.stops("breakpoint", "update");
    editor.evaluate("self.failsTimer = true");
    editor.setBreakpoints(json::array());
    editor.go();
    editor.stops("exception", "timer"); // a function the engine keeps
    editor.setBreakpoints(json::array({at("update")}));
    editor.go();
    editor.stops("breakpoint", "update");
    editor.evaluate("self.fails = true");
    editor.setBreakpoints(json::array());
    editor.go();
    editor.stops("exception", "error"); // and not for the one before, which the script catches
    editor.expect(editor.text.find("broken on purpose") != std::string::npos, "the error: " + editor.text);
    editor.same(editor.value(editor.open(editor.scope("Locals")["enemy"]), "name"), std::string("\"Guard\""),
                "a local where it failed");
    editor.go();
  });
  // The script is told of as without a debugger
  steps.step(2, [&engine] { CHECK(engine.scripts().getLastError().find("broken on purpose") != std::string::npos); });
}

TEST_CASE(lua_debugger_pauses_a_script_that_never_ends) {
  CHECK(engine.scripts().startDebugger(0, false));
  const int port = engine.scripts().debuggerPort();
  debugged(engine);
  drive(steps, [port](Editor &editor) {
    editor.begin(port, json::array({at("update")}));
    editor.stops("breakpoint", "update");
    editor.evaluate("self.spins = true");
    editor.setBreakpoints(json::array());
    editor.go();
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    editor.body("pause", {{"threadId", 1}});
    editor.same(editor.event("stopped").value("reason", std::string()), std::string("pause"), "the pause");
    editor.frames = editor.body("stackTrace", {{"threadId", 1}})["stackFrames"];
    editor.expect(editor.evaluate("self.turns").size() > 1, "it was turning");
    editor.evaluate("self.spins = nil");
    // Leaving while it is paused lets the game go on, with no breakpoint left
    editor.setBreakpoints(json::array({at("update")}));
    editor.leave();
  });
  auto frames = std::make_shared<double>(0.0);
  steps.step(3, [&engine, frames] {
    CHECK(!engine.scripts().lua()["subject"]["spins"].valid());
    *frames = engine.scripts().lua().script("return subject.frames").get<double>();
  });
  steps.step(5, [&engine, frames] {
    CHECK(engine.scripts().lua().script("return subject.frames").get<double>() >= *frames + 4.0);
  });
}

TEST_CASE(lua_debugger_one_editor_and_no_web_page) {
  CHECK(engine.scripts().startDebugger(0, false));
  const int port = engine.scripts().debuggerPort();
  CHECK(engine.scripts().startDebugger(0, false)); // again: the same
  CHECK_EQ(engine.scripts().debuggerPort(), port);
  debugged(engine);
  drive(steps, [port](Editor &editor) {
    {
      Editor page;
      editor.expect(page.connect(port), "no connection");
      page.sendRaw("POST / HTTP/1.1\r\nContent-Length: 60\r\n\r\nContent-Length: 40\r\n\r\n{\"type\":\"request\"}");
      editor.expect(page.closed(), "a web page's request is dropped");
    }
    {
      Editor huge;
      editor.expect(huge.connect(port), "no connection");
      huge.sendRaw("Content-Length: 99999999999999999999\r\n\r\n");
      editor.expect(huge.closed(), "a message too big is dropped");
    }
    editor.begin(port);
    Editor second;
    editor.expect(second.connect(port) && second.closed(), "a second editor is turned away");

    // What makes no sense is answered, and the session goes on
    editor.expect(!editor.request("noSuchThing").value("success", true), "an unknown command");
    editor.expect(!editor.request("setBreakpoints", {{"source", 5}}).value("success", true), "wrong arguments");
    editor.expect(!editor.request("stackTrace", {{"threadId", "one"}}).value("success", true), "a wrong type");
    editor.sendRaw(DebugChannel::frame("{not json") + DebugChannel::frame("[1]") + DebugChannel::frame("{\"type\":7}"));
    editor.expect(editor.body("scopes", {{"frameId", 999}})["scopes"].empty(), "a frame that is not there");
    editor.expect(editor.body("variables", {{"variablesReference", 7}})["variables"].empty(), "nor a variable");
    editor.go(); // it runs already
    editor.same(editor.evaluate("1 + 1"), std::string("2"), "an expression while it runs");
    const json told = editor.body(
        "setBreakpoints", {{"source", {{"path", fixture() + ".none"}}}, {"breakpoints", json::array({{{"line", 1}}})}});
    editor.expect(!told["breakpoints"][0].value("verified", true), "a file that is not there");
    editor.body("disconnect");
    editor.leave();
    // And another may come after it
    Editor next;
    next.begin(port, json::array({at("update")}));
    next.stops("breakpoint", "update");
    next.go();
    editor.problems.insert(editor.problems.end(), next.problems.begin(), next.problems.end());
  });
}

// VS Code connecting to a game that is already open: it asks the editor's server for the port
TEST_CASE(lua_debugger_attaches_to_an_open_game) {
  CHECK(engine.editing().startMcp(0));
  const int mcp = engine.editing().mcpPort();
  CHECK_EQ(engine.scripts().debuggerPort(), 0); // nothing listens until then
  debugged(engine);
  drive(steps, [mcp](Editor &editor) {
    const auto evil = localHttpRequest(mcp, "POST", "/lua-debugger", "", {{"Origin", "https://evil.example"}});
    editor.expect(evil && evil->first == 403, "a web page is refused");
    const auto get = localHttpRequest(mcp, "GET", "/lua-debugger", "");
    editor.expect(get && get->first == 405, "only a POST starts it");
    const auto answer = localHttpRequest(mcp, "POST", "/lua-debugger", "");
    editor.expect(answer && answer->first == 200, "the port is told");
    if (!answer || answer->first != 200)
      return;
    const int port = json::parse(answer->second).value("port", 0);
    editor.begin(port, json::array({at("update")}));
    editor.stops("breakpoint", "update");
    editor.evaluate("print('seen by the editor')");
    editor.expect(editor.prints("seen by the editor"),
                  "what scripts print goes to an editor that did not start the game");
    editor.body("disconnect");
  });
  steps.step(3, [&engine] { CHECK(engine.scripts().lua().script("return subject.frames").get<double>() > 1.0); });
}

// --lua-debugger: the first line of the first script waits for the editor
TEST_CASE(lua_debugger_waits_before_the_first_script) {
  CHECK(engine.scripts().startDebugger(0, true));
  const int port = engine.scripts().debuggerPort();
  auto editor = std::make_shared<Editor>();
  auto done = std::async(std::launch::async, [port, editor] {
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    editor->begin(port, json::array({at("top")}));
    editor->stops("breakpoint", "top");
    if (!editor->frames.empty())
      editor->same(editor->frames[0].value("name", std::string()), std::string("(the file)"), "a file's own code");
    editor->go();
  });
  CHECK(engine.scripts().runSideScript(fixture()));
  done.wait();
  for (const std::string &problem : editor->problems)
    testing::fail(__FILE__, __LINE__, problem);
}

// The game VS Code started ends with the session, even in a script with no end, and with what scripts did to the scene
// not asked about
TEST_CASE(lua_debugger_closes_the_game_it_started) {
  testing::context().expectsEnd = true;
  CHECK(engine.scripts().startDebugger(0, false));
  const int port = engine.scripts().debuggerPort();
  debugged(engine);
  drive(steps, [port](Editor &editor) {
    editor.begin(port, json::array({at("update")}), "launch");
    editor.stops("breakpoint", "update");
    editor.evaluate("self.spins = true");
    editor.setBreakpoints(json::array());
    editor.go();
    editor.leave(); // VS Code closed, or fell
  });
  steps.step(100000, [] { testing::fail(__FILE__, __LINE__, "the game went on"); });
}

// VS Code's Stop: its last request is answered though the game is closing, or it would wait for two seconds
TEST_CASE(lua_debugger_says_goodbye_when_stopped) {
  testing::context().expectsEnd = true;
  CHECK(engine.scripts().startDebugger(0, false));
  const int port = engine.scripts().debuggerPort();
  debugged(engine);
  drive(steps, [port](Editor &editor) {
    editor.expect(editor.connect(port), "no connection");
    editor.body("initialize");
    editor.request("launch");
    editor.body("configurationDone");
    editor.body("pause", {{"threadId", 1}});
    editor.event("stopped");
    // A file the editor never named: the path is one it can open as its own, not "bin/../assets"
    const json frames = editor.body("stackTrace", {{"threadId", 1}}).value("stackFrames", json::array());
    editor.expect(!frames.empty(), "a stack when paused");
    for (const json &frame : frames)
      editor.expect(frame["source"].value("path", std::string("..")).find("..") == std::string::npos,
                    "a clean path: " + frame.dump());
    editor.body("terminate");
    editor.event("terminated");
    editor.body("disconnect");
    editor.expect(editor.closed(), "the connection ends with the game");
  });
  steps.step(100000, [] { testing::fail(__FILE__, __LINE__, "the game went on"); });
}

// Stop with something edited and not saved: the editor asks, and after a Cancel the scripts go on as before
TEST_CASE(lua_debugger_lets_the_game_stay) {
  sol::state lua;
  lua.open_libraries(sol::lib::base);
  int asked = 0;
  LuaDebugger::Host host;
  host.pushFields = [](lua_State *, int) { return false; };
  host.pushScript = [](lua_State *, lua_State *, const std::string &) { return false; };
  host.waiting = [] { return std::vector<std::pair<int, lua_State *>>(); };
  host.pathOf = [](const std::string &name) { return name; };
  host.paused = [](bool) {};
  host.close = [&asked] {
    ++asked;
    return false;
  };
  LuaDebugger debugger(lua.lua_state(), std::move(host));
  CHECK(debugger.listen(0));
  Editor editor;
  auto done = std::async(std::launch::async, [&editor, port = debugger.port()] {
    editor.begin(port, json::array(), "launch");
    editor.body("terminate");
    editor.body("disconnect");
  });
  while (done.wait_for(std::chrono::milliseconds(5)) != std::future_status::ready)
    debugger.poll();
  debugger.poll();
  for (const std::string &problem : editor.problems)
    testing::fail(__FILE__, __LINE__, problem);
  CHECK_EQ(asked, 1);
  CHECK(!debugger.connected());
  const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(2300);
  bool runs = true;
  while (runs && std::chrono::steady_clock::now() < end)
    runs = lua.safe_script("local n = 0\nfor i = 1, 1000 do\n n = n + i\nend", sol::script_pass_on_error).valid();
  CHECK(runs);
}

TEST_CASE(lua_debugger_is_not_in_a_game_for_players) {
  DeveloperTools::setEnabled(false);
  CHECK(!engine.scripts().startDebugger(0, false));
  CHECK_EQ(engine.scripts().debuggerPort(), 0);
  const char *arguments[] = {"game", "--lua-debugger", "5000"};
  CHECK_EQ(Engine::parseCommandLine(3, const_cast<char **>(arguments)).luaDebuggerPort, 0);
  DeveloperTools::setEnabled(true);
  CHECK_EQ(Engine::parseCommandLine(3, const_cast<char **>(arguments)).luaDebuggerPort, 5000);
}

TEST_CASE(lua_debugger_knows_the_lines_with_code) {
  lua_State *lua = engine.scripts().lua().lua_state();
  const std::set<int> lines = luaLinesWithCode(lua, "-- a comment\n"        // 1
                                                    "local a = 1\n"         // 2
                                                    "\n"                    // 3
                                                    "if a then\n"           // 4
                                                    "  a = 2\n"             // 5
                                                    "else\n"                // 6
                                                    "  a = 3\n"             // 7
                                                    "end\n"                 // 8
                                                    "function f(...)\n"     // 9
                                                    "  return function()\n" // 10
                                                    "    return ...\n"      // 11: does not compile here
                                                    "  end\n"
                                                    "end\n");
  CHECK(lines.empty());
  const std::set<int> good =
      luaLinesWithCode(lua, "-- a comment\nlocal a = 1\n\nif a then\n  a = 2\nelse\n  a = 3\nend\n"
                            "function f(...)\n  local b = ...\n  return function()\n    b = 1\n"
                            "  end\nend\n");
  CHECK(good == std::set<int>({2, 4, 5, 7, 9, 10, 12, 13, 14}));
  // Far apart, and many: Lua keeps those lines another way
  std::string far = "local a = 1" + std::string(500, '\n') + "a = 2\n";
  for (int i = 0; i < 300; ++i)
    far += "a = a + 1\n";
  const std::set<int> many = luaLinesWithCode(lua, far);
  CHECK(many.count(1) == 1 && many.count(2) == 0 && many.count(501) == 1 && many.count(801) == 1);
  CHECK_EQ(many.size(), size_t(302));
}
