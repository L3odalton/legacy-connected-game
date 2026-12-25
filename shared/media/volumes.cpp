// The volumes (see volumes.h).
//
// Game side: the profile's settings are bytes, the volumes 19..25 of them (0..10; a new profile has 8, the two
// music volumes 5).
// sub_82D8B4F0 reads the seven through their getters and applies them; it runs after a profile was
// loaded (sub_829F9780), after a change in the settings screen (sub_829FC5E8) and at changes of the
// game state. It is made to find the file's values: they are written with the game's own setter
// first, so the settings screen shows them and the profile keeps them.
//
// The period horn (sound variable 121) has no setting of its own, only the SFX volume over it: it is scaled here.

#include "shared/media/volumes.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "shared/renderer/core/nhl_settings.h"

namespace nhl::volumes {
namespace {

struct Entry {
  const char* key;
  const char* name;
  int fallback;
  int setting;  // index in the game's settings, -1: not one of them
};
constexpr Entry kEntries[kCount] = {
    {"volume_commentary", "Commentary", 8, 23},   {"volume_menu_music", "Menu Music", 5, 20},
    {"volume_arena_music", "Arena Music", 5, 19}, {"volume_sfx", "SFX", 8, 21},
    {"volume_crowd", "Crowd", 8, 22},             {"volume_announcer", "Arena Announcer", 8, 24},
    {"volume_goal_horn", "Goal Horn", 8, 25},     {"volume_period_horn", "Period Horn", kMax, -1},
    {"volume_goal_songs", "Goal Songs", 7, -1},   {"usermusic_gain", "Custom Music", 7, -1},
};

constexpr int kUnset = -1;
std::atomic<int> g_level[kCount];
std::atomic<bool> g_apply{false};  // Set() changed something the game has to take over

// Songs: 2 dB a step, 7 is +12 dB, 0 is silence. usermusic_gain is kept in dB, as the launcher
// always has: 0, 6, 12 and 18 are the levels 1, 4, 7 and 10.
constexpr int kSilence = -60;
int SongDb(int level) { return level <= 0 ? kSilence : 12 + 2 * (level - 7); }
int SongLevel(double db) {
  return db <= -30 ? 0 : std::clamp(int(std::lround((db - 12) / 2)) + 7, 1, kMax);
}
float SongGain(int level) { return level <= 0 ? 0.0f : std::pow(10.0f, SongDb(level) / 20.0f); }

void Load() {
  static std::once_flag once;
  std::call_once(once, [] {
    const auto file = nhl::LoadSettings();
    for (int v = 0; v < kCount; ++v) {
      int level = kUnset;
      if (v == kCustomMusic) {
        const auto it = file.find(kEntries[v].key);
        const char* env = std::getenv("NHL_USERMUSIC_GAIN");  // the launcher's, from before the key
        if (it != file.end() && !it->second.empty()) level = SongLevel(std::atof(it->second.c_str()));
        else if (env && *env) level = SongLevel(std::atof(env));
      } else {
        level = nhl::LoadInt(kEntries[v].key, kUnset, 0, kMax);
      }
      // Rigs: NHL_VOLUMES=<key>=<level>,... wins over the file.
      if (const char* env = std::getenv("NHL_VOLUMES")) {
        const std::string all = std::string(",") + env, key = std::string(",") + kEntries[v].key + "=";
        if (const size_t at = all.find(key); at != std::string::npos)
          level = std::clamp(std::atoi(all.c_str() + at + key.size()), 0, kMax);
      }
      g_level[v] = level;
    }
  });
}

}  // namespace

const char* Name(Volume v) { return kEntries[v].name; }

int Get(Volume v) {
  Load();
  const int level = g_level[v];
  return level == kUnset ? kEntries[v].fallback : level;
}

void Set(Volume v, int level, bool save) {
  Load();
  level = std::clamp(level, 0, kMax);
  if (g_level[v].exchange(level) != level) g_apply = true;
  if (save) nhl::SaveSetting(kEntries[v].key, std::to_string(v == kCustomMusic ? SongDb(level) : level));
}

bool SetByKey(const std::string& key, int level) {
  for (int v = 0; v < kCount; ++v) {
    if (key != kEntries[v].key) continue;
    Set(Volume(v), level, /*save=*/true);
    return true;
  }
  return false;
}

float GoalSongGain() { return SongGain(Get(kGoalSongs)); }
float CustomMusicGain() { return SongGain(Get(kCustomMusic)); }

}  // namespace nhl::volumes

namespace {
using namespace nhl::volumes;

constexpr uint32_t kSettingsPointer = 0x83B6DDC8;  // the settings object (sub_8289F730)
constexpr uint32_t kMixerPointer = 0x83BE4C0C;     // the "VolumeMixer" object (sub_82D8C9C0)
constexpr uint32_t kSettingBytes = 1972;
constexpr uint32_t kPeriodHornVariable = 121;

thread_local bool t_writing = false;  // the setter runs for us, not for the settings screen

int VolumeOf(uint32_t setting) {
  for (int v = 0; v < kCount; ++v) {
    if (kEntries[v].setting >= 0 && uint32_t(kEntries[v].setting) == setting) return v;
  }
  return -1;
}

float LoadFloat(uint8_t* base, uint32_t address) {
  PPCRegister r{};
  r.u32 = REX_LOAD_U32(address);
  return r.f32;
}

}  // namespace

