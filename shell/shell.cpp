// Copyright 2026 Hangouts
// SPDX-License-Identifier: GPL-2.0-or-later

// Three threads of ours. The window has its own, which only pumps messages: a child window of
// another process shares its input queue with that process, so whatever blocks here would block the
// host's mouse and keyboard. The pipe has one, since reading it blocks. Everything slow is main's.

#include "shell.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <optional>
#include <queue>
#include <string_view>
#include <thread>

#include <Windows.h>
#include <Psapi.h>
#include <shellapi.h>

#include "engine.h"

namespace
{
using Clock = std::chrono::steady_clock;
using Shell::Json;
using Shell::Say;

constexpr int PROTOCOL = 1;
constexpr int SLOTS = 3;
constexpr int SEATS = 12;
constexpr size_t LINE_MAX_BYTES = 4096;

// A game that hasn't ended this long after it was asked is cut off: first by the emulator, then with
// the whole process.
constexpr auto POWER_OFF = std::chrono::seconds(3);
constexpr auto CUT_OFF = std::chrono::seconds(10);
// Hangouts says the room as soon as its own end is there.
constexpr auto ROOM_IN = std::chrono::seconds(30);

constexpr UINT WM_BOUNDS = WM_APP + 1;     // wParam: x, y; lParam: w, h
constexpr UINT WM_SHOW_GAME = WM_APP + 2;  // wParam: shown
constexpr UINT WM_KEYBOARD = WM_APP + 3;   // wParam: 1 to the game, 0 to the parent

HWND s_parent = nullptr;
std::atomic<HWND> s_window = nullptr;
HANDLE s_wake = nullptr;  // auto-reset: something for main to do
HANDLE s_out = nullptr;

std::atomic<bool> s_stop = false;
std::atomic<bool> s_resized = false;
std::atomic<bool> s_input = true;
std::atomic<bool> s_keyboard = false;
std::atomic<bool> s_watching = false;
bool s_shown = true;  // main's: whether the picture is to be seen, once there is one
bool s_shared = false;  // main's: a game with one picture for all

std::mutex s_commands_lock;
std::queue<picojson::object> s_commands;
std::optional<Engine::Room> s_room;      // under the same lock, these two
std::optional<Engine::Others> s_others;

std::atomic<Shell::Step> s_at = Shell::Step::Before;

// ---- a crash ----

// All that comes back from somebody else's PC is Hangouts' log, so a player that crashes says where. What may be broken by
// then isn't used: no memory is asked for, and none of our locks.
const ULONGLONG s_born = GetTickCount64();
std::atomic<const char*> s_kind = "";  // play, pad or list
constexpr int CALLERS = 20;

struct Line
{
  char text[2048];
  size_t size = 0;

  void Add(std::string_view more)
  {
    for (const char c : more)
    {
      if (size < sizeof(text))
        text[size++] = c;
    }
  }
  void Add(ULONGLONG number, int base)
  {
    char digits[24];
    Add(std::string_view(digits, std::to_chars(digits, digits + sizeof(digits), number, base).ptr));
  }
  // A module's file name, without its folder, and how far into it. "?": in none, as the game's own code is.
  void AddPlace(DWORD64 at)
  {
    void* module = nullptr;
    if (!RtlPcToFileHeader(reinterpret_cast<void*>(at), &module))
      return Add("?");
    wchar_t name[64] = {};
    // (this one reads Windows' list of modules without its lock, which the crash may have left taken)
    K32GetModuleBaseNameW(GetCurrentProcess(), static_cast<HMODULE>(module), name, static_cast<DWORD>(std::size(name) - 1));
    for (const wchar_t* c = name; *c; ++c)
    {
      const char plain = *c > ' ' && *c < 0x7F && *c != '"' && *c != '\\' ? static_cast<char>(*c) : '_';
      Add(std::string_view(&plain, 1));
    }
    Add("+");
    Add(at - reinterpret_cast<DWORD64>(module), 16);
  }
};

void AddCallers(Line& line, CONTEXT here)
{
  __try
  {
    for (int i = 0; i < CALLERS; ++i)
    {
      DWORD64 module = 0, frame = 0;
      void* data = nullptr;
      if (RUNTIME_FUNCTION* const function = RtlLookupFunctionEntry(here.Rip, &module, nullptr))
      {
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, module, here.Rip, function, &here, &data, &frame, nullptr);
      }
      else  // one that has nothing on the stack but the way back
      {
        here.Rip = *reinterpret_cast<const DWORD64*>(here.Rsp);
        here.Rsp += sizeof(DWORD64);
      }
      if (!here.Rip)
        return;
      line.Add(",\"");
      line.AddPlace(here.Rip);
      line.Add("\"");
    }
  }
  __except (EXCEPTION_EXECUTE_HANDLER)
  {
  }
}

