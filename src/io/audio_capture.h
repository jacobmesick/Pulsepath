#pragma once
#include <memory>
#include <string>
#include <vector>

#include "core/audio_analysis.h"

namespace pp {

// Listens to what the computer is playing (WASAPI loopback on Windows), to a
// microphone or line input, or to a built-in test beat.
class AudioCapture {
 public:
  enum Kind { Desktop, Input, TestBeat };
  struct Source {
    Kind kind = Desktop;
    std::string name;
    int index = -1;  // -1 follows the system default
  };
  AudioCapture();
  ~AudioCapture();
  std::vector<Source> sources();  // refreshes the device list
  bool start(const Source& s);
  const Source& current() const { return current_; }
  const std::string& error() const { return error_; }
  // The newest kFftSize samples, mono. Goes silent when the stream stops.
  void latest(float* out, float dt);
  int sampleRate() const;
  // Everything heard, in stereo, for the replay buffer. Set once, before start().
  void keepIn(class AudioHistory* history);

 private:
  void stop();
  struct Impl;
  std::unique_ptr<Impl> d;
  Source current_;
  std::string error_;
};

}  // namespace pp
