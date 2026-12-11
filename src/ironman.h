#pragma once

// Ironman (ironman_rules.h): the six modes as one game, a Master mode on its own board (custom_modes.h Masters).
//
// The game ends a round by asking for its end (sub_82034408) in the tick its timer runs out or its last ship is lost.
// In Ironman, before the last mode, that ask is kept from the game, and after that same tick the next mode's round is
// started the way the menus start one: the game never shows Game Over between modes. As the new round is set up, the
// score, multiplier and bombs carried are written into it. Everything here happens in game ticks, from the game's own
// state, so a replay of an Ironman run switches modes at the same ticks as the run did.
//
// One run counts once: nothing of a mode's end is kept (no replay, results, XP or score) until the last mode ends. A
// run quit from the pause menu counts for nothing.

#include <cstddef>
#include <cstdint>

#include <rex/ppc/context.h>

namespace gw2::ironman {

// An Ironman run is being played or watched (custom_modes.cpp turns it on with the mode).
void SetOn(bool on);
bool On();
// The mode being played, 0 to kLastLeg.
size_t Leg();
// Game seconds played in the modes before this one.
float EarlierTime();

// Hooks.
// The game asks for its round to end (reason 2: the timer or the last ship): true keeps the ask from the game.
bool HoldRoundEnd(uint8_t* base, uint32_t reason);
// The game ends its round for `reason` (2 as asked above; any other is a quit from the pause menu).
void OnRoundEnd(uint32_t reason);
// The game asks for a round to start: Ironman always starts with Deadline (Retry after a run included).
void BeforeStartRequest(uint8_t* base);
// After every game tick: a mode that ended in it is followed by the next.
void AfterSimTick(PPCContext& ctx, uint8_t* base);
// The round being set up is the next mode of a run, not a new run: replays and stats carry on through it.
bool Switching();
// After the round setup: carries the score, multiplier and bombs into the new mode.
void AfterRoundStart(uint8_t* base);
// The run's end, as run_stats sees it: a mode's end that isn't the run's is no end at all.
bool ModeEndIsRunEnd();
// Whether the run that ended counts (it wasn't quit).
bool RunCounts();

// Around the bomb input (sub_8204F288), which lets a player bomb only in a mode whose settings give bombs: in Ironman,
// opens it for King, Pacifism and Waves, so the bombs carried into them can be used. True: opened, so close it after.
bool OpenBombs(uint8_t* base);
void CloseBombs(uint8_t* base);

}  // namespace gw2::ironman
