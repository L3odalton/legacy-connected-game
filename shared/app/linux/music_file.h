// One MP3 or WAV file as stereo float frames, for shared/media/user_music.cpp: what Media
// Foundation does there on Windows. The runtime's FFmpeg has the MP3 decoder but none of
// FFmpeg's file formats, so the frames are found here. AAC, WMA and FLAC are not decoded.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace nhl::app {

class MusicFile {
 public:
  MusicFile();
  ~MusicFile();
  bool Open(const std::wstring& path);
  uint32_t rate() const;
  uint32_t DurationMs() const;
  // Appends the next frames (left, right) to `out`. False at the end.
  bool Read(std::vector<float>& out);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace nhl::app
