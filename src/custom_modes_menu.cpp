// Custom modes: the list the main menu's right panel opens (main_menu_panels.h), the title card that opens each round
// and the tag while it plays.
//
// The list reads the pad as Watch replays' does (replays_menu_rules.h): while it is open the game is given a neutral
// pad.
//
// The player's own modes first, then the examples, with the cursor on the top row: A plays, nothing to decide. A mode
// that can't be read stays in the list with its first error and the line it is on, so a typo is never silent. RB opens
// the mods folder (made with a copy of the template the first time). A best shows only once a mode has one.
// Sequence practice's row takes Left and Right for its level, and shows that level's best only.
//
// With gw2_native_menus (replays_board.h) the list is the game's own leaderboard screen instead: a mode a row, its
// base and author by its name, its best in the score column, the highlighted mode's description in a line at the top,
// and the builder over it. There RB stays off the mods folder (on a screen like a leaderboard, a bumper is for paging):
// Y in the builder opens it.
//
// X makes a new mode in the mode builder (mode_builder.h), and Y opens it on the highlighted mode: a builder file is
// edited, any other mode is copied. RB opens the mods folder. While a name is typed in the builder, the pad is hidden from the game and the
// list reads none of it, so every key is a letter. After a run played from the builder, the list opens on the builder
// again, on that mode.

#include "custom_modes_menu.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <format>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

#include <imgui.h>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>
#include <rex/ui/imgui_dialog.h>
#include <trg/platform.h>

#include "custom_modes.h"
#include "ironman.h"
#include "ironman_rules.h"
#include "guest_memory.h"
#include "launcher_platform.h"
#include "launcher_settings.h"
#include "key_hints.h"
#include "line_font.h"
#include "master_page.h"
#include "mode_builder.h"
#include "neon_ui.h"
#include "replays_menu.h"
#include "replays_board.h"
#include "replays_menu_rules.h"

REXCVAR_DEFINE_STRING(gw2_dev_builder, "", "Geometry Wars",
                      "Testing: open the mode builder once the main menu shows (new: a new mode; or a mod's folder name)");

namespace gw2::custom_modes_menu {
namespace {

using namespace gw2::neon;
using replays_menu::Action;
using replays_menu::ListInput;
using replays_board::Owner;
namespace rules = gw2::custom_mode;

constexpr uint32_t kGamepadOffset = 4;      // XINPUT_STATE: packet number, then the gamepad
constexpr uint32_t kGamepadSize = 12;
constexpr char kTitle[] = "Custom modes";

// The title card: in, held while the rules flash in, then out to the tag.
constexpr double kCardIn = 0.25;
constexpr double kCardHold = 2.0;
constexpr double kCardOut = 0.45;

std::mutex g_mutex;
ListInput g_input;
std::vector<Action> g_actions;  // from the game thread, applied as the list draws
bool g_opened = false;          // the list was opened and has not drawn yet
std::string g_last_played;      // the folder of the mode last played from the list, this session
std::string g_builder_folder;   // a builder file played from the builder: the list opens on the builder again
bool g_typing = false;          // a name is being typed in the builder: the list reads no pad
std::string g_dev_builder;      // --gw2_dev_builder, once

bool KeyboardMode() {
  return rex::cvar::GetFlagByName(kKeyboardKey) == "true";
}

std::string KeyFor(const char* binding, const char* fallback) {
  const std::string keys = rex::cvar::GetFlagByName(binding);
  std::string first;
  size_t start = 0;
  while (start < keys.size()) {
    size_t end = keys.find(',', start);
    if (end == std::string::npos) end = keys.size();
    std::string key = keys.substr(start, end - start);
    if (key == "Return") key = "Enter";
    if (key == "Enter" || key == "Space" || key == "Backspace") return key;
    if (first.empty()) first = key;
    start = end + 1;
  }
  return first.empty() ? fallback : first;
}

std::string BaseName(uint32_t base) {
  return ModeName(base);
}

// A rounded chip with its text, from `x`; returns its width.
float DrawChip(ImDrawList* draw, ImVec2 at, float size, const std::string& text, ImU32 colour, float fill) {
  const float pad = size * 0.55f;
  const float w = line_font::GameWidth(text, size) + pad * 2.0f;
  const ImVec2 p0(at.x, at.y - size * 0.45f), p1(at.x + w, at.y + size * 1.45f);
  if (fill > 0.0f) draw->AddRectFilled(p0, p1, WithAlpha(colour, fill), size * 0.5f);
  draw->AddRect(p0, p1, colour, size * 0.5f, 0, std::max(1.0f, size * 0.08f));
  line_font::GameText(draw, ImVec2(at.x + pad, at.y), size, text, colour, std::max(1.0f, size * 0.07f));
  return w;
}

// The line font draws letters, digits and a little punctuation: quotes, question marks and brackets become plain text.
std::string Drawable(std::string text) {
  std::string out;
  for (const char c : text) {
    if (c == '"' || c == '?') continue;
    if (c == '(') {
      if (!out.empty() && out.back() == ' ') out.pop_back();
      out += " - ";
      continue;
    }
    if (c == ')') continue;
    out += c;
  }
  return out;
}

// A file the builder made (custom_mode::kBuilderNote first), which the builder may rewrite.
bool IsBuilderFile(const custom_modes::Entry& e) {
  if (e.built_in) return false;
  std::ifstream in(custom_modes::UserFolder() / e.folder / custom_modes::kModeFile);
  std::string first;
  std::getline(in, first);
  if (!first.empty() && first.back() == '\r') first.pop_back();
  return first == rules::kBuilderNote;
}

std::string FirstProblem(const custom_modes::Entry& e) {
  if (e.errors.empty()) return {};
  const rules::Message& m = e.errors.front();
  std::string text = m.line ? std::format("Line {}: {}", m.line, m.text) : m.text;
  if (e.errors.size() > 1) text += std::format("   {} more", e.errors.size() - 1);
  return Drawable(text);
}

// The mods folder, made with the template the first time, so a new author starts from a file that works.
std::filesystem::path PrepareModsFolder() {
  const std::filesystem::path user = custom_modes::UserFolder();
  std::error_code error;
  std::filesystem::create_directories(user, error);
  const std::filesystem::path from =
      rex::filesystem::GetExecutableFolder() / "assets" / "modes" / "_template" / custom_modes::kModeFile;
  const std::filesystem::path to = user / "_template" / custom_modes::kModeFile;
  if (!std::filesystem::exists(to, error) && std::filesystem::exists(from, error)) {
    std::filesystem::create_directories(to.parent_path(), error);
    std::filesystem::copy_file(from, to, error);
  }
  return user;
}

class CustomModesMenu final : public rex::ui::ImGuiDialog {
 public:
  explicit CustomModesMenu(rex::ui::ImGuiDrawer* drawer) : ImGuiDialog(drawer) {}

