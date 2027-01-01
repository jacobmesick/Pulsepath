#pragma once
#include <memory>
#include <string>
#include <vector>

#include "core/replay.h"

namespace pp {

// Turns pictures into H.264 on its own thread, with the graphics card's encoder (NVENC on
// NVIDIA cards) or Windows' own when there is none. Does nothing outside Windows.
class VideoEncoder {
 public:
  VideoEncoder(int width, int height, PacketRing& out);
  ~VideoEncoder();
  static bool supported();
  void push(std::vector<uint8_t>&& nv12, int64_t frame);  // drops pictures when it cannot keep up
  std::vector<uint8_t> spare();        // a used buffer to fill again
  std::string name() const;            // empty until it has started
  std::string error() const;           // set when nothing on this computer can encode
  std::vector<uint8_t> header() const; // setup records, when the encoder keeps them apart
  int dropped() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> d;
};

// Writes encoded video and plain sound into an MP4 file. Returns what went wrong, or "".
std::string writeMp4(const std::string& path, const std::vector<VideoPacketPtr>& video, std::vector<uint8_t> header, int width, int height,
                     const std::vector<int16_t>& stereo);
std::string videosFolder();  // the user's Videos folder

}  // namespace pp
