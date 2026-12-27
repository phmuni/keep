// The local HTTP server (see localHttpServer.h).

#include "mcp/localHttpServer.h"

#include "foundation/localSocket.h"
#include "foundation/logger.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

namespace {
using LocalSocket::Handle;
using LocalSocket::sendAll;
using Clock = std::chrono::steady_clock;

// Reads more into `buffer`; false when the peer closed, the time ran out (each read waits up to the socket's timeout;
// the whole message must arrive before `deadline`) or it grew past `limit`
bool readMore(Handle s, std::string &buffer, size_t limit, Clock::time_point deadline) {
  if (Clock::now() > deadline)
    return false;
  char chunk[16384];
  const int n = LocalSocket::receive(s, chunk, sizeof(chunk));
  if (n <= 0)
    return false;
  buffer.append(chunk, static_cast<size_t>(n));
  return buffer.size() <= limit;
}

std::string lower(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return std::tolower(c); });
  return text;
}

std::string trim(const std::string &text) {
  const size_t a = text.find_first_not_of(" \t");
  const size_t b = text.find_last_not_of(" \t\r");
  return a == std::string::npos ? std::string() : text.substr(a, b - a + 1);
}

const char *reason(int status) {
  switch (status) {
  case 200:
    return "OK";
  case 202:
    return "Accepted";
  case 400:
    return "Bad Request";
  case 403:
    return "Forbidden";
  case 404:
    return "Not Found";
  case 405:
    return "Method Not Allowed";
  case 413:
    return "Payload Too Large";
  case 415:
    return "Unsupported Media Type";
  case 503:
    return "Service Unavailable";
  case 504:
    return "Gateway Timeout";
  default:
    return status < 400 ? "OK" : "Error";
  }
}

// The head of a request or response (up to the empty line) parsed: its first line and its headers
void parseHead(const std::string &head, std::string &first, std::map<std::string, std::string> &headers) {
  size_t at = head.find("\r\n");
  first = head.substr(0, at);
  while (at != std::string::npos && at + 2 < head.size()) {
    const size_t next = head.find("\r\n", at + 2);
    const std::string line = head.substr(at + 2, next == std::string::npos ? std::string::npos : next - at - 2);
    const size_t colon = line.find(':');
    if (colon != std::string::npos)
      headers[lower(trim(line.substr(0, colon)))] = trim(line.substr(colon + 1));
    at = next;
  }
}

// Reads the head and the body (by Content-Length, or chunked) of a message; false when it is malformed or too big
bool readMessage(Handle s, std::string &first, std::map<std::string, std::string> &headers, std::string &body,
                 size_t limit, int &status, Clock::time_point deadline, bool isRequest) {
  std::string buffer;
  size_t headEnd;
  while ((headEnd = buffer.find("\r\n\r\n")) == std::string::npos) {
    if (buffer.size() > 64 * 1024 || !readMore(s, buffer, limit, deadline)) {
      status = 400;
      return false;
    }
  }
  parseHead(buffer.substr(0, headEnd), first, headers);
  std::string rest = buffer.substr(headEnd + 4);
  // A client that waits for leave to send its body (curl does past 1 KB)
  if (isRequest && lower(headers["expect"]) == "100-continue" && rest.empty())
    sendAll(s, "HTTP/1.1 100 Continue\r\n\r\n");
  if (lower(headers["transfer-encoding"]).find("chunked") != std::string::npos) {
    // Size line, data, CRLF, until a size of 0
    body.clear();
    size_t at = 0;
    for (;;) {
      size_t line;
      while ((line = rest.find("\r\n", at)) == std::string::npos)
        if (!readMore(s, rest, limit + 4096, deadline)) {
          status = 400;
          return false;
        }
      const std::string sizeText = rest.substr(at, line - at);
      char *end = nullptr;
      const unsigned long long size = std::strtoull(sizeText.c_str(), &end, 16);
      if (end == sizeText.c_str()) { // no hex digits
        status = 400;
        return false;
      }
      if (size == 0)
        return true;
      if (size > limit - body.size()) {
        status = 413;
        return false;
      }
      while (rest.size() < line + 2 + size + 2)
        if (!readMore(s, rest, limit + 4096, deadline)) {
          status = 400;
          return false;
        }
      body += rest.substr(line + 2, static_cast<size_t>(size));
      at = line + 2 + static_cast<size_t>(size) + 2;
    }
  }
  const unsigned long long length =
      headers.count("content-length") ? std::strtoull(headers["content-length"].c_str(), nullptr, 10) : 0;
  if (length > limit) {
    status = 413;
    return false;
  }
  while (rest.size() < length)
    if (!readMore(s, rest, limit, deadline)) {
      status = 400;
      return false;
    }
  body = rest.substr(0, static_cast<size_t>(length));
  return true;
}
} // namespace

LocalHttpServer::~LocalHttpServer() { stop(); }

