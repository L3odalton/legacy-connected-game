// Player models, their ambient occlusion and their self shadows (see player_models.h).
//
// * Models: sub_8361FA70 fills a table at renderer + 340 once per frame, for each of 44
//   characters {mesh LOD, material LOD} (BE32 each). It writes {1, 2} for a skater on the ice
//   in play (the `_0` meshes, shader lod1) and {2, 3} in close-ups (`_2`, lod0). Other pairs:
//   {1, 1} and {0, 1} bench, {2, 6} scenes with their own lights (the goal celebration). Simple
//   turns {2, 3} and {2, 6} into {1, 2}, detailed {1, 2} into {2, 3}, so every pair drawn is one
//   the game draws itself; simple loses the red of the goal light on the players. A part has all three
//   meshes loaded before it is drawn at all (sub_83627870), so nothing has to be streamed in.
// * Passes: the render script runs both under `ifnot renderoptions is_in_gameplay`, the self
//   shadows first, then the ambient occlusion, one pair per view. sub_8273E498 executes `ifnot`;
//   the hook shows it another value for that one evaluation and puts the game's back.
// * Depth pre-pass: cut-ins (not play, not replays) draw the players' depth first (script variable
//   enable_z_prepass). Its shader and lod1 put the vertices in slightly different places, which
//   tears black holes into the players, so simple models leave it out. sub_8273E2B0 executes `if`.
// * Self shadows not drawn: `dispatchshadowbegin` is what clears each character's shadow map
//   index. Where the pass is skipped the hook clears them, or the close-up shader would read the
//   maps of the last close-up. Index -1 is the game's own "no map": a white texture.
//
// Written: that table, those indices, and the script value during one call. All three belong to
// the renderer and are set again every frame; nothing here is read by the simulation.
#include "shared/performance/player_models.h"

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include <rex/hook.h>
#include <rex/logging.h>

#include "generated/default/nhllegacy_init.h"
#include "shared/renderer/core/nhl_settings.h"

#ifdef __APPLE__
REX_EXTERN(__imp__sub_836372E8);
REX_EXTERN(__imp__sub_8361FA70);
REX_EXTERN(__imp__sub_8273E498);
REX_EXTERN(__imp__sub_8273E2B0);
REX_EXTERN(__imp__sub_8363C8D0);
#endif

namespace nhl::player_models {
namespace {

constexpr struct {
  int (*load)();
  const char* env;  // overrides the saved choice (rigs)
} kItems[kItemCount] = {{nhl::LoadPlayerModels, "NHL_PLAYER_MODELS"},
                        {nhl::LoadPlayerSsao, "NHL_PLAYER_SSAO"},
                        {nhl::LoadPlayerSelfShadows, "NHL_PLAYER_SELF_SHADOWS"}};

std::atomic<int> g_values[kItemCount] = {-1, -1, -1};  // -1 until read

}  // namespace

int Get(Item item) {
  int v = g_values[item].load(std::memory_order_relaxed);
  if (v < 0) {
    const char* env = std::getenv(kItems[item].env);
    v = env && *env ? std::atoi(env) : kItems[item].load();
    if (v < 0 || v > 2) v = 0;
    g_values[item].store(v, std::memory_order_relaxed);
  }
  return v;
}

void Set(Item item, int value) {
  g_values[item].store(value < 0 || value > 2 ? 0 : value, std::memory_order_relaxed);
}

}  // namespace nhl::player_models

