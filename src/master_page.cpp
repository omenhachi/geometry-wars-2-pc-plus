// The Single Player screen's second page (master_page.h).
//
// The screen (built by sub_8208ED00) is the game's menu rows, one per mode tile, added with sub_820900A8 like any menu
// row: a text id (30 Deadline, 28 Evolved, 33 King, 32 Pacifism, 31 Waves, 29 Sequence) and the same action,
// sub_8208D548, which opens a newly unlocked mode's rules first (sub_82093748) and starts it (sub_8208D410). The tile
// drawer reads the tile's scores with XUserReadStats. Every mode is unlocked and counts as played (custom_modes.cpp).
//
// Page two rebuilds the screen with only the Deadline, Evolved, Pacifism and Waves rows; the game fills its tiles column
// by column, three to a column, so Waves (Ironman's tile) lands at the top of the second column. While it shows, their
// names are the Master modes', their views are read from the Master boards
// (live_fix.cpp), and starting one starts the Master mode (custom_modes.h) instead of the game's.

#include "master_page.h"
#include "replays_board.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <span>
#include <string>

#include <imgui.h>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>
#include <rex/ui/imgui_dialog.h>

#include "boards.h"
#include "custom_modes.h"
#include "guest_memory.h"
#include "launcher_settings.h"
#include "line_font.h"
#include "neon_ui.h"
#include "progression.h"
#include "progression_ui.h"

REXCVAR_DEFINE_INT32(gw2_dev_master_page, 0, "Geometry Wars",
                     "Open the Single Player screen as the menus come up, on page 1 or 2; 3: page 1, then page 2, then "
                     "start Master Deadline (for testing; 0: no)");
REXCVAR_DEFINE_INT32(gw2_dev_master_base, 0, "Geometry Wars",
                     "With --gw2_dev_master_page=3, the Master mode started, by base mode (0 Deadline, 1 Evolved, 4 Pacifism)");

REX_EXTERN(sub_8208ED00);  // builds the Single Player screen and switches to it

