#pragma once

// Watch replays and Custom modes as the game's own leaderboard screen (replays_board.cpp): the screen Leaderboards
// opens for a mode, with ten rows a page, a rank, a name and a score, opened from the main menu with our rows. The game
// draws it all, moves the selection, pages and takes Back to the main menu; the menu that opened it (its owner: the
// replays menu, or the custom modes menu) keeps the list and its actions, and publishes what the screen shows.

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <rex/ppc/context.h>

namespace gw2::replays_board {

struct Row {
  uint32_t rank = 0;
  int64_t score = 0;
  std::string name;  // in the name column; long names are drawn whole
  std::optional<std::string> score_text;  // in the score column in place of the score (a time, or nothing)

  bool operator==(const Row&) const = default;
};

// A prompt in the footer: the game's button glyph, or keys written out (`keys`), then what it does.
enum class Glyph { kA, kB, kX, kY, kUpDown, kRight, kLeftRight, kKeys };
struct Prompt {
  Glyph glyph = Glyph::kKeys;
  std::string keys;
  std::string label;

  bool operator==(const Prompt&) const = default;
};

struct View {
  std::string title;   // the screen's title
  std::string filter;  // after the title: "<title> - <filter>"
  std::vector<Row> rows;
  std::string empty;  // said when there are no rows
  std::vector<Prompt> prompts;
  int select = -1;  // put the cursor on this row (from the top) once, or -1

  bool operator==(const View&) const = default;
};

// A (kWatch), Y (kStar), X (kDelete), Left, Right, LB (kPrevious), RB (kNext), and the screen closing.
enum class Press { kWatch, kStar, kDelete, kLeft, kRight, kPrevious, kNext, kSwitch, kClosed };

// Which menu the screen shows.
enum class Owner { kReplays, kModes, kPilot };

// Whether the menus show as the game's screen (gw2_native_menus), rather than over the main menu.
bool Enabled();
// Opens the screen for `owner` from the main menu at the next game frame. Any thread.
void Open(Owner owner);
bool Showing();  // for anyone
bool Showing(Owner owner);
// The screen is `owner`'s, showing or about to (opening): what it should be publishing for.
bool Active(Owner owner);
// The row the screen has selected, from the top, while it shows.
int Selected();
// The rows and words the screen shows, published by its owner while it shows (cheap when unchanged); another's are
// ignored.
void Publish(Owner owner, View view);
// What was pressed on the screen for `owner` since the last call, each with the row (from the top) it was pressed on.
std::vector<std::pair<Press, int>> TakePresses(Owner owner);
// A replay started from row `row`: when it is over and the game goes back to the Single Player screen, the screen
// opens again in its place, on that row. Any thread.
void ReturnAfterReplay(int row);
bool ReturnPending();

// From the hooks: every game frame (the pad poll); a screen switch (sub_8208FFF0), before the game's; the game's text
// by number (live_fix.cpp), our words while the screen shows; the gamercard button on a row (live_fix.cpp), true when
// the row was ours; the pad as the game read it (live_fix.cpp).
void EachFrame(PPCContext& ctx, uint8_t* base);
void BeforeScreenSwitch(PPCContext& ctx, uint8_t* base);
std::optional<uint32_t> Text(uint8_t* base, uint32_t id);
bool Watch(uint64_t xuid);
void FilterPad(uint8_t* base, uint32_t user, uint32_t state);

}  // namespace gw2::replays_board