namespace {

using namespace nhl::player_models;

constexpr uint32_t kDirector = 0x83B6DD00;     // u32: camera director, its scene flags from +500
constexpr uint32_t kGameData = 0x83BFE99C;     // u32: gd; [gd + 24] + 28 = game mode
constexpr uint32_t kCreationZone = 15;
constexpr uint32_t kCharacters = 44;
constexpr uint32_t kShadowSlots = 46;

// The frame being drawn. Render thread only: the hooks below run one after the other in
// sub_8361CAE8, which draws a frame.
struct Frame {
  uint32_t renderer = 0;
  bool creation_zone = false;  // nothing is switched there
  uint32_t scene = 0;        // director bytes +500..+508, one bit each
  uint32_t mesh[3] = {};     // characters by mesh LOD, after the switch
  uint32_t lit = 0;          // of them {2, 6}
  uint32_t changed = 0;      // entries the switch changed
  uint32_t checks = 0;       // `ifnot is_in_gameplay` seen: even = self shadows, odd = SSAO
  bool shadows = false, ssao = false, prepass = false;  // the passes ran
};
Frame g_frame;

// One line when the scene, or what is drawn in it, changes. On when a setting is not the
// original, and with NHL_PLAYER_MODELS_LOG=1 (the original for comparison).
void LogChange(const Frame& f) {
  static const bool wanted = [] {
    const char* v = std::getenv("NHL_PLAYER_MODELS_LOG");
    return v && *v && *v != '0';
  }();
  const int models = Get(kModels), ssao = Get(kAmbientOcclusion), shadows = Get(kSelfShadows);
  if (!f.renderer || (!wanted && !models && !ssao && !shadows)) return;
  // Counts change with every line change on the bench: the kinds present decide.
  const uint32_t key = f.scene | (f.mesh[0] ? 1u << 9 : 0) | (f.mesh[1] ? 1u << 10 : 0) |
                       (f.mesh[2] ? 1u << 11 : 0) | (f.lit ? 1u << 12 : 0) | (f.changed ? 1u << 13 : 0) |
                       (f.shadows ? 1u << 14 : 0) | (f.ssao ? 1u << 15 : 0) |
                       (f.prepass ? 1u << 22 : 0) | uint32_t(models) << 16 |
                       uint32_t(ssao) << 18 | uint32_t(shadows) << 20;
  static uint32_t last = ~0u;
  if (key == last) return;
  last = key;
  REXLOG_INFO("[player-models] {} flags=0x{:03X} meshes _3={} _0={} _2={} (lit {}) switched={} ssao={} "
              "self-shadows={} depth-first={} set={}/{}/{}",
              f.scene & 2 ? "play" : "scene", f.scene, f.mesh[0], f.mesh[1], f.mesh[2], f.lit, f.changed,
              f.ssao ? "on" : "off", f.shadows ? "on" : "off", f.prepass ? "on" : "off", models, ssao, shadows);
}

// The game's "no shadow map" for every character, as dispatchshadowbegin sets it.
void ClearShadowSlots(uint8_t* base) {
  if (!g_frame.renderer) return;
  const uint32_t shadows = REX_LOAD_U32(g_frame.renderer + 352);
  if (!shadows) return;
  for (uint32_t i = 0; i < kShadowSlots; ++i) REX_STORE_U32(shadows + 64 + 4 * i, 0xFFFFFFFFu);
}

bool InCreationZone(uint8_t* base) {
  const uint32_t gd = REX_LOAD_U32(kGameData);
  const uint32_t mode = gd ? REX_LOAD_U32(gd + 24) : 0;
  return mode && REX_LOAD_U32(mode + 28) == kCreationZone;
}

// Address of the value a script condition tests, 0 when its variable is not `wanted` (r4 script,
// r5 command: entry [r5 + 16] of the table at [r4 + 152], the variable at +12 of that, its name
// at +36 and the value's address at +76).
template <size_t N>
uint32_t ConditionValue(PPCContext& ctx, uint8_t* base, const char (&wanted)[N]) {
  const uint32_t entry = REX_LOAD_U32(REX_LOAD_U32(ctx.r4.u32 + 152) + 4 * REX_LOAD_U32(ctx.r5.u32 + 16));
  const uint32_t variable = entry ? REX_LOAD_U32(entry + 12) : 0;
  const uint32_t name = variable ? REX_LOAD_U32(variable + 36) : 0;
  if (!name) return 0;
  for (uint32_t i = 0; i < N; ++i) {
    if (REX_LOAD_U8(name + i) != uint8_t(wanted[i])) return 0;
  }
  return REX_LOAD_U32(variable + 76);
}

}  // namespace

// The renderer's update before a frame's script runs (r3 renderer): the start of a frame here.
REX_HOOK_RAW(sub_836372E8) {
  LogChange(g_frame);
  g_frame = Frame{};
  g_frame.renderer = ctx.r3.u32;
  if (const uint32_t director = REX_LOAD_U32(kDirector)) {
    for (uint32_t i = 0; i < 9; ++i) {
      if (REX_LOAD_U8(director + 500 + i)) g_frame.scene |= 1u << i;
    }
  }
  g_frame.creation_zone = InCreationZone(base);
  __imp__sub_836372E8(ctx, base);
}

