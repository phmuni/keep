#include "scripting/debugger/luaDebugger.h"

#include "foundation/logger.h"
#include "scripting/debugger/debugChannel.h"
#include "scripting/debugger/luaInspector.h"
#include "scripting/debugger/luaLines.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <bitset>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <sol/sol.hpp>
#include <stdexcept>
#include <unordered_map>

using nlohmann::json;

namespace {
constexpr int kRunning = 1;         // the thread that runs scripts, for the editor; coroutines that wait are after it
constexpr int kFirstWaiting = 1000; // + the routine's id
constexpr Uint64 kClosingMs = 2000; // for a script to return by itself once the game is to close
constexpr Uint64 kGoodbyeMs = 500;  // for the editor's last request, once told that the game ends

LuaDebugger *s_debugger = nullptr; // Lua's hooks take no argument

// The same file, however it was written
std::string keyOf(const std::string &path) {
  std::error_code error;
  const std::filesystem::path asked = std::filesystem::u8path(path);
  const std::filesystem::path real = std::filesystem::weakly_canonical(asked, error);
  std::string key = (error ? asked.lexically_normal() : real).generic_u8string();
#ifdef _WIN32
  std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return std::tolower(c); });
#endif
  return key;
}

bool isClosing() { return SDL_HasEvent(SDL_EVENT_QUIT) || SDL_HasEvent(SDL_EVENT_WINDOW_CLOSE_REQUESTED); }
} // namespace

struct LuaDebugger::Impl {
  struct Breakpoint {
    std::string condition, message;
    bool complained = false; // of a condition that raised an error: told once
  };
  using Breakpoints = std::map<int, Breakpoint>; // by line
  struct File {
    std::string path, key;
  };
  enum class Step { None, In, Over, Out };

  lua_State *lua; // the main one
  Host host;
  LuaInspector inspector;
  DebugChannel channel;
  int sequence = 1;

  bool session = false; // an editor is there: the hook is set
  bool ready = false;   // and said where to stop
  bool paused = false, pauseAsked = false, evaluating = false, stopOnErrors = true;
  bool launched = false; // by the editor, and closes with it
  Uint64 closing = 0;    // since when it is to close
  bool asks = false;     // whether to: then only until the next frame, for the question to appear at all
  bool ended = false;    // the engine is going: only a goodbye is still answered
  bool sendsLog = false; // to an editor that did not start the game, and does not read what it prints
  uint64_t logSent = 0;

  std::unordered_map<std::string, Breakpoints> breakpoints; // by file (keyOf)
  std::bitset<4096> lines; // the lines that have one in some file, modulo its size: a quick no for all the others
  std::unordered_map<std::string, File> files;        // by chunk name
  std::unordered_map<std::string, std::string> asked; // the path the editor gave, by file: it opens that same one

  Step step = Step::None;
  lua_State *stepThread = nullptr;
  int stepDepth = 0, stepRef = LUA_NOREF; // (kept, so that no other thread gets its address)

  lua_State *at = nullptr;                 // paused here
  std::vector<LuaInspector::Frame> frames; // told to the editor in this pause; an id is the place here, from 1
  std::vector<int> waitingTold;
  std::unordered_map<lua_State *, int> held; // the threads of `frames`: what is evaluated may end a coroutine

  Impl(lua_State *state, Host given)
      : lua(state), host(std::move(given)), inspector(
                                                state, [this](lua_State *l, int i) { return host.pushFields(l, i); },
                                                [this](lua_State *l, lua_State *thread, const std::string &source) {
                                                  return host.pushScript(l, thread, source);
                                                }) {}

  // --- Messages
  // -------------------------------------------------------------------------------------------------------

  void send(json message) {
    message["seq"] = sequence++;
    channel.send(message);
  }
  void event(const char *name, json body = json::object()) {
    send({{"type", "event"}, {"event", name}, {"body", std::move(body)}});
  }
  void print(const std::string &text, const char *category) {
    event("output", {{"category", category}, {"output", text + "\n"}});
  }

  void handleAll() {
    if (!channel.pending())
      return;
    for (DebugChannel::Event &one : channel.take()) {
      if (one.kind == DebugChannel::Event::Kind::Disconnected)
        endSession();
      else if (one.kind == DebugChannel::Event::Kind::Message && one.message.value("type", json()) == "request")
        answer(one.message);
    }
  }

