// Copyright 2026 Hangouts
// SPDX-License-Identifier: GPL-2.0-or-later

// Dolphin behind engine.h: settings, controllers, saves, the list of games, and what the engine
// asks its front end (Host_*). It changes nothing in how the consoles are emulated.

#include "engine.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <sstream>
#include <thread>
#include <variant>

#include "AudioCommon/AudioCommon.h"
#include "AudioCommon/CubebStream.h"
#include "Common/Config/Config.h"
#include "Common/FileUtil.h"
#include "Common/IniFile.h"
#include "Common/MsgHandler.h"
#include "Common/StringUtil.h"
#include "Common/WindowSystemInfo.h"
#include "Core/Boot/Boot.h"
#include "Core/BootManager.h"
#include "Core/Config/GraphicsSettings.h"
#include "Core/Config/MainSettings.h"
#include "Core/Config/WiimoteSettings.h"
#include "Core/ConfigManager.h"
#include "Core/Core.h"
#include "Core/CoreTiming.h"
#include "Core/HW/GCPad.h"
#include "Core/HW/Memmap.h"
#include "Core/HW/Wiimote.h"
#include "Core/Host.h"
#include "Core/IOS/Network/Room.h"
#include "Core/PowerPC/JitCommon/JitBase.h"
#include "Core/PowerPC/JitInterface.h"
#include "Core/State.h"
#include "Core/System.h"
#include "Core/WiiRoot.h"
#include "Core/TitleDatabase.h"
#include "DiscIO/Enums.h"
#include "DiscIO/VolumeDisc.h"
#include "InputCommon/ControllerEmu/ControllerEmu.h"
#include "InputCommon/ControllerInterface/ControllerInterface.h"
#include "InputCommon/InputConfig.h"
#include "UICommon/CommandLineParse.h"
#include "UICommon/GameFile.h"
#include "UICommon/UICommon.h"
#include "VideoBackends/D3D/DXTexture.h"
#include "VideoCommon/PerformanceMetrics.h"
#include "VideoCommon/Present.h"
#include "VideoCommon/VideoBackendBase.h"
#include "VideoCommon/VideoConfig.h"
#include "VideoCommon/VideoEvents.h"

#include <OptionParser.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_timer.h>

#include <DbgHelp.h>

#include "commit.h"
#include "lend.h"
#include "together.h"
#include "shell.h"
#include "version.h"

// (dinput.h has them, and wants to be told which version it is)
#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>

using Shell::Json;
using Clock = std::chrono::steady_clock;

