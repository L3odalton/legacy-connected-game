// Which season a saved league plays in and which cap line it gets (online/client/gm-connected/season_count.h).
// test_season_count.ps1
//
// Ways it can fail, listed before it was written (AGENTS.md):
//   1  a career of k = 11 saved from January to June gets k = 12: the date's year is one ahead of the count
//   2  the same from July until the count turns (October 1 is the old season's last day, October 2 the new one's first)
//   3  a new league in September, its season already counted, gets one year too few
//   4  with a preseason the count turns on September 13: the same day belongs to either season
//   5  the answer changes over a league's life, or with its later seasons
//   6  a league of the game's own season gets an offset, also a career that begins before the first season (count 2014)
//   7  a year the season file leaves out moves every later year's cap; a year before or after the lines
//   8  an age made without a league depends on k: two copies of an online match would rate a player differently
#include "online/client/gm-connected/season_count.h"

#include <cstdio>
#include <vector>

using namespace nhl::season;

static int g_failed = 0, g_checks = 0;
#define CHECK(x) (void(++g_checks), (x) ? void() : (std::printf("FAILED %d: %s\n", __LINE__, #x), void(++g_failed)))

int main() {
  CHECK(DayNumber(2015, 8, 10) == 42256);
  CHECK(DayNumber(2026, 8, 27) == 46291);
  for (int32_t day = DayNumber(2015, 0, 0); day < DayNumber(2060, 0, 0); ++day) {
    const int32_t y = YearOf(day);
    if (day < DayNumber(y, 0, 0) || day >= DayNumber(y + 1, 0, 0)) CHECK(!"the year of a day");
  }

  int wrong = 0;
  for (const int32_t k : {0, 1, 10, 11, 12, 20}) {
    for (int32_t count = 2015; count < 2040; ++count) {
      const int32_t real = count + k;
      const auto all = [&](int32_t from, int32_t to, int32_t phase) {
        for (int32_t day = from; day <= to; ++day)
          if (Offset(day, count, phase) != k && !wrong++)
            std::printf("FAILED: k %d, count %d, day %d, phase %d: %d\n", k, count, day, phase, Offset(day, count, phase));
      };
      all(DayNumber(real, 8, 12), DayNumber(real, 9, 1), 1);      // a new league, or the preseason
      all(DayNumber(real, 8, 12), DayNumber(real + 1, 1, 27), 2);  // the regular season
      all(DayNumber(real + 1, 1, 27), DayNumber(real + 1, 3, 11), 3);
      all(DayNumber(real + 1, 3, 11), DayNumber(real + 1, 5, 20), 4);
      for (const int32_t phase : {5, 6, 7, 8, 9}) all(DayNumber(real + 1, 5, 1), DayNumber(real + 1, 9, 0), phase);
    }
  }
  CHECK(wrong == 0);
  CHECK(Offset(DayNumber(2015, 4, 21), 2014, 5) == 0);  // a career that begins with the draft
  CHECK(Offset(DayNumber(2015, 9, 0), 2014, 5) == 0);
  CHECK(Offset(DayNumber(2026, 4, 21), 2014, 5) == 11);
  CHECK(Offset(DayNumber(2015, 0, 0), 2015, 2) == 0);  // never behind

  for (int32_t k = 0; k <= 30; ++k) {
    CHECK(DateYear(2015, k, 0) - k == 2015);  // the age without a league: the birth year moves by k as well
    CHECK(DateYear(1997, k, 0) == 1997);      // a birthday
    if (k < 2) continue;
    for (int32_t n = 0; n < 25; ++n) {  // a league's seasons: the data's years and the real ones
      const int32_t autumn = 2015 + k + n, day = DayNumber(autumn, 9, 10), spring = DayNumber(autumn + 1, 2, 10);
      if (n < k - 1) CHECK(DateYear(2015 + n, k, day) == autumn);
      CHECK(DateYear(autumn, k, day) == autumn);
      CHECK(DateYear(autumn, k, spring) == autumn);
      CHECK(DateYear(autumn + 1, k, spring) == autumn + 1);
    }
  }

  struct Cap { int32_t year, cap; };
  const std::vector<Cap> gap{{2026, 104}, {2028, 123}, {2029, 130}}, none;
  CHECK(!CapOf(none, 2026));
  CHECK(!CapOf(gap, 2025));
  CHECK(CapOf(gap, 2026)->cap == 104);
  CHECK(CapOf(gap, 2027)->cap == 104);
  CHECK(CapOf(gap, 2028)->cap == 123);
  CHECK(CapOf(gap, 2029)->cap == 130);
  CHECK(CapOf(gap, 2045)->cap == 130);

  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed != 0;
}