 protected:
  void OnDraw(ImGuiIO& io) override {
    // --gw2_dev_builder: the list, then the builder, as soon as the main menu shows.
    static bool dev_done = false;
    if (!dev_done && !REXCVAR_GET(gw2_dev_builder).empty() && master_page::OnMainMenu()) {
      dev_done = true;
      g_dev_builder = REXCVAR_GET(gw2_dev_builder);
      Open();
    }
    std::vector<Action> actions;
    bool open = false, opened = false;
    {
      std::lock_guard lock(g_mutex);
      actions.swap(g_actions);
      opened = g_opened;
      g_opened = false;
    }
    if (opened) Reload();
    if (opened && builder_) Reopen();  // the builder again over the screen: it takes the pad
    for (const auto& [press, row] : replays_board::TakePresses(Owner::kModes)) ApplyBoard(press, row);
    // Each action goes to the builder while it shows, else to the list (B in the builder can hand back mid-way).
    for (const Action action : actions) {
      if (builder_) {
        Handle(builder_->Apply(action, KeyboardMode()), action);
      } else {
        Apply(action);
      }
    }
    {
      std::lock_guard lock(g_mutex);
      open = g_input.open();
    }
    if (open && builder_) {
      const bool was_typing = builder_->Typing();
      const mode_builder::Outcome outcome = builder_->Draw(io, KeyboardMode());
      const bool typing = builder_ && builder_->Typing();
      {
        std::lock_guard lock(g_mutex);
        g_typing = typing;
      }
      // Typing over: whatever key ended it is still held, and isn't a fresh press for the list.
      if (was_typing && !typing) Reopen();
      Handle(outcome, Action::kNone);
      return;
    }
    if (open) {
      DrawList(io);
      return;
    }
    if (replays_board::Active(Owner::kModes)) {
      // The screen moves the selection: the highlighted mode is whichever row it last moved to.
      if (const int selected = replays_board::Selected(); selected != board_selected_) {
        board_selected_ = selected;
        if (pending_select_ < 0) cursor_ = selected;
      }
      if (!message_.empty()) {  // said in the line at the top for a while
        board_message_ = std::exchange(message_, {});
        message_until_ = Seconds() + 5.0;
      }
      replays_board::Publish(Owner::kModes, BoardView());
      DrawBoardLine(io);
      return;
    }
    DrawPlaying(io);
  }