namespace
{
constexpr int SLOTS = 3;

WindowSystemInfo s_wsi;
std::optional<Common::EventHook> s_state_hook, s_devices_hook, s_present_hook, s_picture_hook;
std::atomic<bool> s_ended = false;
std::atomic<bool> s_devices_changed = true;
bool s_booted = false;
bool s_ran = false;

Core::System& System();

// ---- the controller and the keyboard ----

// What a GameCube controller has: the id of the button that plays it, Dolphin's name for it, what
// the console calls it, and the key it starts with.
// The keys are a PC player's: WASD steers, and the right hand has the four buttons where they are on
// a controller (I, J, K, L), and what's pressed while one of them is held beside them (U, O).
// No Shift: pressed five times, Windows asks about Sticky Keys.
struct Control
{
  const char* id;
  const char* path;
  const char* name;
  const char* key;
};
constexpr Control CONTROLS[] = {
    {"south", "Buttons/A", "A", "K"},
    {"east", "Buttons/B", "B", "L"},
    {"west", "Buttons/X", "X", "J"},
    {"north", "Buttons/Y", "Y", "I"},
    {"right_shoulder", "Buttons/Z", "Z", "O"},
    {"start", "Buttons/Start", "Start", "RETURN"},
    {"left_trigger", "Triggers/L", "L", "U"},
    {"right_trigger", "Triggers/R", "R", "SPACE"},
    {"left_up", "Main Stick/Up", "Stick up", "W"},
    {"left_down", "Main Stick/Down", "Stick down", "S"},
    {"left_left", "Main Stick/Left", "Stick left", "A"},
    {"left_right", "Main Stick/Right", "Stick right", "D"},
    {"right_up", "C-Stick/Up", "C-Stick up", "UP"},
    {"right_down", "C-Stick/Down", "C-Stick down", "DOWN"},
    {"right_left", "C-Stick/Left", "C-Stick left", "LEFT"},
    {"right_right", "C-Stick/Right", "C-Stick right", "RIGHT"},
    {"up", "D-Pad/Up", "Cross up", "T"},
    {"down", "D-Pad/Down", "Cross down", "G"},
    {"left", "D-Pad/Left", "Cross left", "F"},
    {"right", "D-Pad/Right", "Cross right", "H"},
};
constexpr size_t CONTROL_COUNT = std::size(CONTROLS);

// SDL's names for a gamepad's buttons, as Dolphin gives them, and ours.
constexpr std::pair<const char*, const char*> PAD_NAMES[] = {
    {"Button S", "south"},       {"Button E", "east"},          {"Button W", "west"},
    {"Button N", "north"},       {"Pad N", "up"},               {"Pad S", "down"},
    {"Pad W", "left"},           {"Pad E", "right"},            {"Left Y+", "left_up"},
    {"Left Y-", "left_down"},    {"Left X-", "left_left"},      {"Left X+", "left_right"},
    {"Right Y+", "right_up"},    {"Right Y-", "right_down"},    {"Right X-", "right_left"},
    {"Right X+", "right_right"}, {"Shoulder L", "left_shoulder"}, {"Shoulder R", "right_shoulder"},
    {"Trigger L", "left_trigger"}, {"Trigger R", "right_trigger"}, {"Thumb L", "left_stick"},
    {"Thumb R", "right_stick"},  {"Start", "start"},            {"Back", "menu"},
};

constexpr const char* KEYBOARD = "DInput/0/Keyboard Mouse";
constexpr const char* TEST_PAD = "Test pad";

constexpr struct
{
  BYTE code;
  const char* name;
} KEY_CODES[] = {
#include "InputCommon/ControllerInterface/DInput/NamedKeys.h"  // NOLINT
};

std::shared_ptr<ciface::Core::Device> s_pad;
std::string s_pad_name;  // as Dolphin calls the device; "" for none
std::string s_keys[CONTROL_COUNT];
bool s_with_keyboard = false;
bool s_rumble = true;
int s_dead_zone[2] = {};  // of the left and the right stick, in %
bool s_test_pad = false;
std::string s_listening;  // for this button's key
bool s_listen_ready = false;  // every key was up since

std::string s_ours;  // where our own two files are, for `pad` and `play` alike

std::string KeysFile()
{
  return s_ours + "Keys.ini";
}

// What's on the person's own keyboard: Dolphin names keys by where they are on an American one.
std::string Label(const std::string& key)
{
  constexpr std::pair<const char*, const char*> WORDS[] = {
      {"UP", "Up"},           {"DOWN", "Down"},         {"LEFT", "Left"},       {"RIGHT", "Right"},
      {"RETURN", "Enter"},    {"SPACE", "Space"},       {"TAB", "Tab"},         {"BACK", "Backspace"},
      {"LSHIFT", "Left Shift"}, {"RSHIFT", "Right Shift"}, {"LCONTROL", "Left Ctrl"},
      {"RCONTROL", "Right Ctrl"}, {"LMENU", "Alt"},     {"RMENU", "Right Alt"}, {"CAPITAL", "Caps Lock"},
      {"PRIOR", "Page Up"},   {"NEXT", "Page Down"},    {"HOME", "Home"},       {"END", "End"},
      {"INSERT", "Insert"},   {"DELETE", "Delete"},     {"NUMPADENTER", "Numpad Enter"},
  };
  const auto* const word = std::ranges::find(WORDS, key, [](const auto& w) { return w.first; });
  if (word != std::end(WORDS))
    return word->second;
  if (key.starts_with("NUMPAD"))
    return "Numpad " + key.substr(6);
  for (const auto& known : KEY_CODES)
  {
    if (key != known.name)
      continue;
    // the character it types, without its accent (a dead key has the top bit set)
    const UINT virtual_key = MapVirtualKeyW(known.code & 0x7F, MAPVK_VSC_TO_VK);
    const wchar_t types = static_cast<wchar_t>(MapVirtualKeyW(virtual_key, MAPVK_VK_TO_CHAR) & 0xFFFF);
    return types > L' ' && !(known.code & 0x80) ? WStringToUTF8(std::wstring_view(&types, 1)) : key;
  }
  return "";
}

void SayKeys()
{
  picojson::array keys;
  for (size_t i = 0; i < CONTROL_COUNT; ++i)
  {
    keys.push_back(picojson::value(picojson::object{{"id", Json(CONTROLS[i].id)},
                                                    {"name", Json(CONTROLS[i].name)},
                                                    {"key", Json(Label(s_keys[i]))}}));
  }
  Shell::Say({{"ev", Json("keys")}, {"keys", picojson::value(keys)}});
}

void LoadKeys()
{
  Common::IniFile file;
  file.Load(KeysFile());
  const auto* const section = file.GetOrCreateSection("Keys");
  for (size_t i = 0; i < CONTROL_COUNT; ++i)
    section->Get(CONTROLS[i].id, &s_keys[i], CONTROLS[i].key);
}

void SaveKeys()
{
  Common::IniFile file;
  auto* const section = file.GetOrCreateSection("Keys");
  for (size_t i = 0; i < CONTROL_COUNT; ++i)
    section->Set(CONTROLS[i].id, s_keys[i]);
  file.Save(KeysFile());
}

// Player 1's controller: the gamepad with the mapping Dolphin ships for any of them, and beside it
// the keyboard while the game has that. Both at once, so there's nothing to switch.
void MapControls()
{
  Common::IniFile stock;
  Common::IniFile::Section* map = stock.GetOrCreateSection("Profile");
  if (!s_pad_name.empty())
  {
    stock.Load(File::GetSysDirectory() + "Profiles/GCPad/SDL Gamepad.ini");
    map = stock.GetOrCreateSection("Profile");
  }
  s_with_keyboard = Shell::HasKeyboard();
  if (s_with_keyboard)
  {
    for (size_t i = 0; i < CONTROL_COUNT; ++i)
    {
      if (s_keys[i].empty())
        continue;
      const std::string key = fmt::format("`{}:{}`", KEYBOARD, s_keys[i]);
      const std::string path = CONTROLS[i].path;
      for (const std::string& where : {path, path + "-Analog"})
      {
        if (where != path && !path.starts_with("Triggers/"))
          continue;
        std::string on_pad;
        map->Get(where, &on_pad);
        map->Set(where, on_pad.empty() ? key : on_pad + " | " + key);
      }
    }
  }
  // (a key pushes a stick all the way, so that stays as it is)
  map->Set("Main Stick/Dead Zone", s_dead_zone[0]);
  map->Set("C-Stick/Dead Zone", s_dead_zone[1]);
  auto* const controller = Pad::GetConfig()->GetController(0);
  {
    // The motor stops, and from then on the game has none, in one go: in between it could start it again, and nobody
    // would stop that.
    const auto lock = ControllerEmu::EmulatedController::GetStateLock();
    if (!s_rumble)
    {
      Pad::ResetRumble(0);
      map->Set("Rumble/Motor", "");
    }
    controller->LoadConfig(map);
  }
  controller->SetDefaultDevice(s_pad_name.empty() ? KEYBOARD : s_pad_name);
  controller->UpdateReferences(g_controller_interface);
}

// The first gamepad there is.
void FindPad()
{
  const std::string before = s_pad_name;
  s_pad = nullptr;
  s_pad_name.clear();
  for (const std::string& name : g_controller_interface.GetAllDeviceStrings())
  {
    ciface::Core::DeviceQualifier which;
    which.FromString(name);
    const auto device = g_controller_interface.FindDevice(which);
    // (every gamepad SDL knows has this one, whatever is printed on it)
    if (which.source != "SDL" || !device || !device->FindInput("Button S"))
      continue;
    if (s_test_pad && which.name != TEST_PAD)
      continue;
    s_pad = device;
    s_pad_name = name;
    break;
  }
  static bool said = false;
  if (!std::exchange(said, true) || before != s_pad_name)
  {
    Shell::Say({{"ev", Json("controller")}, {"name", Json(s_pad ? s_pad->GetName() : "")}});
    Shell::Sticks({});
  }
  MapControls();
}

// For our own tests, with PLAYER_TEST_PAD set: a gamepad that SDL makes up, and says what its motor is told. The
// person's own is left alone then. Set to 2, its left button is pressed for a moment every two seconds. Set to 3, its
// right stick rests a quarter of the way to the right, and is pushed all the way for a moment every two seconds. Set
// to 4, its left stick goes evenly from left to right in half a second, and back.
void MakeTestPad()
{
  wchar_t how[8] = {};
  s_test_pad = GetEnvironmentVariableW(L"PLAYER_TEST_PAD", how, 8) != 0;
  if (!s_test_pad)
    return;
  static SDL_JoystickID id;
  SDL_VirtualJoystickDesc pad;
  SDL_INIT_INTERFACE(&pad);
  pad.type = SDL_JOYSTICK_TYPE_GAMEPAD;
  pad.naxes = SDL_GAMEPAD_AXIS_COUNT;
  pad.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
  pad.name = TEST_PAD;
  pad.Rumble = [](void*, Uint16 low, Uint16 high) {
    Shell::SayText("note", low || high ? "motor on" : "motor off");
    return true;
  };
  if (how[0] == '2')
  {
    pad.Update = [](void*) {
      if (SDL_Joystick* const on = SDL_GetJoystickFromID(id))
        SDL_SetJoystickVirtualButton(on, SDL_GAMEPAD_BUTTON_WEST, SDL_GetTicks() % 2000 < 200);
    };
  }
  else if (how[0] == '3')
  {
    pad.Update = [](void*) {
      if (SDL_Joystick* const on = SDL_GetJoystickFromID(id))
        SDL_SetJoystickVirtualAxis(on, SDL_GAMEPAD_AXIS_RIGHTX, SDL_GetTicks() % 2000 < 400 ? 32767 : 8192);
    };
  }
  else if (how[0] == '4')
  {
    pad.Update = [](void*) {
      const int at = static_cast<int>(SDL_GetTicks() % 1000);
      if (SDL_Joystick* const on = SDL_GetJoystickFromID(id))
        SDL_SetJoystickVirtualAxis(on, SDL_GAMEPAD_AXIS_LEFTX, static_cast<Sint16>((at < 500 ? at : 1000 - at) * 131 - 32750));
    };
  }
  id = SDL_AttachVirtualJoystick(&pad);
}

void ReadPad()
{
  static bool menu_was = false;
  std::vector<std::string> pressed;
  bool menu = false;
  if (s_pad)
  {
    const auto way = [](const char* more, const char* less) {
      const auto push = [](const char* name) {
        const auto* const input = s_pad->FindInput(name);
        return input ? std::clamp(input->GetState(), 0.0, 1.0) : 0.0;
      };
      return static_cast<int>(std::lround(100 * (push(more) - push(less))));
    };
    if (Engine::Now() == Engine::State::Running)
      Shell::Sticks({});  // the game has them
    else
      Shell::Sticks({{way("Left X+", "Left X-"), way("Left Y+", "Left Y-"), way("Right X+", "Right X-"), way("Right Y+", "Right Y-")}});
    for (const auto* const input : s_pad->Inputs())
    {
      if (!input->IsDetectable() || !(input->GetState() > 0.5))
        continue;
      const std::string name = input->GetName();
      const auto* const known = std::ranges::find(PAD_NAMES, name, [](const auto& p) { return p.first; });
      if (known == std::end(PAD_NAMES))
        continue;
      pressed.emplace_back(known->second);
      menu |= pressed.back() == "menu";
    }
  }
  // View, Create or minus: nothing on a GameCube controller is there, so it's Hangouts'. Never
  // together with the small one on the right: a thumb across both holds the big one between them,
  // and Windows opens its task view.
  if (menu && !menu_was)
    Shell::MenuPressed();
  menu_was = menu;
  Shell::Pressed(std::move(pressed));
}

void ListenForKey()
{
  if (s_listening.empty())
    return;
  ciface::Core::DeviceQualifier which;
  which.FromString(KEYBOARD);
  const auto keyboard = g_controller_interface.FindDevice(which);
  if (!keyboard || !Shell::InFront())
    return;
  std::string down;
  for (const auto& key : KEY_CODES)
  {
    const auto* const input = keyboard->FindInput(key.name);
    if (input && input->GetState() > 0.5)
    {
      down = key.name;
      break;
    }
  }
  // not the one that pressed "change" and is still held
  if (down.empty() || !s_listen_ready)
  {
    s_listen_ready |= down.empty();
    return;
  }
  // Escape and F11 stay Hangouts'
  if (down != "ESCAPE" && down != "F11")
  {
    for (size_t i = 0; i < CONTROL_COUNT; ++i)
    {
      if (s_listening == CONTROLS[i].id)
        s_keys[i] = down;
      else if (s_keys[i] == down)
        s_keys[i].clear();  // one key, one button
    }
    SaveKeys();
    MapControls();
  }
  s_listening.clear();
  SayKeys();
}

// ---- the picture ----

struct Choice
{
  const char* name;
  int value;
};
// Settings of Dolphin's own, by PLAYER.md's names. The controller's are kept with them.
struct PictureOption
{
  const char* id;
  std::vector<Choice> choices;
  const char* normal;
  void (*apply)(int);
  // Whether the running game's own settings, which Dolphin ships for games that need them, are over ours.
  bool (*ruled_out)();
  bool controllers = false;
};
template <typename T>
bool RuledOut(const Config::Info<T>& info)
{
  const Config::LayerType by = Config::GetActiveLayerForConfig(info);
  return by == Config::LayerType::GlobalGame || by == Config::LayerType::LocalGame;
}
template <int STICK>
void SetDeadZone(int percent)
{
  if (std::exchange(s_dead_zone[STICK], percent) != percent)
    s_devices_changed = true;  // mapped anew by the next Poll
}
// (Dolphin takes up to 50)
const std::vector<Choice> DEAD_ZONES = {{"off", 0}, {"5", 5}, {"10", 10}, {"15", 15}, {"20", 20}, {"30", 30}, {"40", 40}};
const PictureOption PICTURE[] = {
    // (0: as many times the console's own size as the window needs)
    {"sharpness",
     {{"1x", 1}, {"2x", 2}, {"3x", 3}, {"4x", 4}, {"fit", 0}},
     "fit",
     [](int v) { Config::SetBase(Config::GFX_EFB_SCALE, v); },
     [] { return RuledOut(Config::GFX_EFB_SCALE); }},
    {"edges",
     {{"off", 1}, {"2x", 2}, {"4x", 4}, {"8x", 8}},
     "off",
     [](int v) { Config::SetBase(Config::GFX_MSAA, static_cast<u32>(v)); },
     [] { return RuledOut(Config::GFX_MSAA); }},
    {"distance",
     {{"off", static_cast<int>(AnisotropicFilteringMode::Default)},
      {"on", static_cast<int>(AnisotropicFilteringMode::Force16x)}},
     "off",
     [](int v) {
       Config::SetBase(Config::GFX_ENHANCE_MAX_ANISOTROPY, static_cast<AnisotropicFilteringMode>(v));
     },
     [] { return RuledOut(Config::GFX_ENHANCE_MAX_ANISOTROPY); }},
    {"shape",
     {{"auto", static_cast<int>(AspectMode::Auto)},
      {"4:3", static_cast<int>(AspectMode::ForceStandard)},
      {"16:9", static_cast<int>(AspectMode::ForceWide)},
      {"fill", static_cast<int>(AspectMode::Stretch)}},
     "auto",
     [](int v) { Config::SetBase(Config::GFX_ASPECT_RATIO, static_cast<AspectMode>(v)); },
     [] { return RuledOut(Config::GFX_ASPECT_RATIO); }},
    {"rumble",
     {{"off", 0}, {"on", 1}},
     "on",
     [](int v) {
       if (s_rumble == (v != 0))
         return;
       s_rumble = v != 0;
       s_devices_changed = true;  // mapped anew by the next Poll
     },
     [] { return false; },
     true},
    {"left_dead_zone", DEAD_ZONES, "off", SetDeadZone<0>, [] { return false; }, true},
    {"right_dead_zone", DEAD_ZONES, "off", SetDeadZone<1>, [] { return false; }, true},
};
std::vector<Shell::Option> s_options;

std::string PictureFile()
{
  return s_ours + "Picture.ini";
}

void SayPicture()
{
  std::vector<Shell::Option> now = s_options;
  std::erase_if(now, [](const Shell::Option& o) {
    return std::ranges::find(PICTURE, o.id, &PictureOption::id)->ruled_out();
  });
  Shell::SayOptions(now);
}

void ApplyPicture()
{
  const Config::ConfigChangeCallbackGuard all_at_once;
  for (const Shell::Option& option : s_options)
  {
    const auto& ours = *std::ranges::find(PICTURE, option.id, &PictureOption::id);
    const auto choice = std::ranges::find(ours.choices, option.set, &Choice::name);
    ours.apply(choice->value);
  }
}

// What this graphics card can do, and what's been set before.
void LoadPicture()
{
  VideoBackendBase::PopulateBackendInfo(s_wsi);
  Common::IniFile file;
  file.Load(PictureFile());
  const auto* const section = file.GetOrCreateSection("Picture");
  for (const PictureOption& ours : PICTURE)
  {
    Shell::Option option{ours.id, {}, ours.normal};
    for (const Choice& c : ours.choices)
    {
      if (std::string_view(ours.id) != "edges" ||
          std::ranges::contains(g_backend_info.AAModes, static_cast<u32>(c.value)))
      {
        option.choices.emplace_back(c.name);
      }
    }
    std::string kept;
    if (section->Get(ours.id, &kept) && std::ranges::contains(option.choices, kept))
      option.set = kept;
    if (option.choices.size() > 1)
      s_options.push_back(std::move(option));
  }
  ApplyPicture();
}

void PictureChanged()
{
  Common::IniFile file;
  auto* const section = file.GetOrCreateSection("Picture");
  for (const Shell::Option& option : s_options)
    section->Set(option.id, option.set);
  file.Save(PictureFile());
  ApplyPicture();
  SayPicture();
}

// ---- saved states ----

std::thread s_saver;
// The emulated clock when each slot was saved in this run, and what came of the last load. The game's thread writes them.
std::atomic<u64> s_saved_ticks[SLOTS + 1] = {};
enum class Loading
{
  None,
  Failed,
  Done,
};
std::atomic<Loading> s_loaded = Loading::None;
int s_loading = 0;  // the slot, while one is being loaded
double s_speed = 100;  // the last good one, in %
std::chrono::steady_clock::time_point s_speed_from;  // before this, the last load or pause is still in Dolphin's measure

// As Dolphin's State.cpp names them.
std::filesystem::path SlotFile(int slot)
{
  return StringToPath(fmt::format("{}{}.s{:02d}", File::GetUserPath(D_STATESAVES_IDX),
                                  SConfig::GetInstance().GetGameID(), slot));
}

s64 SavedAt(const std::filesystem::path& file)
{
  std::error_code error;
  const auto time = std::filesystem::last_write_time(file, error);
  if (error)
    return 0;
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::clock_cast<std::chrono::system_clock>(time).time_since_epoch())
      .count();
}

