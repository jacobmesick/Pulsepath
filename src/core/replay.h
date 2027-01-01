#pragma once
// The parts of the replay buffer that need no window, encoder or sound card.
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <vector>

namespace pp {

inline constexpr double kReplaySeconds = 60;

double clockSeconds();  // one steady clock for picture and sound

// The last minute of sound, placed by when it arrived, so that gaps stay gaps.
// Written from the sound card's thread, read from others.
class AudioHistory {
 public:
  static constexpr int kRate = 48000;
  void write(const float* stereo, int frames, double arrived);
  std::vector<int16_t> read(double from, double to) const;  // stereo; silence where there was none

 private:
  static constexpr int64_t kLength = (int64_t)(kReplaySeconds + 6) * kRate;
  mutable std::mutex lock_;
  std::vector<int16_t> ring_;
  int64_t end_ = -1;  // position after the newest sample, in samples on the shared clock
};

// Picks which pictures to record: 60 a second and evenly spaced, whatever the screen's rate.
class FrameClock {
 public:
  static constexpr int kFps = 60;
  // The number of the video frame to record now, or -1 to skip this picture.
  int64_t next(double now);
  void reset() { last_ = -1; }

 private:
  int64_t last_ = -1;
};

struct VideoPacket {
  std::vector<uint8_t> data;  // H.264 with start codes
  int64_t frame = 0;          // on the FrameClock
  bool key = false;           // a picture that can be shown without the ones before it
};
using VideoPacketPtr = std::shared_ptr<const VideoPacket>;

// Encoded video for the last minute. Always starts at a key picture.
class PacketRing {
 public:
  void add(VideoPacket p);
  void clear();
  std::vector<VideoPacketPtr> last(double seconds) const;
  double seconds() const;
  size_t bytes() const;

 private:
  mutable std::mutex lock_;
  std::deque<VideoPacketPtr> q_;
  size_t bytes_ = 0;
};

// The size clips are recorded at: even, and no larger than every encoder can take.
void replaySize(int canvasW, int canvasH, int& w, int& h);

// The setup records (SPS and PPS) at the start of a key picture, which an MP4 file stores separately.
std::vector<uint8_t> h264Header(const std::vector<uint8_t>& packet);

}  // namespace pp
