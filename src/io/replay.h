#pragma once
#include <algorithm>
#include <atomic>
#include <memory>
#include <string>
#include <thread>

#include "core/replay.h"
#include "frame_grabber.h"
#include "video_encoder.h"

namespace pp {

// Keeps the last minute of picture and sound in memory, and saves clips from it.
// All of it is called from the main thread with the OpenGL context current.
class Replay {
 public:
  ~Replay();
  static bool supported() { return VideoEncoder::supported(); }
  bool on = true;
  AudioHistory sound;  // the sound card's thread writes here

  // Whether a picture is due now, so that none is drawn for nothing.
  bool due(double now);
  void picture(unsigned texture, Color background, int width, int height);  // when due() said so
  void idle();  // collects what has arrived from the graphics card

  void save(double seconds, const std::string& path = "");  // path: only for tests
  bool saving() const { return saver_.joinable(); }
  bool finished(std::string& message);  // true once after each save

  double seconds() const { return std::min(kReplaySeconds, packets_.seconds()); }
  double megabytes() const { return packets_.bytes() / 1048576.0; }
  std::string encoder() const { return encoder_ ? encoder_->name() : ""; }
  std::string error() const { return encoder_ ? encoder_->error() : ""; }
  int skipped() const { return skipped_ + (encoder_ ? encoder_->dropped() : 0); }
  static std::string folder();  // where clips go
  const std::string& lastFile() const { return lastFile_; }

 private:
  void stop();
  FrameClock clock_;
  FrameGrabber grabber_;
  PacketRing packets_;
  std::unique_ptr<VideoEncoder> encoder_;
  int w_ = 0, h_ = 0, skipped_ = 0;
  int64_t frame_ = -1;
  struct Job {
    std::string path, problem;
    double seconds = 0, asked = 0;
    std::atomic<bool> done{false};
  };
  std::shared_ptr<Job> job_;
  std::thread saver_;
  std::string lastFile_;
};

}  // namespace pp