void SaySaves()
{
  picojson::array slots;
  for (int slot = 1; slot <= SLOTS; ++slot)
  {
    if (const s64 at = SavedAt(SlotFile(slot)))
    {
      slots.push_back(picojson::value(
          picojson::object{{"slot", Json(slot)}, {"at", Json(static_cast<double>(at / 1000))}}));
    }
  }
  Shell::Say({{"ev", Json("saves")}, {"slots", picojson::value(slots)}});
}

void SaySlot(const char* event, int slot, bool ok)
{
  Shell::Say({{"ev", Json(event)}, {"slot", Json(slot)}, {"ok", Json(ok)}});
}

// ---- a standstill, for our own tests ----

std::atomic<u32> s_pictures = 0;
// When each picture came, in ms since the first. (Dolphin's own log of that writes a line a picture on the game's
// thread: a slow disk then makes the very stutter it's there to measure.)
std::vector<float> s_picture_times;

// With PLAYER_TIMES set: when each picture came, into Logs/pictures.txt at the end.
// With PLAYER_WATCH_STALLS set to a folder: when a running game shows no picture for 0.12 s, what every
// thread waits for goes into a small dump there, up to twelve a run. From a thread of its own.
void WatchStalls()
{
  wchar_t folder[MAX_PATH];
  const DWORD size = GetEnvironmentVariableW(L"PLAYER_WATCH_STALLS", folder, MAX_PATH);
  const bool watch = size > 0 && size < MAX_PATH;
  if (!watch && GetEnvironmentVariableW(L"PLAYER_TIMES", nullptr, 0) == 0)
    return;
  s_picture_times.reserve(1 << 20);
  s_present_hook = GetVideoEvents().after_present_event.Register([](const PresentInfo&) {
    static const auto first = std::chrono::steady_clock::now();
    const std::chrono::duration<float, std::milli> at = std::chrono::steady_clock::now() - first;
    if (s_picture_times.size() < s_picture_times.capacity())
      s_picture_times.push_back(at.count());
    ++s_pictures;
  });
  if (!watch)
    return;
  std::thread([where = std::wstring(folder)] {
    using Clock = std::chrono::steady_clock;
    u32 before = 0;
    int written = 0;
    bool seen = false;
    auto since = Clock::now();
    while (written < 12)
    {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
      const u32 now = s_pictures;
      if (now != before || now < 600 || Core::GetState(Core::System::GetInstance()) != Core::State::Running)
      {
        before = now;
        since = Clock::now();
        seen = false;
        continue;
      }
      if (seen || Clock::now() - since < std::chrono::milliseconds(120))
        continue;
      seen = true;
      ++written;
      const std::wstring name = where + L"/stall-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                std::to_wstring(written) + L".dmp";
      const HANDLE file = CreateFileW(name.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
      MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file, MiniDumpWithThreadInfo, nullptr,
                        nullptr, nullptr);
      CloseHandle(file);
      Shell::SayText("note", "no picture for 0.12 s, see the dump");
    }
  }).detach();
}

