#pragma once
#include <array>
#include <complex>
#include <vector>

namespace pp {

constexpr int kSpectrumBands = 64;
constexpr int kFftSize = 2048;

// What the nodes see of the music on one frame. Everything is 0..1.
struct AudioFrame {
  float bass = 0, mid = 0, treble = 0, level = 0;
  bool beat = false;     // true for one frame on a kick
  float beatPulse = 0;   // jumps to 1 on a beat, then decays
  std::array<float, kSpectrumBands> spectrum{};
  std::vector<float> waveform;  // latest samples, -1..1
  float autoGain = 1;
  float band(float lowHz, float highHz) const;  // average of the spectrum between
  float at(float u) const;                       // spectrum at 0..1, interpolated
};
float bandFrequency(float band);  // lower edge of a (fractional) spectrum band, in Hz

extern const std::array<float, kSpectrumBands> kWallpaperPink;  // Wallpaper Engine's 64 values for pink noise
float wallpaperBandFrequency(float band);                       // lower edge of one of its bands, in Hz

class AudioAnalyzer {
 public:
  // `mono` holds the most recent kFftSize samples, oldest first.
  const AudioFrame& process(const float* mono, int sampleRate, float dt);
  // For Wallpaper Engine, which only gives a spectrum: its 64 values for one side, low to high, 0 or more.
  const AudioFrame& processBands(const float* bands, float dt);
  const AudioFrame& frame() const { return out_; }
  bool autoLevel = true;
  float gain = 1;

 private:
  void levels(const std::array<float, kSpectrumBands>& raw, float dt, float quietest);  // spectrum, bass, mid, treble
  void beat(float dt);
  AudioFrame out_;
  double waveTime_ = 0;
  std::vector<std::complex<float>> fft_;  // work space
  float peak_ = 0, prevBass_ = 0, fluxAvg_ = 0, sinceBeat_ = 1;
};

}  // namespace pp
