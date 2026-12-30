// Copyright 2026 Hangouts
// SPDX-License-Identifier: GPL-2.0-or-later

// The console's sockets in a room (dolphin/patches/0005), without a console: each check is one a game could make.
#include <cstdio>
#include <cstdlib>
#include <string>

#include "Core/IOS/Network/Room.h"

namespace Room = IOS::HLE::Room;

#define CHECK(what) ((what) ? void(std::printf("ok   %s\n", #what)) : (std::printf("FAIL %s, line %d (%d)\n", #what, __LINE__, WSAGetLastError()), std::exit(1)))

sockaddr_in At(const char* address, u16 port)
{
  sockaddr_in out{};
  out.sin_family = AF_INET;
  inet_pton(AF_INET, address, &out.sin_addr);
  out.sin_port = htons(port);
  return out;
}

const sockaddr* Raw(const sockaddr_in& a)
{
  return reinterpret_cast<const sockaddr*>(&a);
}

s32 New(int type)  // as Dolphin makes them
{
  const SOCKET s = socket(AF_INET, type, 0);
  u_long on = 1;
  ioctlsocket(s, FIONBIO, &on);
  return static_cast<s32>(s);
}

sockaddr_in Name(SOCKET s)
{
  sockaddr_in out{};
  int size = sizeof(out);
  getsockname(s, reinterpret_cast<sockaddr*>(&out), &size);
  return out;
}

bool Is(const sockaddr_in& a, const char* address, u16 port)
{
  const sockaddr_in b = At(address, port);
  return a.sin_addr.s_addr == b.sin_addr.s_addr && a.sin_port == b.sin_port;
}