// ---- settings ----

constexpr int NOTES_MAX = 50;

// Dolphin can't open a file of the console's and asks whether to try again: yes for five seconds, as another program may
// have it for a moment. It would ask for ever, also when the file is gone. But a running game waits as long as it takes: its
// own save can't be out of reach on a real console, and what it does then nobody knows.
bool TryAgain(const std::string& text)
{
  thread_local std::string last;
  thread_local Clock::time_point began, asked;
  const auto now = Clock::now();
  if (std::exchange(last, text) != text || now - asked > std::chrono::seconds(1))
    began = now;
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  asked = Clock::now();
  return Core::IsRunning(System()) || now - began < std::chrono::seconds(5);
}

// `own`: what runs beside a game, or beside another one of these, has a folder of Dolphin's to itself below the data folder.
// Dolphin writes there as it starts and ends, and takes back what a running game has changed; two in one don't go together.
bool OpenFolder(const Engine::Options& options, const std::string& own = "")
{
  std::string folder = options.data;
  std::ranges::replace(folder, '\\', '/');
  if (!folder.ends_with('/'))
    folder += '/';
  s_ours = folder + "Config/";
  std::error_code error;
  std::filesystem::create_directories(StringToPath(s_ours), error);
  if (error)
    return Shell::Fail("data_folder", error.message());

  // before anything can want to show a message box
  Common::RegisterMsgAlertHandler([](const char*, const char* text, bool question, Common::MsgType) {
    static std::atomic<int> said = 0;  // a game can cause these, over and over
    if (said < NOTES_MAX && ++said <= NOTES_MAX)
      Shell::SayText("note", text);
    if (question && std::string_view(text).contains("could not be opened"))
      return TryAgain(text);
    return true;  // another question ("ignore and go on?") is answered yes
  });

  folder += own;
  // Always one of our own: without it Dolphin takes the person's, and writes the registry.
  UICommon::SetUserDirectory(folder);
  // Another release of Dolphin can't load them: then the slots are empty, and don't just fail.
  File::SetUserPath(D_STATESAVES_IDX, fmt::format("{}StateSaves-{}/", folder, DOLPHIN));
  UICommon::CreateDirectories();  // or saving fails without a word

  std::vector<std::string> words = {"player"};
  for (const std::string& set : options.sets)
  {
    words.emplace_back("-C");
    words.push_back(set);
  }
  const auto parser = CommandLineParse::CreateParser(CommandLineParse::ParserOptions::OmitGUIOptions);
  CommandLineParse::ParseArguments(parser.get(), words);

  UICommon::Init();
  Config::SetBase(Config::MAIN_OSD_MESSAGES, false);
  if (options.silent)
    Config::SetCurrent(Config::MAIN_AUDIO_BACKEND, std::string(BACKEND_NULLSOUND));
  // No Wii Remote: the one Dolphin makes up is on the keyboard and the mouse, so a click on the
  // picture would press its A.
  for (int i = 0; i < 4; ++i)
    Config::SetBase(Config::GetInfoForWiimoteSource(i), WiimoteSource::None);
  return true;
}

// ---- a room ----

