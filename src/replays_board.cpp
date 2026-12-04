// Watch replays as the game's own leaderboard screen (replays_board.h).
//
// The leaderboard screen is drawn by sub_8208A2C0 and opened by sub_8208AAB8 (r3 the board, r4 what Back does). It
// shows a page of ten rows (40 bytes each at 0x821EA128: xuid, score, rank, name), fetched by sub_82089A00 for the
// page starting at its first rank; scrolling past a page's end fetches the next (sub_82089EF8), and X changes the
// filter (sub_82089D58: the filter, then a fetch). While our screen shows, the fetch is ours: it fills the page from the
// rows the replays menu published, at once, so the game never waits. Each row's xuid is our own (kXuidBase and its
// index), so the row draw (sub_82089FE8) can give it its long name, and the gamercard button (A) can watch it.
//
// The words are the game's text, renamed while the screen shows: the boards' titles say Watch Replays, the filters
// say the tab, "View Gamer Card" says Watch, and the no-scores line says what the menu says when there are no rows.

#include "replays_board.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

#include "guest_memory.h"
#include "master_page.h"

REXCVAR_DEFINE_BOOL(gw2_native_menus, true, "Geometry Wars",
                    "Watch replays as the game's own leaderboard screen (false: the list over the main menu)");
REXCVAR_DEFINE_BOOL(gw2_dev_dump_text, false, "Geometry Wars", "Testing: log the game's text, by number, once");

REX_EXTERN(sub_8208AAB8);         // opens the leaderboard screen: r3 the board, r4 what Back does, r5 a flag
REX_EXTERN(sub_820826D8);         // the game's text by number
REX_EXTERN(__imp__sub_82089A00);  // fetches the leaderboard screen's page
REX_EXTERN(__imp__sub_82089D58);  // changes its filter
REX_EXTERN(__imp__sub_82089FE8);  // draws one of its rows
REX_EXTERN(__imp__sub_82089BF0);  // its footer
REX_EXTERN(sub_82076E40);         // adds menu text: r4 its colour, r5 a format
REX_EXTERN(sub_82076F40);         // adds the game's text: r4 its colour, r5 the text's number
REX_EXTERN(__imp__sub_8205D740);  // a number as text (r3), into a buffer it returns

