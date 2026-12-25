// The boot language picker. The game asks ION_Platform.GetShowLanguageSelection
// (sub_826F2EC8 -> service vtable +24, sub_82AAD2C8) whether to show it. The
// answer is no only on a North American console (XGetGameRegion bits 8-15 = 0,
// sub_82E54558); the SDK reports 0xFFFF, a console outside North America, so it
// asks on every launch. The pick goes through ION_Platform.SetLanguage
// (sub_826F53D0), which only switches the loaded string table (fe\loc\nhl_*.db):
// nothing keeps it, so every launch starts in English again.
//
// So the picker is always answered "no", and the language in
// <user data>\language.txt, which the launcher writes, is set instead (the same
// service call as the picker's own). Without the file it is English.
#include "shared/app/language.h"

#include <atomic>
#include <fstream>
#include <string>

#include <rex/hook.h>
#include <rex/logging.h>

#include "generated/default/nhllegacy_init.h"

namespace nhl::language {
namespace {

constexpr uint32_t kPlatform = 0x83D9447C;  // ION_Platform's language service
constexpr uint32_t kAptFalse = 0x83D93714;  // the Apt value false
constexpr uint32_t kAptTop = 0x83D953D8;    // the Apt natives' argument stack: top index
constexpr uint32_t kAptArgs = 0x83D953E0;   // ... and its values
constexpr int kLanguages = 8;               // the service ignores ids from 8 up

std::filesystem::path g_file;
std::atomic<int> g_saved{0};  // the language to start in; 0 is English

void Store(int id) {
  if (g_file.empty() || id < 0 || id >= kLanguages || g_saved.exchange(id) == id) return;
  std::ofstream(g_file, std::ios::trunc) << id << "\n";
  REXLOG_INFO("[language] remembered language {} ({})", id, g_file.string());
}

}  // namespace

void Initialize(const std::filesystem::path& user_root) {
  g_file = user_root / "language.txt";
  int id = -1;
  std::ifstream(g_file) >> id;
  if (id >= 0 && id < kLanguages) g_saved = id;
}

}  // namespace nhl::language

using namespace nhl::language;

// ION_Platform.GetShowLanguageSelection.
REX_HOOK_RAW(sub_826F2EC8) {
  const int id = g_saved;
  const uint32_t service = REX_LOAD_U32(kPlatform);
  if (!service) return __imp__sub_826F2EC8(ctx, base);
  rex::CallFrame call(ctx);
  call.ctx.r1.u32 -= 0x70;
  call.ctx.r3.u32 = service;
  call.ctx.r4.u32 = uint32_t(id);
  sub_8299F578(call.ctx, base);  // the service's SetLanguage (vtable +52)
  REXLOG_INFO("[language] language {}: picker skipped", id);
  ctx.r3.u64 = REX_LOAD_U32(kAptFalse);
}

// ION_Platform.SetLanguage(id): the player's pick.
REX_HOOK_RAW(sub_826F53D0) {
  rex::CallFrame call(ctx);
  call.ctx.r1.u32 -= 0x70;
  call.ctx.r3.u32 = REX_LOAD_U32(REX_LOAD_U32(kAptArgs) + (REX_LOAD_U32(kAptTop) - 1) * 4);
  sub_8247AE78(call.ctx, base);  // the Apt value as an int
  const int id = call.ctx.r3.s32;
  __imp__sub_826F53D0(ctx, base);
  Store(id);
}