// In a room others can send packets into the game, and with one picture for all into Dolphin itself. Whoever gets the better of
// them can't start a program from here at least, nor take all of the PC's memory (a game needs about 1 GB).
bool AloneInItsJob()
{
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit = {};
  limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_PROCESS_MEMORY;
  limit.BasicLimitInformation.ActiveProcessLimit = 1;
  limit.ProcessMemoryLimit = SIZE_T{4} << 30;
  // (kept open: the limit goes with it)
  const HANDLE job = CreateJobObjectW(nullptr, nullptr);
  return SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof(limit)) &&
         AssignProcessToJobObject(job, GetCurrentProcess());
}

// The game's own menus lie between its title and the others. A file beside the patch (rooms/<release>/way) knows them: which
// page is up says what to press.
struct Page
{
  std::string at;                    // PLAYER.md, "The way to the others"; "-" and "first" are explained in the file
  std::vector<std::string> buttons;  // one after the other; none: it goes on by itself
};

struct Way
{
  u32 where = 0;  // the game's pointer to its pages
  std::map<u32, Page> pages;

  std::string at;  // as said last
  u32 section = 0;  // the part of the game where the person's own choices began
  std::pair<u32, u32> up;  // the page that stands: its part of the game, and its number. 0: none does right now
  Clock::time_point since, pressed, next;
  std::vector<std::string> buttons;  // still to press for this page
  std::map<u32, int> came;  // how often each page with something to press has come up on this way
  bool first = true;  // the way right after the start
};

std::optional<Way> s_way;
std::atomic<bool> s_going = false;  // it's us who press. The game hears nobody else then
std::atomic<bool> s_taken = false;  // the person has pressed something meanwhile
std::mutex s_press_lock;
std::string s_press;  // Dolphin's "group/name" of our button that's down
Clock::time_point s_press_until, s_taken_from;

constexpr auto STANDS_FOR = std::chrono::milliseconds(700);  // a page still moves in
constexpr auto PRESS_FOR = std::chrono::milliseconds(90), BETWEEN = std::chrono::milliseconds(440);
constexpr auto PRESS_AGAIN = std::chrono::seconds(3), GIVE_UP = std::chrono::seconds(10);
constexpr auto SLOW = std::chrono::seconds(60);  // loading, and pages that go on by themselves
constexpr auto WAITS = std::chrono::seconds(3);  // the globe is there for a moment between two choices, too
constexpr int ROUNDS = 5;  // a login that fails leads back to the main menu, again and again

void LoadWay(const std::string& file)
{
  std::ifstream lines(StringToPath(file));
  Way way;
  for (std::string line; std::getline(lines, line);)
  {
    std::istringstream words(line);
    std::string first, second;
    if (!(words >> first >> second) || first[0] == '#')
      continue;
    if (first == "pages")
    {
      way.where = static_cast<u32>(std::stoul(second, nullptr, 16));
      continue;
    }
    Page& page = way.pages[static_cast<u32>(std::stoul(first, nullptr, 16))];
    page.at = second;
    for (std::string button; words >> button;)
    {
      // (everybody starts with the same faces to choose from)
      const int times = button == "any" ? std::random_device{}() % 5 : 1;
      page.buttons.insert(page.buttons.end(), times, button == "any" ? "left_right" : button);
    }
  }
  if (way.where)
    s_way = std::move(way);
}

// What the game hears, on its own thread.
std::optional<ControlState> Steer(std::string_view group, std::string_view control, ControlState value)
{
  if (!s_going)
    return std::nullopt;
  std::lock_guard guard(s_press_lock);
  const auto now = Clock::now();
  if (std::abs(value) > 0.5 && now > s_taken_from)
    s_taken = true;
  const auto down = [&](std::string_view name) { return now < s_press_until && s_press == fmt::format("{}/{}", group, name); };
  if (group.ends_with("Stick"))
    return control == "X" ? double(down("Right")) - double(down("Left")) : control == "Y" ? double(down("Up")) - double(down("Down")) : 0.0;
  return down(control) ? 1.0 : 0.0;
}

// A word of the game's memory, or 0.
u32 Look(u32 at)
{
  const bool there = (at >= 0x80000000 && at < 0x81800000) || (at >= 0x90000000 && at < 0x94000000);
  return there && at % 4 == 0 ? System().GetMemory().Read_U32(at & 0x3FFFFFFF) : 0;
}

// ponytail: how the one game that has a `way` so far keeps its pages. Another brings its own way of keeping them, and a word for it in `way`.
std::pair<u32, u32> PageUp(u32 where)
{
  const u32 section = Look(Look(where));
  u32 up = 0;
  for (u32 i = 0; section && i < 10; ++i)
  {
    const u32 page = Look(section + 0x354 + 4 * i);
    if (page && Look(page + 8) == 4)  // neither moving in nor out; the last of them is on top
      up = Look(page + 4);
  }
  return {section ? Look(section) : 0, up};
}

void SayAt(const std::string& at)
{
  if (std::exchange(s_way->at, at) != at)
    Shell::Say({{"ev", Json("room")}, {"at", Json(at)}});
}

void Going(bool on)
{
  {
    std::lock_guard guard(s_press_lock);
    s_press.clear();
    s_taken_from = Clock::now() + std::chrono::seconds(1);  // whatever they've just pressed may still be down
  }
  s_taken = false;
  s_going = on;
  s_way->since = Clock::now();
  s_way->pressed = {};
  s_way->buttons.clear();
  s_way->came.clear();
  SayAt(on ? "menus" : "by_hand");
}

void Walk()
{
  const auto now = Clock::now();
  Way& way = *s_way;
  if (now < way.next)
    return;
  way.next = now + std::chrono::milliseconds(50);
  if (s_going && s_taken)
    return Going(false);

  const auto up = PageUp(way.where);
  const bool turned = std::exchange(way.up, up) != up;
  if (turned)
    way.since = now, way.pressed = {}, way.buttons.clear();
  const auto page = way.pages.find(up.second);
  const bool known = page != way.pages.end() && (way.first || page->second.at != "first");
  const std::string at = !known ? "-" : page->second.at == "first" ? "menus" : page->second.at;
  if (turned && known && !page->second.buttons.empty())
    ++way.came[up.second];

  if (at != "menus" && at != "-" && at != "home")  // the person's
  {
    s_going = false;
    way.section = up.first;
    if (at != "waiting" || now - way.since > WAITS)
      SayAt(at);
    return;
  }
  if (!s_going)
  {
    if (at == "home")
      SayAt(at);
    // The menus again after that: the game has gone home. In the same part of the game it's the person who went back.
    if (at == "menus" && way.at != "by_hand" && way.at != "home")
      SayAt(up.first == way.section ? "by_hand" : "home");
    return;
  }
  if (now - way.since > (!up.second || (known && page->second.buttons.empty()) ? SLOW : GIVE_UP) || way.came[up.second] > ROUNDS)
    return Going(false);
  if (way.buttons.empty() && known && now - way.since > STANDS_FOR && now - way.pressed > PRESS_AGAIN)
  {
    way.buttons = page->second.buttons;
    way.pressed = now;
  }
  if (way.buttons.empty())
    return;
  const auto* const control = std::ranges::find(CONTROLS, way.buttons.front(), [](const Control& c) { return std::string(c.id); });
  way.buttons.erase(way.buttons.begin());
  way.next = now + BETWEEN;
  std::lock_guard guard(s_press_lock);
  s_press = control == std::end(CONTROLS) ? "" : control->path;
  s_press_until = now + PRESS_FOR;
}

