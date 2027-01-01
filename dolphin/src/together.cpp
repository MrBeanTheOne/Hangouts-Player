// Copyright 2026 Hangouts
// SPDX-License-Identifier: GPL-2.0-or-later

#include "together.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <sstream>
#include <thread>
#include <vector>

#include <fmt/format.h>

#include "Common/CommonPaths.h"
#include "Common/ENet.h"
#include "Common/FileUtil.h"
#include "Core/Boot/Boot.h"
#include "Core/Config/MainSettings.h"
#include "Core/Config/NetplaySettings.h"
#include "Core/Core.h"
#include "Core/IOS/FS/FileSystem.h"
#include "Core/NetPlayClient.h"
#include "Core/NetPlayServer.h"
#include "Core/System.h"
#include "Core/WiiRoot.h"
#include "UICommon/GameFile.h"

#include "shell.h"

namespace
{
using Clock = std::chrono::steady_clock;
using Shell::Json;
using namespace std::chrono_literals;

// Nobody new and nothing more of the host's saves for so long: then the game doesn't begin. (The saves of a Wii game can be 15 MB,
// which takes two minutes.)
constexpr auto ALL_IN = 30s;
// So that everybody's way there and back has been measured before the first buttons count.
constexpr auto MEASURED = 1200ms;
// Without somebody's buttons for so long it's said whom the game waits for (NetPlayClient::WaitsFor), and in the end it's over.
constexpr auto GIVES_UP = 13500ms;
// Nothing from the host for so long: then it's the host, whoever's buttons are missing.
constexpr u32 SILENT_MS = 1200;
// Somebody who leaves may look apart for a moment. Then the game ends anyway, within this.
constexpr auto APART_IF_STILL_ON = 1500ms;
// NetPlay says first that the game stops, then who has left: so long the second one has.
constexpr auto SAYS_WHO = 400ms;
// Everybody's game still loads and translates a lot then: nobody is called slow for it.
constexpr auto WARMS_UP = 15s;
// What the host's saves may take of a line, for each guest.
constexpr u32 SAVES_KBIT = 1000;

// shared\<release>, its first line: see PLAYER.md. (The player has no use for the number: NetPlay compares Dolphin's own version
// and the game, and Hangouts the number.)
struct Rules
{
  int number = 0, most = 0;
};

std::optional<Rules> ReadRules(const UICommon::GameFile& game)
{
  std::ifstream file(File::GetExeDirectory() + fmt::format("/shared/{}r{}", game.GetGameID(), game.GetRevision()));
  std::string line;
  std::getline(file, line);
  // for our own tests, whose games no file knows
  if (const char* const test = std::getenv("PLAYER_TEST_SHARED"); line.empty() && test)
    line = test;
  std::istringstream in(line);
  Rules rules;
  if (!(in >> rules.number >> rules.most))
    return std::nullopt;
  return rules;
}

// The newest at the back, and no more than `most`. What's in the middle of them.
template <typename T>
T Middle(std::vector<T>& last, T newest, size_t most)
{
  last.push_back(newest);
  if (last.size() > most)
    last.erase(last.begin());
  auto sorted = last;
  std::ranges::sort(sorted);
  return sorted[sorted.size() / 2];
}

// How many of the game's questions a button waits before it counts, from each guest's way to the host and back in ms.
// Measured with both games (2026-12-31): 1.6 times the way from player to player plays as smoothly as no way at all, also with
// a packet in a hundred lost. Below, a game on one home's network still gets what Windows' own clock takes.
unsigned int Steps(std::vector<u32> there_and_back, double asks)
{
  std::ranges::sort(there_and_back, std::greater{});
  double way = 0;  // the longest: from guest to guest by the host, or with two people the host's own
  for (size_t i = 0; i < std::min<size_t>(2, there_and_back.size()); ++i)
    way += there_and_back[i] / 2.0;
  return static_cast<unsigned int>(std::ceil(std::clamp(1.6 * way, 17.0, 250.0) * asks / 1000));
}

class Game final : public NetPlay::NetPlayUI
{
public:
  Game(const std::string& file, const Engine::Others& others, Together::Start start)
      : m_others(others), m_start(start), m_game(std::make_shared<UICommon::GameFile>(file))
  {
  }