REX_EXTERN(__imp__sub_829FE078);
REX_EXTERN(__imp__sub_82D8B4F0);
REX_EXTERN(__imp__sub_82D8B290);
REX_EXTERN(__imp__sub_82D81EB0);
REX_EXTERN(__imp__sub_82D81440);
REX_EXTERN(__imp__sub_82D8C9C0);

namespace {

// What the player had changed in the game before the file knew these keys goes to the file, so the
// launcher shows it. A value nobody changed does not.
void AdoptSettings(uint8_t* base) {
  const uint32_t settings = REX_LOAD_U32(kSettingsPointer);
  if (!settings) return;
  Load();
  std::map<std::string, std::string> changes;
  for (int v = 0; v < kCount; ++v) {
    if (kEntries[v].setting < 0 || g_level[v] != kUnset) continue;
    const int value = REX_LOAD_U8(settings + kSettingBytes + kEntries[v].setting);
    if (value > kMax || value == kEntries[v].fallback) continue;
    g_level[v] = value;
    changes[kEntries[v].key] = std::to_string(value);
    REXLOG_INFO("[volumes] {} is {} in the profile", kEntries[v].key, value);
  }
  if (!changes.empty()) nhl::SaveSettings(changes);  // one write for all of them
}

// The file's values into the game's settings: sub_829FE078(settings, index, value, keep).
void WriteSettings(PPCContext& ctx, uint8_t* base) {
  const uint32_t settings = REX_LOAD_U32(kSettingsPointer);
  if (!settings) return;
  Load();
  for (int v = 0; v < kCount; ++v) {
    const int index = kEntries[v].setting, level = g_level[v];
    if (index < 0 || level == kUnset || REX_LOAD_U8(settings + kSettingBytes + index) == level) continue;
    rex::CallFrame call(ctx);  // gives the float mode back, which the game compares with its own copy
    call.ctx.r3.u64 = settings;
    call.ctx.r4.u64 = uint32_t(index);
    call.ctx.r5.u64 = uint32_t(level);
    call.ctx.r6.u64 = 1;
    t_writing = true;
    __imp__sub_829FE078(call.ctx, base);
    t_writing = false;
  }
}

// The period horn's tuned level (sub_82D81EB0), scaled, through the setter that clamps and stores.
void ApplyPeriodHorn(PPCContext& ctx, uint8_t* base, uint32_t mixer) {
  Load();
  const int level = g_level[kPeriodHorn];
  if (level == kUnset) return;
  rex::CallFrame call(ctx);
  call.ctx.r3.u64 = kPeriodHornVariable;
  __imp__sub_82D81EB0(call.ctx, base);
  const int tuned = call.ctx.r3.s32;
  call.ctx.r3.u64 = mixer;
  call.ctx.r4.u64 = kPeriodHornVariable;
  call.ctx.r5.s64 = tuned * level / kMax;
  __imp__sub_82D81440(call.ctx, base);
}

}  // namespace

// The settings' setter (r3 settings, r4 index, r5 value, r6 also in the profile). A volume the
// player changes in the game's own screen goes to the file.
extern "C" REX_FUNC(sub_829FE078) {
  const int volume = t_writing || !(ctx.r6.u32 & 0xFF) ? -1 : VolumeOf(ctx.r4.u32);
  const int value = static_cast<int8_t>(ctx.r5.u32);
  const bool changed = volume >= 0 && value >= 0 && value <= kMax &&
                       REX_LOAD_U8(ctx.r3.u32 + kSettingBytes + ctx.r4.u32) != value;
  __imp__sub_829FE078(ctx, base);
  if (!changed) return;
  Set(Volume(volume), value, /*save=*/true);
  REXLOG_INFO("[volumes] {} set to {} in the game", kEntries[volume].key, value);
}

// Applies the seven (r3 = the volume object).
extern "C" REX_FUNC(sub_82D8B4F0) {
  const uint32_t mixer = ctx.r3.u32;
  g_apply = false;
  AdoptSettings(base);
  WriteSettings(ctx, base);
  __imp__sub_82D8B4F0(ctx, base);
  ApplyPeriodHorn(ctx, base, mixer);
  // What the game now holds, read back: factors, and the horns' values of 32767.
  REXLOG_INFO(
      "[volumes] applied: commentary {:.2f} menu {:.2f} arena {:.2f} sfx {:.2f} crowd {:.2f} announcer {:.2f} "
      "goal horn {:.2f} ({}) period horn {}; goal songs {:.2f} custom music {:.2f}",
      LoadFloat(base, mixer), LoadFloat(base, mixer + 1448), LoadFloat(base, mixer + 4 * 307),
      LoadFloat(base, mixer + 1452), LoadFloat(base, mixer + 1460), LoadFloat(base, mixer + 8),
      LoadFloat(base, mixer + 1456), REX_LOAD_U32(mixer + 4 * (10 + 120)),
      REX_LOAD_U32(mixer + 4 * (10 + kPeriodHornVariable)), GoalSongGain(), CustomMusicGain());
}

// Sets every sound variable to its tuned value.
extern "C" REX_FUNC(sub_82D8B290) {
  const uint32_t mixer = ctx.r3.u32;
  __imp__sub_82D8B290(ctx, base);
  ApplyPeriodHorn(ctx, base, mixer);
}

namespace nhl::volumes {

void Pump(PPCContext& ctx, uint8_t* base) {
  if (!g_apply.load(std::memory_order_relaxed)) return;
  if (!REX_LOAD_U32(kMixerPointer)) return;  // no sound yet: the game applies them itself
  rex::CallFrame call(ctx);
  sub_82D8C9C0(call.ctx, base);
}

}  // namespace nhl::volumes