// What the others' games can show of a name, for the patch: ten letters, 0 after the last. Its own check of what comes in
// from others lets the same ones through (rooms/patcher.patch, IsNameValid).
std::array<u16, 10> Letters(const std::string& name)
{
  std::wstring wide = UTF8ToWString(name), whole(wide.size() + 1, 0);
  // é as one letter, however it was written
  whole.resize(std::max(0, FoldStringW(MAP_PRECOMPOSED, wide.data(), static_cast<int>(wide.size()), whole.data(), static_cast<int>(whole.size()))));
  std::array<u16, 10> out{};
  size_t n = 0;
  for (const wchar_t c : whole)
  {
    if (n == out.size())
      break;
    if (IS_HIGH_SURROGATE(c) || (n == 0 && c == ' '))
      continue;  // (its second half stands for both)
    // (the game's letters are ASCII and Latin-1, without the Icelandic ones)
    const bool shown = (c >= 0x20 && c <= 0x7E) || c == 0xA1 || (c >= 0xBF && c <= 0xFF && (c & 0xDF) != 0xD0 && (c & 0xDF) != 0xDE);
    out[n++] = shown ? c : '?';
  }
  return out;
}

// The patch reads it from the console's own files. False: it can't be written, and the game calls everybody "Player".
bool WriteName(const std::string& name)
{
  const std::string file = File::GetUserPath(D_WIIROOT_IDX) + "/hangouts/name";
  std::string bytes;
  for (const u16 c : Letters(name))
    bytes += {static_cast<char>(c >> 8), static_cast<char>(c)};
  return File::CreateFullPath(file) && File::WriteStringToFile(file, bytes);
}

// Only a release that there's a patch for (`rooms`): it closes the game's own holes, and leads it to Hangouts' names,
// the only ones there are in a room. False: there's none for this one.
bool Enter(const Engine::Room& room, const BootParameters& boot)
{
  const auto* const disc = std::get_if<BootParameters::Disc>(&boot.parameters);
  if (!disc)
    return false;
  const std::string release = fmt::format("{}r{}", disc->volume->GetGameID(), disc->volume->GetRevision().value_or(0));
  if (!File::Exists(File::GetExeDirectory() + "/rooms/" + release + "/payload") || !AloneInItsJob())
    return false;
  // The first piece of the patch is a code in Sys/GameSettings, on in a room only.
  Config::SetCurrent(Config::MAIN_ENABLE_CHEATS, true);
  auto& on = IOS::HLE::Room::g_room;
  std::ranges::copy(room.secret, on.secret.begin());
  std::ranges::copy(room.address, on.address.begin());
  on.port = static_cast<u16>(room.port);
  if (!WriteName(room.name))
    Shell::SayText("note", "the name can't be written");
  LoadWay(File::GetExeDirectory() + "/rooms/" + release + "/way");
  return true;
}

// ---- the list ----

// A broken file can make Dolphin's readers loop, crash or ask for gigabytes. It costs its own entry then, not the list.
constexpr auto FILE_TIME = std::chrono::seconds(3);
constexpr int STUCK_MAX = 8;  // so many at once: enough of this folder
constexpr SIZE_T LIST_MEMORY = SIZE_T{2} << 30;

struct Reading
{
  std::string path;
  std::unique_ptr<UICommon::GameFile> game;
  HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  ~Reading() { CloseHandle(done); }
};

void ReadGame(Reading* reading)
{
  try
  {
    auto game = std::make_unique<UICommon::GameFile>(reading->path);
    if (game->IsValid())
      reading->game = std::move(game);
  }
  catch (const std::exception&)
  {
  }
}

// (a function of its own: __try and C++ objects don't go together)
void ReadGuarded(Reading* reading)
{
  __try
  {
    ReadGame(reading);
  }
  __except (EXCEPTION_EXECUTE_HANDLER)
  {
  }
}

// Null for a file that's no game of ours. `stuck` counts those that never ended: their thread stays, until the process goes.
std::unique_ptr<UICommon::GameFile> ReadInTime(const std::string& path, int& stuck)
{
  const auto reading = std::make_shared<Reading>(path);
  std::thread([reading] {
    ReadGuarded(reading.get());
    SetEvent(reading->done);
  }).detach();
  const auto limit = static_cast<DWORD>(std::chrono::milliseconds(FILE_TIME).count());
  if (WaitForSingleObject(reading->done, limit) != WAIT_OBJECT_0)
  {
    ++stuck;
    Shell::SayText("note", "gave up on " + path);
    return nullptr;
  }
  return std::move(reading->game);
}

void LimitMemory(SIZE_T bytes)
{
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit = {};
  limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY;
  limit.ProcessMemoryLimit = bytes;
  // (kept open: the limit goes with it)
  const HANDLE job = CreateJobObjectW(nullptr, nullptr);
  SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof(limit));
  AssignProcessToJobObject(job, GetCurrentProcess());
}

// The list reads files nobody chose. With these rights, one that gets the better of Dolphin's readers can't change the
// person's files. (It can still read them, and whatever is open already stays open.)
void LowerRights()
{
  HANDLE token = nullptr;
  OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_DEFAULT | TOKEN_QUERY, &token);
  SID low = {SID_REVISION, 1, SECURITY_MANDATORY_LABEL_AUTHORITY, {SECURITY_MANDATORY_LOW_RID}};
  TOKEN_MANDATORY_LABEL label = {{&low, SE_GROUP_INTEGRITY}};
  if (!SetTokenInformation(token, TokenIntegrityLevel, &label, sizeof(label)))
    Shell::SayText("note", "the list keeps its rights");
  CloseHandle(token);
}

void KeepAwake(bool on)
{
  // somebody with a controller touches neither mouse nor keyboard
  SetThreadExecutionState(ES_CONTINUOUS | (on ? ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED : 0));
}

Core::System& System()
{
  return Core::System::GetInstance();
}

// ---- where it sounds ----

std::string s_output;  // as asked, "" for Windows' default
std::optional<std::string> s_output_said;

void SayOutput(bool always)
{
  const CubebStream* const sound = CubebStream::s_current;  // null with `--silent`
  const std::string on = !sound ? s_output : sound->IsLost() ? "none" : sound->GetDevice();
  if (always || on != s_output_said)
    Shell::Say({{"ev", Json("output")}, {"on", Json(on)}});
  s_output_said = on;
}

// Once a game runs. A device that isn't there gives the default.
void PlayOn(const std::string& device)
{
  CubebStream* const sound = CubebStream::s_current;
  const auto there = [&](const std::string& id) {
    return (!sound->IsLost() && sound->GetDevice() == id) || sound->SetDevice(id);
  };
  if (sound && !there(device))
    there("");
  SayOutput(true);
}

// Its device can go in the middle of a game. Windows' default does for it, and with none there either, whatever comes.
void WatchOutput(Engine::State now)
{
  using Clock = std::chrono::steady_clock;
  static u32 calls = 0;
  static Clock::time_point heard, again;
  CubebStream* const sound = CubebStream::s_current;
  const auto time = Clock::now();
  if (!sound || now != Engine::State::Running || sound->GetCalls() != std::exchange(calls, sound->GetCalls()))
    heard = time;
  const bool ended = time - heard > std::chrono::seconds(1);  // without a word: then that device may still do
  if (!sound || time < again || !(sound->IsLost() || ended))
    return;
  if (sound->IsLost() || !sound->SetDevice(sound->GetDevice()))
    sound->SetDevice("");
  heard = time;
  again = time + std::chrono::seconds(2);
  SayOutput(false);
}
}  // namespace