  void answer(const json &request) {
    const json name = request.value("command", json());
    const std::string command = name.is_string() ? name.get<std::string>() : "";
    json response{{"type", "response"}, {"request_seq", request.value("seq", json(0))}, {"command", command}};
    std::string error;
    json body;
    try {
      if (ended && command != "disconnect")
        throw std::runtime_error("the game is closing");
      const auto arguments = request.find("arguments");
      body = handle(command, arguments != request.end() && arguments->is_object() ? *arguments : json::object(), error);
    } catch (const std::exception &wrong) { // an argument of another type
      error = wrong.what();
    }
    response["success"] = error.empty();
    if (error.empty())
      response["body"] = body.is_null() ? json::object() : body;
    else
      response["message"] = error;
    send(response);
    if (command == "initialize")
      event("initialized"); // it may tell its breakpoints now
    else if (command == "disconnect")
      endSession();
  }

  json handle(const std::string &command, const json &arguments, std::string &error) {
    if (command == "initialize") {
      beginSession();
      return {{"supportsConfigurationDoneRequest", true},
              {"supportsConditionalBreakpoints", true},
              {"supportsLogPoints", true},
              {"supportsEvaluateForHovers", true},
              {"supportsTerminateRequest", true},
              {"exceptionBreakpointFilters",
               json::array({{{"filter", "errors"},
                             {"label", "Script errors"},
                             {"description", "Stop where a script raises an error that it does not catch"},
                             {"default", true}}})}};
    }
    if (command == "launch" || command == "attach") {
      sendsLog = command == "attach";
      launched = !sendsLog;
      logSent = Logger::lastSequence();
      return {};
    }
    if (command == "configurationDone") {
      ready = true;
      return {};
    }
    if (command == "setBreakpoints")
      return setBreakpoints(arguments);
    if (command == "setExceptionBreakpoints") {
      const std::vector<std::string> filters = arguments.value("filters", std::vector<std::string>{});
      stopOnErrors = std::find(filters.begin(), filters.end(), "errors") != filters.end();
      return {};
    }
    if (command == "threads")
      return threads();
    if (command == "stackTrace")
      return stackTrace(arguments.value("threadId", kRunning), arguments.value("startFrame", 0),
                        arguments.value("levels", 0));
    if (command == "scopes") {
      const LuaInspector::Frame *frame = frameOf(arguments);
      return {{"scopes", frame ? inspector.scopes(*frame) : json::array()}};
    }
    if (command == "variables")
      return {{"variables", paused ? inspector.variables(arguments.value("variablesReference", 0)) : json::array()}};
    if (command == "evaluate")
      return evaluate(arguments, error);
    if (command == "continue") {
      paused = false;
      return {{"allThreadsContinued", true}};
    }
    if (command == "next" || command == "stepIn" || command == "stepOut") {
      beginStep(command == "next"     ? Step::Over
                : command == "stepIn" ? Step::In
                                      : Step::Out,
                arguments.value("threadId", kRunning));
      return {};
    }
    if (command == "pause") {
      pauseAsked = !paused;
      return {};
    }
    if (command == "terminate") {
      launched = false; // once is enough
      close();
      return {};
    }
    if (command != "disconnect")
      error = "the engine's Lua debugger does not know \"" + command + "\"";
    return {};
  }

  void beginSession() {
    session = true;
    ready = false;
    stopOnErrors = true;
    lua_sethook(lua, &hook, LUA_MASKLINE, 0); // and every coroutine made from now on
  }

  void close() {
    paused = pauseAsked = false;
    endStep();
    closing = std::max<Uint64>(SDL_GetTicks(), 1);
    asks = !host.close();
  }

  // A frame went by after it asked: no script is in the way, and the game may go on
  void afterAsking() {
    if (!std::exchange(asks, false))
      return;
    closing = 0;
    if (!session)
      lua_sethook(lua, nullptr, 0, 0);
  }

  void endSession() {
    if (std::exchange(launched, false))
      close();
    session = ready = paused = pauseAsked = sendsLog = false;
    breakpoints.clear();
    lines.reset();
    asked.clear();
    files.clear();
    endStep();
    if (closing == 0)
      lua_sethook(lua, nullptr, 0, 0); // the coroutines' ones take themselves away
  }

  // --- Breakpoints
  // ----------------------------------------------------------------------------------------------------

