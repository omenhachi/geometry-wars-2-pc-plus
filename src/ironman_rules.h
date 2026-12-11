#pragma once

// Ironman's rules, kept apart from the game so the tests can check them (tests/ironman_tests.cpp).
//
// Ironman is one game through six modes: Deadline, King, Evolved, Pacifism, Waves, then Sequence. When a mode would end
// (its timer, or its last ship), the next one starts at once, carrying the score, the multiplier and the bombs left.
// Each mode brings its own ships and bombs; the bombs carried are added to its own, up to the nine the HUD shows.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace gw2::ironman {

// The game modes in order (the game's mode ids: 0 Deadline, 1 Evolved, 2 Sequence, 3 Waves, 4 Pacifism, 5 King).
inline constexpr std::array<uint32_t, 6> kLegs = {0, 5, 1, 4, 3, 2};
inline constexpr size_t kLastLeg = kLegs.size() - 1;
inline constexpr uint32_t kMaxBombs = 9;

// The mode after leg `leg`, or none after the last.
constexpr std::optional<uint32_t> NextMode(size_t leg) {
  if (leg >= kLastLeg) return std::nullopt;
  return kLegs[leg + 1];
}

// A mode's own bombs and the ones carried in, up to nine.
constexpr uint32_t CarriedBombs(uint32_t own, uint32_t carried) {
  return std::min<uint32_t>(own + std::min(carried, kMaxBombs), kMaxBombs);
}

// The game gives an extra ship or bomb when the score reaches a threshold, then makes the threshold ten times bigger,
// one step a kill. A carried score starts above the mode's first thresholds, so they move on past it first: the next
// reward comes at the next threshold the run hasn't passed, not in a burst of kills.
constexpr uint64_t RaisedThreshold(uint64_t threshold, uint64_t score) {
  if (threshold == 0) return 0;  // a mode that gives none
  while (threshold <= score && threshold <= UINT64_MAX / 10) threshold *= 10;
  return threshold;
}

}  // namespace gw2::ironman