 private:
  void Reload() {
    entries_ = custom_modes::Scan();
    own_.clear();
    for (const custom_modes::Entry& e : entries_) own_.push_back(IsBuilderFile(e));
    cursor_ = 0;  // on the mode last played, so playing it again is one press
    for (int i = 0; i < int(entries_.size()); ++i) {
      if (entries_[size_t(i)].folder == g_last_played) cursor_ = i;
    }
    first_ = 0;
    pending_select_ = cursor_;
    message_.clear();
    builder_.reset();
    if (!g_dev_builder.empty()) {
      std::string which = g_dev_builder;
      g_dev_builder.clear();
      const bool enemies = which.ends_with(":enemies");
      if (enemies) which.resize(which.size() - 8);
      if (which == "list") return;  // just the list
      cursor_ = int(entries_.size());
      for (int i = 0; i < int(entries_.size()); ++i) {
        if (entries_[size_t(i)].folder == which) cursor_ = i;
      }
      OpenBuilder();
      if (builder_ && enemies) builder_->SetTab(mode_builder::Tab::kEnemies);
      return;
    }
    // Back from a run played from the builder: the builder again, on that mode.
    if (!g_builder_folder.empty()) {
      for (const custom_modes::Entry& e : entries_) {
        if (e.folder == g_builder_folder && e.mode && IsBuilderFile(e)) {
          builder_.emplace(*e.mode, e.folder, entries_, false);
        }
      }
    }
  }

  // The builder's outcome for an action: play, back to the list, or stay. A or B closed the list as it was pressed,
  // so staying (a typed name begun, a delete armed, a save that failed) opens it again.
  void Handle(const mode_builder::Outcome& outcome, Action action) {
    switch (outcome.kind) {
      case mode_builder::Outcome::kPlay:
        g_builder_folder = outcome.folder;
        if (!outcome.folder.empty()) g_last_played = outcome.folder;
        builder_.reset();
        {
          std::lock_guard lock(g_mutex);
          g_input.SetOpen(false);
          g_typing = false;
        }
        custom_modes::Play(*outcome.mode);  // the round starts next frame
        return;
      case mode_builder::Outcome::kBack: {
        g_builder_folder.clear();
        if (!outcome.folder.empty()) g_last_played = outcome.folder;
        const std::string message = outcome.message;
        const std::string was = cursor_ >= 0 && cursor_ < int(entries_.size()) ? entries_[size_t(cursor_)].folder : "";
        Reload();
        if (outcome.folder.empty()) {  // nothing saved: back on the mode the builder was opened on
          for (int i = 0; i < int(entries_.size()); ++i) {
            if (entries_[size_t(i)].folder == was) cursor_ = pending_select_ = i;
          }
        }
        message_ = message;
        Reopen();
        return;
      }
      case mode_builder::Outcome::kStay:
        if (outcome.open_mods && builder_) {
          trg::OpenInFileManager(Utf8(PrepareModsFolder()));
          builder_->Say("Opened your mods folder. Each mode is a folder with a mode.toml; _template shows every rule.");
        }
        if (action == Action::kWatch || action == Action::kClose) Reopen();
        return;
    }
  }

  // X: a new mode, starting as Evolved.
  void OpenNew() {
    rules::Mode fresh{"", "", "", rules::Rules{.base = 1}};
    builder_.emplace(fresh, std::string(), entries_, true);
  }

  // Y: the builder on the highlighted mode (edited if the builder made it, else copied).
  void OpenBuilder() {
    if (cursor_ < 0 || cursor_ >= int(entries_.size())) {
      OpenNew();
      return;
    }
    const custom_modes::Entry& e = entries_[size_t(cursor_)];
    if (!e.mode) {
      message_ = "Fix this mode's file before building on it.";
      return;
    }
    if (IsBuilderFile(e)) {
      builder_.emplace(*e.mode, e.folder, entries_, false);
    } else {
      builder_.emplace(*e.mode, std::string(), entries_, true);
    }
  }

  bool OnPractice() const {
    return cursor_ >= 0 && cursor_ < int(entries_.size()) && entries_[cursor_].built_in &&
           entries_[cursor_].folder == custom_modes::kPracticeFolder;
  }

  // The list takes the pad again; on the game's screen only the builder does (the screen reads the pad itself).
  void Reopen() {
    const bool screen = replays_board::Showing(Owner::kModes) && !builder_;
    std::lock_guard lock(g_mutex);
    g_input.SetOpen(!screen);
  }

  // What was pressed on the game's screen, on row `row`.
  void ApplyBoard(replays_board::Press press, int row) {
    using replays_board::Press;
    if (builder_) return;
    const bool any = row >= 0 && row < int(entries_.size());
    if (any) cursor_ = row;
    switch (press) {
      case Press::kWatch:
        if (any) Apply(Action::kWatch);
        break;
      case Press::kDelete:  // X: a new mode
        OpenNew();
        Reopen();
        break;
      case Press::kStar:  // Y: edit, or copy and edit, this mode
        if (!any) break;
        OpenBuilder();
        if (builder_) Reopen();
        break;
      case Press::kLeft:
      case Press::kRight:
        Apply(press == Press::kLeft ? Action::kLeft : Action::kRight);
        break;
      case Press::kClosed:
        message_.clear();
        board_selected_ = -1;
        break;
      default:
        break;
    }
  }

