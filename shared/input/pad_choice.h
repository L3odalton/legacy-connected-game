#pragma once
// Which pad's button icons to show (ps_buttons.cpp), from what each connected pad last did.
//
// - The pad used last decides. Only the start of a press or a clear movement is a use
//   (rex/input/pad_use.h).
// - Another pad takes over only once the one shown has been quiet for kQuietMs, so two players
//   do not make the icons flicker.
// - Until a pad has been used, the one plugged in last decides (of several at once, the lowest slot).
// - With every pad gone the icons stay as they are.
// - One pad can be there twice, as itself and as the virtual Xbox pad of a tool (DS4Windows). Both
//   then report each press together; after kTwinUses of them the pair counts as the PlayStation pad.
#include <array>
#include <cstdint>
#include <algorithm>
#include <vector>

#include <rex/input/pad_use.h>

namespace nhl {

class PadChoice {
 public:
  static constexpr uint64_t kQuietMs = 1500, kTogetherMs = 40, kLateMs = 150, kPluggedMs = 1000;
  static constexpr int kTwinUses = 3;

  // `pads` in slot order, connected ones only; `first_only`: the game ignores the others.
  // True when PlayStation icons are due.
  bool Next(const std::vector<rex::input::PadUse>& pads, bool first_only, uint64_t now) {
    FindTwin(pads, now);
    const rex::input::PadUse *shown = nullptr, *used = nullptr, *plugged = nullptr;
    for (size_t i = 0; i < pads.size(); ++i) {
      if (first_only && i) break;
      const auto& p = pads[i];
      if (p.device == device_) shown = &p;
      if (p.used_at && (!used || p.used_at > used->used_at)) used = &p;
      if (!plugged || p.connected_at > plugged->connected_at + kPluggedMs) plugged = &p;
    }
    if (!shown || !shown->used_at) {
      shown = used ? used : plugged;
    } else if (used != shown && now >= shown->used_at + kQuietMs) {
      shown = used;
    }
    if (!shown) return playstation_;
    device_ = shown->device;
    return playstation_ = shown->kind == rex::input::PadKind::kPlayStation ||
                          (twin_[0] && (device_ == twin_[0] || device_ == twin_[1]));
  }
  uint32_t device() const { return device_; }
  bool twin() const { return twin_[0] != 0; }

 private:
  void FindTwin(const std::vector<rex::input::PadUse>& pads, uint64_t now) {
    using rex::input::PadKind;
    const auto has = [&](uint32_t device) {
      for (const auto& p : pads)
        if (p.device == device) return true;
      return false;
    };
    if (twin_[0] && (!has(twin_[0]) || !has(twin_[1]))) twin_ = {}, together_ = 0;
    for (const auto& real : pads) {
      if (real.kind != PadKind::kPlayStation || !real.used_at) continue;
      for (const auto& copy : pads) {
        if (copy.kind == PadKind::kPlayStation || !copy.used_at) continue;
        const uint64_t late = std::max(real.used_at, copy.used_at), early = std::min(real.used_at, copy.used_at);
        if (late == judged_ || now < late + kLateMs) continue;  // its other half may still come
        const bool together = late - early <= kTogetherMs && real.last_control == copy.last_control;
        judged_ = late;
        // Their dead zones can differ: a stray miss does not part them.
        together_ = std::clamp(together_ + (together ? 1 : -2), 0, 2 * kTwinUses);
        if (together_ >= kTwinUses) twin_ = {real.device, copy.device};
        else if (!together_) twin_ = {};
      }
    }
  }

  uint32_t device_ = 0;
  bool playstation_ = false;
  std::array<uint32_t, 2> twin_{};
  uint64_t judged_ = 0;
  int together_ = 0;
};

}  // namespace nhl
