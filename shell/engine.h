// Copyright 2026 Hangouts
// SPDX-License-Identifier: GPL-2.0-or-later

// What the shell needs from an emulator. One of them is linked in: dolphin.cpp or stand_in.cpp.
#pragma once

#include <array>
#include <string>
#include <vector>

#include <Windows.h>

namespace Engine
{
enum class State
{
  Starting,
  Running,
  Paused,
  Ended,
};

struct Options
{
  std::string data;
  std::string output;  // as in Output
  bool silent = false;
  bool play = false;  // a game follows; false: only the controller, on Hangouts' pages
  // For our own tests only: "System.Section.Key=Value", in the emulator's words.
  std::vector<std::string> sets;
};

// A game with others: Hangouts' end of it, and which console of the room this one is.
struct Room
{
  int port = 0;
  std::array<unsigned char, 32> secret{};
  std::array<unsigned char, 4> address{};
  std::string name;  // the person's, as Hangouts has it
};

// A game with one picture for all: who plays, by their seats in Hangouts' room, from the lowest up, and where Hangouts' end of
// the way to them is. At the host a port for each of the others, in the same order, else one, to the host.
struct Others
{
  int seat = 0;
  int host = 0;
  std::vector<int> seats;
  std::vector<int> ports;
};

// Who it is, for `hello`.
const char* Name();
std::string Version();
// The commit of this repo it was built from.
std::string Commit();
std::vector<std::string> Can();
int Players();

// `list`: says each game. Nothing else of this is called then. False: it has said why it can't.
bool List(const Options& options, const std::string& folder);

// The rest is called on the main thread only, and may take its time: the window doesn't wait for it.

// Its folder, its settings, the controllers. False: it has said why (Shell::Fail).
bool Open(const Options& options, HWND window);
// `room` and `others`: null for a game alone, and never both. With others it only comes back once they're all there. True also if
// it was asked to end meanwhile.
bool Boot(const std::string& game, const Room* room, const Others* others);
State Now();
// In %, while it runs.
double Speed();
// Every 15 ms or sooner: controllers, keys, saves that got done.
void Poll();
void Pause(bool on);
void Volume(int percent);
// Windows' id of the device the game sounds on, "" for Windows' default. Answered by the event `output`.
void Output(const std::string& device);
void Save(int slot);
void Load(int slot);
// The next key pressed becomes this button's; "" gives it up.
void Listen(const std::string& id);
void ResetKeys();
// One of the picture's settings (PLAYER.md). What it doesn't know it ignores.
void SetOption(const std::string& id, const std::string& choice);
void ResetOptions();
// The window has another size.
void Resized();
// In a room: through the game's menus to the others, once more (PLAYER.md, "The way to the others").
void Join();
// Asks the game to end by itself, so it can save. False: there's nobody to ask.
bool PowerOff();
void Close();
}  // namespace Engine