  // The screen's rows and words.
  replays_board::View BoardView() {
    using replays_board::Glyph;
    replays_board::View view;
    view.title = "Custom Modes";
    view.filter = "Unranked";
    for (int i = 0; i < int(entries_.size()); ++i) {
      const custom_modes::Entry& e = entries_[size_t(i)];
      replays_board::Row row;
      row.rank = uint32_t(i + 1);
      if (!e.mode) {
        row.name = e.folder + " - ";
        if (e.errors.empty()) {
          row.name += "Needs a newer PC Plus";
        } else {  // the first problem; the next in the line at the top as it's highlighted
          const rules::Message& first = e.errors.front();
          row.name += Drawable(first.line ? std::format("Line {}: {}", first.line, first.text) : first.text);
        }
        row.score_text = "";
      } else {
        const rules::Mode& m = *e.mode;
        row.name = m.name;
        if (m.rules.level) row.name += " - Level " + std::to_string(*m.rules.level);
        if (m.name.find(BaseName(m.rules.base)) == std::string::npos) row.name += " - " + BaseName(m.rules.base);
        if (!m.author.empty()) row.name += " by " + m.author;
        if (!e.best) {
          row.score_text = "";
        } else if (m.rules.score == rules::Score::kTime) {
          row.score_text = custom_modes::ScoreText(m.rules, *e.best);
        } else {
          row.score = int64_t(*e.best);
        }
      }
      view.rows.push_back(std::move(row));
    }
    view.empty = "No custom modes yet. Press X to make one.";
    const bool own = cursor_ >= 0 && cursor_ < int(own_.size()) && own_[size_t(cursor_)];
    view.prompts.push_back({Glyph::kUpDown, "", "Navigate"});
    if (OnPractice()) view.prompts.push_back({Glyph::kLeftRight, "", "Level"});
    if (!entries_.empty()) view.prompts.push_back({Glyph::kA, "", "Play"});
    view.prompts.push_back({Glyph::kX, "", "New"});
    if (!entries_.empty()) view.prompts.push_back({Glyph::kY, "", own ? "Edit" : "Copy"});
    view.prompts.push_back({Glyph::kB, "", "Back"});
    view.select = std::exchange(pending_select_, -1);
    return view;
  }

  // A line at the top of the screen, above its title: a message for a few seconds, else the highlighted mode's
  // description (or its rules, or what's wrong with it).
  void DrawBoardLine(ImGuiIO& io) {
    std::string text;
    bool message = false;
    if (!board_message_.empty() && Seconds() < message_until_) {
      text = Drawable(board_message_);
      message = true;
    } else {
      text = Description();
      if (text.empty() && cursor_ >= 0 && cursor_ < int(entries_.size()) && entries_[size_t(cursor_)].mode) {
        for (const std::string& chip : rules::ListChips(entries_[size_t(cursor_)].mode->rules)) {
          text += (text.empty() ? "" : "   ") + chip;
        }
      }
    }
    if (text.empty()) return;
    const float u = std::min(io.DisplaySize.x, io.DisplaySize.y * 16.0f / 9.0f) * 9.0f / 16.0f / 100.0f;
    const float room = std::min(io.DisplaySize.x, io.DisplaySize.y * 16.0f / 9.0f) * 0.86f;
    float size = u * 1.9f;
    if (const float w = line_font::GameWidth(text, size); w > room) size = std::max(u * 1.35f, size * room / w);
    while (text.size() > 4 && line_font::GameWidth(text, size) > room) text = text.substr(0, text.size() - 4) + "...";
    const float w = line_font::GameWidth(text, size);
    const float canvas_top = (io.DisplaySize.y - u * 100.0f) * 0.5f;
    const ImVec2 at((io.DisplaySize.x - w) * 0.5f, canvas_top + u * 2.6f);
    const ImVec2 b0(at.x - u * 1.5f, at.y - u * 0.9f), b1(at.x + w + u * 1.5f, at.y + size + u * 0.9f);
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    draw->AddRectFilled(b0, b1, Rgba(0.02f, 0.03f, 0.08f, 0.9f), u * 0.8f);
    draw->AddRect(b0, b1, Theme(0.0, message ? 0.9f : 0.55f), u * 0.8f, 0, 1.5f);
    line_font::GameText(draw, at, size, text, message ? Rgba(1.0f, 0.82f, 0.35f) : Rgba(0.85f, 0.9f, 1.0f, 0.95f),
                        std::max(1.0f, size * 0.07f));
  }

