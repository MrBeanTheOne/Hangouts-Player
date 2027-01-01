// Copyright 2026 Hangouts
// SPDX-License-Identifier: GPL-2.0-or-later

// A player without an emulator, to build and test Hangouts' side with. Its games are files named
// *.standin with nothing in them, and it can do less than a real one on purpose: no saves, no keys,
// and only two of the picture's settings and the controller's, which do nothing.
// What a "game" does is in its name:
//   crash   ends without a word after 3 s        freeze  stops answering after 3 s
//   broken  can't be opened                      over    ends by itself after 3 s
//   slow    runs at 40 %                         wide    16:9 (else 4:3)
//   tone    sounds: 1 kHz, quietly (the others make no sound)
// In a room it's on its way for 6 s, 2 s each at `menus`, `yours` and `waiting`, and then in its race. With
//   home    in its name it's sent home after 3 s of that, until `join`; with
//   hand    it lets go of the menus after 1 s, until `join`

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <numbers>
#include <thread>

#include <Windows.h>
#include <Audioclient.h>
#include <d3d11_1.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include "commit.h"
#include "engine.h"
#include "lend.h"
#include "shell.h"

using Microsoft::WRL::ComPtr;
using Shell::Json;
using Clock = std::chrono::steady_clock;

namespace
{
HWND s_window;
std::string s_game;
std::string s_output;
bool s_silent = false;
Engine::State s_state = Engine::State::Starting;
Clock::time_point s_booted;
double s_seconds = 0;  // of play, without the pauses
double s_joined = 0;   // when it set out for the others
bool s_room = false, s_again = false;
std::optional<Engine::Others> s_others;
size_t s_told = 0;  // how much of a shared game's course is said
std::string s_at;
Clock::time_point s_last;
Shell::Option s_sharpness = {"sharpness", {"1x", "2x"}, "1x"};
Shell::Option s_shape = {"shape", {"auto", "fill"}, "auto"};
Shell::Option s_rumble = {"rumble", {"off", "on"}, "on"};
Shell::Option s_left = {"left_dead_zone", {"off", "5", "10", "15", "20", "30", "40"}, "off"};
Shell::Option s_right = {"right_dead_zone", s_left.choices, "off"};
ComPtr<ID3D11Device> s_device;
ComPtr<ID3D11DeviceContext> s_context;
ComPtr<IDXGISwapChain> s_chain;

// How it stands with the others, as PLAYER.md has it.
void SayNet(const char* is, const char* key = nullptr, picojson::value value = {})
{
  picojson::object event = {{"ev", Json("net")}, {"is", Json(is)}};
  if (key)
    event[key] = std::move(value);
  Shell::Say(std::move(event));
}

bool Is(const char* what)
{
  return std::filesystem::path(reinterpret_cast<const char8_t*>(s_game.c_str()))
             .stem()
             .u8string()
             .find(reinterpret_cast<const char8_t*>(what)) != std::u8string::npos;
}

// A test picture that moves: stripes, and a box that runs along them.
// ponytail: it stays on the device it starts on, and takes for granted that Windows mixes in float, as it does.
void Tone()
{
  std::thread([id = std::wstring(s_output.begin(), s_output.end())] {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComPtr<IMMDeviceEnumerator> all;
    ComPtr<IMMDevice> device;
    ComPtr<IAudioClient> client;
    ComPtr<IAudioRenderClient> render;
    WAVEFORMATEX* format = nullptr;
    UINT32 size = 0;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&all))) ||
        FAILED(id.empty() ? all->GetDefaultAudioEndpoint(eRender, eConsole, &device) : all->GetDevice(id.c_str(), &device)) ||
        FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client)) || FAILED(client->GetMixFormat(&format)) ||
        FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 1'000'000, 0, format, nullptr)) ||
        FAILED(client->GetBufferSize(&size)) || FAILED(client->GetService(IID_PPV_ARGS(&render))) || FAILED(client->Start()))
      return Shell::SayText("note", "no sound");
    const double step = 2 * std::numbers::pi * 1000 / format->nSamplesPerSec;
    for (double at = 0;; Sleep(10))
    {
      UINT32 waiting = 0;
      BYTE* data = nullptr;
      if (FAILED(client->GetCurrentPadding(&waiting)) || FAILED(render->GetBuffer(size - waiting, &data)))
        return;
      auto* out = reinterpret_cast<float*>(data);
      for (UINT32 i = 0; i < size - waiting; ++i, at += step)
        out = std::fill_n(out, format->nChannels, s_state == Engine::State::Running ? 0.1f * static_cast<float>(std::sin(at)) : 0.0f);
      render->ReleaseBuffer(size - waiting, 0);
    }
  }).detach();
}