namespace Engine
{
const char* Name()
{
  return "dolphin";
}

std::string Version()
{
  return fmt::format("{}.{}", DOLPHIN, OURS);
}

std::string Commit()
{
  return PLAYER_COMMIT;
}

std::vector<std::string> Can()
{
  return {"saves", "keys", "options", "lends", "rooms"};
}

int Players()
{
  return 1;
}

bool List(const Options& options, const std::string& folder)
{
  if (!OpenFolder(options, "List/"))
    return false;
  LimitMemory(LIST_MEMORY);
  const Core::TitleDatabase titles;
  LowerRights();
  constexpr std::string_view KINDS[] = {".iso",  ".gcm", ".gcz", ".ciso", ".rvz",
                                        ".wbfs", ".wia", ".tgc", ".nfs"};
  int games = 0, skipped = 0, stuck = 0;
  std::error_code error;
  auto at = std::filesystem::recursive_directory_iterator(
      StringToPath(folder), std::filesystem::directory_options::skip_permission_denied, error);
  // (a folder that can't be read ends this one, not the program)
  for (; !error && at != std::filesystem::end(at) && !Shell::Stopping() && stuck < STUCK_MAX; at.increment(error))
  {
    std::error_code no;
    if (!at->is_regular_file(no))
      continue;
    std::string kind = PathToString(at->path().extension());
    Common::ToLower(&kind);
    if (std::ranges::find(KINDS, kind) == std::end(KINDS))
      continue;
    std::string path = PathToString(at->path());
    std::ranges::replace(path, '\\', '/');  // or a game without a name is called by all of it
    const auto read = ReadInTime(path, stuck);
    if (!read)
    {
      ++skipped;
      continue;
    }
    const UICommon::GameFile& game = *read;
    if (game.GetPlatform() == DiscIO::Platform::Triforce)  // see Boot
    {
      ++skipped;
      continue;
    }
    ++games;
    const auto region = [&]() -> std::string {
      switch (game.GetRegion())
      {
      case DiscIO::Region::NTSC_J:
        return "Japan";
      case DiscIO::Region::NTSC_U:
        return "America";
      case DiscIO::Region::PAL:
        return "Europe";
      case DiscIO::Region::NTSC_K:
        return "Korea";
      default:
        return "";
      }
    }();
    std::string name = game.GetName(titles);
    if (name == PathToString(at->path().filename()))  // it has none
      name = PathToString(at->path().stem());
    Shell::Say({{"ev", Json("game")},
                {"file", Json(PathToString(at->path()))},
                {"id", Json(game.GetGameID())},
                {"name", Json(name)},
                {"system", Json(DiscIO::IsWii(game.GetPlatform()) ? "Wii" : "GameCube")},
                {"region", Json(region)},
                {"revision", Json(game.GetRevision())},
                {"disc", Json(game.GetDiscNumber() + 1)},
                {"discs", Json(game.IsTwoDiscGame() ? 2 : 1)},
                {"bytes", Json(static_cast<double>(game.GetFileSize()))}});
  }
  Shell::Say({{"ev", Json("done")}, {"games", Json(games)}, {"skipped", Json(skipped)}});
  return true;
}

bool Open(const Options& options, HWND window)
{
  if (!OpenFolder(options, options.play ? "" : "Pad/"))
    return false;
  s_wsi.type = WindowSystemType::Windows;
  s_wsi.render_window = window;
  s_wsi.render_surface = window;
  CubebStream::s_first_device = s_output = options.output;
  LoadPicture();
  SayPicture();
  LoadKeys();
  UICommon::InitControllers(s_wsi);
  MakeTestPad();
  s_devices_hook = g_controller_interface.RegisterDevicesChangedCallback([] {
    s_devices_changed = true;
    Shell::Wake();
  });
  SayKeys();
  return true;
}

bool Begin(std::unique_ptr<BootParameters> boot, const Room* room);

bool Boot(const std::string& game, const Room* room, const Others* others)
{
  if (const auto rescued = Core::RescueSession(); rescued != Core::Rescued::Nothing)
    Shell::SayText("note", rescued == Core::Rescued::Saves ? "the last game with others didn't end in order, and its saves are back now" : "the last game with others didn't end in order, and its saves can't be read");
  if (Core::SessionIsMarked())
  {
    Shell::SayText("note", "the saves of the last game with others can't be brought home now");
    if (others)
      return Shell::Fail("cant_start", "They'd be lost by another game with others");
  }
  if (!others)
    return Begin(BootParameters::GenerateFromFile(game), room);
  if (!AloneInItsJob())
    return Shell::Fail("no_net", "It can't be kept from starting programs");
  return Together::Begin(game, *others, [](std::unique_ptr<BootParameters> boot) { return Begin(std::move(boot), nullptr); });
}

bool Begin(std::unique_ptr<BootParameters> boot, const Room* room)
{
  if (!boot)
    return Shell::Fail("cant_open", "Dolphin doesn't know this file");
  // A coin-op machine, no console: its board has sockets of its own, which our network switch doesn't know.
  if (const auto* const disc = std::get_if<BootParameters::Disc>(&boot->parameters);
      disc && disc->volume->GetVolumeType() == DiscIO::Platform::Triforce)
    return Shell::Fail("cant_open", "An arcade machine's disc");
  if (room && !Enter(*room, *boot))
    return Shell::Fail("cant_play_together", "There's no patch for this release");
  s_state_hook = Core::AddOnStateChangedCallback([](const Core::State state) {
    if (state == Core::State::Uninitialized)
      s_ended = true;
    Shell::Wake();
  });
  if (!BootManager::BootCore(System(), std::move(boot), s_wsi))
    return Shell::Fail("cant_start", "Dolphin can't boot this game");
  s_booted = true;
  WatchStalls();
  KeepAwake(true);
  return true;
}

State Now()
{
  if (s_ended || Together::Over())
    return State::Ended;
  switch (Core::GetState(System()))
  {
  case Core::State::Running:
    return State::Running;
  case Core::State::Paused:
    return State::Paused;
  default:
    return State::Starting;
  }
}

double Speed()
{
  // Dolphin takes it over the last second, and a load makes the emulated clock jump, a pause the real one. The last good
  // one until then.
  if (!s_loading && std::chrono::steady_clock::now() > s_speed_from)
    s_speed = System().GetPerfMetrics().GetSpeed() * 100;
  return s_speed;
}

void Poll()
{
  Core::HostDispatchJobs(System());
  Together::Poll();
  const State now = Now();
  if (!s_ran && now == State::Running)
  {
    s_ran = true;
    // booting loaded the controllers' settings from the file, over ours
    s_devices_changed = true;
    SaySaves();
    SayPicture();
    PlayOn(s_output);
    if (s_way)
    {
      Pad::GetConfig()->GetController(0)->SetInputOverrideFunction(Steer);
      Going(true);
    }
    // (another backend of Dolphin's draws with something else)
    if (g_backend_info.api_type == APIType::D3D && !s_picture_hook)
    {
      Lend::Open();
      s_picture_hook = GetVideoEvents().picture_event.Register([](const AbstractTexture& t, const MathUtil::Rectangle<int>& r) {
        Lend::Picture(static_cast<const DX11::DXTexture&>(t).GetD3DTexture(), {r.left, r.top, r.right, r.bottom});
      });
    }
    // (the last bytes of Dolphin's code are the end of its fixed routines' constants, which fill up from the front)
    if (Config::Get(Config::MAIN_CPU_CORE) == PowerPC::CPUCore::JIT64 &&
        !Shell::MadeCode(static_cast<JitBase*>(System().GetJitInterface().GetCore())->GetAsmRoutines()->enter_code))
    {
      Shell::SayText("note", "a crash in the game's own code won't be heard");
    }
  }
  if (s_ran && (now == State::Running || now == State::Paused))
    WatchOutput(now);
  if (s_devices_changed.exchange(false))
    FindPad();
  else if (s_with_keyboard != Shell::HasKeyboard())
    MapControls();
  // the running game reads the controllers itself
  if (now != State::Running)
    g_controller_interface.UpdateInput();
  else if (s_way)
    Walk();
  ReadPad();
  ListenForKey();
  if (s_loading && s_loaded != Loading::None)
  {
    s_speed_from = std::chrono::steady_clock::now() + std::chrono::milliseconds(1200);
    SaySlot("loaded", std::exchange(s_loading, 0), s_loaded == Loading::Done);
  }
}

void Pause(bool on)
{
  // cubeb misses it when Windows gets another default while the sound stands still
  if (CubebStream* const sound = CubebStream::s_current; !on && sound && !sound->IsLost() && sound->GetDevice().empty())
    sound->SetDevice("");
  Core::SetState(System(), on ? Core::State::Paused : Core::State::Running);
  s_speed_from = std::chrono::steady_clock::now() + std::chrono::milliseconds(1200);
  KeepAwake(!on);
}

void Volume(int percent)
{
  Config::SetBase(Config::MAIN_AUDIO_VOLUME, percent);
  AudioCommon::UpdateSoundStream(System());
}

void Output(const std::string& device)
{
  s_output = device;
  // (not while it ends: Dolphin takes the sound down on another thread then)
  if (const State now = Now(); s_ran && (now == State::Running || now == State::Paused))
    PlayOn(device);
}

void Save(int slot)
{
  if (s_saver.joinable())
    s_saver.join();
  const auto file = SlotFile(slot);
  const s64 before = SavedAt(file);
  s_saved_ticks[slot] = 0;
  Core::RunOnCPUThread(System(), [slot] { s_saved_ticks[slot] = System().GetCoreTiming().GetTicks(); });
  // From this thread, not in the job above: it takes Dolphin's "a save is under way" lock at once, and the thread below
  // waits for that one. (The two moments differ only while the game runs, and then no load is of "this very moment".)
  ::State::Save(System(), static_cast<u32>(slot));
  // Dolphin writes it on a thread of its own, and this waits for that.
  s_saver = std::thread([slot, file, before] {
    ::State::GetUnixTimeOfSlot(static_cast<u32>(slot));
    const bool ok = SavedAt(file) > before;
    SaySaves();
    SaySlot("saved", slot, ok);
  });
}

void Load(int slot)
{
  if (s_saver.joinable())
    s_saver.join();
  if (!SavedAt(SlotFile(slot)))
    return SaySlot("loaded", slot, false);
  s_loading = slot;
  s_loaded = Loading::None;
  // Dolphin says nowhere whether it could load a file; it goes back to where it was if it couldn't. So the emulated
  // clock tells: it stands where it stood, unless the state is of this very moment.
  Core::RunOnCPUThread(System(), [slot] {
    const auto& clock = System().GetCoreTiming();
    const u64 before = clock.GetTicks();
    ::State::Load(System(), static_cast<u32>(slot));  // at once, on this thread
    const u64 now = clock.GetTicks();
    s_loaded = now != before || now == s_saved_ticks[slot] ? Loading::Done : Loading::Failed;
    Shell::Wake();
  });
}

void Listen(const std::string& id)
{
  const bool known = std::ranges::any_of(CONTROLS, [&](const Control& c) { return id == c.id; });
  if (!known && !std::exchange(s_listening, "").empty())
    SayKeys();
  if (!known)
    return;
  s_listening = id;
  s_listen_ready = false;
}

void ResetKeys()
{
  for (size_t i = 0; i < CONTROL_COUNT; ++i)
    s_keys[i] = CONTROLS[i].key;
  SaveKeys();
  MapControls();
  SayKeys();
}

void SetOption(const std::string& id, const std::string& choice)
{
  for (Shell::Option& option : s_options)
  {
    if (option.id == id && std::ranges::contains(option.choices, choice))
      option.set = choice;
  }
  PictureChanged();
}

void ResetOptions()
{
  for (Shell::Option& option : s_options)
  {
    const auto& ours = *std::ranges::find(PICTURE, option.id, &PictureOption::id);
    if (!ours.controllers)
      option.set = ours.normal;
  }
  PictureChanged();
}

void Join()
{
  if (s_way && (s_way->at == "home" || s_way->at == "by_hand"))
    s_way->first = false, Going(true);
}

void Resized()
{
  if (g_presenter)
    g_presenter->ResizeSurface();
}

bool PowerOff()
{
  return !Together::Leave() && s_booted && UICommon::TriggerSTMPowerEvent();
}

void Close()
{
  Shell::At(Shell::Step::Save);
  if (s_saver.joinable())
    s_saver.join();
  Together::Leave();
  if (s_booted)
  {
    Shell::At(Shell::Step::StopGame);
    Core::Stop(System());
    Shell::At(Shell::Step::ConsoleDown);
    Core::Shutdown(System());
    KeepAwake(false);
  }
  Shell::At(Shell::Step::CloseEmulator);
  Together::Close();
  s_state_hook.reset();
  s_devices_hook.reset();
  s_present_hook.reset();
  s_picture_hook.reset();
  if (!s_picture_times.empty())
  {
    std::string lines;
    for (const float at : s_picture_times)
      lines += fmt::format("{:.2f}\n", at);
    File::WriteStringToFile(File::GetUserPath(D_LOGS_IDX) + "pictures.txt", lines);
  }
  s_pad = nullptr;
  UICommon::ShutdownControllers();
  UICommon::Shutdown();
}
}  // namespace Engine