  void Apply(Action action) {
    switch (action) {
      case Action::kUp:
        if (cursor_ > 0) --cursor_;
        break;
      case Action::kDown:
        if (cursor_ + 1 < int(entries_.size())) ++cursor_;
        break;
      case Action::kDelete:  // X: a new mode
        OpenNew();
        break;
      case Action::kStar:  // Y: edit, or copy and edit, this mode
        OpenBuilder();
        break;
      case Action::kLeft:
      case Action::kRight:
        if (OnPractice()) {
          const int32_t step = action == Action::kLeft ? -1 : 1;
          custom_modes::SetPracticeLevel(std::clamp(custom_modes::PracticeLevel() + step, 1, rules::kSequenceLevels));
          entries_[cursor_] = custom_modes::PracticeEntry(custom_modes::PracticeLevel());
        }
        break;
      case Action::kNextTab: {  // RB: the mods folder
        const std::filesystem::path folder = PrepareModsFolder();
        trg::OpenInFileManager(Utf8(folder));
        message_ = "Opened your mods folder. Modes are folders with a mode.toml in them; _template shows every rule.";
        break;
      }
      case Action::kWatch: {  // A: play
        if (cursor_ < 0 || cursor_ >= int(entries_.size())) {
          Reopen();
          break;
        }
        const custom_modes::Entry& e = entries_[cursor_];
        if (!e.mode) {
          message_ = e.newer_format ? "This mode needs a newer version of PC Plus." : "Fix this mode's file to play it.";
          Reopen();
          break;
        }
        g_last_played = e.folder;
        custom_modes::Play(*e.mode);  // the list has closed; the round starts next frame
        break;
      }
      default:
        break;
    }
  }

  void DrawList(ImGuiIO& io) {
    const float cw = std::min(io.DisplaySize.x, io.DisplaySize.y * 16.0f / 9.0f);
    const float ch = cw * 9.0f / 16.0f;
    const ImVec2 origin((io.DisplaySize.x - cw) * 0.5f, (io.DisplaySize.y - ch) * 0.5f);
    const float u = ch / 100.0f;
    const ImVec2 p0(origin.x + cw * 0.12f, origin.y + ch * 0.10f);
    const ImVec2 p1(origin.x + cw * 0.88f, origin.y + ch * 0.92f);
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    draw->AddRectFilled(ImVec2(0, 0), io.DisplaySize, Rgba(0, 0, 0, 0.45f));
    draw->AddRectFilled(p0, p1, Rgba(0.02f, 0.03f, 0.08f, 1.0f), u * 1.2f);
    TileGrid(draw, p0, p1, u);
    draw->AddRect(p0, p1, Theme(0.0, 0.25f), u * 1.2f, 0, u * 0.9f);
    draw->AddRect(p0, p1, Theme(0.0, 0.9f), u * 1.2f, 0, u * 0.25f);
    const float pad = u * 3.0f;
    const float title = u * 4.6f;
    line_font::GameText(draw, ImVec2(p0.x + pad, p0.y + pad), title, kTitle, Theme(), std::max(1.2f, title * 0.06f));

    const float left = p0.x + pad, right = p1.x - pad;
    {
      const std::string note = "Custom runs never count for leaderboards, achievements or unlocks";
      const float size = u * 1.6f;
      line_font::GameText(draw, ImVec2(left, p0.y + pad + title + u * 1.4f), size, note,
                      Rgba(0.7f, 0.75f, 0.85f, 0.6f), std::max(1.0f, size * 0.07f));
    }
    const float list_top = p0.y + pad + title + u * 5.0f;
    // The footer holds the hints, a message and the selected mode's description: as tall as they are, so the rows get
    // the rest.
    const std::vector<key_hints::Hint> hints = Hints();
    const float hint_size = u * 1.6f;
    float footer = key_hints::Draw(nullptr, hints, p0.x + pad, p1.x - pad, 0, hint_size) + u * 1.8f + pad;
    if (!message_.empty()) footer += float(key_hints::Wrap(message_, u * 1.9f, p1.x - p0.x - pad * 2, 2).size()) * u * 2.8f;
    const std::string description = Description();
    if (!description.empty()) {
      footer += float(key_hints::Wrap(description, u * 1.7f * 1.15f, p1.x - p0.x - pad * 2, 2).size()) * (u * 1.955f + u * 0.9f);
    }
    footer += u * 1.0f;
    // Each mode's box holds its name and its chips, with clear space before the next.
    const float row_h = u * 10.2f;
    const float row_gap = u * 1.4f;
    const int visible = std::max(1, int((p1.y - footer - list_top) / row_h));
    first_ = std::clamp(first_, std::max(0, cursor_ - visible + 1), cursor_);
    const int rows = int(entries_.size());
    const float text = u * 2.5f;
    const float note_size = u * 1.7f;
    const float thin = std::max(1.0f, text * 0.07f);
    const float note_thin = std::max(1.0f, note_size * 0.07f);
    const ImU32 white = Rgba(1, 1, 1, 0.92f);
    const ImU32 dim = Rgba(0.7f, 0.75f, 0.85f, 0.85f);
    const ImU32 red = Rgba(1.0f, 0.42f, 0.45f);
    const ImU32 amber = Rgba(1.0f, 0.82f, 0.35f);

    if (entries_.empty()) {
      line_font::GameText(draw, ImVec2(left, list_top + u * 2.0f), text, "No custom modes found.", white, thin);
      line_font::GameText(draw, ImVec2(left, list_top + u * 6.0f), note_size,
                      "Press X to make one, or RB to open your mods folder.", dim, note_thin);
    }
    for (int i = first_; i < rows && i < first_ + visible; ++i) {
      const float y = list_top + float(i - first_) * row_h;
      const custom_modes::Entry& e = entries_[i];
      const ImVec2 r0(left, y), r1(right, y + row_h - row_gap);
      const bool hovered = ImGui::IsMouseHoveringRect(r0, r1, false);
      if (hovered && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) cursor_ = i;
      if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        cursor_ = i;
        {
          std::lock_guard lock(g_mutex);
          g_input.SetOpen(false);
        }
        Apply(Action::kWatch);
      }
      const bool current = i == cursor_;
      if (current) {
        draw->AddRectFilled(r0, r1, Theme(0.0, 0.12f), u * 0.6f);
        draw->AddRect(r0, r1, Theme(0.0, 0.8f), u * 0.6f, 0, 1.5f);
      }
      const float x = left + u * 2.0f;
      const float top = y + u * 1.4f;
      if (!e.mode) {
        line_font::GameText(draw, ImVec2(x, top), text, e.folder, red, thin);
        line_font::GameText(draw, ImVec2(x, top + text + u * 1.2f), note_size, FirstProblem(e), red, note_thin);
        continue;
      }
      const rules::Mode& m = *e.mode;
      float name_w = line_font::GameText(draw, ImVec2(x, top), text, m.name, Theme(double(i) * 0.15), thin);
      std::string by = BaseName(m.rules.base);
      if (!m.author.empty()) by += "  by " + m.author;
      line_font::GameText(draw, ImVec2(x + name_w + u * 2.0f, top + (text - note_size) * 0.5f), note_size, by, dim, note_thin);
      if (e.best) {
        const std::string best = "Best " + custom_modes::ScoreText(m.rules, *e.best);
        line_font::GameText(draw, ImVec2(right - u * 2.0f - line_font::GameWidth(best, text), top), text, best, white, thin);
      }
      float cx = x;
      const float chip_y = top + text + u * 1.4f;
      for (const std::string& chip : rules::ListChips(m.rules)) {
        cx += DrawChip(draw, ImVec2(cx, chip_y), note_size, chip, Theme(double(i) * 0.15, 0.95f), 0.10f) + u * 1.0f;
      }
      if (!e.warnings.empty()) {
        cx += DrawChip(draw, ImVec2(cx, chip_y), note_size, Drawable(e.warnings.front().text), amber, 0.0f) + u * 1.0f;
      }
    }