namespace gw2::master_page {
namespace {

// Screens, by their draw function (sub_8208FFF0's r5).
constexpr uint32_t kSinglePlayerScreen = 0x8208D5B8;  // the one sub_8208ED00 switches to
constexpr uint32_t kRulesScreen = 0x8207B058;         // a mode's rules, between its tile and its round
constexpr uint32_t kIntroScreen = 0x8207ACD0;         // the other screen between a tile and its round (Evolved's)
constexpr uint32_t kMainMenuScreen = 0x8208F9B8;
constexpr uint32_t kTileAction = 0x8208D548;          // every Single Player tile's action
constexpr uint32_t kDeadlineText = 30;
constexpr uint32_t kEvolvedText = 28;
constexpr uint32_t kPacifismText = 32;
constexpr uint32_t kWavesText = 31;  // page two: Ironman
constexpr uint32_t kDeadlineLeaderboardText = 61;  // "Deadline Leaderboard", the leaderboard screen's title
constexpr uint32_t kEvolvedLeaderboardText = 59;
constexpr uint32_t kPacifismLeaderboardText = 63;
constexpr uint32_t kWavesLeaderboardText = 62;
constexpr uint32_t kStartState = 0x821993F0;  // 0 or 3 in the menus
constexpr uint16_t kRightShoulder = 0x0200;
// The Single Player screen's score reads (sub_8208BA90's state at 0x821EBE78): the byte at +36 asks for them again,
// which the game otherwise only does when the signed-in player changes.
constexpr uint32_t kScoresDirty = 0x821EBE78 + 36;
constexpr uint32_t kGamepadOffset = 4;  // XINPUT_STATE: packet number, then the gamepad

std::atomic<uint32_t> g_screen{0};     // the screen last switched to
std::atomic<bool> g_page_two{false};  // from RB until the main menu shows
std::atomic<uint32_t> g_chosen{0};     // the text id of the Master tile pressed (its action's row, +4)
std::atomic<bool> g_turn{false};       // asked for by RB, made on the game thread
std::atomic<bool> g_in_menus{false};
std::mutex g_mutex;
std::array<uint16_t, 4> g_buttons{};  // each pad's buttons the poll before
bool g_holding = false;               // the RB that turned the page is kept from the game until let go

bool OnScreen() {
  return g_screen.load(std::memory_order_relaxed) == kSinglePlayerScreen;
}

// The Master page or a screen it led to before the round.
bool PageTwo() {
  const uint32_t screen = g_screen.load(std::memory_order_relaxed);
  return g_page_two.load(std::memory_order_relaxed) &&
         (screen == kSinglePlayerScreen || screen == kRulesScreen || screen == kIntroScreen);
}

uint32_t GuestText(const char* text) {
  const uint32_t slot = rex::system::kernel_memory()->SystemHeapAlloc(520);  // a whole slot, as the game's are
  if (slot == 0) return 0;
  uint8_t* host = rex::system::kernel_memory()->TranslateVirtual<uint8_t*>(slot);
  std::memset(host, 0, 520);
  std::memcpy(host, text, std::strlen(text));
  return slot;
}

const custom_modes::Master* MasterForText(uint32_t id) {
  if (id == kDeadlineText) return custom_modes::MasterFor(0);
  if (id == kEvolvedText) return custom_modes::MasterFor(1);
  if (id == kPacifismText) return custom_modes::MasterFor(4);
  if (id == kWavesText) return custom_modes::MasterOnBoard(boards::kIronmanBoard);
  return nullptr;
}

// Builds the Single Player screen again for the page now chosen, reading every tile's scores afresh (through
// ViewSource, so page two's come from the Master boards and the HUD's score to beat follows them).
void Rebuild(PPCContext& ctx, uint8_t* base) {
  base[kScoresDirty] = 1;
  PPCContext call = ctx;
  call.r3.u64 = 1;  // with its scores
  sub_8208ED00(call, base);
}

// Each tile's board and where the game puts it (column, row), page one then page two.
struct TilePlace {
  uint32_t board;
  int column, row;
};
constexpr TilePlace kPageOne[] = {{0, 0, 0}, {4, 1, 0}, {5, 0, 1}, {3, 1, 1}, {1, 0, 2}, {2, 1, 2}};
constexpr TilePlace kPageTwo[] = {{6, 0, 0}, {7, 0, 1}, {8, 0, 2}, {boards::kIronmanBoard, 1, 0}};

// The pilot's tier on each tile (progression.h), in its top-left corner above the mode's icon.
void DrawTiers(ImDrawList* draw, ImVec2 o, float cw, float ch, float u, bool two) {
  using namespace gw2::neon;
  const progression::State state = progression::Snapshot();
  // The tiles' top-left corners as shares of the canvas: the two columns, and each page's rows.
  constexpr float kColumns[] = {0.052f, 0.504f};
  constexpr float kRowsOne[] = {0.158f, 0.391f, 0.638f};
  constexpr float kRowsTwo[] = {0.124f, 0.384f, 0.636f};
  const auto places = two ? std::span<const TilePlace>(kPageTwo) : std::span<const TilePlace>(kPageOne);
  for (const TilePlace& place : places) {
    const progression::Tier tier = progression::TierOf(state, place.board);
    const float x = o.x + cw * (kColumns[place.column] + 0.026f);
    const float y = o.y + ch * ((two ? kRowsTwo : kRowsOne)[place.row] + 0.05f);
    const float r = u * 1.7f;
    progression_ui::DrawTierBadge(draw, ImVec2(x, y), r, tier);
    const std::string name(progression::TierName(tier));
    const float size = u * 1.7f;
    line_font::GameText(draw, ImVec2(x + r * 1.9f, y - size * 0.5f), size, name, progression_ui::TierColour(tier),
                        std::max(1.0f, size * 0.08f));
  }
}

// Ironman's tile is the game's Waves tile: its icon and name are covered by Ironman's own, six linked rings (one a mode,
// in the interface colour, Rainbow's spread round them) over its name.
void DrawIronmanTile(ImDrawList* draw, ImVec2 o, float cw, float ch, float u) {
  using namespace gw2::neon;
  const float cx = o.x + cw * 0.568f, cy = o.y + ch * 0.262f;
  draw->AddRectFilled(ImVec2(o.x + cw * 0.528f, o.y + ch * 0.215f), ImVec2(o.x + cw * 0.608f, o.y + ch * 0.33f),
                      Rgba(0.0f, 0.0f, 0.02f, 1.0f), u * 0.6f);
  const float ring = u * 3.1f, dot = u * 0.95f;
  const float spin = float(Seconds()) * 0.6f;
  ImVec2 at[6];
  for (int i = 0; i < 6; ++i) {
    const float a = spin + float(i) * 1.0471976f;
    at[i] = ImVec2(cx + std::cos(a) * ring, cy + std::sin(a) * ring);
  }
  for (int i = 0; i < 6; ++i) {
    draw->AddLine(at[i], at[(i + 1) % 6], Theme(double(i) / 6.0, 0.55f), std::max(1.0f, u * 0.25f));
  }
  for (int i = 0; i < 6; ++i) {
    draw->AddCircleFilled(at[i], dot * 1.8f, Theme(double(i) / 6.0, 0.15f), 16);
    draw->AddCircle(at[i], dot, Theme(double(i) / 6.0), 16, std::max(1.2f, u * 0.22f));
  }
  const std::string name = "Ironman";
  const float size = u * 2.3f;
  line_font::GameText(draw, ImVec2(cx - line_font::GameWidth(name, size) * 0.5f, o.y + ch * 0.292f), size, name, Theme(),
                      std::max(1.2f, size * 0.08f));
}

class Overlay final : public rex::ui::ImGuiDialog {
 public:
  explicit Overlay(rex::ui::ImGuiDrawer* drawer) : ImGuiDialog(drawer) {}