// ---- what the engine asks its front end ----

std::vector<std::string> Host_GetPreferredLocales()
{
  return {};
}
void Host_PPCSymbolsChanged()
{
}
void Host_PPCBreakpointsChanged()
{
}
bool Host_UIBlocksControllerState()
{
  return !Shell::InputOn();
}
void Host_Message(const HostMessageID id)
{
  if (id == HostMessageID::WMUserStop)
    s_ended = true;
  Shell::Wake();
}
void Host_UpdateTitle(const std::string&)
{
}
void Host_UpdateDisasmDialog()
{
}
void Host_JitCacheInvalidation()
{
}
void Host_JitProfileDataWiped()
{
}
void Host_RequestRenderWindowSize(int width, int height)
{
  Shell::Say({{"ev", Json("shape")}, {"w", Json(width)}, {"h", Json(height)}});
  Lend::Shape(width, height);
}
// The game hears the controller while Hangouts' window is in front, whichever part of it has the
// keyboard. The keyboard it hears only while it has it (MapControls).
bool Host_RendererHasFocus()
{
  return Shell::InFront() || s_test_pad;  // (our tests' window never is)
}
bool Host_RendererHasFullFocus()
{
  return Shell::InFront();
}
bool Host_RendererIsFullscreen()
{
  return false;
}
bool Host_TASInputHasFocus()
{
  return false;
}
void Host_YieldToUI()
{
}
void Host_TitleChanged()
{
}
void Host_UpdateDiscordClientID(const std::string&)
{
}
bool Host_UpdateDiscordPresenceRaw(const std::string&, const std::string&, const std::string&,
                                   const std::string&, const std::string&, const std::string&,
                                   const int64_t, const int64_t, const int, const int)
{
  return false;
}
std::unique_ptr<GBAHostInterface> Host_CreateGBAHost(std::weak_ptr<HW::GBA::Core>)
{
  return nullptr;
}