    // From the bottom up: the key hints, any message, and the selected mode's description, wrapped to the panel.
    float fy = p1.y - pad - key_hints::Draw(draw, hints, left, right, p1.y - pad, hint_size) - u * 1.8f;
    const auto lines_up = [&](const std::string& s, float size, ImU32 colour) {
      const auto lines = key_hints::Wrap(s, size, right - left, 2);
      for (size_t i = lines.size(); i-- > 0;) {
        fy -= size + u * 0.9f;
        line_font::GameText(draw, ImVec2(left, fy), size, lines[i], colour, std::max(1.0f, size * 0.07f));
      }
    };
    if (!message_.empty()) lines_up(message_, u * 1.9f, amber);
    if (!description.empty()) lines_up(description, note_size * 1.15f, white);
  }

  // The key hints for the highlighted row.
  std::vector<key_hints::Hint> Hints() const {
    const bool own = cursor_ < int(own_.size()) && own_[size_t(cursor_)];
    const bool any = cursor_ >= 0 && cursor_ < int(entries_.size());
    const bool keyboard = KeyboardMode();
    std::vector<key_hints::Hint> hints;
    if (OnPractice()) hints.push_back({"<>", "Level"});
    if (any) hints.push_back({keyboard ? KeyFor("keybind_start", "Enter") : "A", "Play"});
    hints.push_back({keyboard ? KeyFor("keybind_x", "H") : "X", "Make a new mode"});
    if (any) hints.push_back({keyboard ? KeyFor("keybind_y", "L") : "Y", own ? "Edit" : "Copy and edit"});
    hints.push_back({keyboard ? KeyFor("keybind_right_shoulder", "3") : "RB", "Mods folder"});
    hints.push_back({keyboard ? "Esc" : "B", "Back"});
    return hints;
  }

  // The highlighted mode's description, or what's wrong with it.
  std::string Description() const {
    if (cursor_ < 0 || cursor_ >= int(entries_.size())) return {};
    const custom_modes::Entry& e = entries_[size_t(cursor_)];
    std::string line;
    if (e.mode) line = e.mode->description;
    if (e.mode && !e.warnings.empty() && line.empty()) line = std::format("Line {}: {}", e.warnings.front().line, e.warnings.front().text);
    if (!e.mode && e.errors.size() > 1) line = std::format("Line {}: {}", e.errors[1].line, e.errors[1].text);
    return Drawable(line);
  }

