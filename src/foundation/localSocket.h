#pragma once
// TCP sockets on this machine only (127.0.0.1): BSD sockets, or Winsock on Windows. What the editor's MCP server
// (mcp/localHttpServer.h) and the Lua debugger (scripting/debugger/debugChannel.h) are made with.

#include <cstddef>
#include <cstdint>
#include <string>

namespace LocalSocket {
using Handle = intptr_t;
constexpr Handle kNone = -1;

// Listens on 127.0.0.1:`port` (0: any free port), and says which port it got; kNone when it cannot be had (taken by
// another program)
Handle listen(int port, int &listening);
Handle accept(Handle listener); // kNone when nobody was waiting after all
Handle connect(int port);       // kNone when nobody listens there

// Waits up to `ms` for something to read, or a connection to accept
bool readable(Handle socket, int ms);
// How long a read and a write may take. Call it for every connection: it also keeps one that closed from ending the
// program (SIGPIPE).
void setTimeout(Handle socket, int ms);
bool sendAll(Handle socket, const std::string &data);
int receive(Handle socket, char *into, size_t size); // the bytes read; 0 or less when it closed or the time ran out
void close(Handle socket);
} // namespace LocalSocket