  bool Begin()
  {
    if (!m_game->IsValid())
      return Shell::Fail("cant_open", "Dolphin doesn't know this file");
    const auto rules = ReadRules(*m_game);
    if (!rules || m_others.seats.size() > static_cast<size_t>(rules->most))
      return Shell::Fail("cant_play_together", "Not known to run in step, or not with so many");
    Config::SetCurrent(Config::NETPLAY_USE_INDEX, false);
    Config::SetCurrent(Config::NETPLAY_ENABLE_QOS, false);
    Config::SetCurrent(Config::NETPLAY_SYNC_CODES, false);  // there are none
    Config::SetCurrent(Config::MAIN_WII_SD_CARD, false);    // everybody has another one, and a guest's own stays as it is
    Config::SetCurrent(Config::NETPLAY_ENABLE_CHUNKED_UPLOAD_LIMIT, true);
    Config::SetCurrent(Config::NETPLAY_CHUNKED_UPLOAD_LIMIT, SAVES_KBIT);

    m_moved = Clock::now();
    if (Hosts() && !Listen())
      return Shell::Fail("no_net", "Can't listen on this PC");
    for (; Clock::now() - m_moved.load() < ALL_IN && !m_over; std::this_thread::sleep_for(15ms))
    {
      if (Shell::Stopping())
        return true;
      // (the host may not be there yet)
      if (!m_client)
      {
        if (Join(m_others.ports.front()))
          Common::ENet::HearOnly({static_cast<u16>(m_others.ports.front())});
        else if (m_other_version)
          return Shell::Fail("cant_play_together", "The host has another version, or isn't a player of ours");
        continue;
      }
      Core::HostDispatchJobs(Core::System::GetInstance());
      if (m_booted)
        return *m_booted;
      if (m_other_game)
        return Shell::Fail("cant_play_together", "The host has another release");
      if (Hosts())
        StartOnceAllAreIn();
      else
        SayWhoIsIn(WhoIsIn());
    }
    // (at a guest that's a start that no player of ours sends)
    return m_refused && !Hosts() ? Shell::Fail("cant_play_together", "The host's start isn't one of ours") : Shell::Fail("not_all_came", "");
  }

  void Poll()
  {
    // (a game that's still loading can't end in order, and it has only so long for that)
    if (m_over || m_finished || !m_booted || Core::GetState(Core::System::GetInstance()) == Core::State::Starting)
      return;
    if (!m_titles.empty())
      Core::MarkSession(std::exchange(m_titles, {}));  // (by now all of them are in the game's own folder)
    if (const int seat = m_gone.exchange(0))
      return End("gone", "seat", Json(seat));
    const auto now = Clock::now();
    if (const auto at = m_stopped.load(); at != Clock::time_point{})
    {
      if (m_waits)
        Gone(m_waits);
      else if (now - at > SAYS_WHO)
        Finish();
      return;
    }
    if (const auto at = m_apart.load(); at != Clock::time_point{} && now - at > APART_IF_STILL_ON)
      return End("apart");
    LookWhoIsMissing(now);
    if (now - m_looked < 1s)
      return;
    const double seconds = std::chrono::duration<double>(now - m_looked).count();
    m_looked = now;
    // How often it asks is the game's own, and may differ from one part of it to the next. While it loads it hardly asks at all,
    // and right after that more often.
    if (const double asks = m_client->TakeAsked() / seconds; asks >= 20 && seconds < 2)
      m_asks = Middle(m_counts, asks, 9);
    LookWhoIsSlow(now);
    if (Hosts())
      SetDelay(now);
    if (const int ms = static_cast<int>(std::lround(m_steps_now * 1000 / m_asks)); std::abs(ms - m_said_ms) > 4)
      Say("delay", "ms", Json(m_said_ms = ms));
  }

  bool Over() const { return m_over; }

  bool Leave()
  {
    m_finished = true;
    if (m_client)
      m_client->Stop();
    return !Hosts();
  }

  // (the client first: at the host it talks to the server)
  void Close()
  {
    m_client.reset(), m_server.reset();
    // A Wii game's copy of the host's saves goes by itself. (After a crash the next game clears both away.)
    if (const std::string copy = File::GetUserPath(D_GCUSER_IDX) + GC_MEMCARD_NETPLAY DIR_SEP; !Hosts() && File::Exists(copy))
      File::DeleteDirRecursively(copy);
  }

  // ---- what NetPlay asks and tells, mostly from its own thread ----