 protected:
  void OnDraw(ImGuiIO& io) override {
    if (!OnScreen() || !g_in_menus.load(std::memory_order_relaxed)) return;
    using namespace gw2::neon;
    const bool two = g_page_two.load(std::memory_order_relaxed);
    const float cw = std::min(io.DisplaySize.x, io.DisplaySize.y * 16.0f / 9.0f);
    const float ch = cw * 9.0f / 16.0f;
    const ImVec2 o((io.DisplaySize.x - cw) * 0.5f, (io.DisplaySize.y - ch) * 0.5f);
    const float u = ch / 100.0f;
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    const float pulse = 0.7f + 0.3f * std::sin(float(Seconds()) * 4.0f);

    // The page, top right beside the title: which one shows, and RB (3) to the other, with a bobbing arrow.
    {
      // The line font has no slash.
      const std::string page = two ? "Master modes  2 of 2" : "Game modes  1 of 2";
      // The key, then where it goes, as the game's own hints are written.
      const bool keyboard = rex::cvar::GetFlagByName(kKeyboardKey) == "true";
      const std::string key = std::string(keyboard ? "3" : "RB") + (two ? "  Game modes" : "  Master modes");
      const float size = u * 2.2f, key_size = u * 1.5f;
      const float right = o.x + cw * 0.955f, top = o.y + ch * 0.045f;
      const float w = std::max(line_font::GameWidth(page, size), line_font::GameWidth(key, key_size) + u * 4.0f);
      const ImVec2 p0(right - w - u * 2.0f, top), p1(right, top + size + key_size + u * 3.2f);
      draw->AddRectFilled(p0, p1, Rgba(0.02f, 0.03f, 0.08f, 0.85f), u);
      TileGrid(draw, p0, p1, u);
      draw->AddRect(p0, p1, Theme(0.0, pulse), u, 0, std::max(1.5f, u * 0.3f));
      line_font::GameText(draw, ImVec2(p0.x + u, top + u), size, page, Theme(), std::max(1.2f, size * 0.08f));
      const float ky = top + size + u * 2.0f;
      const float dir = two ? -1.0f : 1.0f;
      const float bob = std::sin(float(Seconds()) * 5.0f) * u * 0.35f * dir;
      const float ax = two ? p0.x + u * 1.8f : p1.x - u * 1.8f;
      const float ay = ky + key_size * 0.5f;
      draw->AddTriangleFilled(ImVec2(ax + bob + dir * u * 0.9f, ay), ImVec2(ax + bob - dir * u * 0.4f, ay - u * 0.8f),
                              ImVec2(ax + bob - dir * u * 0.4f, ay + u * 0.8f), Theme());
      const float kx = two ? p0.x + u * 3.6f : p1.x - u * 3.6f - line_font::GameWidth(key, key_size);
      line_font::GameText(draw, ImVec2(kx, ky), key_size, key, Rgba(0.9f, 0.93f, 1.0f, 0.9f), std::max(1.0f, key_size * 0.07f));
      // Page one: where a single Sequence level can be played.
      if (!two) {
        const std::string hint = "Practise any Sequence level in Custom modes";
        const float hint_size = u * 1.4f;
        line_font::GameText(draw, ImVec2(right - line_font::GameWidth(hint, hint_size), p1.y + u * 1.4f), hint_size, hint,
                            Rgba(0.8f, 0.85f, 0.95f, 0.75f), std::max(1.0f, hint_size * 0.07f));
      }
    }
    DrawTiers(draw, o, cw, ch, u, two);
    if (!two) return;
    DrawIronmanTile(draw, o, cw, ch, u);

    // Page two's right half under the Ironman tile, where the game has no tiles: what the Master modes are.
    const ImVec2 p0(o.x + cw * 0.504f, o.y + ch * 0.384f), p1(o.x + cw * 0.948f, o.y + ch * 0.866f);
    draw->AddRectFilled(p0, p1, Rgba(0.02f, 0.03f, 0.08f, 0.75f), u * 1.2f);
    TileGrid(draw, p0, p1, u);
    draw->AddRect(p0, p1, Theme(0.0, 0.3f), u * 1.2f, 0, u * 0.9f);
    draw->AddRect(p0, p1, Theme(0.0, pulse), u * 1.2f, 0, u * 0.25f);
    float y = p0.y + u * 2.2f;
    const float x = p0.x + u * 3.0f;
    const float title = u * 3.6f;
    line_font::GameText(draw, ImVec2(x + u * 0.15f, y + u * 0.15f), title, "Master modes", Theme(0.0, 0.3f),
                    std::max(2.0f, title * 0.12f));
    line_font::GameText(draw, ImVec2(x, y), title, "Master modes", Theme(), std::max(1.5f, title * 0.07f));
    y += title + u * 2.0f;
    const ImU32 white = Rgba(1, 1, 1, 0.95f);
    const ImU32 dim = Rgba(0.8f, 0.85f, 0.95f, 0.85f);
    // Each Master mode's rules under its name (custom_modes.cpp Masters).
    struct Line {
      const char* text;
      bool heading;
    };
    constexpr Line kRules[] = {{"Master Deadline and Master Evolved", true},
                               {"One ship. No extra lives, ever.", false},
                               {"A bomb at 100K, 1M, 10M and 100M.", false},
                               {"Three bombs to start, and no others.", false},
                               {"Master Pacifism", true},
                               {"Every grunt is a weaver: quicker, and", false},
                               {"they dodge. You still can't shoot.", false},
                               {"Ironman", true},
                               {"All six modes as one game. Score,", false},
                               {"multiplier and bombs carry on.", false},
                               {"Quit and the run doesn't count.", false}};
    constexpr const char* kNotes[] = {"Their own leaderboards.", "No achievements or unlocks."};
    // Each line as big as fits the panel, across and down.
    const float room = p1.x - x - u * 3.0f;
    float widest = 0;
    for (const Line& l : kRules) widest = std::max(widest, line_font::GameWidth(l.text, 1.0f));
    size_t headings = 0;
    for (const Line& l : kRules) headings += l.heading ? 1 : 0;
    // Down: every line and its gap (the gap 0.55 of a line), a gap above each heading but the first, then the notes.
    const float rows = float(std::size(kRules)) * 1.55f + float(headings - 1) * 0.55f + 0.6f + float(std::size(kNotes)) * 1.3f;
    const float line = std::min({u * 2.2f, room / widest, (p1.y - y - u * 1.5f) / rows});
    const float gap = line * 0.55f;
    for (size_t i = 0; i < std::size(kRules); ++i) {
      const Line& l = kRules[i];
      if (l.heading && i > 0) y += gap;
      line_font::GameText(draw, ImVec2(x, y), line, l.text, l.heading ? Theme() : white, std::max(1.0f, line * 0.07f));
      y += line + gap;
    }
    y += line * 0.6f;
    for (const char* text : kNotes) {
      line_font::GameText(draw, ImVec2(x, y), line * 0.8f, text, dim, std::max(1.0f, line * 0.06f));
      y += line * 1.3f;
    }
  }
};

}  // namespace

bool SkipRow(const PPCContext& row) {
  if (!g_page_two.load(std::memory_order_relaxed) || row.r4.u32 != kTileAction) return false;
  return row.r3.u32 != kDeadlineText && row.r3.u32 != kEvolvedText && row.r3.u32 != kPacifismText &&
         row.r3.u32 != kWavesText;
}

std::optional<uint32_t> Text(uint32_t id) {
  if (g_page_two.load(std::memory_order_relaxed)) {
    static const uint32_t deadline_board = GuestText("Master Deadline Leaderboard");
    static const uint32_t evolved_board = GuestText("Master Evolved Leaderboard");
    static const uint32_t pacifism_board = GuestText("Master Pacifism Leaderboard");
    static const uint32_t ironman_board = GuestText("Ironman Leaderboard");
    if (id == kWavesLeaderboardText && ironman_board) return ironman_board;
    if (id == kDeadlineLeaderboardText && deadline_board) return deadline_board;
    if (id == kEvolvedLeaderboardText && evolved_board) return evolved_board;
    if (id == kPacifismLeaderboardText && pacifism_board) return pacifism_board;
  }
  if (!PageTwo()) return std::nullopt;
  static const uint32_t deadline = GuestText("Master Deadline");
  static const uint32_t evolved = GuestText("Master Evolved");
  static const uint32_t pacifism = GuestText("Master Pacifism");
  static const uint32_t ironman = GuestText("Ironman");
  if (id == kWavesText && ironman) return ironman;
  if (id == kDeadlineText && deadline) return deadline;
  if (id == kEvolvedText && evolved) return evolved;
  if (id == kPacifismText && pacifism) return pacifism;
  return std::nullopt;
}

uint32_t LeaderboardSource(uint32_t view) {
  if (!g_page_two.load(std::memory_order_relaxed)) return view;
  if (view == 3) return boards::kIronmanBoard;  // the Waves tile is Ironman's
  const custom_modes::Master* master = custom_modes::MasterFor(view);
  return master ? master->board : view;
}

bool StartTile(const PPCContext&, const uint8_t*) {
  // A Master tile pressed on page two holds until its round starts, whichever screens the game shows between: the
  // page stays two until the main menu shows.
  if (!g_page_two.load(std::memory_order_relaxed)) return false;
  const custom_modes::Master* master = MasterForText(g_chosen.load(std::memory_order_relaxed));
  if (!master) return false;
  REXLOG_INFO("Master modes: {} starts", master->mode.name);
  custom_modes::PlayMaster(*master);
  return true;
}

void FilterPad(uint8_t* base, uint32_t user, uint32_t state) {
  if (state == 0 || user >= g_buttons.size()) return;
  const uint32_t pad = state + kGamepadOffset;
  const uint16_t buttons = LoadBE16(base, pad);
  std::lock_guard lock(g_mutex);
  const uint16_t pressed = uint16_t(buttons & ~g_buttons[user]);
  g_buttons[user] = buttons;
  if (g_holding) {
    if (!(buttons & kRightShoulder)) g_holding = false;
    StoreBE<uint16_t>(base, pad, uint16_t(buttons & ~kRightShoulder));
    return;
  }
  if (!OnScreen() || !g_in_menus.load(std::memory_order_relaxed) || !(pressed & kRightShoulder)) return;
  g_turn.store(true, std::memory_order_relaxed);
  g_holding = true;
  StoreBE<uint16_t>(base, pad, uint16_t(buttons & ~kRightShoulder));
}

void EachFrame(PPCContext& ctx, uint8_t* base) {
  const uint32_t start = LoadBE32(base, kStartState);
  g_in_menus.store(start == 0 || start == 3, std::memory_order_relaxed);
  static bool dev_opened = false;
  static int dev_frames = 0;  // --gw2_dev_master_page=3: frames since page 1 opened
  if (dev_frames > 0 && ++dev_frames == 120) g_turn.store(true, std::memory_order_relaxed);
  if (dev_frames == 240) {
    dev_frames = 0;
    if (const custom_modes::Master* master = custom_modes::MasterFor(uint32_t(REXCVAR_GET(gw2_dev_master_base)))) {
      custom_modes::PlayMaster(*master);
    }
  }
  if (REXCVAR_GET(gw2_dev_master_page) != 0 && !dev_opened && g_screen.load(std::memory_order_relaxed) != 0 &&
      (start == 0 || start == 3)) {
    dev_opened = true;
    g_page_two.store(REXCVAR_GET(gw2_dev_master_page) == 2, std::memory_order_relaxed);
    dev_frames = REXCVAR_GET(gw2_dev_master_page) == 3 ? 1 : 0;
    REXLOG_INFO("Master modes: opening Single Player page {} (--gw2_dev_master_page)", REXCVAR_GET(gw2_dev_master_page));
    Rebuild(ctx, base);
    return;
  }
  if (!g_turn.exchange(false, std::memory_order_relaxed) || !OnScreen()) return;
  const bool two = !g_page_two.load(std::memory_order_relaxed);
  g_page_two.store(two, std::memory_order_relaxed);
  REXLOG_INFO("Master modes: Single Player page {}", two ? 2 : 1);
  Rebuild(ctx, base);
}

void CreateOverlay(rex::ui::ImGuiDrawer* drawer) {
  new Overlay(drawer);  // retained by the drawer for the session
}

void OnScreenSwitch(uint32_t screen) {
  g_screen.store(screen, std::memory_order_relaxed);
  if (screen == kMainMenuScreen) g_page_two.store(false, std::memory_order_relaxed);
}

bool OnSinglePlayer() {
  return OnScreen();
}

bool OnMainMenu() {
  return g_screen.load(std::memory_order_relaxed) == kMainMenuScreen && g_in_menus.load(std::memory_order_relaxed);
}

void OnTile(const uint8_t* base, uint32_t row) {
  if (g_page_two.load(std::memory_order_relaxed) && row != 0) {
    g_chosen.store(LoadBE32(base, row + 4), std::memory_order_relaxed);
  }
}

}  // namespace gw2::master_page

// Switches the screen: r5 is the screen's draw function.
REX_EXTERN(__imp__sub_8208FFF0);
REX_HOOK_RAW(sub_8208FFF0) {
  gw2::replays_board::BeforeScreenSwitch(ctx, base);
  gw2::master_page::OnScreenSwitch(ctx.r5.u32);
  __imp__sub_8208FFF0(ctx, base);
}

// A Single Player tile's action (r4 its row, the text id at +4): on the Master page, which Master mode was chosen.
REX_EXTERN(__imp__sub_8208D548);
REX_HOOK_RAW(sub_8208D548) {
  gw2::master_page::OnTile(base, ctx.r4.u32);
  __imp__sub_8208D548(ctx, base);
}

