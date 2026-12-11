// Ironman tests: the order of its modes, the bombs it carries, and the reward thresholds it moves past a carried score.
// Pure; no game.

#include <cstdio>

#include "ironman_rules.h"

using namespace gw2::ironman;

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                 \
  do {                                                              \
    ++g_checks;                                                     \
    if (!(cond)) {                                                  \
      ++g_failures;                                                 \
      std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
    }                                                               \
  } while (0)

}  // namespace

int main() {
  // Deadline, King, Evolved, Pacifism, Waves, Sequence: every game mode once.
  CHECK(kLegs[0] == 0 && kLegs[1] == 5 && kLegs[2] == 1 && kLegs[3] == 4 && kLegs[4] == 3 && kLegs[5] == 2);
  unsigned seen = 0;
  for (const uint32_t mode : kLegs) seen |= 1u << mode;
  CHECK(seen == 0x3f);
  CHECK(kLastLeg == 5);
  for (size_t leg = 0; leg < kLastLeg; ++leg) CHECK(NextMode(leg) == kLegs[leg + 1]);
  CHECK(!NextMode(kLastLeg));
  CHECK(!NextMode(kLastLeg + 1));

  // Bombs: a mode's own and the ones carried, never past nine.
  CHECK(CarriedBombs(0, 0) == 0);
  CHECK(CarriedBombs(0, 4) == 4);   // into Pacifism, which has none of its own
  CHECK(CarriedBombs(3, 2) == 5);   // into Evolved
  CHECK(CarriedBombs(3, 6) == 9);
  CHECK(CarriedBombs(3, 9) == 9);
  CHECK(CarriedBombs(9, 9) == 9);
  CHECK(CarriedBombs(0, 4'000'000'000u) == 9);  // no overflow from a nonsense count

  // Thresholds move past the carried score by tens, as the game moves them.
  CHECK(RaisedThreshold(100'000, 0) == 100'000);
  CHECK(RaisedThreshold(100'000, 99'999) == 100'000);
  CHECK(RaisedThreshold(100'000, 100'000) == 1'000'000);  // reached is passed: the game gives it at >=
  CHECK(RaisedThreshold(100'000, 2'500'000) == 10'000'000);
  CHECK(RaisedThreshold(75'000, 18'600'000) == 75'000'000);
  CHECK(RaisedThreshold(0, 5'000'000) == 0);  // a mode that gives none stays so
  // A score near the top of the range ends the loop instead of overflowing.
  CHECK(RaisedThreshold(100'000, UINT64_MAX) > UINT64_MAX / 10);

  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