  void BootGame(const std::string& file, std::unique_ptr<BootSessionData> session) override
  {
    const std::vector<u64> titles = session->GetWiiSyncTitles();
    auto boot = BootParameters::GenerateFromFile(file, std::move(*session));
    m_booted = boot ? m_start(std::move(boot)) : Shell::Fail("cant_open", "Dolphin doesn't know this file");
    m_plays = *m_booted;
    if (Hosts())
      m_titles = titles;
  }
  void StopGame() override { m_stopped = Clock::now(), Shell::Wake(); }
  bool IsHosting() const override { return Hosts(); }
  bool GivesUp() override { return Shell::Stopping() || Clock::now() - m_moved.load() >= ALL_IN; }
  void OnMsgStartGame() override
  {
    m_gone = 0;  // whoever went before this may have come again
    Core::QueueHostJob([this](Core::System&) { m_client->StartGame(m_game->GetFilePath()); }, true);  // true: nothing runs yet
  }
  void OnPlayerDisconnect(const std::string& who) override
  {
    if (const auto seat = Seat(who))
      Gone(*seat);
  }
  void OnPadBufferChanged(u32 steps) override { m_steps_now = steps; }
  void OnDesync(u32 frame, const std::string& who) override
  {
    Shell::SayText("note", fmt::format("seat {} is out of step at {}", who, frame));
    m_apart = Clock::now();
  }
  void OnConnectionLost() override { Gone(m_others.host); }
  void OnConnectionError(const std::string& text) override { Shell::SayText("note", text); }
  void OnGameStartAborted() override { m_refused = true, m_over = true; }
  void AppendChat(const std::string& text) override { Shell::SayText("note", text); }
  std::shared_ptr<const UICommon::GameFile> FindGameFile(const NetPlay::SyncIdentifier& id, NetPlay::SyncIdentifierComparison* found) override
  {
    const auto same = m_game->CompareSyncIdentifier(id);
    if (found)
      *found = same;
    if (same == NetPlay::SyncIdentifierComparison::SameGame)
      return m_game;
    m_other_game = true;
    return nullptr;
  }
  void SetHostWiiSyncData(std::vector<u64> titles, std::string folder) override
  {
    if (m_client)
      m_client->SetWiiSyncData(nullptr, std::move(titles), std::move(folder));
  }

  // nothing of ours
  void Update() override {}
  void OnMsgChangeGame(const NetPlay::SyncIdentifier&, const std::string&) override {}
  void OnMsgChangeGBARom(int, const NetPlay::GBAConfig&) override {}
  void OnMsgStopGame() override {}
  void OnMsgPowerButton() override {}
  void OnPlayerConnect(const std::string&) override {}
  void OnHostInputAuthorityChanged(bool) override {}
  void OnTraversalError(Common::TraversalClient::FailureReason) override {}
  void OnTraversalStateChanged(Common::TraversalClient::State) override {}
  void OnGolferChanged(bool, const std::string&) override {}
  void OnTtlDetermined(u8) override {}
  bool IsRecording() override { return false; }
  std::string FindGBARomPath(const std::array<u8, 20>&, std::string_view, int) override { return {}; }
  void ShowGameDigestDialog(const std::string&) override {}
  void SetGameDigestProgress(int, int) override {}
  void SetGameDigestResult(int, const std::string&) override {}
  void AbortGameDigest() override {}
  void OnIndexAdded(bool, std::string) override {}
  void OnIndexRefreshFailed(std::string) override {}
  void ShowChunkedProgressDialog(const std::string&, u64, std::span<const int>) override {}
  void HideChunkedProgressDialog() override {}
  void SetChunkedProgress(int, u64) override { m_moved = Clock::now(); }

private:
  bool Hosts() const { return m_others.seat == m_others.host; }

  static void Say(const char* is, const char* key = nullptr, picojson::value value = {})
  {
    picojson::object event = {{"ev", Json("net")}, {"is", Json(is)}};
    if (key)
      event[key] = std::move(value);
    Shell::Say(std::move(event));
  }

  // Everybody's name in NetPlay is their seat.
  std::optional<int> Seat(const std::string& name) const
  {
    for (const int seat : m_others.seats)
    {
      if (name == std::to_string(seat))
        return seat;
    }
    return std::nullopt;
  }

