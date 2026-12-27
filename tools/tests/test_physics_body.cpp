// The repair of a broken body (shared/runtime/physics_body.h; its list of failures is numbered there).
// From the repo root: clang++ -std=c++20 -I. tools/tests/test_physics_body.cpp -o <exe>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <limits>

#include "shared/runtime/physics_body.h"

using namespace nhl::physics;

namespace {
int failures = 0, checks = 0;
void Check(bool ok, const char* what) {
  ++checks;
  if (!ok) ++failures, std::printf("FAIL %s\n", what);
}
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN(), kInf = std::numeric_limits<float>::infinity();
State Healthy(float n) { return {{n, 1, -n, 7}, {80, n, 3, 7}, {n, 2, 1, 7}, {0, 0.6f, 0, 0.8f}}; }
bool Same(const void* a, const void* b, size_t n) { return !std::memcmp(a, b, n); }
}  // namespace

int main() {
  const int others[2] = {1, 2};
  {  // 1, 8
    State s[3] = {Healthy(5), Healthy(6), Healthy(7)}, was[3];
    s[0].position[3] = s[0].momentum[3] = s[0].spin[3] = kNaN;
    s[0].turn[1] = 3e-10f, s[0].turn[3] = 0;  // short, but the game can still divide by it
    s[1].position[0] = kNaN;                  // another state's fault is not this one's
    std::memcpy(was, s, sizeof s);
    Check(Repair(s, 0, others) == 0, "1/8 a healthy state is left alone");
    Check(Same(was, s, sizeof s), "1 not a bit changed");
  }
  for (const float bad : {kNaN, kInf, -kInf, 1e30f})  // 2, 4, 6, 9
    for (int field = 0; field < 4; ++field)
      for (int i = 0; i < 3; ++i) {
        State s[3] = {Healthy(5), Healthy(6), Healthy(7)};
        const State was = s[0], next = s[1];
        (field == 0 ? s[0].position : field == 1 ? s[0].momentum : field == 2 ? s[0].spin : s[0].turn)[i] = bad;
        Check(Repair(s, 0, others) == (1u << field), "2/9 it says what was broken");
        Check(!nhl::physics::Check(s[0]), "2/9 the state is whole");
        Check(s[0].momentum[0] == 0 && s[0].momentum[1] == 0 && s[0].spin[0] == 0 && s[0].spin[2] == 0, "6 at rest");
        const State& pose = field == 0 || field == 3 ? next : was;
        Check(Same(s[0].position, pose.position, 16) && Same(s[0].turn, pose.turn, 16), "4/7 the whole pose of one state");
        Check(Same(&s[1], &next, sizeof next), "1 the others are left alone");
      }
  {  // 3
    State s[3] = {Healthy(5), Healthy(6), Healthy(7)};
    for (float& v : s[0].turn) v = 0;
    Check(Repair(s, 0, others) == kTurn, "3 a turn of length zero");
    Check(s[0].turn[3] == 0.8f, "3 the turn of the next state");
  }
  {  // 4
    State s[3] = {Healthy(5), Healthy(6), Healthy(7)};
    s[0].position[0] = kNaN, s[1].turn[2] = kNaN;
    Repair(s, 0, others);
    Check(s[0].position[0] == 7 && s[0].turn[3] == 0.8f, "4 a broken state is passed over");
  }
  {  // 5
    State s[3] = {Healthy(5), Healthy(6), Healthy(7)};
    for (State& t : s) t.position[0] = kNaN;
    Repair(s, 0, others);
    Check(!nhl::physics::Check(s[0]) && s[0].turn[3] == 0.8f, "5 nothing broken left, its own turn kept");
    for (State& t : s) t.position[2] = t.turn[3] = kInf;
    Repair(s, 0, others);
    Check(!nhl::physics::Check(s[0]), "5 nothing broken left");
  }
  std::printf("%d checks, %d failed\n", checks, failures);
  return failures != 0;
}