namespace gw2::replays_board {
namespace {

constexpr uint32_t kBoardScreen = 0x8208A2C0;  // the leaderboard screen's draw function
constexpr uint32_t kSinglePlayerScreen = 0x8208D5B8;
constexpr uint32_t kMainMenuScreen = 0x8208F9B8;
constexpr uint32_t kBackToMainMenu = 0x8208FEA8;
// The controller the menus answer to (sub_820336B8), -1 for any: set by the main menu as a row is chosen there, and read
// by the leaderboard screen to see who is signed in. The panels choose with the game's pad hidden, so it is set here.
constexpr uint32_t kActiveController = 0x821993DC;

// The leaderboard screen's state.
constexpr uint32_t kLoading = 0x821EB5B1;    // three bytes: a fetch under way
constexpr uint32_t kNotRanked = 0x821EB5B2;  // of them, "not yet ranked": the screen says text 126 in place of rows
constexpr uint32_t kTotal = 0x821EB5B8;      // rows on the board
constexpr uint32_t kPageStart = 0x821EB5BC;  // the page's first row, from 0
constexpr uint32_t kSelected = 0x821EB5C0;   // on the page
constexpr uint32_t kPageRows = 0x821EB5C4;
constexpr uint32_t kFriendRows = 0x821EA124;
constexpr uint32_t kRows = 0x821EA128;
constexpr uint32_t kRowSize = 40;
constexpr uint32_t kRowName = 20;
constexpr uint32_t kRowNameSize = kRowSize - kRowName;
constexpr int kPageSize = 10;

constexpr uint64_t kXuidBase = 0x00FA11D0FEED0000ull;  // our rows' xuids: this plus the row's index
// A row with words in its score column stores this plus its index as its score: the number's text is ours as it draws.
constexpr uint64_t kScoreTextBase = 0x7FFA11D0FEED0000ull;
constexpr size_t kMaxName = 46;                        // characters that fit before the score column

// The game's text: the boards' titles (59 to 64), the filters' names (41 to 43), the gamercard button (50) and the
// lines the screen says without rows (124 to 126).
constexpr uint32_t kFirstTitle = 59, kLastTitle = 64;
constexpr uint32_t kFirstFilter = 41, kLastFilter = 43;
constexpr uint32_t kGamerCard = 50;
constexpr uint32_t kFirstEmpty = 124, kLastEmpty = 126;
// The footer's words go in text the screen never shows (Change Filter, Adjust, How To Play, Leaderboard, Select, Quit,
// Continue, Switch Copilot Positions, Back To Game), lent while it shows.
constexpr uint32_t kPromptTexts[] = {49, 45, 47, 48, 51, 55, 56, 57, 58};

// The menu font's button glyphs, as the game's footers pass them, and the footer's colours (glyph, then words).
constexpr uint32_t kGlyphA = 0x82005D70, kGlyphB = 0x820048E8, kGlyphX = 0x82005F04, kGlyphY = 0x82005D7C;
constexpr uint32_t kGlyphUpDown = 0x82005D74, kGlyphLeftRight = 0x82005DD8;
constexpr uint32_t kFooterColours = 0x821F4610;
constexpr uint32_t kGlyphColour = kFooterColours + 64, kWordsColour = kFooterColours + 32;

std::mutex g_mutex;
bool g_open_request = false;
Owner g_owner = Owner::kReplays;      // whose the screen is (set as it opens)
std::atomic<int> g_selected{0};       // the selected row, kept each frame
int g_return_row = -1;      // a replay started from this row: the screen comes back when it is over
bool g_return_now = false;  // and it is over: the game went back to the Single Player screen
std::atomic<bool> g_showing{false};
View g_view;
bool g_refill = false;  // the view changed: the page is filled again at the next frame
int g_last_select = -1;  // the selection the owner last asked for: asked again if the game opens the screen again
std::vector<std::pair<Press, int>> g_presses;
std::array<uint16_t, 4> g_pad_last{};
// Buttons held as the screen opened (the A that chose it, kept from the game by the panel): kept from the game until
// they are let go, so the screen doesn't take them as new presses.
std::atomic<bool> g_hold_held{false};
std::array<uint16_t, 4> g_held{};
uint32_t g_name_row = 0;                          // guest memory for a row with a long name
uint32_t g_score_text = 0;                        // and for each page row's score column words (64 bytes each)
thread_local bool t_drawing_row = false;          // a row is being drawn (on this thread)
std::unordered_map<uint32_t, uint32_t> g_texts;  // our text's slots by id

uint32_t Alloc(uint32_t size) {
  const uint32_t at = rex::system::kernel_memory()->SystemHeapAlloc(size);
  return at;
}

// Our text for id `id`, in a slot of its own (as the game's are, 512 bytes and a flag).
uint32_t TextSlot(uint8_t* base, uint32_t id, const std::string& text) {
  uint32_t& slot = g_texts[id];
  if (slot == 0) slot = Alloc(520);
  if (slot == 0) return 0;
  std::memset(base + slot, 0, 520);
  std::memcpy(base + slot, text.data(), std::min<size_t>(text.size(), 511));
  return slot;
}

std::string Fit(const std::string& name) {
  if (name.size() <= kMaxName) return name;
  return name.substr(0, kMaxName - 3) + "...";
}

int RowAt(uint8_t* base) {
  return int(LoadBE32(base, kPageStart)) + int(LoadBE32(base, kSelected));
}

// Fills the page that starts at the screen's page start from the view, done at once.
void Fill(uint8_t* base, const View& view) {
  const int total = int(view.rows.size());
  int start = int(LoadBE32(base, kPageStart));
  if (start < 0 || start >= total) start = std::max(0, (total - 1) / kPageSize * kPageSize);
  const int rows = std::clamp(total - start, 0, kPageSize);
  for (int i = 0; i < rows; ++i) {
    const Row& row = view.rows[size_t(start + i)];
    const uint32_t at = kRows + uint32_t(i) * kRowSize;
    std::memset(base + at, 0, kRowSize);
    StoreBE64(base, at, kXuidBase + uint64_t(start + i));
    StoreBE64(base, at + 8, row.score_text ? kScoreTextBase + uint64_t(start + i) : uint64_t(row.score));
    StoreBE32(base, at + 16, row.rank);
    std::memcpy(base + at + kRowName, row.name.data(), std::min<size_t>(row.name.size(), kRowNameSize - 1));
  }
  std::memset(base + kLoading, 0, 3);
  base[kNotRanked] = total == 0 ? 1 : 0;  // so the screen says the view's empty line
  StoreBE32(base, kFriendRows, 0);
  StoreBE32(base, kTotal, uint32_t(total));
  StoreBE32(base, kPageStart, uint32_t(start));
  StoreBE32(base, kPageRows, uint32_t(rows));
  const int selected = int(LoadBE32(base, kSelected));
  StoreBE32(base, kSelected, uint32_t(std::clamp(selected, 0, std::max(0, rows - 1))));
}

void Select(uint8_t* base, int row) {
  StoreBE32(base, kPageStart, uint32_t(row / kPageSize * kPageSize));
  StoreBE32(base, kSelected, uint32_t(row % kPageSize));
}

void DumpText(PPCContext& ctx, uint8_t* base) {
  static bool dumped = false;
  if (dumped || !REXCVAR_GET(gw2_dev_dump_text) || !master_page::OnMainMenu()) return;
  dumped = true;
  for (uint32_t id = 0; id <= 176; ++id) {
    PPCContext call = ctx;
    call.r3.u64 = id;
    sub_820826D8(call, base);
    const char* text = reinterpret_cast<const char*>(base + call.r3.u32);
    REXLOG_INFO("Text {}: {}", id, std::string(text, strnlen(text, 120)));
  }
}

}  // namespace

bool Enabled() {
  return REXCVAR_GET(gw2_native_menus);
}

void Open(Owner owner) {
  std::lock_guard lock(g_mutex);
  g_open_request = true;
  if (!g_showing.load()) {
    g_owner = owner;
    g_view = View{};  // the last owner's rows never show under this one's
    g_presses.clear();
  }
}

bool Showing() {
  return g_showing.load(std::memory_order_acquire);
}

bool Showing(Owner owner) {
  if (!Showing()) return false;
  std::lock_guard lock(g_mutex);
  return g_owner == owner;
}

bool Active(Owner owner) {
  std::lock_guard lock(g_mutex);
  return g_owner == owner && (g_showing.load() || g_open_request);
}

int Selected() {
  return g_selected.load(std::memory_order_relaxed);
}

void Publish(Owner owner, View view) {
  std::lock_guard lock(g_mutex);
  if (owner != g_owner) return;
  if (view.select < 0 && g_refill) view.select = g_view.select;  // a selection not yet taken is kept
  if (view == g_view) return;
  g_view = std::move(view);
  g_refill = true;
}

std::vector<std::pair<Press, int>> TakePresses(Owner owner) {
  std::lock_guard lock(g_mutex);
  if (owner != g_owner) return {};
  return std::exchange(g_presses, {});
}

void ReturnAfterReplay(int row) {
  std::lock_guard lock(g_mutex);
  g_return_row = row;
}

bool ReturnPending() {
  std::lock_guard lock(g_mutex);
  return g_return_row >= 0;
}

void EachFrame(PPCContext& ctx, uint8_t* base) {
  DumpText(ctx, base);
  bool open = false, refill = false;
  int row = 0;
  View view;
  {
    std::lock_guard lock(g_mutex);
    if (g_open_request && master_page::OnMainMenu() && !g_showing.load()) {
      g_open_request = false;
      open = true;
    }
    if (g_return_now) {
      g_return_now = false;
      row = std::exchange(g_return_row, -1);
      open = row >= 0;
      if (open) g_owner = Owner::kReplays;
    }
    if (g_showing.load() && g_refill) {
      g_refill = false;
      refill = true;
      view = g_view;
      if (view.select >= 0) g_last_select = view.select;
      g_view.select = -1;  // once
    }
  }
  if (open) {
    if (g_name_row == 0) g_name_row = Alloc(256);
    if (g_score_text == 0) g_score_text = Alloc(64 * kPageSize);
    g_hold_held.store(true, std::memory_order_release);
    if (int32_t(LoadBE32(base, kActiveController)) < 0) StoreBE32(base, kActiveController, 0);
    PPCContext call = ctx;
    call.r3.u64 = 0;
    call.r4.u64 = kBackToMainMenu;
    call.r5.u64 = 0;
    sub_8208AAB8(call, base);  // which starts on the top row
    if (row > 0) {
      std::lock_guard lock(g_mutex);
      g_last_select = row;  // and again if the game opens the screen again as it checks sign-in
      if (row < int(g_view.rows.size())) {
        Select(base, row);
        Fill(base, g_view);
      }
    }
    REXLOG_INFO("{}: opened as the game's screen", g_owner == Owner::kModes   ? "Custom modes"
                                                   : g_owner == Owner::kPilot ? "Pilot"
                                                                              : "Watch replays");
    return;
  }
  if (Showing()) g_selected.store(RowAt(base), std::memory_order_relaxed);
  if (refill) {
    if (view.select >= 0 && view.select < int(view.rows.size())) Select(base, view.select);
    Fill(base, view);
  }
}

void BeforeScreenSwitch(PPCContext& ctx, uint8_t*) {
  // A replay's Game Over goes on to Single Player (Continue, or a quit from pause): Watch replays comes back instead.
  if (ctx.r5.u32 == kSinglePlayerScreen) {
    std::lock_guard lock(g_mutex);
    if (g_return_row >= 0) g_return_now = true;
  }
  if (ctx.r5.u32 == kMainMenuScreen) {  // the replay ended some other way (a quit from pause): no return later
    std::lock_guard lock(g_mutex);
    g_return_row = -1;
    g_return_now = false;
  }
  // Ours is the leaderboard screen with Back to the main menu (the game's goes back to Leaderboards); the game opens it
  // again itself as it checks who is signed in.
  const bool showing = ctx.r5.u32 == kBoardScreen && ctx.r4.u32 == kBackToMainMenu;
  const bool was = g_showing.exchange(showing, std::memory_order_acq_rel);
  std::lock_guard lock(g_mutex);
  if (was && !showing) {
    g_presses.emplace_back(Press::kClosed, 0);
    g_last_select = -1;
  }
  if (was && showing && g_last_select >= 0) {  // opened again (as it checks who is signed in), on the top row
    g_view.select = g_last_select;
    g_refill = true;
  }
}

std::optional<uint32_t> Text(uint8_t* base, uint32_t id) {
  if (!Showing()) return std::nullopt;
  std::string text;
  {
    std::lock_guard lock(g_mutex);
    const auto lent = std::find(std::begin(kPromptTexts), std::end(kPromptTexts), id);
    if (lent != std::end(kPromptTexts) && size_t(lent - std::begin(kPromptTexts)) < g_view.prompts.size()) {
      text = g_view.prompts[size_t(lent - std::begin(kPromptTexts))].label;
    } else if (id >= kFirstTitle && id <= kLastTitle) {
      text = g_view.title;
    } else if (id >= kFirstFilter && id <= kLastFilter) {
      text = g_view.filter;
    } else if (id == kGamerCard) {
      text = g_owner == Owner::kModes ? "Play" : g_owner == Owner::kPilot ? "Wear" : "Watch";
    } else if (id >= kFirstEmpty && id <= kLastEmpty && g_view.rows.empty()) {
      text = g_view.empty;
    } else {
      return std::nullopt;
    }
  }
  const uint32_t slot = TextSlot(base, id, text);
  return slot ? std::optional<uint32_t>(slot) : std::nullopt;
}

bool Watch(uint64_t xuid) {
  if (!Showing() || xuid < kXuidBase || xuid >= kXuidBase + 0x10000) return false;
  std::lock_guard lock(g_mutex);
  g_presses.emplace_back(Press::kWatch, int(xuid - kXuidBase));
  return true;
}

void FilterPad(uint8_t* base, uint32_t user, uint32_t state) {
  if (state == 0 || user >= g_pad_last.size()) return;
  const uint32_t pad = state + 4;  // XINPUT_STATE: packet number, then the gamepad
  const uint16_t raw = LoadBE16(base, pad);
  if (g_hold_held.exchange(false, std::memory_order_acq_rel)) g_held.fill(0xFFFF);
  g_held[user] &= raw;  // let go: the game has it again
  const uint16_t buttons = uint16_t(raw & ~g_held[user]);
  if (g_held[user]) StoreBE<uint16_t>(base, pad, buttons);
  const uint16_t pressed = uint16_t(buttons & ~g_pad_last[user]);
  g_pad_last[user] = buttons;
  if (!Showing()) return;
  // Y, X, left, right, LB and RB are the owner's (the screen's paging stays on scrolling): the game never sees them.
  constexpr uint16_t kLeft = 0x0004, kRight = 0x0008, kLb = 0x0100, kRb = 0x0200, kX = 0x4000, kY = 0x8000;
  constexpr uint16_t kOurs = kLeft | kRight | kLb | kRb | kX | kY;
  if (pressed & kOurs) {
    const int row = RowAt(base);
    std::lock_guard lock(g_mutex);
    if (pressed & kY) g_presses.emplace_back(Press::kStar, row);
    if (pressed & kX) g_presses.emplace_back(Press::kDelete, row);
    if (pressed & kLeft) g_presses.emplace_back(Press::kLeft, row);
    if (pressed & kRight) g_presses.emplace_back(Press::kRight, row);
    if (pressed & kLb) g_presses.emplace_back(Press::kPrevious, row);
    if (pressed & kRb) g_presses.emplace_back(Press::kNext, row);
  }
  StoreBE<uint16_t>(base, pad, uint16_t(LoadBE16(base, pad) & ~kOurs));
}

}  // namespace gw2::replays_board