  bool Listen()
  {
    m_server = std::make_unique<NetPlay::NetPlayServer>(0, false, this, NetPlay::NetTraversalConfig{});
    if (!m_server->is_connected)
      return false;
    m_server->ChangeGame(m_game->GetSyncIdentifier(), "game");
    const u16 port = m_server->GetPort();
    if (!Join(port))
      return false;
    // From here on nobody but Hangouts is heard: any program of this PC could send something to that port.
    std::vector<u16> ours = {port, m_server->GetPeople().front().port};
    ours.insert(ours.end(), m_others.ports.begin(), m_others.ports.end());
    Common::ENet::HearOnly(std::move(ours));
    Say("open", "port", Json(static_cast<int>(port)));
    return true;
  }

  bool Join(int port)
  {
    m_client = std::make_unique<NetPlay::NetPlayClient>("127.0.0.1", static_cast<u16>(port), this, std::to_string(m_others.seat), NetPlay::NetTraversalConfig{});
    if (m_client->IsConnected())
      return true;
    m_other_version = m_client->WhyNot() == NetPlay::ConnectionError::VersionMismatch;
    m_client.reset();
    return false;
  }

  // A guest's view: what the host says.
  std::vector<int> WhoIsIn()
  {
    std::vector<int> in;
    for (const auto& player : m_client->CopyPlayers())
    {
      if (const auto seat = Seat(player.name))
        in.push_back(*seat);
    }
    return in;
  }

  void SayWhoIsIn(std::vector<int> in)
  {
    std::ranges::sort(in);
    if (in == m_in)
      return;
    m_in = in;
    m_moved = Clock::now();
    picojson::array seats;
    for (const int seat : in)
      seats.push_back(Json(seat));
    Say("in", "seats", picojson::value(seats));
  }

  // The host's.
  void StartOnceAllAreIn()
  {
    if (m_asked)
      return;
    // Whose seat it is says the port, which Hangouts gives, and not the guest.
    const auto people = m_server->GetPeople();
    NetPlay::PadMappingArray pads{};
    std::vector<int> in;
    for (const auto& one : people)
    {
      const int seat = one.pid == 1 ? m_others.host : SeatAt(one.port);
      const auto place = std::ranges::find(m_others.seats, seat);
      if (place == m_others.seats.end() || one.name != std::to_string(seat) || pads[place - m_others.seats.begin()] != 0)
      {
        m_server->KickPlayer(one.pid);
        return;
      }
      pads[place - m_others.seats.begin()] = one.pid;
      in.push_back(seat);
    }
    SayWhoIsIn(in);
    const auto now = Clock::now();
    if (in.size() != std::exchange(m_were_in, in.size()))
      m_since = now;
    if (in.size() < m_others.seats.size() || now - m_since < MEASURED || !m_client->DoAllPlayersHaveGame())
      return;
    m_asked = true;
    m_server->SetPadMapping(pads);
    m_server->SetWiimoteMapping({});  // in a Wii game NetPlay gives everybody one of those, too, and then the game waits for them
    SetDelay(now);
    if (!m_server->RequestStartGame())
      m_over = true;
  }

  int SeatAt(u16 port) const
  {
    size_t i = 0;
    for (const int seat : m_others.seats)
    {
      if (seat != m_others.host && m_others.ports[i++] == port)
        return seat;
    }
    return 0;
  }

  // The host's, once a second. One slow answer is no slow way, so the middle of the last five counts. Longer when two seconds in
  // a row ask for it, shorter only when it has been too long for half a minute: each change is a hitch.
  void SetDelay(Clock::time_point now)
  {
    std::vector<u32> ways;
    for (const auto& one : m_server->GetPeople())
    {
      if (one.pid == 1)
        continue;
      ways.push_back(Middle(m_pings[one.pid], one.ping, 5));
    }
    const unsigned int steps = Steps(std::move(ways), m_asks);
    m_more = steps > m_steps ? m_more + 1 : 0;
    if (steps + 1 >= m_steps)
      m_enough = now, m_lower = 0;
    else
      m_lower = std::max(m_lower, steps);
    if (!m_steps || m_more >= 2)
      m_server->AdjustPadBufferSize(m_steps = steps), m_more = 0;
    else if (now - m_enough > 30s)
      m_server->AdjustPadBufferSize(m_steps = m_lower), m_enough = now, m_lower = 0;
  }

