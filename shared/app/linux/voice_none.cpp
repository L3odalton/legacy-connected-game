// online/client/social/voice.h without voice chat, which the native Linux build leaves out.
// Muting a player still hides their chat messages.

#include "online/client/social/voice.h"

#include <algorithm>
#include <mutex>

#include "shared/renderer/core/nhl_settings.h"

namespace nhl::voice {
namespace {

std::string Lower(std::string text) {
  for (char& c : text)
    if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
  return text;
}

std::mutex g_mutex;
std::vector<std::string>& Muted() {  // under g_mutex; the setting as voice.cpp keeps it
  static std::vector<std::string> names = [] {
    std::vector<std::string> out;
    const std::string saved = nhl::LoadString("voice_muted", "");
    for (size_t at = 0; at < saved.size();) {
      const size_t end = std::min(saved.find(',', at), saved.size());
      if (end > at) out.push_back(Lower(saved.substr(at, end - at)));
      at = end + 1;
    }
    return out;
  }();
  return names;
}

}  // namespace

void SetGame(uint64_t) {}
void SetSide(int) {}
void OnTunnelPacket(const char*, int) {}
Status GetStatus() { return {}; }

bool Enabled() { return false; }
void SetEnabled(bool) {}
Mode GetMode() { return Mode::kOpenMic; }
void SetMode(Mode) {}
int PushToTalkKey() { return 0; }
void SetPushToTalkKey(int) {}
int Sensitivity() { return 1; }
void SetSensitivity(int) {}
int Volume() { return 100; }
void SetVolume(int, bool) {}
int MicVolume() { return 100; }
void SetMicVolume(int, bool) {}
std::vector<std::string> InputDevices() { return {}; }
std::string InputDevice() { return {}; }
void SetInputDevice(const std::string&) {}
bool MicMuted() { return false; }
void SetMicMuted(bool) {}
std::string KeyName(int) { return {}; }

bool IsMuted(const std::string& name) {
  std::lock_guard lock(g_mutex);
  return std::find(Muted().begin(), Muted().end(), Lower(name)) != Muted().end();
}
void SetMuted(const std::string& name, bool muted) {
  std::lock_guard lock(g_mutex);
  auto& names = Muted();
  std::erase(names, Lower(name));
  if (muted) names.push_back(Lower(name));
  std::string saved;
  for (const auto& n : names) saved += (saved.empty() ? "" : ",") + n;
  nhl::SaveSetting("voice_muted", saved);
}

}  // namespace nhl::voice
