// The arithmetic of season_year.cpp, without the game: tools/tests/test_season_count.ps1.
#pragma once

#include <algorithm>
#include <cstdint>
#include <iterator>

namespace nhl::season {

// Days from 1900-01-01 (the game's day numbers) to a date; month and day from 0.
constexpr int32_t DayNumber(int32_t year, int32_t month0, int32_t day0) {
  // days_from_civil (Howard Hinnant), 1900-01-01 = 0.
  const int32_t m = month0 + 1, d = day0 + 1;
  const int32_t y = year - (m <= 2);
  const int32_t era = (y >= 0 ? y : y - 399) / 400;
  const int32_t yoe = y - era * 400;
  const int32_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const int32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 693901;  // 693901: 1900-01-01 is day 0
}

constexpr int32_t YearOf(int32_t day) {
  const int32_t z = day + 693901, era = z / 146097, doe = z - era * 146097;
  const int32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  return yoe + era * 400 + (doy >= 306);
}

// The first autumn of the season a league's date lies in. The game counts the next season from October 2 on
// (sub_82B3D030), with a preseason from September 13 (sub_82B1BBD0, day 22). A new league begins in September with its
// season already counted, so between July and that day the date alone does not tell; the phase does: 1 and 2 are the
// new season's, the old one has 5 and later since June.
constexpr int32_t AutumnOf(int32_t today, int32_t phase) {
  const int32_t year = YearOf(today);
  if (today >= DayNumber(year, 9, 1)) return year;
  return today >= DayNumber(year, 6, 0) && (phase == 1 || phase == 2) ? year : year - 1;
}

// How many years a saved league's dates are ahead of its season on the game's count. A league cannot be behind it.
constexpr int32_t Offset(int32_t today, int32_t count, int32_t phase) { return std::max(AutumnOf(today, phase) - count, 0); }

// The year of a date the game makes. It mixes both kinds: its data's (2015 on, k years behind) and the year of a date it
// already has. The league's date tells them apart: nothing asks for a date more than a year back. 2015 itself is always the
// data's: without a league the game counts every age on 2015-09-15 (sub_829803E8), and a player's ratings follow his age
// (sub_82B0E070), so it has to come out the same whatever k an earlier career left. `today` is 0 without a league.
constexpr int32_t DateYear(int32_t year, int32_t k, int32_t today) {
  if (!k || year < 2010) return year;  // a birthday
  const int32_t now = std::max(2015 + k, today ? YearOf(today) : 0);
  return year <= 2015 || year < now - 1 ? year + k : year;
}

// The salary cap line of a year: its own, or the last one before it when the season file leaves the year out. Null
// before the first line. `caps` is sorted by year.
template <typename Caps>
auto CapOf(const Caps& caps, int32_t year) -> decltype(&*std::begin(caps)) {
  auto after = std::upper_bound(std::begin(caps), std::end(caps), year, [](int32_t y, const auto& c) { return y < c.year; });
  return after == std::begin(caps) ? nullptr : &*std::prev(after);
}

}  // namespace nhl::season
