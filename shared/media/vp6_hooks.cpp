// The movie player's VP6 decoder objects, with the decoding done on the host
// (shared/media/vp6_bridge.cpp; the recompiled decoder draws green blocks).
//
// The movie player's decode thread (sub_8277ABB8) has one decoder object for the colour stream
// (player +580) and one for the mask (player +576, chunks ALhd/AL0K/AL0F). They are two classes
// with the same steps:
//
//             set up         decode a picture   tear down
//   colour    sub_8278AD30   sub_8278AFD8       sub_8278AE10
//   alpha     sub_8278A978   sub_8278AB50       sub_8278AA58
//
// The originals decode a picture on job threads or, when the game was given no job system, right
// away: decode the chunk, ask the player for the picture to fill, copy the planes into it, mark it
// ready. The replacements below are that second path, with the chunk decoded by libavcodec. The
// player's own code handles both paths, so the job threads simply have nothing to do, and the
// guest decoder's buffers stay unused.
#include "generated/default/nhllegacy_init.h"

#include "shared/media/vp6_bridge.h"

#include <atomic>

#include <rex/hook.h>
#include <rex/logging.h>

REX_EXTERN(__imp__sub_8278AD30);
REX_EXTERN(__imp__sub_8278AE10);
REX_EXTERN(__imp__sub_8278A978);
REX_EXTERN(__imp__sub_8278AA58);

namespace {

using nhl::vp6::Planes;
using nhl::vp6::Size;
using nhl::vp6::Stream;

// A picture of the player's ring (guest offsets).
constexpr uint32_t kY = 16, kU = 20, kV = 24, kAlpha = 28;                      // planes
constexpr uint32_t kYBytes = 32, kUBytes = 36, kVBytes = 40, kAlphaBytes = 44;  // their sizes
constexpr uint32_t kYPitch = 48, kUPitch = 52, kVPitch = 56, kAlphaPitch = 60;
constexpr uint32_t kWidth = 64, kHeight = 68;
constexpr uint32_t kType = 80;   // 3 and 4 have memory to copy into
constexpr uint32_t kIndex = 84;  // the picture's number in the movie
constexpr uint32_t kPacked = 88;  // 1: all planes in one buffer at +16
constexpr uint32_t kColorReady = 96, kAlphaReady = 97;

bool HasMemory(uint32_t picture, uint8_t* base) {
  const uint32_t type = REX_LOAD_U32(picture + kType);
  return type == 3 || type == 4;
}

// The planes must be in memory before the render thread sees the picture as ready.
void MarkReady(uint32_t flag, uint8_t* base) {
  std::atomic_thread_fence(std::memory_order_release);
  REX_STORE_U8(flag, 1);
}

// The player's callback: takes the chunk back and names the picture to fill, 0 when the movie is
// closing. Waits while every picture is still waiting to be shown.
void Claim(PPCContext& ctx, uint8_t* base, uint32_t callback, uint32_t chunk, uint32_t player) {
  ctx.r3.u64 = chunk;
  ctx.r4.u64 = player;
  REX_CALL_INDIRECT_FUNC(callback);
}

// A frame below the hooked function's caller, with its back chain for stack walks.
constexpr uint32_t kFrame = 144, kLocal = 96;
void PushFrame(PPCContext& ctx, uint8_t* base) {
  const uint32_t outer = ctx.r1.u32;
  ctx.r1.u64 = (outer - kFrame) & ~15u;
  REX_STORE_U32(ctx.r1.u32, outer);
}

// What sub_8277CC98 does for the colour planes.
void PublishColor(uint32_t decoder, uint32_t picture, Size size, uint8_t* base) {
  const uint32_t w = size.width, h = size.height, area = w * h;
  const bool packed = REX_LOAD_U32(picture + kPacked) == 1;
  uint32_t y = REX_LOAD_U32(picture + kY), u, v;
  Planes to;
  to.y_pitch = REX_LOAD_U32(picture + kYPitch);
  if (packed) {
    REX_STORE_U32(picture + kYBytes, area * 3 / 2);
    u = y + area;
    v = y + area * 5 / 4;
    to.u_pitch = to.v_pitch = to.y_pitch / 2;
  } else {
    REX_STORE_U32(picture + kYBytes, area);
    REX_STORE_U32(picture + kUBytes, area / 4);
    REX_STORE_U32(picture + kVBytes, area / 4);
    u = REX_LOAD_U32(picture + kU);
    v = REX_LOAD_U32(picture + kV);
    to.u_pitch = REX_LOAD_U32(picture + kUPitch);
    to.v_pitch = REX_LOAD_U32(picture + kVPitch);
  }
  REX_STORE_U32(picture + kWidth, w);
  REX_STORE_U32(picture + kHeight, h);
  to.layout = packed ? "packed" : "planar";
  if (!HasMemory(picture, base)) {
    to.layout = "none";
  } else {
    to.y = y ? REX_RAW_ADDR(y) : nullptr;
    to.u = y && u ? REX_RAW_ADDR(u) : nullptr;
    to.v = y && v ? REX_RAW_ADDR(v) : nullptr;
  }
  nhl::vp6::Publish(decoder, to);
}

// What sub_8277CBD8 does for the mask: the alpha stream's luma, nothing else.
void PublishAlpha(uint32_t decoder, uint32_t picture, Size size, bool turn, uint8_t* base) {
  const uint32_t area = size.width * size.height;
  const bool packed = REX_LOAD_U32(picture + kPacked) == 1;
  uint32_t alpha;
  if (packed) {  // behind the colour planes
    REX_STORE_U32(picture + kYBytes, REX_LOAD_U32(picture + kYBytes) + area);
    alpha = REX_LOAD_U32(picture + kY);
    if (alpha) alpha += area * 3 / 2;
  } else {
    REX_STORE_U32(picture + kAlphaBytes, area);
    alpha = REX_LOAD_U32(picture + kAlpha);
  }
  Planes to;
  to.y_pitch = REX_LOAD_U32(picture + kAlphaPitch);
  to.top_down = turn;
  to.layout = packed ? "packed" : "planar";
  if (!HasMemory(picture, base))
    to.layout = "none";
  else
    to.y = alpha ? REX_RAW_ADDR(alpha) : nullptr;
  nhl::vp6::Publish(decoder, to);
}

}  // namespace

