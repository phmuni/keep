#pragma once
// The connection the Lua debugger is driven through: a TCP port of this machine (127.0.0.1) and messages framed as the
// Debug Adapter Protocol frames them (a `Content-Length: n` line, an empty line, n bytes of JSON). A thread reads them
// into a list the engine takes; sending is done from the engine's thread.
//
// One editor at a time: a second one is turned away until the first leaves. A connection that starts with anything but
// `Content-Length:` is dropped at once, so that a web page posting to the port cannot drive the game.

#include "foundation/localSocket.h"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>
#include <thread>
#include <vector>

class DebugChannel {
public:
  static constexpr size_t kMaxBody = 8u << 20;
  static constexpr size_t kMaxHeader = 4096;

  struct Event {
    enum class Kind { Connected, Message, Disconnected } kind;
    nlohmann::json message;
  };

  DebugChannel() = default;
  ~DebugChannel() { stop(); }
  DebugChannel(const DebugChannel &) = delete;
  DebugChannel &operator=(const DebugChannel &) = delete;

  bool start(int port); // 0: any free port; false when it cannot be had
  void stop();
  bool running() const { return m_listener != LocalSocket::kNone; }
  int port() const { return m_port; }

  // Whether take() has something. An atomic read: cheap enough for every line of a script.
  bool pending() const { return m_pending.load(std::memory_order_relaxed); }
  std::vector<Event> take();
  void wait(int ms); // until something is pending, at most that long
  void send(const nlohmann::json &message);

  // The first whole message of `buffer`, taken out of it. False when there is none yet, or, with `broken`, when what
  // came is no such message.
  static bool unframe(std::string &buffer, std::string &body, bool &broken);
  static std::string frame(const std::string &body);

private:
  void serve();
  void post(Event event);
  void dropClient();

  LocalSocket::Handle m_listener = LocalSocket::kNone;
  LocalSocket::Handle m_client = LocalSocket::kNone; // set and closed by the thread, under m_sending
  int m_port = 0;
  std::thread m_thread;
  std::atomic<bool> m_stop{false}, m_pending{false};
  std::mutex m_sending, m_mutex;
  std::condition_variable m_arrived;
  std::vector<Event> m_events;
};