  // While a custom mode plays: its title card as each round begins, then a tag at the bottom. In Ironman each mode's
  // round is a new round, so each mode's name fades in over play as it begins.
  void DrawPlaying(ImGuiIO& io) {
    const std::optional<custom_modes::Current> current = custom_modes::Active();
    if (!current || current->round == 0) {
      card_round_ = 0;
      return;
    }
    const double now = Seconds();
    if (current->round != card_round_) {
      card_round_ = current->round;
      card_start_ = now;
    }
    if (!custom_modes::Ticking()) return;  // the menus, or the pause menu
    const float u = std::min(io.DisplaySize.x, io.DisplaySize.y * 16.0f / 9.0f) * 9.0f / 16.0f / 100.0f;
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    const rules::Mode& m = current->mode;
    const double t = now - card_start_;
    if (current->ironman) {
      const size_t leg = std::min(ironman::Leg(), ironman::kLastLeg);
      rules::Mode shown = m;
      shown.name = BaseName(ironman::kLegs[leg]);
      shown.rules = rules::Rules{};
      shown.rules.base = ironman::kLegs[leg];
      const std::string of = std::format("{}  {} of {}", m.name, leg + 1, ironman::kLegs.size());
      DrawBombRings(draw, io, u);
      if (t < kCardIn + kCardHold + kCardOut) {
        DrawCard(draw, io, u, shown, current->replay, t, of, leg > 0);
        return;
      }
      custom_modes::Current tag = *current;
      tag.mode.name = std::format("{}  {}", of, shown.name);
      DrawTag(draw, io, u, tag);
      return;
    }
    DrawBombRings(draw, io, u);
    if (t < kCardIn + kCardHold + kCardOut) {
      DrawCard(draw, io, u, m, current->replay, t);
      return;
    }
    DrawTag(draw, io, u, *current);
  }

  // The bombs where the HUD shows none (custom_mode_rules.h HudShowsBombs): the game's bomb rings, under the multiplier.
  void DrawBombRings(ImDrawList* draw, ImGuiIO& io, float u) {
    const int bombs = custom_modes::HudBombs();
    if (bombs <= 0) return;
    const float ch = std::min(io.DisplaySize.x, io.DisplaySize.y * 16.0f / 9.0f) * 9.0f / 16.0f;
    const float top = (io.DisplaySize.y - ch) * 0.5f;
    const float r = u * 1.45f, gap = u * 4.2f;
    const float y = top + u * 16.0f;
    float x = io.DisplaySize.x * 0.5f - gap * float(bombs - 1) * 0.5f;
    for (int i = 0; i < bombs; ++i, x += gap) {
      draw->AddCircle(ImVec2(x, y), r * 1.6f, Theme(0.0, 0.18f), 24, u * 0.9f);  // glow
      draw->AddCircle(ImVec2(x, y), r, Theme(), 24, std::max(1.5f, u * 0.28f));
      draw->AddCircleFilled(ImVec2(x, y), r * 0.3f, Theme(), 12);
    }
  }

  // `sub`, when given, is written under the name in place of the base mode and author.
  void DrawCard(ImDrawList* draw, ImGuiIO& io, float u, const rules::Mode& m, bool replay, double t,
                const std::string& sub_text = {}, bool calm = false) {
    const float in = float(std::clamp(t / kCardIn, 0.0, 1.0));
    const float out = float(std::clamp((t - kCardIn - kCardHold) / kCardOut, 0.0, 1.0));
    const float ease_in = 1.0f - (1.0f - in) * (1.0f - in);
    const float alpha = ease_in * (1.0f - out);
    const float cy = io.DisplaySize.y * (0.30f - 0.22f * out * out);  // above the ship as it spawns
    const float size = u * 9.0f * (1.25f - 0.25f * ease_in) * (1.0f - 0.5f * out);
    // A band across the screen, a flash as it lands. `calm` (a mode change in the middle of Ironman's play): a lighter
    // band and no flash, so the enemies spawning under it stay in sight.
    const float band = size * 2.6f;
    draw->AddRectFilled(ImVec2(0, cy - band * 0.5f), ImVec2(io.DisplaySize.x, cy + band * 0.5f),
                        Rgba(0.01f, 0.01f, 0.04f, (calm ? 0.3f : 0.72f) * alpha));
    draw->AddLine(ImVec2(0, cy - band * 0.5f), ImVec2(io.DisplaySize.x, cy - band * 0.5f), Theme(0.0, alpha), u * 0.3f);
    draw->AddLine(ImVec2(0, cy + band * 0.5f), ImVec2(io.DisplaySize.x, cy + band * 0.5f), Theme(0.3, alpha), u * 0.3f);
    const float flash = float(std::max(0.0, 1.0 - t / (kCardIn * 2.0)));
    if (flash > 0 && !calm) draw->AddRectFilled(ImVec2(0, 0), io.DisplaySize, Rgba(1, 1, 1, 0.18f * flash));
    const std::string& name = m.name;  // small capitals, as the game writes its own headings
    const float w = line_font::GameWidth(name, size);
    const ImVec2 at((io.DisplaySize.x - w) * 0.5f, cy - size * 0.75f);
    line_font::GameText(draw, ImVec2(at.x, at.y), size, name, Theme(0.0, alpha * 0.25f), std::max(2.0f, size * 0.11f));
    line_font::GameText(draw, at, size, name, Theme(0.0, alpha), std::max(1.5f, size * 0.07f));
    const float sub = size * 0.28f;
    std::string by = std::string(replay ? "Replay  " : "") + (sub_text.empty() ? BaseName(m.rules.base) : sub_text);
    if (!m.author.empty() && sub_text.empty()) by += "  by " + m.author;
    line_font::GameText(draw, ImVec2((io.DisplaySize.x - line_font::GameWidth(by, sub)) * 0.5f, cy + size * 0.45f), sub, by,
                    Rgba(1, 1, 1, 0.85f * alpha), std::max(1.0f, sub * 0.07f));
    // The rules flash in one by one.
    const auto chips = rules::Chips(m.rules);
    const float chip = size * 0.24f;
    float total = 0;
    for (const auto& c : chips) total += line_font::GameWidth(c, chip) + chip * 1.1f + u;
    float x = (io.DisplaySize.x - total) * 0.5f;
    for (size_t i = 0; i < chips.size(); ++i) {
      const double shown = t - kCardIn - 0.18 * double(i);
      if (shown < 0) break;
      const float pop = float(std::max(0.0, 1.0 - shown / 0.25));
      x += DrawChip(draw, ImVec2(x, cy + size * 0.95f), chip, chips[i], Theme(double(i) * 0.2, alpha), 0.15f + 0.6f * pop) + u;
    }
  }