using namespace gw2;
using namespace gw2::replays_board;

// The leaderboard screen's page fetch: ours fills the page at once.
REX_HOOK_RAW(sub_82089A00) {
  if (!Showing()) {
    __imp__sub_82089A00(ctx, base);
    return;
  }
  View view;
  {
    std::lock_guard lock(g_mutex);
    view = g_view;
  }
  Fill(base, view);
}

// X, the screen's filter: ours switches between your replays and the online boards.
REX_HOOK_RAW(sub_82089D58) {
  if (!Showing()) {
    __imp__sub_82089D58(ctx, base);
    return;
  }
  StoreBE32(base, kPageStart, 0);
  StoreBE32(base, kSelected, 0);
  std::lock_guard lock(g_mutex);
  g_presses.emplace_back(Press::kSwitch, 0);
}

// A row: ours with its long name, in a copy of the row (the row's own room holds 19 characters).
REX_HOOK_RAW(sub_82089FE8) {
  const uint32_t row = ctx.r6.u32;
  if (Showing() && row != 0 && g_name_row != 0) {
    const uint64_t xuid = LoadBE64(base, row);
    if (xuid >= kXuidBase && xuid < kXuidBase + 0x10000) {
      std::string name;
      std::optional<std::string> score_text;
      {
        std::lock_guard lock(g_mutex);
        const size_t index = size_t(xuid - kXuidBase);
        if (index < g_view.rows.size()) {
          name = Fit(g_view.rows[index].name);
          score_text = g_view.rows[index].score_text;
        }
      }
      if (score_text && g_score_text != 0) {
        const uint32_t at = g_score_text + uint32_t((xuid - kXuidBase) % kPageSize) * 64;
        std::memset(base + at, 0, 64);
        std::memcpy(base + at, score_text->data(), std::min<size_t>(score_text->size(), 63));
      }
      std::memcpy(base + g_name_row, base + row, kRowName);
      std::memset(base + g_name_row + kRowName, 0, 256 - kRowName);
      std::memcpy(base + g_name_row + kRowName, name.data(), name.size());
      ctx.r6.u64 = g_name_row;
    }
  }
  t_drawing_row = true;
  __imp__sub_82089FE8(ctx, base);
  t_drawing_row = false;
}