  void LookWhoIsMissing(Clock::time_point now)
  {
    const int pad = m_client->WaitsFor();
    if (pad < 0)
    {
      if (std::exchange(m_waits, 0))
        Say("plays");
      return;
    }
    const bool silent = !Hosts() && m_client->SilentMs() > SILENT_MS;
    const int seat = silent || pad >= static_cast<int>(m_others.seats.size()) ? m_others.host : m_others.seats[pad];
    if (!m_waits)
      m_missing = now;
    if (std::exchange(m_waits, seat) != seat)
      Say("waits", "seat", Json(seat));
    if (now - m_missing > GIVES_UP)
      Gone(seat);
  }

  // Once a second: whoever has held up the game for more than 6 % of the last seconds is slow, until it's under 2 %.
  void LookWhoIsSlow(Clock::time_point now)
  {
    if (m_from == Clock::time_point{})
      m_from = now;
    size_t most = 0;
    for (size_t pad = 0; pad < m_held.size(); ++pad)
    {
      const u32 ms = m_client->TakeWaitedMs(static_cast<int>(pad));
      // (a standstill is said already, and is no slowness)
      m_held[pad] = now - m_from < WARMS_UP ? 0 : 0.8 * m_held[pad] + 0.2 * std::min<u32>(ms, 300);
      if (m_held[pad] > m_held[most])
        most = pad;
    }
    if (most >= m_others.seats.size() || m_waits)
      return;
    const int seat = m_others.seats[most];
    if (m_held[most] > 60 && std::exchange(m_said_slow, seat) != seat)
      Say("slow", "seat", Json(seat));
    if (m_held[most] < 20 && std::exchange(m_said_slow, 0))
      Say("even");
  }

  // From any thread. It's said by the main one, once the game plays: somebody can go while it's still booting.
  void Gone(int seat)
  {
    m_gone = seat;
    Shell::Wake();
  }

  void End(const char* is, const char* key = nullptr, picojson::value value = {})
  {
    Say(is, key, std::move(value));
    Finish();
  }

  // Nobody waits for a guest's copy of the game. The host's ends in order, as alone: a Wii game hears its power button and may be
  // writing a save, which goes back to the host's own only after that.
  void Finish()
  {
    m_finished = true;
    if (Hosts())
      Shell::AskToStop();
    else
      m_over = true, Shell::Wake();
  }

  const Engine::Others m_others;
  const Together::Start m_start;
  const std::shared_ptr<const UICommon::GameFile> m_game;
  std::atomic<int> m_gone = 0;
  bool m_finished = false;
  std::atomic<Clock::time_point> m_moved = Clock::time_point{};
  std::atomic<bool> m_over = false, m_other_game = false, m_plays = false, m_refused = false;
  std::atomic<Clock::time_point> m_apart = Clock::time_point{}, m_stopped = Clock::time_point{};
  std::optional<bool> m_booted;  // the main thread's; the others look at m_plays
  bool m_asked = false, m_other_version = false;
  std::vector<u64> m_titles;  // the host's saves that the game has, until they're marked
  std::vector<int> m_in;
  size_t m_were_in = 0;
  unsigned int m_steps = 0, m_lower = 0, m_more = 0;
  std::map<NetPlay::PlayerId, std::vector<u32>> m_pings;
  double m_asks = 120;  // a second; both games known so far, until it has been counted
  std::atomic<u32> m_steps_now = 0;
  int m_said_ms = 0;
  int m_waits = 0, m_said_slow = 0;
  std::array<double, 4> m_held{};  // ms a second, by controller
  std::vector<double> m_counts;
  Clock::time_point m_since{}, m_from{}, m_looked{}, m_enough{}, m_missing{};
  std::unique_ptr<NetPlay::NetPlayServer> m_server;
  std::unique_ptr<NetPlay::NetPlayClient> m_client;
};

std::unique_ptr<Game> s_game;
}  // namespace

namespace Together
{
bool Begin(const std::string& game, const Engine::Others& others, Start start)
{
  s_game = std::make_unique<Game>(game, others, start);
  return s_game->Begin();
}

void Poll()
{
  if (s_game)
    s_game->Poll();
}

bool Over()
{
  return s_game && s_game->Over();
}

bool Leave()
{
  return s_game && s_game->Leave();
}

void Close()
{
  if (s_game)
    s_game->Close();
}
}  // namespace Together
