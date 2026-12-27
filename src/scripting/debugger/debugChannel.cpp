#include "scripting/debugger/debugChannel.h"

#include <algorithm>
#include <cctype>
#include <chrono>

namespace {
const std::string kLength = "Content-Length:";
const std::string kHeaderEnd = "\r\n\r\n";
} // namespace

bool DebugChannel::start(int port) {
  stop();
  m_listener = LocalSocket::listen(port, m_port);
  if (!running())
    return false;
  m_stop = false;
  m_thread = std::thread([this] { serve(); });
  return true;
}

void DebugChannel::stop() {
  if (!running())
    return;
  m_stop = true;
  m_thread.join();
  LocalSocket::close(m_listener);
  m_listener = LocalSocket::kNone;
}

std::vector<DebugChannel::Event> DebugChannel::take() {
  std::lock_guard<std::mutex> lock(m_mutex);
  m_pending = false;
  return std::exchange(m_events, {});
}

void DebugChannel::wait(int ms) {
  std::unique_lock<std::mutex> lock(m_mutex);
  m_arrived.wait_for(lock, std::chrono::milliseconds(ms), [this] { return !m_events.empty(); });
}

void DebugChannel::post(Event event) {
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_events.push_back(std::move(event));
    m_pending = true;
  }
  m_arrived.notify_all();
}

void DebugChannel::send(const nlohmann::json &message) {
  const std::string text = frame(message.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
  std::lock_guard<std::mutex> lock(m_sending);
  if (m_client != LocalSocket::kNone)
    LocalSocket::sendAll(m_client, text); // (one that is gone is noticed by the thread, which reads)
}

std::string DebugChannel::frame(const std::string &body) {
  return kLength + " " + std::to_string(body.size()) + kHeaderEnd + body;
}

bool DebugChannel::unframe(std::string &buffer, std::string &body, bool &broken) {
  broken = buffer.compare(0, std::min(buffer.size(), kLength.size()), kLength, 0,
                          std::min(buffer.size(), kLength.size())) != 0;
  if (broken)
    return false;
  const size_t end = buffer.find(kHeaderEnd);
  if (end == std::string::npos) {
    broken = buffer.size() > kMaxHeader;
    return false;
  }
  size_t at = kLength.size(), size = 0, digits = 0;
  while (at < end && buffer[at] == ' ')
    ++at;
  for (; at < end && std::isdigit(static_cast<unsigned char>(buffer[at])) && size <= kMaxBody; ++at, ++digits)
    size = size * 10 + static_cast<size_t>(buffer[at] - '0');
  broken = digits == 0 || size > kMaxBody || (at < end && buffer[at] != '\r');
  if (broken || buffer.size() < end + kHeaderEnd.size() + size)
    return false;
  body = buffer.substr(end + kHeaderEnd.size(), size);
  buffer.erase(0, end + kHeaderEnd.size() + size);
  return true;
}

void DebugChannel::dropClient() {
  {
    std::lock_guard<std::mutex> lock(m_sending);
    LocalSocket::close(m_client);
    m_client = LocalSocket::kNone;
  }
  post({Event::Kind::Disconnected, {}});
}

void DebugChannel::serve() {
  std::string buffer, body;
  while (!m_stop) {
    const bool connected = m_client != LocalSocket::kNone; // (only this thread changes it)
    // One that left right before the next came is let go first, for the next not to be turned away
    if (LocalSocket::readable(m_listener, connected ? 0 : 50) && !(connected && LocalSocket::readable(m_client, 0))) {
      const LocalSocket::Handle client = LocalSocket::accept(m_listener);
      if (client == LocalSocket::kNone)
        continue;
      if (connected) {
        LocalSocket::close(client);
        continue;
      }
      LocalSocket::setTimeout(client, 2000);
      buffer.clear();
      {
        std::lock_guard<std::mutex> lock(m_sending);
        m_client = client;
      }
      post({Event::Kind::Connected, {}});
      continue;
    }
    if (!connected || !LocalSocket::readable(m_client, 50))
      continue;
    char chunk[16384];
    const int n = LocalSocket::receive(m_client, chunk, sizeof(chunk));
    if (n <= 0) {
      dropClient();
      continue;
    }
    buffer.append(chunk, static_cast<size_t>(n));
    bool broken = false;
    while (unframe(buffer, body, broken)) {
      nlohmann::json message = nlohmann::json::parse(body, nullptr, false);
      if (message.is_object())
        post({Event::Kind::Message, std::move(message)});
    }
    if (broken)
      dropClient();
  }
  if (m_client != LocalSocket::kNone)
    dropClient();
}