void SayCrash(DWORD code, const CONTEXT& here)
{
  static std::atomic<bool> said = false;
  if (said.exchange(true))
    return;
  // First the place alone, then once more with its callers: looking for them reads a stack that may be broken.
  for (const bool callers : {false, true})
  {
    static Line line;
    line.size = 0;
    line.Add(R"({"ev":"crashed","kind":")");
    line.Add(s_kind.load());
    line.Add(R"(","seconds":)");
    line.Add((GetTickCount64() - s_born) / 1000, 10);
    line.Add(R"(,"step":)");
    line.Add(static_cast<ULONGLONG>(s_at.load()), 10);
    line.Add(R"(,"code":")");
    line.Add(code, 16);
    line.Add(R"(","at":[")");
    line.AddPlace(here.Rip);
    line.Add("\"");
    if (callers)
      AddCallers(line, here);
    line.Add("]}\n");
    DWORD written = 0;
    WriteFile(s_out, line.text, static_cast<DWORD>(line.size), &written, nullptr);
  }
}

// After it Windows goes on as without it: its own report, and the crash's code as the exit code.
LONG WINAPI Crashed(EXCEPTION_POINTERS* what)
{
  SayCrash(what->ExceptionRecord->ExceptionCode, *what->ContextRecord);
  return EXCEPTION_CONTINUE_SEARCH;
}

// The runtime gives up by itself, as after an exception that nobody caught in a thread. That doesn't come by the other one.
void Aborted(int)
{
  CONTEXT here;
  RtlCaptureContext(&here);
  SayCrash(static_cast<DWORD>(STATUS_FATAL_APP_EXIT), here);
}

// What got through to code that's made at run time: nobody further in has caught it, and Windows would end the process now
// without asking `Crashed` or anybody else, as it finds no way out through such code.
EXCEPTION_DISPOSITION CrashedInMadeCode(EXCEPTION_RECORD* what, void*, CONTEXT* here, void*)
{
  SayCrash(what->ExceptionCode, *here);
  // as for any other thread: Windows' own report first
  EXCEPTION_POINTERS both{what, here};
  if (UnhandledExceptionFilter(&both) == EXCEPTION_EXECUTE_HANDLER)
    TerminateProcess(GetCurrentProcess(), what->ExceptionCode);
  return ExceptionContinueSearch;
}

void AskToStop()
{
  if (s_stop.exchange(true))
    return;
  Shell::Wake();
  // whatever hangs on the way out, the process doesn't stay
  std::thread([] {
    std::this_thread::sleep_for(CUT_OFF);
    TerminateProcess(GetCurrentProcess(), 3 + static_cast<UINT>(s_at.load()));
  }).detach();
}

// ---- the window ----

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
  switch (msg)
  {
  case WM_BOUNDS:
    SetWindowPos(hwnd, nullptr, static_cast<int>(static_cast<uint32_t>(wparam)),
                 static_cast<int>(wparam >> 32), static_cast<int>(static_cast<uint32_t>(lparam)),
                 static_cast<int>(lparam >> 32), SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
    return 0;
  case WM_SHOW_GAME:
    ShowWindow(hwnd, wparam ? SW_SHOWNA : SW_HIDE);
    return 0;
  case WM_KEYBOARD:
    SetFocus(wparam ? hwnd : s_parent);
    return 0;

  case WM_SIZE:
    s_resized = true;
    Shell::Wake();
    return 0;
  case WM_LBUTTONDOWN:
  case WM_RBUTTONDOWN:
    SetFocus(hwnd);
    return 0;
  case WM_SETFOCUS:
  case WM_KILLFOCUS:
    s_keyboard = msg == WM_SETFOCUS;
    Say({{"ev", Json("focus")}, {"on", Json(msg == WM_SETFOCUS)}});
    Shell::Wake();
    return 0;
  case WM_KEYDOWN:
    // (not again while it's held)
    if ((wparam == VK_ESCAPE || wparam == VK_F11) && !(lparam & (1 << 30)))
      Say({{"ev", Json("key")}, {"key", Json(wparam == VK_ESCAPE ? "escape" : "f11")}});
    return 0;
  case WM_ERASEBKGND:
    return 1;
  case WM_DESTROY:
    s_window = nullptr;
    AskToStop();  // the parent took it along, unless we're ending already
    return 0;
  }
  return DefWindowProcW(hwnd, msg, wparam, lparam);
}

void WindowThread(HANDLE made)
{
  WNDCLASSEXW wc = {};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = WndProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = L"HangoutsPlayer";
  RegisterClassExW(&wc);

  // hidden until the game runs: the host shows its own page until then
  s_window = CreateWindowExW(WS_EX_NOPARENTNOTIFY, wc.lpszClassName, L"", WS_CHILD | WS_CLIPSIBLINGS, 0,
                             0, 640, 480, s_parent, nullptr, wc.hInstance, nullptr);
  SetEvent(made);
  if (!s_window)
    return;

  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0) > 0)
  {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
}