  json setBreakpoints(const json &arguments) {
    const std::string path = arguments.at("source").at("path").get<std::string>();
    const std::string key = keyOf(path);
    asked[key] = path;
    files.clear(); // (a file may be somewhere else since)

    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    const bool read = file.good();
    const std::string source((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const std::set<int> withCode = luaLinesWithCode(lua, source);

    Breakpoints &here = breakpoints[key];
    here.clear();
    json told = json::array();
    for (const json &one : arguments.value("breakpoints", json::array())) {
      int line = one.at("line").get<int>();
      if (!read) {
        told.push_back({{"verified", false}, {"line", line}, {"message", "The file cannot be read"}});
        continue;
      }
      // On an empty line or a comment: the next line that runs. One that does not compile keeps them where they are.
      if (!withCode.empty()) {
        const auto next = withCode.lower_bound(line);
        line = next != withCode.end() ? *next : *withCode.rbegin();
      }
      here[line] = {one.value("condition", ""), one.value("logMessage", "")};
      told.push_back({{"verified", true}, {"line", line}});
    }

    lines.reset();
    for (const auto &[name, set] : breakpoints)
      for (const auto &entry : set)
        lines.set(static_cast<size_t>(entry.first) % lines.size());
    return {{"breakpoints", told}};
  }

  const File &fileOf(const char *source) {
    const auto found = files.find(source);
    if (found != files.end())
      return found->second;
    File file;
    std::error_code failed;
    const auto path = std::filesystem::absolute(std::filesystem::u8path(host.pathOf(source + 1)), failed);
    file.path = failed ? host.pathOf(source + 1) : path.lexically_normal().u8string(); // the editor would open "a/../b"
    file.key = keyOf(file.path);
    if (const auto same = asked.find(file.key); same != asked.end())
      file.path = same->second;
    return files[source] = std::move(file);
  }

  // Whether to stop at the breakpoint of this line, if it has one
  bool stopsHere(lua_State *thread, const lua_Debug &ar) {
    const auto file = breakpoints.find(fileOf(ar.source).key);
    if (file == breakpoints.end())
      return false;
    const auto found = file->second.find(ar.currentline);
    if (found == file->second.end())
      return false;
    Breakpoint &breakpoint = found->second;
    const LuaInspector::Frame frame{thread, 0};
    evaluating = true;
    bool stops = true;
    if (std::string error;
        !breakpoint.condition.empty() && !inspector.isTrue(frame, breakpoint.condition, stops, error)) {
      stops = true; // not passed over in silence
      if (!std::exchange(breakpoint.complained, true))
        print("The breakpoint's condition failed: " + error, "stderr");
    }
    if (stops && !breakpoint.message.empty()) {
      print(filled(breakpoint.message, frame), "console");
      stops = false;
    }
    inspector.clear();
    evaluating = false;
    return stops;
  }

  // A log message with the values of its {expressions}
  std::string filled(const std::string &message, const LuaInspector::Frame &frame) {
    std::string out;
    for (size_t i = 0; i < message.size(); ++i) {
      const size_t end = message[i] == '{' ? message.find('}', i) : std::string::npos;
      if (end == std::string::npos) {
        out += message[i];
        continue;
      }
      json value;
      std::string error;
      out += inspector.evaluate(&frame, message.substr(i + 1, end - i - 1), value, error)
                 ? value["value"].get<std::string>()
                 : "<" + error + ">";
      i = end;
    }
    return out;
  }

  // --- Running, line by line
  // ------------------------------------------------------------------------------------------

  static void hook(lua_State *thread, lua_Debug *ar) {
    Impl *impl = s_debugger ? s_debugger->m_impl.get() : nullptr;
    if (impl && impl->closing > 0) {
      // A loop with no end would keep the game open: it ends here, with nothing of C++ on the way
      if (!impl->evaluating && SDL_GetTicks() - impl->closing > kClosingMs)
        luaL_error(thread, "the debugger closed the game");
    } else if (impl && impl->session) {
      impl->onLine(thread, *ar);
    } else {
      lua_sethook(thread, nullptr, 0, 0); // of an editor that left
    }
  }

  void onLine(lua_State *thread, lua_Debug &ar) {
    if (paused || evaluating) // a script's function, called by what the editor asked
      return;
    if (channel.pending()) { // here too, and not once a frame alone: a script may never end
      handleAll();
      if (!session)
        return;
    }
    const char *reason = pauseAsked ? "pause" : step != Step::None && stepEnds(thread) ? "step" : nullptr;
    if (!reason && !lines[static_cast<size_t>(ar.currentline) % lines.size()])
      return;
    lua_getinfo(thread, "S", &ar);
    if (ar.source[0] != '@') // the engine's, or typed somewhere: no file to show
      return;
    if (stopsHere(thread, ar))
      pause(thread, "breakpoint", "");
    else if (reason)
      pause(thread, reason, "");
  }

  static int depthOf(lua_State *thread) {
    int depth = 0;
    lua_Debug ar;
    while (lua_getstack(thread, depth, &ar))
      ++depth;
    return depth;
  }

  void beginStep(Step kind, int threadId) {
    endStep();
    step = kind;
    stepThread = threadOf(threadId);
    if (stepThread) {
      stepDepth = depthOf(stepThread);
      lua_pushthread(stepThread);
      stepRef = luaL_ref(stepThread, LUA_REGISTRYINDEX);
    } else {
      step = Step::None;
    }
    paused = false;
  }

  void endStep() {
    step = Step::None;
    stepThread = nullptr;
    luaL_unref(lua, LUA_REGISTRYINDEX, std::exchange(stepRef, LUA_NOREF));
  }

  bool stepEnds(lua_State *thread) {
    if (step == Step::In)
      return true;
    if (thread == stepThread)
      return depthOf(thread) <= (step == Step::Over ? stepDepth : stepDepth - 1);
    // Another one, which the script stepped over; unless its own is over, and there is nothing left to step in
    lua_Debug ar;
    const int status = lua_status(stepThread);
    return status != LUA_YIELD && (status != LUA_OK || lua_getstack(stepThread, 0, &ar) == 0);
  }

  // --- Paused
  // ---------------------------------------------------------------------------------------------------------

  void pause(lua_State *thread, const char *reason, const std::string &error) {
    if (isClosing())
      return;
    paused = true;
    pauseAsked = false;
    at = thread;
    endStep();
    host.paused(true);
    json stopped{{"reason", reason}, {"threadId", kRunning}, {"allThreadsStopped", true}};
    if (!error.empty()) {
      stopped["description"] = "Script error";
      stopped["text"] = error;
    }
    event("stopped", std::move(stopped));
    while (paused) {
      channel.wait(10);
      handleAll();
      sendLog();
      SDL_PumpEvents(); // the system sees that the window lives
      if (isClosing() && paused) {
        paused = false;
        event("continued", {{"threadId", kRunning}, {"allThreadsContinued", true}});
      }
      // What was pressed meanwhile was not for the game. Releases stay, so that nothing sticks down.
      SDL_FlushEvent(SDL_EVENT_KEY_DOWN);
      SDL_FlushEvent(SDL_EVENT_TEXT_INPUT);
      SDL_FlushEvent(SDL_EVENT_MOUSE_MOTION);
      SDL_FlushEvent(SDL_EVENT_MOUSE_BUTTON_DOWN);
      SDL_FlushEvent(SDL_EVENT_MOUSE_WHEEL);
    }
    forgetFrames();
    at = nullptr;
    for (const int id : std::exchange(waitingTold, {}))
      event("thread", {{"reason", "exited"}, {"threadId", id}}); // told of while paused, and not while it runs
    host.paused(false);
  }

  lua_State *threadOf(int id) {
    if (id == kRunning)
      return at;
    for (const auto &[routine, thread] : host.waiting())
      if (routine + kFirstWaiting == id)
        return thread;
    return nullptr;
  }

  // The line of a file where a thread is: that of the innermost function with one
  std::string placeOf(lua_State *thread) {
    lua_Debug ar;
    for (int level = 0; lua_getstack(thread, level, &ar); ++level) {
      lua_getinfo(thread, "Sl", &ar);
      if (ar.currentline > 0 && ar.source[0] == '@')
        return std::string(ar.short_src) + ":" + std::to_string(ar.currentline);
    }
    return "";
  }

  json threads() {
    json list = json::array({{{"id", kRunning}, {"name", "Scripts"}}});
    waitingTold.clear();
    if (paused)
      for (const auto &[routine, thread] : host.waiting()) {
        if (thread == at)
          continue;
        waitingTold.push_back(routine + kFirstWaiting);
        list.push_back({{"id", waitingTold.back()}, {"name", "Waiting at " + placeOf(thread)}});
      }
    return {{"threads", list}};
  }

  void hold(lua_State *thread) {
    if (held.count(thread) > 0 || !lua_checkstack(thread, 1))
      return;
    lua_pushthread(thread);
    held[thread] = luaL_ref(thread, LUA_REGISTRYINDEX);
  }

  void forgetFrames() {
    inspector.clear();
    frames.clear();
    for (const auto &[thread, reference] : std::exchange(held, {}))
      luaL_unref(lua, LUA_REGISTRYINDEX, reference);
  }

  json stackTrace(int threadId, int first, int count) {
    json list = json::array();
    int total = 0;
    const auto add = [&](lua_State *thread) {
      lua_Debug ar;
      for (int level = 0; lua_getstack(thread, level, &ar); ++level) {
        lua_getinfo(thread, "nSl", &ar);
        if (ar.currentline < 0 || ar.source[0] != '@')
          continue; // the engine's
        const int place = total++;
        if (place < first || (count > 0 && place >= first + count))
          continue;
        frames.push_back({thread, level});
        hold(thread);
        const File &file = fileOf(ar.source);
        list.push_back(
            {{"id", frames.size()},
             {"name", inspector.functionName(frames.back(), ar)},
             {"line", ar.currentline},
             {"column", 1},
             {"source", {{"name", std::filesystem::u8path(file.path).filename().u8string()}, {"path", file.path}}}});
      }
    };
    if (lua_State *thread = paused ? threadOf(threadId) : nullptr) {
      add(thread);
      if (threadId == kRunning && thread != lua)
        add(lua); // what started or resumed the coroutine
    }
    return {{"stackFrames", list}, {"totalFrames", total}};
  }

  const LuaInspector::Frame *frameOf(const json &arguments) {
    const int id = arguments.value("frameId", 0);
    return paused && id >= 1 && id <= static_cast<int>(frames.size()) ? &frames[static_cast<size_t>(id - 1)] : nullptr;
  }

  json evaluate(const json &arguments, std::string &error) {
    const LuaInspector::Frame *found = frameOf(arguments);
    const LuaInspector::Frame frame = found ? *found : LuaInspector::Frame{};
    const std::string expression = arguments.value("expression", ""); // (one that is not a text ends here)
    json value;
    evaluating = true;
    const bool ok = inspector.evaluate(found ? &frame : nullptr, expression, value, error);
    evaluating = false;
    if (!paused) { // nothing can be opened once the script goes on
      inspector.clear();
      value["variablesReference"] = 0;
    }
    if (!ok)
      return {};
    value["result"] = value["value"];
    value.erase("value");
    value.erase("name");
    return value;
  }

  void sendLog() {
    if (!sendsLog || Logger::lastSequence() == logSent)
      return;
    for (const Logger::Line &line : Logger::recent(logSent)) {
      logSent = line.sequence;
      print(line.text, line.level >= Logger::Level::Warn ? "stderr" : "stdout");
    }
  }
};

LuaDebugger::LuaDebugger(lua_State *lua, Host host) : m_impl(std::make_unique<Impl>(lua, std::move(host))) {
  s_debugger = this;
}

LuaDebugger::~LuaDebugger() {
  m_impl->launched = false; // it is closing
  m_impl->ended = true;
  if (m_impl->session) {
    m_impl->event("terminated");
    // The editor says goodbye, and waits two seconds for an answer that a closed connection would not give
    for (const Uint64 end = SDL_GetTicks() + kGoodbyeMs; m_impl->session && SDL_GetTicks() < end;) {
      m_impl->channel.wait(10);
      m_impl->handleAll();
    }
  }
  m_impl->endSession();
  m_impl->channel.stop();
  if (s_debugger == this)
    s_debugger = nullptr;
}

bool LuaDebugger::listen(int port) {
  if (m_impl->channel.running())
    return true;
  if (!m_impl->channel.start(port)) {
    LOG_W("[Lua debugger] Could not listen on port %d (taken by another program)", port);
    return false;
  }
  LOG_I("[Lua debugger] Listening on port %d", this->port());
  return true;
}

int LuaDebugger::port() const { return m_impl->channel.running() ? m_impl->channel.port() : 0; }
bool LuaDebugger::connected() const { return m_impl->session; }

void LuaDebugger::waitForEditor(double seconds) {
  if (!m_impl->channel.running())
    return;
  const Uint64 end = SDL_GetTicks() + static_cast<Uint64>(seconds * 1000.0);
  while (!m_impl->ready && SDL_GetTicks() < end && !isClosing()) {
    m_impl->channel.wait(10);
    m_impl->handleAll();
    SDL_PumpEvents();
  }
  if (!m_impl->ready)
    LOG_W("[Lua debugger] No editor connected: the game goes on without one");
}

void LuaDebugger::poll() {
  m_impl->afterAsking();
  m_impl->handleAll();
  m_impl->sendLog();
}

void LuaDebugger::resuming(lua_State *thread) {
  if (m_impl->session)
    lua_sethook(thread, &Impl::hook, LUA_MASKLINE, 0);
}

void LuaDebugger::onError(lua_State *lua, const std::string &message) {
  Impl &impl = *m_impl;
  if (!impl.ready || !impl.stopOnErrors || impl.paused || impl.evaluating || impl.closing > 0 ||
      impl.placeOf(lua).empty())
    return;
  impl.pause(lua, "exception", message);
}