int main()
{
  WSADATA data;
  WSAStartup(MAKEWORD(2, 2), &data);
  CHECK(!Room::On());

  // Hangouts' end: TCP and UDP on one port
  const SOCKET door = socket(AF_INET, SOCK_STREAM, 0), packets = socket(AF_INET, SOCK_DGRAM, 0);
  const sockaddr_in any = At("127.0.0.1", 0);
  CHECK(bind(door, Raw(any), sizeof(any)) == 0 && listen(door, 8) == 0);
  const sockaddr_in at = Name(door);
  CHECK(bind(packets, Raw(at), sizeof(at)) == 0);
  DWORD soon = 1000;
  setsockopt(packets, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char*>(&soon), sizeof(soon));

  Room::g_room.secret.fill('s');
  Room::g_room.address = {127, 1, 44, 2};
  Room::g_room.port = ntohs(at.sin_port);
  const std::string secret(32, 's');

  // names
  const auto found = [](const char* name) {
    const hostent* const host = Room::HostByName(name);
    if (!host)
      return std::string("none");
    char text[16];
    return std::string(inet_ntop(AF_INET, host->h_addr_list[0], text, sizeof(text)));
  };
  CHECK(found("gpcm.gs.hangouts.test") == "127.1.44.254");
  CHECK(found("patch.hangouts.test") == "127.1.44.253");
  CHECK(found("127.1.44.3") == "127.1.44.3");
  CHECK(found("localhost") == "none" && found("nas.nintendowifi.net") == "none" && found("") == "none");
  CHECK(found("hangouts.test.example.com") == "none" && found("1.2.3") == "none");
  CHECK(Room::Number("example.com") == nullptr && Room::Number(nullptr) == nullptr);
  CHECK(std::string(Room::Number("nas.hangouts.test")) == "127.1.44.254");

  // a stream: Hangouts hears where it was to go, then what the game says
  const s32 tcp = New(SOCK_STREAM);
  CHECK(Room::Connect(tcp, At("192.168.1.1", 29900), true) == 0);
  const SOCKET came = accept(door, nullptr, nullptr);
  char got[4096];
  CHECK(recv(came, got, 38, MSG_WAITALL) == 38 && std::string(got, 32) == secret);
  CHECK(std::string(got + 32, 6) == std::string("\xC0\xA8\x01\x01\x74\xCC", 6));
  CHECK(Room::SendTo(tcp, "hello", 5, 0, nullptr, 0, true) == 5);
  CHECK(recv(came, got, 5, MSG_WAITALL) == 5 && std::string(got, 5) == "hello");
  CHECK(send(came, "there", 5, 0) == 5);
  Sleep(50);
  CHECK(Room::RecvFrom(tcp, got, 100, 0, nullptr, nullptr, true) == 5 && std::string(got, 5) == "there");

  // packets
  const s32 udp = New(SOCK_DGRAM);
  const sockaddr_in to = At("127.1.44.3", 50123);
  CHECK(Room::SendTo(udp, "one", 3, 0, Raw(to), sizeof(to), false) == 3);
  const sockaddr_in own = Name(udp);
  CHECK(own.sin_addr.s_addr == htonl(INADDR_LOOPBACK) && own.sin_port != 0);  // never on the home network
  sockaddr_in from{};
  socklen_t size = sizeof(from);
  CHECK(recvfrom(packets, got, sizeof(got), 0, reinterpret_cast<sockaddr*>(&from), &size) == 41);
  CHECK(from.sin_port == own.sin_port && std::string(got, 32) == secret && std::string(got + 38, 3) == "one");
  CHECK(std::string(got + 32, 6) == std::string("\x7F\x01\x2C\x03\xC3\xCB", 6));
  CHECK(sendto(packets, "\x7F\x01\x2C\x03\xC3\xCBtwo", 9, 0, Raw(own), sizeof(own)) == 9);
  Sleep(50);
  size = sizeof(from);
  CHECK(Room::RecvFrom(udp, got, 100, 0, reinterpret_cast<sockaddr*>(&from), &size, false) == 3);
  CHECK(std::string(got, 3) == "two" && Is(from, "127.1.44.3", 50123));
  // a small box, and a game that doesn't ask who it's from
  sendto(packets, "\x7F\x01\x2C\x03\xC3\xCBthree", 11, 0, Raw(own), sizeof(own));
  Sleep(50);
  CHECK(Room::RecvFrom(udp, got, 2, 0, nullptr, nullptr, false) == 2 && std::string(got, 2) == "th");

  // whoever isn't Hangouts isn't heard, whether the game asks who it is or not
  const SOCKET stranger = socket(AF_INET, SOCK_DGRAM, 0);
  for (const bool ask : {true, false})
  {
    sendto(stranger, "\x7F\x01\x2C\x03\xC3\xCBhack", 10, 0, Raw(own), sizeof(own));
    Sleep(50);
    size = sizeof(from);
    CHECK(Room::RecvFrom(udp, got, 100, 0, ask ? reinterpret_cast<sockaddr*>(&from) : nullptr, ask ? &size : nullptr, false) == -1);
    CHECK(WSAGetLastError() == WSAEWOULDBLOCK);
  }
  sendto(packets, "short", 5, 0, Raw(own), sizeof(own));
  Sleep(50);
  CHECK(Room::RecvFrom(udp, got, 100, 0, nullptr, nullptr, false) == -1);

  // packets have no connection here, and nothing goes out without an address
  CHECK(Room::Connect(New(SOCK_DGRAM), to, false) == -1 && WSAGetLastError() == WSAEACCES);
  CHECK(Room::SendTo(udp, "x", 1, 0, nullptr, 0, false) == -1);

  // a game that names a place that isn't there
  CHECK(Room::SendTo(udp, nullptr, 3, 0, Raw(to), sizeof(to), false) == -1 && WSAGetLastError() == WSAEFAULT);
  CHECK(Room::SendTo(udp, "x", -1, 0, Raw(to), sizeof(to), false) == -1);
  sendto(packets, "\x7F\x01\x2C\x03\xC3\xCBtwo", 9, 0, Raw(own), sizeof(own));
  Sleep(50);
  CHECK(Room::RecvFrom(udp, nullptr, 100, 0, nullptr, nullptr, false) == -1 && WSAGetLastError() == WSAEFAULT);
  CHECK(Room::RecvFrom(udp, got, 100, 0, nullptr, nullptr, false) == 3);

  // Hangouts is gone: the game hears it soon
  closesocket(door);
  const auto began = GetTickCount64();
  CHECK(Room::Connect(New(SOCK_STREAM), At("127.1.44.254", 80), true) == -1);
  CHECK(GetTickCount64() - began < 400);
  std::printf("all well\n");
}