void ToWindow(UINT msg, WPARAM wparam = 0, LPARAM lparam = 0)
{
  if (const HWND hwnd = s_window)
    PostMessageW(hwnd, msg, wparam, lparam);
}

// ---- the commands ----

std::optional<int> Number(const picojson::object& command, const char* key, int least, int most)
{
  const auto it = command.find(key);
  if (it == command.end() || !it->second.is<double>())
    return std::nullopt;
  const double value = it->second.get<double>();
  if (!(value >= least && value <= most))
    return std::nullopt;
  return static_cast<int>(value);
}

std::string Text(const picojson::object& command, const char* key)
{
  const auto it = command.find(key);
  return it != command.end() && it->second.is<std::string>() ? it->second.get<std::string>() : "";
}

bool On(const picojson::object& command)
{
  const auto it = command.find("on");
  return it == command.end() || !it->second.is<bool>() || it->second.get<bool>();
}

// Bytes from hex, all of `out` or nothing.
template <size_t N>
bool Bytes(const std::string& hex, std::array<unsigned char, N>& out)
{
  if (hex.size() != 2 * N || hex.find_first_not_of("0123456789abcdef") != hex.npos)
    return false;
  for (size_t i = 0; i < N; ++i)
    out[i] = static_cast<unsigned char>(std::stoi(hex.substr(2 * i, 2), nullptr, 16));
  return true;
}

void HearRoom(const picojson::object& command)
{
  Engine::Room room;
  const auto port = Number(command, "port", 1, 65535);
  if (!port || !Bytes(Text(command, "secret"), room.secret) || !Bytes(Text(command, "address"), room.address))
    return;
  room.port = *port;
  room.name = Text(command, "name");
  std::lock_guard guard(s_commands_lock);
  s_room = room;
}

// Whole numbers from `least` to `most`, or nothing if anything else is among them.
std::vector<int> Numbers(const picojson::object& command, const char* key, int least, int most)
{
  const auto it = command.find(key);
  std::vector<int> out;
  if (it == command.end() || !it->second.is<picojson::array>())
    return out;
  for (const auto& value : it->second.get<picojson::array>())
  {
    const auto number = Number({{"n", value}}, "n", least, most);
    if (!number)
      return {};
    out.push_back(*number);
  }
  return out;
}

void HearOthers(const picojson::object& command)
{
  const auto seat = Number(command, "seat", 1, SEATS), host = Number(command, "host", 1, SEATS);
  Engine::Others others = {seat.value_or(0), host.value_or(0), Numbers(command, "seats", 1, SEATS), Numbers(command, "ports", 1, 65535)};
  const auto& seats = others.seats;
  const auto in = [&seats](int one) { return std::ranges::find(seats, one) != seats.end(); };
  // from the lowest up, each once
  const bool right = seats.size() >= 2 && std::ranges::adjacent_find(seats, std::ranges::greater_equal{}) == seats.end();
  if (!right || !in(others.seat) || !in(others.host) || others.ports.size() != (others.seat == others.host ? seats.size() - 1 : 1))
    return;
  std::lock_guard guard(s_commands_lock);
  s_others = others;
}

