// Copyright 2026 Hangouts
// SPDX-License-Identifier: GPL-2.0-or-later

// The half of a player that Hangouts talks to: the pipe, the window, the end. It knows no emulator.
// The messages are in Hangouts' repo: crates/client/src/arcade/PLAYER.md.
#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include <picojson.h>

namespace Shell
{
// From any thread.
void Say(picojson::object event);
void Say(const char* event);
void SayText(const char* event, const std::string& text);
// Says it can't go on. Always false.
bool Fail(const char* code, const std::string& text);
// Something for the main thread to look at now.
void Wake();
// Where the main thread is. A player that hangs on its way out ends with 3 and this: the exit code is all that gets into
// Hangouts' log.
enum class Step
{
  Before,
  PowerButton,
  Save,
  StopGame,
  ConsoleDown,
  CloseEmulator,
};
void At(Step step);
// An emulator that makes code at run time says where, once it's there: any address in it. Without that, a crash under it
// is one without a word (`crashed`), and it's the thread the game runs on.
bool MadeCode(const void* in_it);

// Whether it's asked to end: a long `list` looks at this.
bool Stopping();
// Ends the game in order, as the command `stop` does.
void AskToStop();
// Whether the parent's window is the one in front.
bool InFront();
// Whether the game has the keyboard.
bool HasKeyboard();
// Whether the game may hear anything (`input`).
bool InputOn();
// The buttons that are down, by PLAYER.md's names: says them if somebody watches and they changed.
void Pressed(std::vector<std::string> buttons);
// Where the sticks stand, in % of the whole way: the left one's x and y, then the right one's. Says it if somebody
// watches and one has moved. Nothing: whatever comes next is news. The main loop comes by every 8 ms then.
void Sticks(const std::optional<std::array<int, 4>>& now);
struct Option
{
  std::string id;
  std::vector<std::string> choices;
  std::string set;
};
void SayOptions(const std::vector<Option>& options);
// A key of Hangouts', pressed on the controller.
void MenuPressed();

inline picojson::value Json(const std::string& s)
{
  return picojson::value(s);
}
inline picojson::value Json(const char* s)
{
  return picojson::value(std::string(s));
}
inline picojson::value Json(bool b)
{
  return picojson::value(b);
}
inline picojson::value Json(double n)
{
  return picojson::value(n);
}
inline picojson::value Json(int n)
{
  return picojson::value(static_cast<double>(n));
}
}  // namespace Shell