// Fills the table of LODs (r3 table, r4 the scene's lights), called by the function above. The
// switch works on a copy on the guest stack, so nobody ever sees an entry change twice in a frame.
REX_HOOK_RAW(sub_8361FA70) {
  // A fight draws with a shader pass of its own (`fight_opaque`), made for the close-up models.
  const bool fight = g_frame.scene & (1u << 4);
  const int models = g_frame.creation_zone || fight ? int(kOriginal) : Get(kModels);
  const uint32_t table = ctx.r3.u32;
  uint32_t filled = table;
  if (models == kOriginal) {
    __imp__sub_8361FA70(ctx, base);
  } else {
    PPCContext call = ctx;
    call.r1.u64 = (ctx.r1.u32 - 0x200) & ~0xFu;
    REX_STORE_U32(call.r1.u32, ctx.r1.u32);
    filled = call.r1.u32 + 0x20;
    // The original leaves the table alone when no character manager is up.
    for (uint32_t i = 0; i < kCharacters; ++i) REX_STORE_U64(filled + 8 * i, REX_LOAD_U64(table + 8 * i));
    call.r3.u64 = filled;
    __imp__sub_8361FA70(call, base);
  }
  constexpr uint64_t kPlay = (uint64_t(1) << 32) | 2, kCloseUp = (uint64_t(2) << 32) | 3,
                     kCloseUpLit = (uint64_t(2) << 32) | 6;
  for (uint32_t i = 0; i < kCharacters; ++i) {
    uint64_t lod = REX_LOAD_U64(filled + 8 * i);
    if (models == kSimple && (lod == kCloseUp || lod == kCloseUpLit)) {
      lod = kPlay;
      ++g_frame.changed;
    } else if (models == kDetailed && lod == kPlay) {
      lod = kCloseUp;
      ++g_frame.changed;
    }
    if (filled != table) REX_STORE_U64(table + 8 * i, lod);
    const uint32_t mesh = uint32_t(lod >> 32);
    if (mesh < 3) ++g_frame.mesh[mesh];
    if (uint32_t(lod) == 6) ++g_frame.lit;
  }
}

// Render script command `if`.
REX_HOOK_RAW(sub_8273E2B0) {
  const uint32_t value = ConditionValue(ctx, base, "enable_z_prepass");
  const uint8_t stock = value ? REX_LOAD_U8(value) : 0;
  if (!stock) {
    __imp__sub_8273E2B0(ctx, base);
    return;
  }
  // NHL_PLAYER_DEPTH_FIRST=0: never, for measuring what it costs.
  static const bool never = [] {
    const char* v = std::getenv("NHL_PLAYER_DEPTH_FIRST");
    return v && *v == '0';
  }();
  g_frame.prepass = !never && !(g_frame.changed && Get(kModels) == kSimple);
  if (g_frame.prepass) {
    __imp__sub_8273E2B0(ctx, base);
    return;
  }
  REX_STORE_U8(value, 0);
  __imp__sub_8273E2B0(ctx, base);
  REX_STORE_U8(value, stock);
}

// Render script command `ifnot`.
REX_HOOK_RAW(sub_8273E498) {
  const uint32_t value = ConditionValue(ctx, base, "is_in_gameplay");
  if (!value) {
    __imp__sub_8273E498(ctx, base);
    return;
  }
  const bool is_shadows = g_frame.checks++ % 2 == 0;
  const uint8_t stock = REX_LOAD_U8(value);
  uint8_t shown = stock;
  if (!g_frame.creation_zone) {
    const int set = Get(is_shadows ? kSelfShadows : kAmbientOcclusion);
    if (set != kPassOriginal) shown = set == kPassOff ? 1 : 0;
  }
  (is_shadows ? g_frame.shadows : g_frame.ssao) = shown == 0;
  if (is_shadows && shown != 0 && (Get(kModels) == kDetailed || Get(kSelfShadows) == kPassOff))
    ClearShadowSlots(base);
  if (shown == stock) {
    __imp__sub_8273E498(ctx, base);
    return;
  }
  REX_STORE_U8(value, shown);
  __imp__sub_8273E498(ctx, base);
  REX_STORE_U8(value, stock);
}

// `dispatchshadowbegin`: only inside the first check of a pair. Anything else means the
// script is not the one this was written for, and the two passes are being mixed up.
REX_HOOK_RAW(sub_8363C8D0) {
  if (g_frame.checks % 2 != 1) {
    static bool said = false;
    if (!said) {
      said = true;
      REXLOG_WARN("[player-models] self shadows drawn after {} checks: render script not as expected",
                  g_frame.checks);
    }
  }
  __imp__sub_8363C8D0(ctx, base);
}