// Handled at once, off main: these must not wait for a boot or a save.
bool AtOnce(const std::string& name, const picojson::object& command)
{
  if (name == "bounds")
  {
    const auto x = Number(command, "x", -32768, 32767), y = Number(command, "y", -32768, 32767);
    const auto w = Number(command, "w", 1, 16384), h = Number(command, "h", 1, 16384);
    if (x && y && w && h)
    {
      const auto pack = [](int low, int high) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(high)) << 32) | static_cast<uint32_t>(low);
      };
      ToWindow(WM_BOUNDS, pack(*x, *y), static_cast<LPARAM>(pack(*w, *h)));
    }
  }
  else if (name == "focus" || name == "blur")
    ToWindow(WM_KEYBOARD, name == "focus");
  else if (name == "input")
    s_input = On(command);
  else if (name == "watch")
    s_watching = On(command);
  else if (name == "stop")
    AskToStop();
  else if (name == "room")
    HearRoom(command), Shell::Wake();
  else if (name == "net")
    HearOthers(command), Shell::Wake();
  else
    return false;
  return true;
}

void ReaderThread()
{
  const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
  std::string line;
  bool too_long = false;
  char chunk[4096];
  DWORD got = 0;
  while (ReadFile(in, chunk, sizeof(chunk), &got, nullptr) && got > 0)
  {
    for (const char c : std::string_view(chunk, got))
    {
      if (c != '\n')
      {
        if (line.size() < LINE_MAX_BYTES)
          line += c;
        else
          too_long = true;
        continue;
      }
      picojson::value value;
      if (!too_long && picojson::parse(value, line).empty() && value.is<picojson::object>())
      {
        const auto& command = value.get<picojson::object>();
        if (!AtOnce(Text(command, "cmd"), command))
        {
          std::lock_guard guard(s_commands_lock);
          s_commands.push(command);
          Shell::Wake();
        }
      }
      line.clear();
      too_long = false;
    }
  }
  AskToStop();  // the host closed its end, or is gone
}

// The pipe should say so, but a handle some other child of the host inherited would keep it open.
void WatchHost()
{
  DWORD pid = 0;
  GetWindowThreadProcessId(s_parent, &pid);
  const HANDLE host = OpenProcess(SYNCHRONIZE, FALSE, pid);
  if (!host)
    return;
  std::thread([host] {
    WaitForSingleObject(host, INFINITE);
    AskToStop();
  }).detach();
}

void Show(bool on, bool started)
{
  s_shown = on;
  if (started)
    ToWindow(WM_SHOW_GAME, on);
}

// False: it has to wait for the game.
bool Obey(const picojson::object& command, bool started)
{
  const std::string name = Text(command, "cmd");
  const Engine::State state = Engine::Now();
  // (in its turn with `pause` and `resume`, which show and hide too: the last one counts)
  if (name == "show")
    Show(On(command), started);
  else if (name == "volume")
  {
    if (const auto volume = Number(command, "value", 0, 100))
      Engine::Volume(*volume);
  }
  else if (name == "output")
    Engine::Output(Text(command, "to"));
  else if (name == "listen")
    Engine::Listen(Text(command, "id"));
  else if (name == "keys_reset")
    Engine::ResetKeys();
  else if (name == "set")
    Engine::SetOption(Text(command, "id"), Text(command, "to"));
  else if (name == "options_reset")
    Engine::ResetOptions();
  else if (name == "join")
    Engine::Join();
  else if (name == "pause" || name == "resume" || name == "save" || name == "load")
  {
    if (!started)
      return false;
    if (s_shared)
      return true;  // it's everybody's game
    if (name == "pause" && state == Engine::State::Running)
    {
      Show(false, started);
      Engine::Pause(true);
      Say("paused");
    }
    else if (name == "resume" && state == Engine::State::Paused)
    {
      Show(true, started);
      Engine::Pause(false);
      Say("resumed");
    }
    else if (const auto slot = Number(command, "slot", 1, SLOTS))
      name == "save" ? Engine::Save(*slot) : Engine::Load(*slot);
  }
  return true;
}

