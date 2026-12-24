// Shader compilation in line with the draws, for as long as someone needs it.
//
// The dev pad's traces and the equipment composites both need the SDK's
// async_shader_compilation off for a while, and their times overlap. If each saved
// and restored the setting itself, the first to finish would turn it back on under
// the other, so it is changed only here: off with the first user, back to what it
// was with the last.

#pragma once

#include <cstdint>
#include <mutex>

#include <rex/cvar.h>

REXCVAR_DECLARE(bool, async_shader_compilation);

namespace nhl::sync_shaders {
namespace detail {
inline std::mutex mutex;
inline uint32_t users = 0;
inline bool previous = false;  // the setting before the first user
}  // namespace detail

// Any thread. Every Force needs exactly one Release, from any thread. To be called
// even if the setting is off already: another user may be the reason.
inline void Force() {
  std::lock_guard<std::mutex> lock(detail::mutex);
  if (detail::users++) return;
  detail::previous = REXCVAR_GET(async_shader_compilation);
  if (detail::previous) REXCVAR_SET(async_shader_compilation, false);
}

inline void Release() {
  std::lock_guard<std::mutex> lock(detail::mutex);
  if (!detail::users || --detail::users) return;
  if (detail::previous) REXCVAR_SET(async_shader_compilation, true);
}

}  // namespace nhl::sync_shaders