  void DrawTag(ImDrawList* draw, ImGuiIO& io, float u, const custom_modes::Current& c) {
    std::string text = c.mode.name;
    if (c.replay) text = "Replay  " + text;
    if (c.mode.rules.score == rules::Score::kTime) {
      text += "   " + rules::TimeText(uint64_t(std::floor(c.elapsed * 100.0)));
    } else if (c.mode.rules.time_limit) {
      text += "   " + Clock2(float(std::max(0.0, double(*c.mode.rules.time_limit) - c.elapsed)) + 0.49f);
    }
    const float size = u * 2.2f;
    const float w = line_font::GameWidth(text, size);
    const ImVec2 at((io.DisplaySize.x - w) * 0.5f, io.DisplaySize.y - u * 5.0f);
    draw->AddRectFilled(ImVec2(at.x - u * 1.5f, at.y - u), ImVec2(at.x + w + u * 1.5f, at.y + size + u),
                        Rgba(0.02f, 0.03f, 0.08f, 0.8f), u * 0.8f);
    draw->AddRect(ImVec2(at.x - u * 1.5f, at.y - u), ImVec2(at.x + w + u * 1.5f, at.y + size + u), Theme(0.0, 0.85f),
                  u * 0.8f, 0, 1.5f);
    line_font::GameText(draw, at, size, text, Theme(), std::max(1.0f, size * 0.07f));
  }

  std::vector<custom_modes::Entry> entries_;
  std::optional<mode_builder::Screen> builder_;
  std::vector<bool> own_;  // each entry: a file the builder made (it can be edited, not just copied)
  int cursor_ = 0;
  int first_ = 0;
  int pending_select_ = -1;   // on the game's screen: put its selection here once
  int board_selected_ = -1;   // the screen's selection, as last seen
  std::string board_message_;
  double message_until_ = 0;
  std::string message_;
  uint32_t card_round_ = 0;
  double card_start_ = 0;
};

}  // namespace

void Open() {
  if (replays_board::Enabled()) {  // the game's screen, which reads the pad itself
    replays_board::Open(Owner::kModes);
    std::lock_guard lock(g_mutex);
    g_actions.clear();
    g_opened = true;
    return;
  }
  std::lock_guard lock(g_mutex);
  g_input.SetOpen(true);
  g_actions.clear();
  g_opened = true;
}

bool IsOpen() {
  std::lock_guard lock(g_mutex);
  return g_input.open();
}

void CreateCustomModesMenu(rex::ui::ImGuiDrawer* drawer) {
  new CustomModesMenu(drawer);  // retained by the drawer for the session
}

void FilterPad(uint8_t* base, uint32_t user, uint32_t state) {
  if (state == 0) return;
  std::lock_guard lock(g_mutex);
  const uint32_t pad = state + kGamepadOffset;
  if (g_typing) {  // every key is a letter: the game and the list see nothing
    std::memset(base + pad, 0, kGamepadSize);
    return;
  }
  if (!g_input.HidesInput()) return;
  const replays_menu::Pad read{LoadBE16(base, pad), int16_t(LoadBE16(base, pad + 6)), int16_t(LoadBE16(base, pad + 10)),
                               int16_t(LoadBE16(base, pad + 4)), int16_t(LoadBE16(base, pad + 8))};
  const ListInput::Verdict verdict = g_input.Poll(user, read);
  if (verdict.action != Action::kNone) g_actions.push_back(verdict.action);
  if (verdict.hide) std::memset(base + pad, 0, kGamepadSize);
}

}  // namespace gw2::custom_modes_menu
