// Custom modes: the library, the mode being played and the hooks that give it its rules (custom_modes.h).
//
// The rules reach the game in three places:
//  - each mode's setup function (0x82034EA0..0x82035130) writes its settings into one block: starting lives (+15860)
//    and bombs (+15864), which the round start (sub_82032FF8) copies to each player, and the time limit (+15848). A
//    custom mode's values are written straight after the setup runs. Not every setup writes every field (only
//    Deadline's writes a time limit), so before any setup runs, whatever a custom mode changed is put back: an
//    official round always finds the block as the game left it;
//  - the enemy spawner (sub_8203BEE8, one switch over every type, from every mode's spawning): type 16 is the gate
//    pair, and without gates it is skipped, as is an enemy the mode's [enemies] turns off (EnemyForSpawn); an enemy
//    [enemies.swap] swaps is made as its target instead, at the same place. Its callers ignore the enemy it returns,
//    and it returns none when it can't allocate one, so none is safe. All 29 calls come from the modes' spawning code
//    (sub_8203C8D0..sub_8203ECC0: the wave and pattern spawners), none from enemies themselves, so a swap or a skip
//    never touches an enemy's own children;
//  - each simulation tick: the game step (0x8219D280) is scaled for the tick and put back after it, before the replay
//    records it, so a replay keeps the scaled steps; and a time score is written to the player's score after it.

#include "custom_modes.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <vector>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ui/keybinds.h>

#include "boards.h"
#include "ironman.h"
#include "ironman_rules.h"
#include "custom_modes_menu.h"
#include "demo.h"
#include "master_page.h"
#include "guest_memory.h"
#include "player_records.h"

REXCVAR_DEFINE_BOOL(gw2_custom_mode_test_keys, false, "Geometry Wars", "F8 plays the first custom mode (for testing)");
REXCVAR_DEFINE_STRING(gw2_play_mode, "", "Geometry Wars",
                      "A custom mode's folder name to play as soon as the menus are up (for testing and shortcuts)");
REXCVAR_DEFINE_INT32(gw2_dev_spawn_as, 0, "Geometry Wars",
                     "Research: every enemy the spawner makes comes out as this spawn type (1-25; 0: off)");

REX_EXTERN(sub_8208FFF0);  // switches the screen (here to the in-game HUD, sub_8207CA48)
REX_EXTERN(sub_82032F90);  // queues the function that sets up the next round
REX_EXTERN(sub_820334F8);  // asks for a round to start, for the pad in r3
REX_EXTERN(sub_8208FD00);  // builds the main menu and switches to it (r3 0, as Back from Single Player calls it)

