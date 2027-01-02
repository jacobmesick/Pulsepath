#include "audio_analysis.h"

#include <algorithm>
#include <cmath>
#include <complex>

namespace pp {

static constexpr float kLow = 30, kHigh = 16000;
float bandFrequency(float b) { return kLow * std::pow(kHigh / kLow, b / kSpectrumBands); }
static float frequencyBand(float hz) {
  return kSpectrumBands * std::log(std::max(hz, 1.f) / kLow) / std::log(kHigh / kLow);
}

float AudioFrame::band(float lo, float hi) const {
  if (lo > hi) std::swap(lo, hi);
  float a = std::clamp(frequencyBand(lo), 0.f, kSpectrumBands - 1.f);
  float b = std::clamp(frequencyBand(hi), a + 1, (float)kSpectrumBands);
  float sum = 0, w = 0;
  for (int i = (int)a; i < kSpectrumBands && i < b; i++) {
    float k = std::min(b, i + 1.f) - std::max(a, (float)i);
    sum += spectrum[i] * k, w += k;
  }
  return w > 0 ? sum / w : 0;
}
float AudioFrame::at(float u) const {
  float x = std::clamp(u, 0.f, 1.f) * (kSpectrumBands - 1);
  int i = std::min((int)x, kSpectrumBands - 2);
  return spectrum[i] + (spectrum[i + 1] - spectrum[i]) * (x - i);
}

using cpx = std::complex<float>;
static void fft(cpx* a, int n) {
  for (int i = 1, j = 0; i < n; i++) {
    int bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) std::swap(a[i], a[j]);
  }
  static const std::vector<cpx> tw = [] {
    std::vector<cpx> t(kFftSize / 2);
    for (int i = 0; i < kFftSize / 2; i++) t[i] = std::polar(1.f, -6.2831853f * i / kFftSize);
    return t;
  }();
  for (int len = 2; len <= n; len <<= 1)
    for (int i = 0; i < n; i += len)
      for (int k = 0; k < len / 2; k++) {
        cpx u = a[i + k], v = a[i + k + len / 2] * tw[k * (kFftSize / len)];
        a[i + k] = u + v, a[i + k + len / 2] = u - v;
      }
}

const AudioFrame& AudioAnalyzer::process(const float* x, int rate, float dt) {
  static const std::vector<float> window = [] {
    std::vector<float> w(kFftSize);
    for (int i = 0; i < kFftSize; i++) w[i] = 0.5f - 0.5f * std::cos(6.2831853f * i / (kFftSize - 1));
    return w;
  }();
  auto& buf = fft_;
  buf.resize(kFftSize);
  float rms = 0;
  for (int i = 0; i < kFftSize; i++) {
    buf[i] = x[i] * window[i];
    rms += x[i] * x[i];
  }
  rms = std::sqrt(rms / kFftSize);
  fft(buf.data(), kFftSize);

  const float hzPerBin = (float)rate / kFftSize;
  auto mag = [&](float bin) {
    int i = std::clamp((int)bin, 0, kFftSize / 2 - 1);
    float f = std::min(bin - i, 1.f);
    return std::lerp(std::abs(buf[i]), std::abs(buf[i + 1]), f) * (4.f / kFftSize);
  };
  // Peak magnitude per band. Music falls off towards the treble, so tilt it up
  // (about 3 dB per octave); otherwise high bands would barely move.
  std::array<float, kSpectrumBands> raw;
  for (int b = 0; b < kSpectrumBands; b++) {
    float f0 = bandFrequency((float)b), f1 = bandFrequency(b + 1.f);
    float m = std::max(mag(f0 / hzPerBin), mag((f0 + f1) / 2 / hzPerBin));
    for (int i = (int)std::ceil(f0 / hzPerBin); i < f1 / hzPerBin; i++) m = std::max(m, mag((float)i));
    raw[b] = m;
  }
  for (int b = 0; b < kSpectrumBands; b++) raw[b] *= std::sqrt(std::max(bandFrequency((float)b), 60.f) / 60.f);
  levels(raw, dt, 0.004f);
  out_.level = std::clamp(rms * (autoLevel ? out_.autoGain * 0.6f : gain * 2), 0.f, 1.f);
  out_.waveform.assign(x + kFftSize / 2, x + kFftSize);
  beat(dt);
  return out_;
}

// What Wallpaper Engine reports, on average, for pink noise (people who make visualizers measured it): far more treble
// than bass, because it adds up everything inside a band and its high bands are wide.
const std::array<float, kSpectrumBands> kWallpaperPink = {
  1.18f, 0.852f, 0.688f, 0.638f, 0.545f, 0.507f, 0.468f, 0.442f, 0.42f, 0.415f, 0.413f, 0.406f, 0.399f, 0.382f, 0.383f, 0.375f,
  0.366f, 0.376f, 0.398f, 0.394f, 0.379f, 0.394f, 0.385f, 0.391f, 0.381f, 0.402f, 0.402f, 0.4f, 0.398f, 0.511f, 0.662f, 0.663f,
  0.742f, 0.746f, 0.848f, 0.857f, 0.964f, 0.998f, 1.06f, 1.11f, 1.18f, 1.26f, 1.32f, 1.37f, 1.5f, 1.53f, 1.62f, 1.71f,
  1.77f, 1.85f, 1.92f, 2.01f, 2.08f, 2.16f, 2.22f, 2.27f, 2.32f, 2.36f, 2.4f, 2.4f, 2.43f, 2.39f, 2.4f, 2.36f};