void ObeyAll(bool started)
{
  std::queue<picojson::object> now, later;
  {
    std::lock_guard guard(s_commands_lock);
    now.swap(s_commands);
  }
  for (; !now.empty(); now.pop())
  {
    if (!Obey(now.front(), started))
      later.push(std::move(now.front()));
  }
  if (later.empty())
    return;
  // before what came in meanwhile
  std::lock_guard guard(s_commands_lock);
  for (; !s_commands.empty(); s_commands.pop())
    later.push(std::move(s_commands.front()));
  s_commands.swap(later);
}

// ---- main ----

// The command that says who else plays: nothing begins before it. `said`: one of the two under the commands' lock.
template <typename T>
std::optional<T> WaitFor(const std::optional<T>& said)
{
  for (const auto until = Clock::now() + ROOM_IN; !s_stop && Clock::now() < until;)
  {
    {
      std::lock_guard guard(s_commands_lock);
      if (said)
        return said;
    }
    WaitForSingleObject(s_wake, 100);
  }
  return std::nullopt;
}

void MainLoop(bool with_game)
{
  auto next_alive = Clock::now();
  std::optional<Clock::time_point> stopping;
  bool started = false;
  while (true)
  {
    const auto wait = std::chrono::duration_cast<std::chrono::milliseconds>(next_alive - Clock::now());
    // often enough for a quick tap on the controller, and where a stick is watched, for it to move evenly
    const bool sticks = s_watching && !(with_game && Engine::Now() == Engine::State::Running);
    WaitForSingleObject(s_wake, static_cast<DWORD>(std::clamp<long long>(wait.count(), 0, sticks ? 8 : 15)));

    if (s_resized.exchange(false))
      Engine::Resized();
    Engine::Poll();

    const Engine::State state = Engine::Now();
    if (with_game && state == Engine::State::Ended)
      return;
    if (with_game && !started && state == Engine::State::Running)
    {
      started = true;
      Show(s_shown, started);
      Say("started");
    }
    ObeyAll(started);

    if (s_stop && !stopping)
    {
      if (!with_game)
        return;
      stopping = Clock::now();
      Shell::At(Shell::Step::PowerButton);
      // a paused game can't hear its power button
      if (Engine::Now() == Engine::State::Paused)
        Engine::Pause(false);
      if (!Engine::PowerOff())
        return;
    }
    if (stopping && Clock::now() - *stopping > POWER_OFF)
      return;

    if (Clock::now() >= next_alive)
    {
      next_alive = Clock::now() + std::chrono::seconds(1);
      picojson::object alive = {{"ev", Json("alive")}};
      if (started && state == Engine::State::Running && !stopping)
        alive["speed"] = Json(Engine::Speed());
      Say(std::move(alive));
    }
  }
}

std::string Utf8(const wchar_t* wide)
{
  const int size = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
  std::string out(static_cast<size_t>(std::max(size, 1)), '\0');
  WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), size, nullptr, nullptr);
  out.pop_back();  // its zero
  return out;
}

struct Arguments
{
  std::string mode, parent, game, games;
  bool room = false, shared = false;
  Engine::Options options;
};

std::optional<Arguments> Read()
{
  int count = 0;
  wchar_t** const words = CommandLineToArgvW(GetCommandLineW(), &count);
  if (!words || count < 2)
    return std::nullopt;
  Arguments a;
  a.mode = Utf8(words[1]);
  for (int i = 2; i < count; ++i)
  {
    const std::string name = Utf8(words[i]);
    if (name == "--silent")
    {
      a.options.silent = true;
      continue;
    }
    if (name == "--room" || name == "--shared")
    {
      (name == "--room" ? a.room : a.shared) = true;
      continue;
    }
    if (++i == count)
      return std::nullopt;
    const std::string value = Utf8(words[i]);
    if (name == "--parent")
      a.parent = value;
    else if (name == "--data")
      a.options.data = value;
    else if (name == "--output")
      a.options.output = value;
    else if (name == "--game")
      a.game = value;
    else if (name == "--games")
      a.games = value;
    else if (name == "--set")
      a.options.sets.push_back(value);
    else
      return std::nullopt;
  }
  LocalFree(words);
  a.options.play = a.mode == "play";
  const bool right = a.mode == "play" ? !a.parent.empty() && !a.game.empty() :
                     a.mode == "pad"  ? !a.parent.empty() :
                                        a.mode == "list" && !a.games.empty();
  // Without a folder of its own an emulator would take the person's.
  if (!right || a.options.data.empty() || (a.room && a.shared))
    return std::nullopt;
  return a;
}