// Set up (r3 decoder, r4 allocator, r5 width, r6 height).
extern "C" REX_FUNC(sub_8278AD30) {
  nhl::vp6::Open(ctx.r3.u32, Stream::kColor, {ctx.r5.u32, ctx.r6.u32});
  __imp__sub_8278AD30(ctx, base);
}

extern "C" REX_FUNC(sub_8278A978) {
  nhl::vp6::Open(ctx.r3.u32, Stream::kAlpha, {ctx.r5.u32, ctx.r6.u32});
  __imp__sub_8278A978(ctx, base);
}

// Tear down (r3 decoder).
extern "C" REX_FUNC(sub_8278AE10) {
  nhl::vp6::Close(ctx.r3.u32);
  __imp__sub_8278AE10(ctx, base);
}

extern "C" REX_FUNC(sub_8278AA58) {
  nhl::vp6::Close(ctx.r3.u32);
  __imp__sub_8278AA58(ctx, base);
}

// Decode a colour picture: r3 decoder, r4 compressed data, r5 its size, r6 picture number,
// r7 callback (chunk, player), r8 chunk, r9 player, r10 where a job system leaves the job for the
// mask to wait on (stays 0).
extern "C" REX_FUNC(sub_8278AFD8) {
  const uint32_t decoder = ctx.r3.u32, index = ctx.r6.u32, callback = ctx.r7.u32;
  const uint32_t chunk = ctx.r8.u32, player = ctx.r9.u32;
  REX_STORE_U32(decoder + 8, index);
  // Before the callback: it gives the chunk's memory back to the file reader.
  const Size size =
      nhl::vp6::Decode(decoder, Stream::kColor, player, REX_RAW_ADDR(ctx.r4.u32), ctx.r5.u32, index);
  rex::CallFrame call(ctx);
  PushFrame(call.ctx, base);
  Claim(call.ctx, base, callback, chunk, player);
  if (const uint32_t picture = call.ctx.r3.u32) {
    PublishColor(decoder, picture, size, base);
    REX_STORE_U32(picture + kIndex, index);
    MarkReady(picture + kColorReady, base);
  }
  ctx.r3.u64 = 1;
}

// Decode a mask picture: the same arguments. Its callback (chunk, player, number, flag) finds the
// colour picture with that number and says whether the mask is stored the other way up.
extern "C" REX_FUNC(sub_8278AB50) {
  const uint32_t decoder = ctx.r3.u32, index = ctx.r6.u32, callback = ctx.r7.u32;
  const uint32_t chunk = ctx.r8.u32, player = ctx.r9.u32;
  REX_STORE_U32(decoder + 8, index);
  const Size size =
      nhl::vp6::Decode(decoder, Stream::kAlpha, player, REX_RAW_ADDR(ctx.r4.u32), ctx.r5.u32, index);
  rex::CallFrame call(ctx);
  PushFrame(call.ctx, base);
  const uint32_t turn = call.ctx.r1.u32 + kLocal;
  REX_STORE_U8(turn, 0);
  call.ctx.r5.u64 = index;
  call.ctx.r6.u64 = turn;
  Claim(call.ctx, base, callback, chunk, player);
  if (const uint32_t picture = call.ctx.r3.u32) {
    PublishAlpha(decoder, picture, size, REX_LOAD_U8(turn) != 0, base);
    MarkReady(picture + kAlphaReady, base);
  }
  ctx.r3.u64 = 1;
}
