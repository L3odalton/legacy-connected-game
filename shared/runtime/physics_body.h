#pragma once
// A rigid body of the collision engine and what makes it unusable. A body keeps three states (now, next and one to
// spare), each a position, a momentum, a spin (angular momentum) and a turn (quaternion).
//
// What can go wrong, by number (tools/tests/test_physics_body.cpp):
//  1 a healthy body is changed in any bit: the games that never had the fault would play differently
//  2 a position that is not a number stays: nothing is "too far apart" from it any more
//  3 a turn of length zero passes for healthy: the game divides by its length
//  4 the pose comes from a state that is broken itself, or half from one state and half from another
//  5 no state is healthy: still no broken value may be left
//  6 the speed that broke the pose stays and breaks it again
//  7 the pose is thrown away though only the speed was broken: the player jumps back
//  8 the fourth value of a position, a momentum or a spin is judged: the game never sets it to anything
//  9 a number that is finite but whose square is not passes

#include <cmath>
#include <cstdint>

namespace nhl::physics {

struct State {
  float position[4], momentum[4], spin[4], turn[4];
};

enum Broken : uint32_t { kPosition = 1, kMomentum = 2, kSpin = 4, kTurn = 8 };

// The rink is 61 m long and the fastest thing on it a puck; not a limit play can reach.
constexpr float kMost = 1e7f;
constexpr float kLeastLength = 1.2e-38f;  // squared; below it the game's square is 0

inline bool Sane(float v) { return std::fabs(v) <= kMost; }  // false for not-a-number
inline bool SaneVector(const float* v) { return Sane(v[0]) && Sane(v[1]) && Sane(v[2]); }
inline bool SaneTurn(const float* v) {
  return SaneVector(v) && Sane(v[3]) && v[0] * v[0] + v[1] * v[1] + v[2] * v[2] + v[3] * v[3] >= kLeastLength;
}

inline uint32_t Check(const State& s) {
  return (SaneVector(s.position) ? 0 : kPosition) | (SaneVector(s.momentum) ? 0 : kMomentum) |
         (SaneVector(s.spin) ? 0 : kSpin) | (SaneTurn(s.turn) ? 0 : kTurn);
}

// Makes state `at` usable: at rest, in its own pose if that is whole, else in the first whole one of `others`.
// Answers what was broken; 0: nothing was touched.
inline uint32_t Repair(State (&states)[3], int at, const int (&others)[2]) {
  State& s = states[at];
  const uint32_t broken = Check(s);
  if (!broken) return 0;
  const auto copy = [](float* to, const float* from) { for (int i = 0; i < 4; ++i) to[i] = from[i]; };
  constexpr uint32_t kPose = kPosition | kTurn;
  if (broken & kPose) {
    const State* from = nullptr;
    for (const int o : others)
      if (!from && !(Check(states[o]) & kPose)) from = &states[o];
    static constexpr float kCentre[4] = {0, 0, 0, 0}, kUpright[4] = {0, 0, 0, 1};
    if (from) {
      copy(s.position, from->position);
      copy(s.turn, from->turn);
    } else {
      if (broken & kPosition) copy(s.position, kCentre);
      if (broken & kTurn) copy(s.turn, kUpright);
    }
  }
  for (int i = 0; i < 4; ++i) s.momentum[i] = s.spin[i] = 0;
  return broken;
}

}  // namespace nhl::physics