// A number as text: a row's words in place of its score, while the row draws.
REX_HOOK_RAW(sub_8205D740) {
  if (t_drawing_row && g_score_text != 0 && ctx.r3.u64 >= kScoreTextBase && ctx.r3.u64 < kScoreTextBase + 0x10000) {
    ctx.r3.u64 = g_score_text + uint32_t((ctx.r3.u64 - kScoreTextBase) % kPageSize) * 64;
    return;
  }
  __imp__sub_8205D740(ctx, base);
}

// The footer: ours while the screen shows, a glyph and words for each prompt, as the game's footers are made.
REX_HOOK_RAW(sub_82089BF0) {
  if (!Showing()) {
    __imp__sub_82089BF0(ctx, base);
    return;
  }
  std::vector<Prompt> prompts;
  {
    std::lock_guard lock(g_mutex);
    prompts = g_view.prompts;
  }
  static std::unordered_map<std::string, uint32_t> keys_text;
  const uint32_t menu = ctx.r3.u32;
  for (size_t i = 0; i < prompts.size() && i < std::size(kPromptTexts); ++i) {
    uint32_t glyph = 0;
    switch (prompts[i].glyph) {
      case Glyph::kA: glyph = kGlyphA; break;
      case Glyph::kB: glyph = kGlyphB; break;
      case Glyph::kX: glyph = kGlyphX; break;
      case Glyph::kY: glyph = kGlyphY; break;
      case Glyph::kUpDown: glyph = kGlyphUpDown; break;
      case Glyph::kLeftRight: glyph = kGlyphLeftRight; break;
      case Glyph::kRight:
      case Glyph::kKeys: {
        const std::string text = prompts[i].glyph == Glyph::kRight ? std::string(" \x0A ") : " " + prompts[i].keys + " ";
        uint32_t& at = keys_text[text];
        if (at == 0 && (at = Alloc(64)) != 0) {
          std::memset(base + at, 0, 64);
          std::memcpy(base + at, text.data(), std::min<size_t>(text.size(), 63));
        }
        glyph = at;
        break;
      }
    }
    if (glyph == 0) continue;
    PPCContext call = ctx;
    call.r3.u64 = menu;
    call.r4.u64 = kGlyphColour;
    call.r5.u64 = glyph;
    sub_82076E40(call, base);
    call = ctx;
    call.r3.u64 = menu;
    call.r4.u64 = kWordsColour;
    call.r5.u64 = kPromptTexts[i];
    sub_82076F40(call, base);
  }
}