bool LocalHttpServer::start(int port, Handler handler) {
  stop();
  m_socket = LocalSocket::listen(port, m_port);
  if (m_socket == LocalSocket::kNone)
    return false;
  m_handler = std::move(handler);
  m_stop = false;
  m_running = true;
  m_thread = std::thread([this] { serve(); });
  return true;
}

void LocalHttpServer::stop() {
  if (!m_running)
    return;
  m_stop = true;
  if (m_thread.joinable())
    m_thread.join();
  LocalSocket::close(m_socket);
  m_socket = LocalSocket::kNone;
  m_running = false;
}

void LocalHttpServer::serve() {
  // Each connection on its own thread, so one slow or idle client (or a tool waiting on the engine) never holds up the
  // others; at most kMaxConnections at once, the rest turned away at once
  struct Worker {
    std::thread thread;
    std::shared_ptr<std::atomic<bool>> done;
  };
  std::vector<Worker> workers;
  auto reap = [&](bool all) {
    for (auto it = workers.begin(); it != workers.end();)
      if (all || *it->done) {
        it->thread.join();
        it = workers.erase(it);
      } else {
        ++it;
      }
  };
  while (!m_stop) {
    reap(false);
    if (!LocalSocket::readable(m_socket, 100))
      continue;
    const Handle client = LocalSocket::accept(m_socket);
    if (client == LocalSocket::kNone)
      continue;
    LocalSocket::setTimeout(client, 2000);
    if (workers.size() >= kMaxConnections) {
      sendAll(client, "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
      LocalSocket::close(client);
      continue;
    }
    auto done = std::make_shared<std::atomic<bool>>(false);
    workers.push_back({std::thread([this, client, done] {
                         answer(client);
                         LocalSocket::close(client);
                         *done = true;
                       }),
                       done});
  }
  reap(true);
}

void LocalHttpServer::answer(intptr_t client) {
  Request request;
  std::string first;
  int status = 400;
  Response response;
  if (readMessage(client, first, request.headers, request.body, kMaxBody, status,
                  Clock::now() + std::chrono::seconds(kRequestSeconds), true)) {
    const size_t space = first.find(' ');
    const size_t space2 = first.find(' ', space + 1);
    request.method = first.substr(0, space);
    request.path = space == std::string::npos ? std::string() : first.substr(space + 1, space2 - space - 1);
    request.path = request.path.substr(0, request.path.find('?'));
    try {
      response = m_handler(request);
    } catch (const std::exception &error) {
      LOG_E("[MCP] A request failed: %s", error.what());
      response = Response{500, "text/plain", "internal error"};
    }
  } else {
    response = Response{status, "text/plain", reason(status)};
  }
  std::string out = "HTTP/1.1 " + std::to_string(response.status) + " " + reason(response.status) + "\r\n";
  if (!response.body.empty() || response.status == 200)
    out += "Content-Type: " + response.contentType + "\r\n";
  out += "Content-Length: " + std::to_string(response.body.size()) + "\r\nConnection: close\r\n\r\n";
  out += response.body;
  sendAll(client, out);
}

namespace {
Handle connectLocal(int port) {
  const Handle s = LocalSocket::connect(port);
  if (s != LocalSocket::kNone)
    LocalSocket::setTimeout(s, 30000);
  return s;
}

std::optional<std::pair<int, std::string>> exchange(Handle s, const std::string &out) {
  std::optional<std::pair<int, std::string>> result;
  if (sendAll(s, out)) {
    std::string first, received;
    std::map<std::string, std::string> headers;
    int status = 0;
    if (readMessage(s, first, headers, received, LocalHttpServer::kMaxBody * 2, status,
                    Clock::now() + std::chrono::seconds(120), false)) {
      const size_t space = first.find(' ');
      result = std::make_pair(std::atoi(first.c_str() + (space == std::string::npos ? 0 : space + 1)), received);
    }
  }
  LocalSocket::close(s);
  return result;
}
} // namespace

std::optional<std::pair<int, std::string>> localHttpRaw(int port, const std::string &raw) {
  const Handle s = connectLocal(port);
  if (s == LocalSocket::kNone)
    return std::nullopt;
  return exchange(s, raw);
}

std::function<void()> localHttpOpen(int port, const std::string &raw) {
  const Handle s = connectLocal(port);
  if (s == LocalSocket::kNone)
    return [] {};
  sendAll(s, raw);
  return [s] { LocalSocket::close(s); };
}

std::optional<std::pair<int, std::string>> localHttpRequest(int port, const std::string &method,
                                                            const std::string &path, const std::string &body,
                                                            const std::map<std::string, std::string> &headers) {
  std::string out = method + " " + path + " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) + "\r\n";
  for (const auto &[name, value] : headers)
    out += name + ": " + value + "\r\n";
  out += "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
  return localHttpRaw(port, out);
}