int Play(const Arguments& arguments)
{
  s_parent = reinterpret_cast<HWND>(static_cast<uintptr_t>(strtoull(arguments.parent.c_str(), nullptr, 0)));
  if (!IsWindow(s_parent))
    return Shell::Fail("no_window", "the parent is no window"), 1;

  const HANDLE made = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  std::thread window(WindowThread, made);
  WaitForSingleObject(made, INFINITE);
  CloseHandle(made);
  if (!s_window)
  {
    window.join();
    return Shell::Fail("no_window", "can't make the window"), 1;
  }
  WatchHost();
  std::thread(ReaderThread).detach();

  bool ok = false;
  if (Engine::Open(arguments.options, s_window))
  {
    const bool with_game = arguments.mode == "play";
    const auto room = with_game && arguments.room ? WaitFor(s_room) : std::nullopt;
    const auto others = with_game && arguments.shared ? WaitFor(s_others) : std::nullopt;
    s_shared = others.has_value();
    if (with_game && arguments.room && !room)
      ok = s_stop || Shell::Fail("no_room", "nobody said which room");  // (asked to end before it began: that's fine)
    else if (with_game && arguments.shared && !others)
      ok = s_stop || Shell::Fail("no_net", "nobody said who plays");
    else if (ok = !with_game || Engine::Boot(arguments.game, room ? &*room : nullptr, others ? &*others : nullptr); ok)
      MainLoop(with_game);
    Engine::Close();
  }

  if (ok)
    Say("ended");
  // The window goes with the process. Destroying it ourselves would wait for the parent's thread, which may be waiting
  // for us to end: Hangouts does when it quits.
  window.detach();
  return ok ? 0 : 1;
}
}  // namespace