// Its bands are one 23.4 Hz step each up to about 680 Hz, then widen evenly to 15 kHz.
float wallpaperBandFrequency(float b) {
  constexpr float kStep = 48000.f / 2048, kEven = 28;
  return kStep * (b < kEven ? b + 1 : 29 * std::pow(640 / 29.f, (b - kEven) / (kSpectrumBands - kEven)));
}
static float wallpaperBand(float hz) {  // the other way round
  constexpr float kStep = 48000.f / 2048, kEven = 28;
  const float bin = hz / kStep;
  return bin < 29 ? bin - 1 : kEven + (kSpectrumBands - kEven) * std::log(bin / 29) / std::log(640 / 29.f);
}

const AudioFrame& AudioAnalyzer::processBands(const float* bands, float dt) {
  // Take out the slope of their bands, move them to the frequencies of ours, and put in the slope of ours. Without this
  // the treble counts as the loudest part of every song, and auto level then shrinks the bass and the beats.
  std::array<float, kSpectrumBands> flat, raw;
  for (int b = 0; b < kSpectrumBands; b++) flat[b] = std::isfinite(bands[b]) ? std::max(0.f, bands[b]) / kWallpaperPink[b] : 0;
  auto at = [&](float x) {  // x counts from the middle of their lowest band
    x = std::clamp(x, 0.f, kSpectrumBands - 1.f);
    const int i = std::min((int)x, kSpectrumBands - 2);
    return std::lerp(flat[i], flat[i + 1], x - i);
  };
  float power = 0;
  for (int b = 0; b < kSpectrumBands; b++) {
    const float x0 = wallpaperBand(bandFrequency((float)b)) - 0.5f, x1 = wallpaperBand(bandFrequency(b + 1.f)) - 0.5f;
    float m = std::max(at(x0), at((x0 + x1) / 2));
    for (int i = (int)std::ceil(std::max(x0, 0.f)); i < x1 && i < kSpectrumBands; i++) m = std::max(m, flat[i]);
    const float ours = b < 8 ? 1.1f - 0.05f * b : 0.68f + 0.84f * std::pow((b - 8) / 55.f, 1.3f);  // process() on pink noise
    raw[b] = m * ours;
    power += raw[b] * raw[b] / std::max(bandFrequency((float)b), 60.f) * 60;
  }
  levels(raw, dt, 0.001f);
  out_.level = std::clamp(std::sqrt(power) * 0.3f * (autoLevel ? out_.autoGain : gain * 2), 0.f, 1.f);
  // There are no samples to show, so draw a wave with the same mix of low and high.
  constexpr int kSamples = kFftSize / 2, kVoices = 16;
  waveTime_ += dt;
  out_.waveform.assign(kSamples, 0);
  for (int v = 0; v < kVoices; v++) {
    const int b = v * 3;
    const float amp = out_.spectrum[b] * out_.spectrum[b] * 0.25f;
    if (amp < 0.002f) continue;
    const double turns = bandFrequency(b + 0.5f) / 48000.0, phase = std::fmod(waveTime_ * (1.3 + v * 0.37), 1.0);
    for (int i = 0; i < kSamples; i++) out_.waveform[i] += amp * (float)std::sin(6.283185307 * (phase + turns * i));
  }
  beat(dt);
  return out_;
}

void AudioAnalyzer::levels(const std::array<float, kSpectrumBands>& raw, float dt, float quietest) {
  float loudest = 0;
  for (float v : raw) loudest = std::max(loudest, v);
  // Auto level: streaming apps and volume sliders vary wildly, so scale by a
  // peak that rises fast and forgets over several seconds. The floor stops it
  // from turning near-silence into full-scale movement.
  peak_ = std::max(loudest, peak_ * std::exp(-dt / 6.f));
  float g = gain * (autoLevel ? 1.f / std::max(peak_, quietest) : 2.f);
  out_.autoGain = g;
  for (int b = 0; b < kSpectrumBands; b++)
    out_.spectrum[b] = std::pow(std::clamp(raw[b] * g, 0.f, 1.f), 0.7f);
  out_.bass = out_.band(30, 150);
  out_.mid = out_.band(250, 2500);
  out_.treble = out_.band(4000, 14000);
}

void AudioAnalyzer::beat(float dt) {
  // Beat: a jump in bass well above the recent average of such jumps. Rates are
  // per second so the result does not depend on the frame rate.
  float flux = dt > 0 ? std::max(0.f, out_.bass - prevBass_) / dt : 0;
  prevBass_ = out_.bass;
  sinceBeat_ += dt;
  out_.beat = flux > 2.5f && flux > fluxAvg_ * 2.2f && out_.bass > 0.3f && sinceBeat_ > 0.22f;
  fluxAvg_ += (flux - fluxAvg_) * std::min(1.f, dt / 0.6f);
  if (out_.beat) sinceBeat_ = 0, out_.beatPulse = 1;
  else out_.beatPulse *= std::exp(-dt / 0.15f);
}

}  // namespace pp