namespace gw2::custom_modes {
namespace {

namespace rules = gw2::custom_mode;

constexpr uint32_t kSettings = 0x82199470;  // the block every mode's setup writes
constexpr uint32_t kTimeLimitOffset = 15848;
constexpr uint32_t kModeOffset = 15844;
constexpr uint32_t kLivesOffset = 15860;
constexpr uint32_t kBombsOffset = 15864;
// Nonzero: a player is always given another ship (Deadline's setup writes 2). Zero: only while lives remain.
constexpr uint32_t kRespawnAlwaysOffset = 15836;
constexpr uint32_t kStepAddress = 0x8219D280;
// Sequence's level, 0-19, and the level its round starts on, which its round setup (sub_82039628) copies into it: a
// field the game keeps at 0. sub_820397E8 moves to the next level, and finishes the run after the last.
constexpr uint32_t kSequenceLevel = 0x8219D3E8;
constexpr uint32_t kSequenceStartLevel = 0x8219D438 + 32;
constexpr uint32_t kSequenceLastLevel = 19;
constexpr uint32_t kModeAddress = 0x8219D254;  // the game mode being played (king_records.h)
constexpr uint32_t kStartState = 0x821993F0;  // 0 or 3 in the menus, 1 as a round begins, 2 in play, 4 at Game Over
constexpr uint32_t kPlaying = 2;
constexpr uint32_t kPlayingPad = 0x821993E0 + 12;
constexpr uint32_t kHudScreen = 0x8207CA48;
constexpr uint32_t kModeSetups[] = {0x82034EA0, 0x82034F38, 0x82034FA8, 0x82035030, 0x820350B0, 0x82035130};
constexpr uint32_t kScoreOffset = 40;  // the player record's score (u64)
constexpr char kBestsFile[] = "bests.txt";
// The game's 48-byte profile per user (sub_82093600), as saved in setting 0x63E83FFF: two volumes, then from +16 the
// mask of unlocked modes and each mode's unlock progress.
constexpr uint32_t kProfiles = 0x821F47B8;
constexpr uint32_t kProfileSize = 48;
constexpr uint32_t kProfileUsers = 4;
constexpr uint32_t kProgressOffset = 16;
constexpr uint32_t kProgressSize = 32;
// The unlocked-modes mask's bits for the modes the game unlocks (sub_82093640), and after the mask one word per mode
// (by unlock index, sub_82093448) that is 0 while a newly unlocked mode is still unplayed: its tile then says "Game
// mode unlocked!" and its first round opens with its rules (sub_82093748). Every mode is open from the start and
// counts as played, so there is nothing to unlock, announce or hold back.
constexpr uint32_t kAllModesUnlocked = 0x01 | 0x04 | 0x08 | 0x10 | 0x20;
constexpr uint32_t kModesPlayedOffset = 4;  // from the mask
constexpr uint32_t kUnlockIndices = 6;

// Opens every mode on each profile. The game reads a profile in from its save at any time, so it is done every frame.
void UnlockAllModes(uint8_t* base) {
  for (uint32_t user = 0; user < kProfileUsers; ++user) {
    const uint32_t mask = kProfiles + user * kProfileSize + kProgressOffset;
    const uint32_t unlocked = LoadBE32(base, mask);
    if ((unlocked & kAllModesUnlocked) != kAllModesUnlocked) StoreBE32(base, mask, unlocked | kAllModesUnlocked);
    for (uint32_t index = 0; index < kUnlockIndices; ++index) {
      const uint32_t played = mask + kModesPlayedOffset + index * 4;
      if (LoadBE32(base, played) == 0) StoreBE32(base, played, 1);
    }
  }
}

struct Touched {
  uint32_t address;
  uint32_t before;
};

struct State {
  std::filesystem::path built_in;
  std::filesystem::path user;
  std::filesystem::path shared;  // read only: another copy's modes (the Experimental build reads the main game's)
  std::optional<rules::Mode> requested;
  std::optional<uint32_t> requested_board;
  std::optional<Current> active;
  std::vector<Touched> touched;    // fields a custom mode changed, with what they held
  std::optional<uint32_t> step;    // the step as it was before this tick's scaling
  // Every user's unlocks and unlock progress as they were before play that doesn't count began.
  std::optional<std::array<uint8_t, kProfileUsers * kProgressSize>> progress;
};

std::mutex g_mutex;
State g_state;
std::atomic<bool> g_active{false};
std::atomic<bool> g_no_gates{false};
std::atomic<uint16_t> g_enemies_off{0};  // rules::Rules::enemies_off of the active mode
std::atomic<uint32_t> g_enemies_logged{0};  // the ones whose first skip has been logged, since the mode began
std::array<std::atomic<uint8_t>, rules::kEnemyCount> g_swap_to{};  // rules::Rules::swap_to of the active mode
std::atomic<uint32_t> g_swaps_logged{0};
std::atomic<int> g_hud_bombs{-1};  // HudBombs()
std::atomic<bool> g_infinite_bombs{false};
std::atomic<int32_t> g_practice_level{1};  // Sequence practice's level, this session
std::atomic<int64_t> g_last_tick_ms{0};
// A mode from the Custom modes list was played: leaving its Game Over goes back to the list, not to Single Player.
std::atomic<bool> g_back_to_list{false};

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void SetActive(std::optional<Current> active) {
  g_state.active = std::move(active);
  const bool on = g_state.active.has_value();
  g_active.store(on, std::memory_order_relaxed);
  ironman::SetOn(on && g_state.active->ironman);
  g_hud_bombs.store(-1, std::memory_order_relaxed);
  g_no_gates.store(on && !g_state.active->mode.rules.gates, std::memory_order_relaxed);
  g_enemies_off.store(on ? g_state.active->mode.rules.enemies_off : 0, std::memory_order_relaxed);
  g_enemies_logged.store(0, std::memory_order_relaxed);
  for (size_t i = 0; i < rules::kEnemyCount; ++i) {
    g_swap_to[i].store(on ? g_state.active->mode.rules.swap_to[i] : 0, std::memory_order_relaxed);
  }
  g_swaps_logged.store(0, std::memory_order_relaxed);
  g_infinite_bombs.store(on && g_state.active->mode.rules.infinite_bombs, std::memory_order_relaxed);
}

void Touch(uint8_t* base, uint32_t address, uint32_t value) {
  const bool seen = std::any_of(g_state.touched.begin(), g_state.touched.end(),
                                [&](const Touched& t) { return t.address == address; });
  if (!seen) g_state.touched.push_back({address, LoadBE32(base, address)});
  StoreBE32(base, address, value);
}

void PutBack(uint8_t* base) {
  for (auto it = g_state.touched.rbegin(); it != g_state.touched.rend(); ++it) StoreBE32(base, it->address, it->before);
  g_state.touched.clear();
}

std::map<std::string, uint64_t> ReadBests(const std::filesystem::path& folder) {
  std::map<std::string, uint64_t> bests;
  std::ifstream in(folder / kBestsFile);
  std::string line;
  while (std::getline(in, line)) {
    std::istringstream fields(line);
    std::string id;
    uint64_t score = 0;
    if (fields >> id >> score && id.size() == 16) bests[id] = std::max(bests[id], score);
  }
  return bests;
}

void WriteBests(const std::filesystem::path& folder, const std::map<std::string, uint64_t>& bests) {
  std::error_code error;
  std::filesystem::create_directories(folder, error);
  const std::filesystem::path temp = folder / (std::string(kBestsFile) + ".tmp");
  {
    std::ofstream out(temp, std::ios::trunc);
    for (const auto& [id, score] : bests) out << id << ' ' << score << '\n';
    if (!out) {
      REXLOG_WARN("Custom modes: could not write {}", temp.string());
      return;
    }
  }
  std::filesystem::rename(temp, folder / kBestsFile, error);
  if (error) REXLOG_WARN("Custom modes: could not save the bests: {}", error.message());
}

void ScanFolder(const std::filesystem::path& root, bool built_in, const std::map<std::string, uint64_t>& bests,
                std::vector<Entry>& out) {
  std::error_code error;
  if (root.empty() || !std::filesystem::is_directory(root, error)) return;
  std::vector<std::filesystem::path> folders;
  for (const auto& item : std::filesystem::directory_iterator(root, error)) {
    if (!item.is_directory(error)) continue;
    const std::string name = item.path().filename().string();
    if (name.empty() || name[0] == '_' || name[0] == '.') continue;  // _template and the like
    if (std::filesystem::is_regular_file(item.path() / kModeFile, error)) folders.push_back(item.path());
  }
  std::sort(folders.begin(), folders.end());
  constexpr uintmax_t kMaxModeFile = 64 * 1024;
  for (const auto& folder : folders) {
    Entry entry;
    entry.folder = folder.filename().string();
    entry.built_in = built_in;
    const std::filesystem::path file = folder / kModeFile;
    const uintmax_t size = std::filesystem::file_size(file, error);
    std::string text;
    if (!error && size <= kMaxModeFile) {
      std::ifstream in(file, std::ios::binary);
      text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    if (error || size > kMaxModeFile) {
      entry.errors.push_back({0, "mode.toml can't be read"});
    } else {
      rules::ParseResult parsed = rules::Parse(text);
      entry.errors = std::move(parsed.errors);
      entry.warnings = std::move(parsed.warnings);
      entry.newer_format = parsed.newer_format;
      if (parsed.mode) {
        entry.id = rules::Id(parsed.mode->rules);
        if (const auto best = bests.find(entry.id); best != bests.end()) entry.best = best->second;
        entry.mode = std::move(parsed.mode);
        // The Master modes' names are PC Plus's own: a mode file of the same name is marked as custom.
        for (const Master& master : Masters()) {
          if (entry.mode->name == master.mode.name) entry.mode->name += " (custom)";
        }
      }
    }
    out.push_back(std::move(entry));
  }
}

}  // namespace

namespace detail {

constexpr uint32_t kGatePair = 16;  // sub_8203BEE8's type for a pair of gates (two of enemy type 24)

// After a mode's setup has written its settings: the custom mode's own, for its base mode only.
void AfterSetup(uint32_t mode, uint8_t* base) {
  std::lock_guard lock(g_mutex);
  if (!g_state.active) return;
  const rules::Rules& r = g_state.active->mode.rules;
  if (r.base != mode) return;
  if (r.lives) {
    Touch(base, kSettings + kLivesOffset, uint32_t(r.SpareLives()));
    Touch(base, kSettings + kRespawnAlwaysOffset, 0);
  }
  if (r.bombs) Touch(base, kSettings + kBombsOffset, uint32_t(*r.bombs));
  if (r.time_limit) Touch(base, kSettings + kTimeLimitOffset, std::bit_cast<uint32_t>(*r.time_limit));
  if (r.level) Touch(base, kSequenceStartLevel, uint32_t(*r.level - 1));
  REXLOG_INFO("Custom modes: \"{}\" set up on mode {}", g_state.active->mode.name, mode);
}

void BeforeSetup(uint8_t* base) {
  std::lock_guard lock(g_mutex);
  PutBack(base);
}

void BeforeNextLevel(uint8_t* base) {
  std::lock_guard lock(g_mutex);
  if (!g_state.active || !g_state.active->mode.rules.level) return;
  REXLOG_INFO("Custom modes: Sequence leaves level {}", LoadBE32(base, kSequenceLevel) + 1);
  // Its one level cleared: the run ends as if it were the last.
  if (LoadBE32(base, kSequenceLevel) == uint32_t(*g_state.active->mode.rules.level - 1)) {
    StoreBE32(base, kSequenceLevel, kSequenceLastLevel);
  }
}

bool NoGates() {
  return g_no_gates.load(std::memory_order_relaxed);
}

uint32_t SpawnSwap(uint32_t type) {
  const auto enemy = rules::EnemyForSpawn(type);
  if (!enemy) return type;
  const uint8_t to = g_swap_to[size_t(*enemy)].load(std::memory_order_relaxed);
  if (!to) return type;
  const uint32_t bit = 1u << uint8_t(*enemy);
  if (!(g_swaps_logged.fetch_or(bit, std::memory_order_relaxed) & bit)) {
    REXLOG_INFO("Custom modes: [enemies.swap] makes spawn type {} where the game asked for a {} (spawn type {})", to,
                rules::kEnemyNames[size_t(*enemy)], type);
  }
  return to;
}

bool SpawnOff(uint32_t type) {
  if (type == kGatePair) return NoGates();
  const uint16_t off = g_enemies_off.load(std::memory_order_relaxed);
  if (!off) return false;
  const auto enemy = rules::EnemyForSpawn(type);
  if (!enemy || !(off & (1u << uint8_t(*enemy)))) return false;
  // Once per enemy while the mode is active, so a mode maker can see [enemies] at work in the log.
  const uint32_t bit = 1u << uint8_t(*enemy);
  if (!(g_enemies_logged.fetch_or(bit, std::memory_order_relaxed) & bit)) {
    REXLOG_INFO("Custom modes: [enemies] keeps {} from spawning (spawn type {})", rules::kEnemyNames[size_t(*enemy)], type);
  }
  return true;
}

void EndForSinglePlayer() {
  std::lock_guard lock(g_mutex);
  if (g_state.active) REXLOG_INFO("Custom modes: \"{}\" ends; the Single Player screen starts a round", g_state.active->mode.name);
  SetActive(std::nullopt);
  g_back_to_list.store(false, std::memory_order_relaxed);
}

// The Single Player screen is about to be built: after a round from the Custom modes list (its Game Over, or a quit from
// pause) the main menu is built instead, as Back from Single Player builds it, and the list opens over it. Picking
// Single player on the main menu always goes there.
bool BackToList(PPCContext& ctx, uint8_t* base) {
  if (!g_back_to_list.exchange(false, std::memory_order_relaxed) || master_page::OnMainMenu()) return false;
  REXLOG_INFO("Custom modes: back to the Custom modes list");
  PPCContext call = ctx;
  call.r3.u64 = 0;
  sub_8208FD00(call, base);
  custom_modes_menu::Open();
  return true;
}

}  // namespace detail

void SetFolders(std::filesystem::path built_in, std::filesystem::path user, std::filesystem::path shared) {
  std::lock_guard lock(g_mutex);
  g_state.built_in = std::move(built_in);
  g_state.user = std::move(user);
  g_state.shared = std::move(shared);
}

std::filesystem::path UserFolder() {
  std::lock_guard lock(g_mutex);
  return g_state.user;
}

std::vector<Entry> Scan() {
  std::filesystem::path built_in, user, shared;
  {
    std::lock_guard lock(g_mutex);
    built_in = g_state.built_in;
    user = g_state.user;
    shared = g_state.shared;
  }
  const auto bests = ReadBests(user);
  std::vector<Entry> entries;
  ScanFolder(user, false, bests, entries);
  // The shared folder's modes, read only like the examples (Copy and edit saves to the player's own folder); one the
  // player's folder also has is left out, so an edited copy takes its place.
  if (!shared.empty() && shared != user) {
    std::vector<Entry> others;
    ScanFolder(shared, true, bests, others);
    for (Entry& e : others) {
      const bool clash = std::any_of(entries.begin(), entries.end(), [&](const Entry& own) { return own.folder == e.folder; });
      if (!clash) entries.push_back(std::move(e));
    }
  }
  entries.push_back(PracticeEntry(PracticeLevel()));
  ScanFolder(built_in, true, bests, entries);
  return entries;
}

std::map<std::string, uint64_t> SavedBests() {
  return ReadBests(UserFolder());
}

rules::Mode SequencePractice(int32_t level) {
  rules::Rules r;
  r.base = rules::kSequenceBase;
  r.level = std::clamp(level, 1, rules::kSequenceLevels);
  return {"Sequence practice", "PC Plus",
          "One Sequence level, with the usual bombs. The run ends with it.", r};
}

Entry PracticeEntry(int32_t level) {
  Entry entry;
  entry.folder = kPracticeFolder;
  entry.built_in = true;
  entry.mode = SequencePractice(level);
  entry.id = rules::Id(entry.mode->rules);
  const auto bests = ReadBests(UserFolder());
  if (const auto best = bests.find(entry.id); best != bests.end()) entry.best = best->second;
  return entry;
}

int32_t PracticeLevel() {
  return g_practice_level.load(std::memory_order_relaxed);
}

void SetPracticeLevel(int32_t level) {
  g_practice_level.store(std::clamp(level, 1, rules::kSequenceLevels), std::memory_order_relaxed);
}

void Play(const rules::Mode& mode) {
  std::lock_guard lock(g_mutex);
  g_state.requested = mode;
  g_state.requested_board.reset();
}

const std::vector<Master>& Masters() {
  static const std::vector<Master> masters = [] {
    // Frozen: a change to these rules would make a different board's scores, so it would need a new board.
    rules::Rules master;
    master.lives = 1;
    master.extra_lives = false;
    master.extra_bombs = false;
    master.bonus_bombs_at = {100'000, 1'000'000, 10'000'000, 100'000'000};
    rules::Mode deadline{"Master Deadline", "PC Plus",
                         "Deadline with a single ship. One death and it's over. A bomb at 100K, 1M, 10M and 100M.",
                         master};
    deadline.rules.base = 0;
    rules::Mode evolved{"Master Evolved", "PC Plus",
                        "Evolved with a single ship and no extra lives, ever. Bombs only at 100K, 1M, 10M and 100M.",
                        master};
    evolved.rules.base = 1;
    // Pacifism with every grunt a weaver (the user's Green Pacifism): only the swap, the rest as Pacifism has it.
    rules::Rules pacifism_rules;
    pacifism_rules.base = 4;
    pacifism_rules.swap_to[size_t(rules::Enemy::kGrunt)] = 3;  // weaver
    rules::Mode pacifism{"Master Pacifism", "PC Plus",
                         "Pacifism where every grunt is a weaver: quicker, and they dodge. You still can't shoot.",
                         pacifism_rules};
    // Ironman: the game's own modes, one after another (ironman.h); its rules are the modes' own.
    rules::Mode ironman{"Ironman", "PC Plus",
                        "Deadline, King, Evolved, Pacifism, Waves and Sequence as one game. Your score, multiplier and "
                        "bombs carry on into each mode.",
                        rules::Rules{}};
    ironman.rules.base = ironman::kLegs[0];
    return std::vector<Master>{{boards::kMasterDeadlineBoard, deadline},
                               {boards::kMasterEvolvedBoard, evolved},
                               {boards::kMasterPacifismBoard, pacifism},
                               {boards::kIronmanBoard, ironman}};
  }();
  return masters;
}

const Master* MasterFor(uint32_t base) {
  for (const Master& master : Masters()) {
    if (master.board != boards::kIronmanBoard && master.mode.rules.base == base) return &master;
  }
  return nullptr;
}

const Master* MasterOnBoard(uint32_t board) {
  for (const Master& master : Masters()) {
    if (master.board == board) return &master;
  }
  return nullptr;
}

void PlayMaster(const Master& master) {
  std::lock_guard lock(g_mutex);
  g_state.requested = master.mode;
  g_state.requested_board = master.board;
}

std::optional<Board> OwnBoard() {
  std::lock_guard lock(g_mutex);
  if (!g_state.active || !g_state.active->board || g_state.active->replay) return std::nullopt;
  if (g_state.active->ironman) {
    // A quit run is nothing's: the menus after it read the modes' own boards again.
    if (!ironman::RunCounts()) return std::nullopt;
    return Board{ironman::kLegs[ironman::kLastLeg], *g_state.active->board, true};
  }
  return Board{g_state.active->mode.rules.base, *g_state.active->board};
}

std::optional<Current> Active() {
  std::lock_guard lock(g_mutex);
  return g_state.active;
}

bool IsActive() {
  return g_active.load(std::memory_order_relaxed);
}

bool InfiniteBombs() {
  return g_infinite_bombs.load(std::memory_order_relaxed);
}

bool LivesLimited() {
  std::lock_guard lock(g_mutex);
  return g_state.active && g_state.active->mode.rules.lives.has_value();
}

void AfterKillAward(uint8_t* base, uint32_t index, uint32_t lives, uint32_t bombs) {
  std::lock_guard lock(g_mutex);
  if (!g_state.active) return;
  const rules::Rules& r = g_state.active->mode.rules;
  if (!r.extra_lives && LoadBE32(base, players::LivesAddress(index)) > lives) {
    StoreBE32(base, players::LivesAddress(index), lives);
  }
  if (!r.extra_bombs && LoadBE32(base, players::BombsAddress(index)) > bombs) {
    StoreBE32(base, players::BombsAddress(index), bombs);
  }
}

int HudBombs() {
  return g_hud_bombs.load(std::memory_order_relaxed);
}

bool Ticking() {
  return NowMs() - g_last_tick_ms.load(std::memory_order_relaxed) < 250;
}

void ForReplay(std::optional<rules::Mode> mode, bool ironman) {
  g_back_to_list.store(false, std::memory_order_relaxed);
  std::lock_guard lock(g_mutex);
  g_state.requested.reset();
  g_state.requested_board.reset();
  if (!mode) {
    SetActive(std::nullopt);
    return;
  }
  Current current;
  current.id = rules::Id(mode->rules);
  current.mode = std::move(*mode);
  current.replay = true;
  current.ironman = ironman;
  SetActive(std::move(current));
}

std::string ScoreText(const rules::Rules& r, uint64_t score) {
  if (r.score == rules::Score::kTime) return rules::TimeText(score);
  std::string digits = std::to_string(score);
  for (int i = int(digits.size()) - 3; i > 0; i -= 3) digits.insert(size_t(i), ",");
  return digits;
}

void StartRequested(PPCContext& ctx, uint8_t* base) {
  uint32_t mode = 0;
  {
    std::lock_guard lock(g_mutex);
    if (!g_state.requested) return;
    // Only from the menus: a round in play or ending is left alone, and the request waits.
    const uint32_t start = LoadBE32(base, kStartState);
    if (start != 0 && start != 3) return;
    Current current;
    current.id = rules::Id(g_state.requested->rules);
    current.mode = std::move(*g_state.requested);
    current.board = g_state.requested_board;
    current.ironman = current.board == boards::kIronmanBoard;
    g_state.requested.reset();
    g_state.requested_board.reset();
    mode = current.mode.rules.base;
    REXLOG_INFO("Custom modes: playing \"{}\" ({}), on mode {}", current.mode.name, current.id, mode);
    g_back_to_list.store(!current.board, std::memory_order_relaxed);  // a Master tile's round goes back to its page
    SetActive(std::move(current));
  }
  uint32_t pad = LoadBE32(base, kPlayingPad);
  if (pad > 3) pad = 0;
  PPCContext call = ctx;
  call.r3.u64 = 0;
  call.r4.u64 = 0;
  call.r5.u64 = kHudScreen;
  call.r6.u64 = 0;
  call.r7.u64 = 0;
  call.r8.u64 = 0;
  sub_8208FFF0(call, base);
  call = ctx;
  call.r3.u64 = kModeSetups[mode];
  sub_82032F90(call, base);
  call = ctx;
  call.r3.u64 = pad;
  sub_820334F8(call, base);
}

void EachFrame(uint8_t* base) {
  UnlockAllModes(base);
  // --gw2_play_mode: once, at the first menu frame.
  static bool auto_played = false;
  if (!auto_played && !REXCVAR_GET(gw2_play_mode).empty() && !UserFolder().empty()) {  // the folders are set up
    const uint32_t menus = LoadBE32(base, kStartState);
    if (menus == 0 || menus == 3) {
      auto_played = true;
      const std::string wanted = REXCVAR_GET(gw2_play_mode);
      bool found = false;
      for (const Master& master : Masters()) {
        // Its name in lower case, words joined by '-': master-deadline, ironman.
        std::string id = master.mode.name;
        for (char& c : id) c = c == ' ' ? '-' : char(std::tolower(static_cast<unsigned char>(c)));
        if (wanted != id) continue;
        PlayMaster(master);
        found = true;
      }
      // sequence-practice-N: that level.
      const std::string practice = std::string(kPracticeFolder) + "-";
      if (!found && wanted.starts_with(practice)) {
        SetPracticeLevel(std::atoi(wanted.c_str() + practice.size()));
        Play(SequencePractice(PracticeLevel()));
        found = true;
      }
      for (const Entry& entry : found ? std::vector<Entry>{} : Scan()) {
        if (entry.folder != wanted || !entry.mode) continue;
        Play(*entry.mode);
        found = true;
        break;
      }
      if (found) REXLOG_INFO("Custom modes: --gw2_play_mode plays {}", wanted);
      else REXLOG_WARN("Custom modes: no playable mode in a folder named {}", wanted);
      rex::FlushLogging();
    }
  }
  std::lock_guard lock(g_mutex);
  // Back in the menus after its round, and once its score has been sent (and kept from the boards), the custom mode is
  // over. The Game Over screen is already a menu here, and the score is sent from it, so the send is waited for; a
  // round left without one keeps the mode until another starts. A replay's mode ends with the replay (demo.cpp).
  const uint32_t start = LoadBE32(base, kStartState);
  if (g_state.active && !g_state.active->replay && g_state.active->score_written && (start == 0 || start == 3)) {
    REXLOG_INFO("Custom modes: \"{}\" ends; back in the menus", g_state.active->mode.name);
    SetActive(std::nullopt);
  }
  // demo::HowRunCounts asks OwnBoard, which takes this lock: the same answer from the state held here. Only the game's
  // own modes keep progress: no replay and no custom or Master mode.
  const bool counts = !demo::Watching() && !g_state.active;
  if (!counts && !g_state.progress) {
    auto& saved = g_state.progress.emplace();
    for (uint32_t user = 0; user < kProfileUsers; ++user) {
      std::memcpy(saved.data() + user * kProgressSize, base + kProfiles + user * kProfileSize + kProgressOffset,
                  kProgressSize);
    }
    return;
  }
  if (!g_state.progress) return;
  bool changed = false;
  for (uint32_t user = 0; user < kProfileUsers; ++user) {
    uint8_t* live = base + kProfiles + user * kProfileSize + kProgressOffset;
    const uint8_t* saved = g_state.progress->data() + user * kProgressSize;
    if (std::memcmp(live, saved, kProgressSize) != 0) {
      std::memcpy(live, saved, kProgressSize);
      changed = true;
    }
  }
  if (changed) REXLOG_INFO("Custom modes: unlock progress from play that doesn't count was put back");
  if (counts) g_state.progress.reset();
}

void BeforeSimTick(uint8_t* base) {
  std::lock_guard lock(g_mutex);
  g_state.step.reset();
  if (!g_state.active || g_state.active->mode.rules.game_speed == 1.0f) return;
  const uint32_t bits = LoadBE32(base, kStepAddress);
  g_state.step = bits;
  StoreBE32(base, kStepAddress, std::bit_cast<uint32_t>(std::bit_cast<float>(bits) * g_state.active->mode.rules.game_speed));
}

void AfterSimTick(uint8_t* base) {
  std::lock_guard lock(g_mutex);
  if (!g_state.active) return;
  Current& active = *g_state.active;
  const float step = std::bit_cast<float>(LoadBE32(base, kStepAddress));
  if (g_state.step) StoreBE32(base, kStepAddress, *g_state.step);
  g_state.step.reset();
  if (LoadBE32(base, kStartState) == kPlaying) g_last_tick_ms.store(NowMs(), std::memory_order_relaxed);
  {
    const uint32_t record = players::kFirstRecordAddress;
    const uint32_t mode = LoadBE32(base, kModeAddress);
    // King, Pacifism and Waves only let a player bomb in Ironman (ironman.h OpenBombs): no rings for bombs that can't go.
    const bool usable = ironman::On() || rules::BombsUsable(mode);
    const bool shown = !usable || rules::HudShowsBombs(mode, LoadBE32(base, record + players::kLivesOffset),
                                                       LoadBE32(base, kSettings + kRespawnAlwaysOffset) != 0);
    g_hud_bombs.store(shown ? -1 : int(LoadBE32(base, record + players::kBombsOffset)), std::memory_order_relaxed);
  }
  if (active.run_over || LoadBE32(base, kStartState) != kPlaying) return;
  if (std::isfinite(step) && step > 0.0f) active.elapsed += step;
  if (active.mode.rules.score == rules::Score::kTime) {
    StoreBE64(base, players::kFirstRecordAddress + kScoreOffset, uint64_t(std::floor(active.elapsed * 100.0)));
  }
  // A bomb for each bonus score passed, from the score after the tick, so a replay gives the same ones.
  const std::vector<uint64_t>& bonus = active.mode.rules.bonus_bombs_at;
  const uint64_t score = LoadBE64(base, players::kFirstRecordAddress + kScoreOffset);
  while (active.next_bonus < bonus.size() && score >= bonus[active.next_bonus]) {
    const uint32_t bombs = players::BombsAddress(0);
    StoreBE32(base, bombs, std::min<uint32_t>(LoadBE32(base, bombs) + 1, rules::kMaxBombs));
    REXLOG_INFO("Custom modes: a bonus bomb at {}", rules::ShortScore(bonus[active.next_bonus]));
    ++active.next_bonus;
  }
}

void OnRoundStart(uint8_t* base) {
  std::lock_guard lock(g_mutex);
  if (!g_state.active) return;
  g_state.active->elapsed = 0;
  g_state.active->run_over = false;
  g_state.active->score_written = false;
  g_state.active->next_bonus = 0;
  if (LoadBE32(base, players::kPlayerCountAddress) != 1) {
    SetActive(std::nullopt);  // custom modes are single-player
    return;
  }
  ++g_state.active->round;
}

void OnRunEnd(const uint8_t* base) {
  std::string id, name;
  std::filesystem::path folder;
  uint64_t score = 0;
  {
    std::lock_guard lock(g_mutex);
    if (!g_state.active) return;
    g_state.active->run_over = true;
    // A Master mode's best is on its own board (live_fix.cpp), not with the custom modes'.
    if (g_state.active->replay || demo::Watching() || g_state.active->board) return;
    id = g_state.active->id;
    name = g_state.active->mode.name;
    folder = g_state.user;
    score = LoadBE64(base, players::kFirstRecordAddress + kScoreOffset);
  }
  if (folder.empty() || score == 0) return;
  auto bests = ReadBests(folder);
  if (bests[id] >= score) return;
  bests[id] = score;
  WriteBests(folder, bests);
  REXLOG_INFO("Custom modes: a new best in \"{}\": {}", name, score);
}

void OnScoreWritten() {
  std::lock_guard lock(g_mutex);
  if (g_state.active) g_state.active->score_written = true;
}

void RegisterKeys() {
  rex::ui::RegisterBind("bind_gw2_custom_mode_play_first", "F8", "Play the first custom mode (test)", [] {
    if (!REXCVAR_GET(gw2_custom_mode_test_keys)) return;
    for (const Entry& entry : Scan()) {
      if (!entry.mode) continue;
      REXLOG_INFO("Custom modes: test key plays {}", entry.folder);
      Play(*entry.mode);
      return;
    }
    REXLOG_INFO("Custom modes: no playable mode found");
  });
}

}  // namespace gw2::custom_modes

// The six modes' setup functions, queued by sub_82032F90 and run as the round is prepared.
#define GW2_CUSTOM_MODE_SETUP(address, mode)              REX_EXTERN(__imp__sub_##address);                       REX_HOOK_RAW(sub_##address) {                             gw2::custom_modes::detail::BeforeSetup(base);           __imp__sub_##address(ctx, base);                        gw2::custom_modes::detail::AfterSetup(mode, base);    }
GW2_CUSTOM_MODE_SETUP(82034EA0, 0)
GW2_CUSTOM_MODE_SETUP(82034F38, 1)
GW2_CUSTOM_MODE_SETUP(82034FA8, 2)
GW2_CUSTOM_MODE_SETUP(82035030, 3)
GW2_CUSTOM_MODE_SETUP(820350B0, 4)
GW2_CUSTOM_MODE_SETUP(82035130, 5)
#undef GW2_CUSTOM_MODE_SETUP

// Sequence moves on to its next level, or finishes the run after the last.
REX_EXTERN(__imp__sub_820397E8);
REX_HOOK_RAW(sub_820397E8) {
  gw2::custom_modes::detail::BeforeNextLevel(base);
  __imp__sub_820397E8(ctx, base);
}

// Spawns an enemy of type r3 (1-25) and returns it, or 0 when none could be made; callers ignore the result.
REX_EXTERN(__imp__sub_8203BEE8);
REX_HOOK_RAW(sub_8203BEE8) {
  // Research only: one enemy type in place of every ordinary enemy (gates and groups left alone).
  if (const int32_t as = REXCVAR_GET(gw2_dev_spawn_as); as >= 1 && as <= 25 && gw2::custom_mode::EnemyForSpawn(ctx.r3.u32)) {
    static std::atomic<bool> logged{false};
    if (!logged.exchange(true)) REXLOG_INFO("Research: spawn type {} in place of {}", as, ctx.r3.u32);
    ctx.r3.u64 = uint32_t(as);
  }
  if (gw2::custom_modes::detail::SpawnOff(ctx.r3.u32)) {
    ctx.r3.u64 = 0;
    return;
  }
  // [enemies.swap], once, on the enemy the game asked for (its position and arguments go to the new one).
  ctx.r3.u64 = gw2::custom_modes::detail::SpawnSwap(ctx.r3.u32);
  __imp__sub_8203BEE8(ctx, base);
}

// The Single Player screen starts a mode: the round that follows is the game's own.
REX_EXTERN(__imp__sub_8208D410);
REX_HOOK_RAW(sub_8208D410) {
  if (gw2::master_page::StartTile(ctx, base)) return;  // a Master tile: its mode starts instead
  gw2::custom_modes::detail::EndForSinglePlayer();
  __imp__sub_8208D410(ctx, base);
}

// Builds the Single Player screen (after a Game Over too): a round from the Custom modes list goes back to the list.
REX_EXTERN(__imp__sub_8208ED00);
REX_HOOK_RAW(sub_8208ED00) {
  if (gw2::custom_modes::detail::BackToList(ctx, base)) return;
  __imp__sub_8208ED00(ctx, base);
}
