#include "foundation/localSocket.h"

#include <algorithm>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#include <mutex>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace {
#ifdef _WIN32
using Native = SOCKET;
constexpr Native kNoSocket = INVALID_SOCKET;
constexpr int kSendFlags = 0;
bool socketsReady() {
  static std::once_flag once;
  static bool ready = false;
  std::call_once(once, [] {
    WSADATA data;
    ready = WSAStartup(MAKEWORD(2, 2), &data) == 0;
  });
  return ready;
}
#else
using Native = int;
constexpr Native kNoSocket = -1;
bool socketsReady() { return true; }
#ifdef MSG_NOSIGNAL
constexpr int kSendFlags = MSG_NOSIGNAL;
#else
constexpr int kSendFlags = 0;
#endif
#endif

Native native(LocalSocket::Handle socket) { return static_cast<Native>(socket); }
LocalSocket::Handle handle(Native socket) {
  return socket == kNoSocket ? LocalSocket::kNone : static_cast<LocalSocket::Handle>(socket);
}

sockaddr_in localAddress(int port) {
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // this machine only
  address.sin_port = htons(static_cast<uint16_t>(port));
  return address;
}
} // namespace

LocalSocket::Handle LocalSocket::listen(int port, int &listening) {
  if (port < 0 || port > 65535 || !socketsReady())
    return kNone;
  const Native s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == kNoSocket)
    return kNone;
#ifdef _WIN32
  const BOOL exclusive = TRUE; // never share the port with another program
  setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char *>(&exclusive), sizeof(exclusive));
#else
  const int one = 1; // a port left in TIME_WAIT by the last run can be taken again
  setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#endif
  sockaddr_in address = localAddress(port);
  if (::bind(s, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0 || ::listen(s, 8) != 0) {
    close(handle(s));
    return kNone;
  }
  socklen_t size = sizeof(address);
  getsockname(s, reinterpret_cast<sockaddr *>(&address), &size);
  listening = ntohs(address.sin_port);
  return handle(s);
}

LocalSocket::Handle LocalSocket::accept(Handle listener) {
  return handle(::accept(native(listener), nullptr, nullptr));
}

LocalSocket::Handle LocalSocket::connect(int port) {
  if (port <= 0 || port > 65535 || !socketsReady())
    return kNone;
  const Native s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == kNoSocket)
    return kNone;
  const sockaddr_in address = localAddress(port);
  if (::connect(s, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) != 0) {
    close(handle(s));
    return kNone;
  }
  return handle(s);
}

bool LocalSocket::readable(Handle socket, int ms) {
#ifdef _WIN32
  WSAPOLLFD fd{};
  fd.fd = native(socket);
  fd.events = POLLRDNORM;
  return WSAPoll(&fd, 1, ms) > 0;
#else
  pollfd fd{};
  fd.fd = native(socket);
  fd.events = POLLIN;
  return ::poll(&fd, 1, ms) > 0;
#endif
}

void LocalSocket::setTimeout(Handle socket, int ms) {
  const Native s = native(socket);
#ifdef _WIN32
  const DWORD value = static_cast<DWORD>(ms);
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&value), sizeof(value));
  setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char *>(&value), sizeof(value));
#else
  timeval value{};
  value.tv_sec = ms / 1000;
  value.tv_usec = (ms % 1000) * 1000;
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &value, sizeof(value));
  setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &value, sizeof(value));
#ifdef SO_NOSIGPIPE
  const int one = 1;
  setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one)); // a client gone mid-answer must not kill the engine
#endif
#endif
}

bool LocalSocket::sendAll(Handle socket, const std::string &data) {
  size_t sent = 0;
  while (sent < data.size()) {
    const int chunk = static_cast<int>(std::min<size_t>(data.size() - sent, 1 << 20));
    const auto n = ::send(native(socket), data.data() + sent, chunk, kSendFlags);
    if (n <= 0)
      return false;
    sent += static_cast<size_t>(n);
  }
  return true;
}

int LocalSocket::receive(Handle socket, char *into, size_t size) {
  return static_cast<int>(::recv(native(socket), into, static_cast<int>(size), 0));
}

void LocalSocket::close(Handle socket) {
#ifdef _WIN32
  closesocket(native(socket));
#else
  ::close(native(socket));
#endif
}