void Draw()
{
  ComPtr<ID3D11Texture2D> back;
  ComPtr<ID3D11RenderTargetView> view;
  ComPtr<ID3D11DeviceContext1> context;
  if (!s_chain || FAILED(s_chain->GetBuffer(0, IID_PPV_ARGS(&back))) ||
      FAILED(s_device->CreateRenderTargetView(back.Get(), nullptr, &view)) || FAILED(s_context.As(&context)))
  {
    return;
  }
  D3D11_TEXTURE2D_DESC size;
  back->GetDesc(&size);
  const LONG w = static_cast<LONG>(size.Width), h = static_cast<LONG>(size.Height);
  constexpr float COLOURS[6][4] = {{.36f, .25f, .63f, 1}, {.72f, .61f, 1, 1},   {.2f, .6f, .55f, 1},
                                   {.93f, .71f, .29f, 1}, {.85f, .37f, .4f, 1}, {.14f, .12f, .22f, 1}};
  for (LONG i = 0; i < 6; ++i)
  {
    const D3D11_RECT stripe = {w * i / 6, 0, w * (i + 1) / 6, h};
    context->ClearView(view.Get(), COLOURS[i], &stripe, 1);
  }
  const LONG side = std::max(h / 6, 1L);
  const LONG x = static_cast<LONG>(s_seconds * w / 4) % std::max(w - side, 1L);
  const D3D11_RECT box = {x, h / 2 - side / 2, x + side, h / 2 + side / 2};
  constexpr float WHITE[4] = {1, 1, 1, 1};
  context->ClearView(view.Get(), WHITE, &box, 1);
  Lend::Picture(back.Get(), {0, 0, w, h});
  s_chain->Present(0, 0);
}
}  // namespace

namespace Engine
{
const char* Name()
{
  return "stand-in";
}
std::string Version()
{
  return "1";
}
std::string Commit()
{
  return PLAYER_COMMIT;
}
std::vector<std::string> Can()
{
  return {"options", "lends", "rooms"};
}
int Players()
{
  return 1;
}

bool List(const Options&, const std::string& folder)
{
  int found = 0;
  std::error_code error;
  const std::filesystem::path root(reinterpret_cast<const char8_t*>(folder.c_str()));
  for (const auto& file : std::filesystem::recursive_directory_iterator(
           root, std::filesystem::directory_options::skip_permission_denied, error))
  {
    if (Shell::Stopping())
      break;
    if (file.path().extension() != L".standin")
      continue;
    const auto text = [](const std::u8string& s) { return std::string(s.begin(), s.end()); };
    const std::string name = text(file.path().stem().u8string());
    ++found;
    Shell::Say({{"ev", Json("game")},
                {"file", Json(text(file.path().u8string()))},
                {"id", Json("S" + std::to_string(10000 + std::hash<std::string>()(name) % 90000))},  // six, as on a disc
                {"name", Json(name)},
                {"system", Json("Stand-in")},
                {"region", Json("Europe")},
                {"revision", Json(0)},
                {"disc", Json(1)},
                {"discs", Json(1)},
                {"bytes", Json(0)}});
  }
  Shell::Say({{"ev", Json("done")}, {"games", Json(found)}, {"skipped", Json(0)}});
  return true;
}

bool Open(const Options& options, HWND window)
{
  s_window = window;
  Output(options.output);
  s_silent = options.silent;
  std::error_code error;
  std::filesystem::create_directories(reinterpret_cast<const char8_t*>(options.data.c_str()), error);
  if (error)
    return Shell::Fail("data_folder", error.message());
  Shell::Say({{"ev", Json("controller")}, {"name", Json("")}});
  Shell::SayOptions({s_sharpness, s_shape, s_rumble, s_left, s_right});
  return true;
}

void Join()
{
  if (s_at == "home" || s_at == "by_hand")
    s_joined = s_seconds, s_again = true;
}
bool Boot(const std::string& game, const Room* room, const Others* others)
{
  s_game = game;
  s_room = room;
  if (others)
    s_others = *others;
  if (Is("broken") || !std::filesystem::exists(reinterpret_cast<const char8_t*>(game.c_str())))
    return Shell::Fail("cant_open", "broken on purpose, or not there");
  DXGI_SWAP_CHAIN_DESC desc = {};
  desc.BufferCount = 2;
  desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  desc.OutputWindow = s_window;
  desc.SampleDesc.Count = 1;
  desc.Windowed = TRUE;
  desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
  if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                           D3D11_SDK_VERSION, &desc, &s_chain, &s_device, nullptr, &s_context)))
  {
    return Shell::Fail("cant_start", "no Direct3D 11");
  }
  Shell::Say({{"ev", Json("shape")}, {"w", Json(Is("wide") ? 854 : 640)}, {"h", Json(480)}});
  if (s_others)
  {
    // the others are made up: nothing goes over `ports`
    picojson::array in;
    if (s_others->seat == s_others->host)
      SayNet("open", "port", Json(50000));
    for (const int seat : s_others->seats)
      in.push_back(Json(seat)), SayNet("in", "seats", picojson::value(in));
    SayNet("delay", "ms", Json(67));
    if (Is("alone"))
      return Shell::Fail("not_all_came", "");
  }
  s_booted = s_last = Clock::now();
  return true;
}