namespace Shell
{
// ponytail: a blocking write. The pipe holds a minute of these; a host that reads nothing that long is hung.
void Say(picojson::object event)
{
  static std::mutex lock;
  const std::string line = picojson::value(std::move(event)).serialize() + "\n";
  std::lock_guard guard(lock);
  DWORD written = 0;
  // nobody there any more: `list` has no other way to find out
  if (!WriteFile(s_out, line.data(), static_cast<DWORD>(line.size()), &written, nullptr))
    AskToStop();
}

void Say(const char* event)
{
  Say({{"ev", Json(event)}});
}

void SayText(const char* event, const std::string& text)
{
  Say({{"ev", Json(event)}, {"text", Json(text)}});
}

bool Fail(const char* code, const std::string& text)
{
  Say({{"ev", Json("error")}, {"code", Json(code)}, {"text", Json(text)}});
  return false;
}

void Wake()
{
  SetEvent(s_wake);
}

bool MadeCode(const void* in_it)
{
  MEMORY_BASIC_INFORMATION part;
  if (!VirtualQuery(in_it, &part, sizeof(part)))
    return false;
  const void* const all = part.AllocationBase;
  auto* const base = static_cast<BYTE*>(part.AllocationBase);
  BYTE* end = base;
  DWORD last = 0;
  for (; VirtualQuery(end, &part, sizeof(part)) && part.AllocationBase == all; end += part.RegionSize)
    last = part.Protect;

  // For Windows it's one large function that has nothing on the stack and a handler. What says so counts from `base` in 32
  // bits, and near it there may be no room at all: so it goes to the very end of the code itself, if nothing is there.
  struct Tail
  {
    BYTE unwind[4];  // version and flags, then none of anything
    DWORD handler;
    BYTE jump[12];
  };
  auto* const tail = reinterpret_cast<Tail*>(end - sizeof(Tail));
  if (last != PAGE_EXECUTE_READWRITE || std::any_of(end - sizeof(Tail), end, [](BYTE b) { return b != 0; }))
    return false;
  const DWORD here = static_cast<DWORD>(end - sizeof(Tail) - base);
  const auto handler = reinterpret_cast<DWORD64>(&CrashedInMadeCode);
  tail->unwind[0] = 1 | UNW_FLAG_EHANDLER << 3;
  tail->handler = here + offsetof(Tail, jump);
  std::memcpy(tail->jump, "\x48\xB8", 2);  // mov rax, handler
  std::memcpy(tail->jump + 2, &handler, sizeof(handler));
  std::memcpy(tail->jump + 10, "\xFF\xE0", 2);  // jmp rax
  static RUNTIME_FUNCTION function;  // ours, as the emulator's memory goes before the process does
  function.BeginAddress = 0;
  function.EndAddress = static_cast<DWORD>(end - base);
  function.UnwindData = here + offsetof(Tail, unwind);
  return FlushInstructionCache(GetCurrentProcess(), tail, sizeof(Tail)) && RtlAddFunctionTable(&function, 1, reinterpret_cast<DWORD64>(base));
}

void At(Step step)
{
  s_at = step;
}

bool InFront()
{
  return s_parent && GetForegroundWindow() == GetAncestor(s_parent, GA_ROOT);
}

bool HasKeyboard()
{
  return s_keyboard;
}

bool InputOn()
{
  return s_input && !s_stop;
}

bool Stopping()
{
  return s_stop;
}

void AskToStop()
{
  ::AskToStop();
}

void Pressed(std::vector<std::string> buttons)
{
  static std::vector<std::string> before;
  if (!s_watching)
  {
    before.clear();
    return;
  }
  if (!InFront())
    buttons.clear();
  if (buttons == before)
    return;
  picojson::array names;
  for (const std::string& b : buttons)
    names.push_back(Json(b));
  before = std::move(buttons);
  Say({{"ev", Json("pad")}, {"pressed", picojson::value(names)}});
}

void SayOptions(const std::vector<Option>& options)
{
  picojson::array all;
  for (const Option& o : options)
  {
    picojson::array choices;
    for (const std::string& c : o.choices)
      choices.push_back(Json(c));
    all.push_back(picojson::value(picojson::object{
        {"id", Json(o.id)}, {"choices", picojson::value(choices)}, {"set", Json(o.set)}}));
  }
  Say({{"ev", Json("options")}, {"options", picojson::value(all)}});
}

void Sticks(const std::optional<std::array<int, 4>>& now)
{
  static std::optional<std::array<int, 4>> before;
  if (!s_watching || !now)
  {
    before.reset();
    return;
  }
  // (a stick that nobody touches still shivers by 1)
  const auto same = [](int a, int b) { return std::abs(a - b) < 2; };
  if (before && std::ranges::equal(*now, *before, same))
    return;
  before = now;
  const auto stick = [&](int i) { return picojson::value(picojson::array{Json((*now)[i]), Json((*now)[i + 1])}); };
  Say({{"ev", Json("sticks")}, {"left", stick(0)}, {"right", stick(2)}});
}

void MenuPressed()
{
  if (InFront())
    Say({{"ev", Json("key")}, {"key", Json("menu")}});
}
}  // namespace Shell

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
  // Our lines have a handle of their own, and nothing else gets between them. (Reopening stdout
  // closes the handle it had.)
  DuplicateHandle(GetCurrentProcess(), GetStdHandle(STD_OUTPUT_HANDLE), GetCurrentProcess(), &s_out, 0,
                  FALSE, DUPLICATE_SAME_ACCESS);
  SetUnhandledExceptionFilter(Crashed);
  std::signal(SIGABRT, Aborted);
  FILE* nothing = nullptr;
  freopen_s(&nothing, "NUL", "w", stdout);
  s_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);

  picojson::array can;
  for (const std::string& what : Engine::Can())
    can.push_back(Json(what));
  Say({{"ev", Json("hello")},
       {"protocol", Json(PROTOCOL)},
       {"player", Json(Engine::Name())},
       {"version", Json(Engine::Version())},
       {"commit", Json(Engine::Commit())},
       {"can", picojson::value(can)},
       {"players", Json(Engine::Players())}});

  int result = 1;
  const auto arguments = Read();
  for (const char* const kind : {"play", "pad", "list"})
  {
    if (arguments && arguments->mode == kind)
      s_kind = kind;
  }
  if (!arguments)
    Shell::Fail("arguments", "see PLAYER.md");
  else if (arguments->mode == "list")
  {
    // so it ends when nobody listens any more, also in the middle of a huge folder
    std::thread(ReaderThread).detach();
    result = Engine::List(arguments->options, arguments->games) ? 0 : 1;
  }
  else
    result = Play(*arguments);
  // our detached threads still wait in the kernel: nothing left for them to clean up
  ExitProcess(static_cast<UINT>(result));
}