State Now()
{
  return s_state;
}
double Speed()
{
  return Is("slow") ? 40 : 100;
}

void Poll()
{
  const auto now = Clock::now();
  if (s_state == State::Starting && !s_game.empty() && now - s_booted > std::chrono::milliseconds(800))
  {
    s_state = State::Running;
    Output(s_output);
    Lend::Open();
    if (Is("tone") && !s_silent)
      Tone();
  }
  if (s_state == State::Running)
  {
    s_seconds += std::chrono::duration<double>(now - s_last).count();
    Draw();
    if (s_room)
    {
      const double on = s_seconds - s_joined;
      const char* at = on < 2 ? "menus" : on < 4 ? "yours" : on < 6 ? "waiting" : "race";
      if (!s_again && ((on > 9 && Is("home")) || (on > 1 && Is("hand"))))
        at = Is("home") ? "home" : "by_hand";
      if (std::exchange(s_at, at) != at)
        Shell::Say({{"ev", Json("room")}, {"at", Json(at)}});
    }
    if (s_others)
    {
      // what happens goes by the game's name: one of the others is slow, stands still, goes, or it runs apart
      const int other = s_others->seats[s_others->seats.front() == s_others->seat];
      const struct
      {
        const char* name;
        double from;
        const char* is;
        bool who, over;
      } course[] = {{"slow", 3, "slow", true, false}, {"slow", 8, "even", false, false}, {"waits", 3, "waits", true, false}, {"waits", 8, "plays", false, false},
                    {"gone", 3, "waits", true, false}, {"gone", 6, "gone", true, true}, {"apart", 3, "apart", false, true}};
      for (; s_told < std::size(course) && (!Is(course[s_told].name) || s_seconds > course[s_told].from); ++s_told)
      {
        const auto& now = course[s_told];
        if (!Is(now.name))
          continue;
        now.who ? SayNet(now.is, "seat", Json(other)) : SayNet(now.is);
        if (now.over)
          s_state = State::Ended;
      }
    }
    if (s_seconds > 3 && Is("crash"))
      TerminateProcess(GetCurrentProcess(), 0xC0000005);
    if (s_seconds > 3 && Is("over"))
      s_state = State::Ended;
    if (s_seconds > 3 && Is("freeze"))
    {
      // all of it, the window too, as a real one would
      const auto suspend = reinterpret_cast<LONG(NTAPI*)(HANDLE)>(
          reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtSuspendProcess")));
      suspend(GetCurrentProcess());
    }
  }
  s_last = now;
}

void Pause(bool on)
{
  s_state = on ? State::Paused : State::Running;
}
void Resized()
{
  RECT r;
  if (s_chain && GetClientRect(s_window, &r))
    s_chain->ResizeBuffers(0, static_cast<UINT>(std::max(r.right, 1L)), static_cast<UINT>(std::max(r.bottom, 1L)), DXGI_FORMAT_UNKNOWN, 0);
}
bool PowerOff()
{
  return false;
}
void Close()
{
}

void Volume(int)
{
}
void Output(const std::string& device)
{
  s_output = device.starts_with("gone") ? "" : device.starts_with("none") ? "none" : device;
  if (s_state == State::Running || s_state == State::Paused)
    Shell::Say({{"ev", Json("output")}, {"on", Json(s_output)}});
}
void Save(int)
{
}
void Load(int)
{
}
void Listen(const std::string&)
{
}
void ResetKeys()
{
}
void SetOption(const std::string& id, const std::string& choice)
{
  for (Shell::Option* o : {&s_sharpness, &s_shape, &s_rumble, &s_left, &s_right})
  {
    if (o->id == id && std::ranges::find(o->choices, choice) != o->choices.end())
      o->set = choice;
  }
  Shell::SayOptions({s_sharpness, s_shape, s_rumble, s_left, s_right});
}
void ResetOptions()
{
  s_sharpness.set = "1x";
  s_shape.set = "auto";
  Shell::SayOptions({s_sharpness, s_shape, s_rumble, s_left, s_right});
}
}  // namespace Engine
