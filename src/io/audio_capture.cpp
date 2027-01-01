#include "audio_capture.h"

#include "core/replay.h"

#include <atomic>
#include <cmath>
#include <cstring>

#define MA_NO_ENCODING
#define MA_NO_DECODING
#define MA_NO_GENERATION
#define MA_NO_ENGINE
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

namespace pp {
constexpr unsigned kRing = 1 << 15;

struct AudioCapture::Impl {
  ma_context context{};
  bool haveContext = false, running = false;
  ma_device device{};
  std::vector<ma_device_info> outputs, inputs;
  std::atomic<float> ring[kRing]{};
  std::atomic<unsigned> written{0};
  unsigned lastSeen = 0;
  float idle = 0;
  double testTime = 0;
  int rate = 48000;
  AudioHistory* history = nullptr;
  void push(float v) {
    unsigned w = written.load(std::memory_order_relaxed);
    ring[w % kRing].store(v, std::memory_order_relaxed);
    written.store(w + 1, std::memory_order_release);
  }
  static void onAudio(ma_device* dev, void*, const void* in, ma_uint32 frames) {
    auto* self = (Impl*)dev->pUserData;
    auto* x = (const float*)in;
    if (!x) return;
    if (self->history) self->history->write(x, (int)frames, clockSeconds());
    for (ma_uint32 i = 0; i < frames; i++) self->push((x[i * 2] + x[i * 2 + 1]) * 0.5f);
  }
};

AudioCapture::AudioCapture() : d(new Impl) { d->haveContext = ma_context_init(nullptr, 0, nullptr, &d->context) == MA_SUCCESS; }
AudioCapture::~AudioCapture() {
  stop();
  if (d->haveContext) ma_context_uninit(&d->context);
}
void AudioCapture::stop() {
  if (d->running) ma_device_uninit(&d->device);
  d->running = false;
}
int AudioCapture::sampleRate() const { return d->rate; }
void AudioCapture::keepIn(AudioHistory* h) { d->history = h; }

std::vector<AudioCapture::Source> AudioCapture::sources() {
  std::vector<Source> list{{Desktop, "Desktop audio (follows your default speakers)", -1}};
  ma_device_info *out, *in;
  ma_uint32 nOut, nIn;
  if (d->haveContext && ma_context_get_devices(&d->context, &out, &nOut, &in, &nIn) == MA_SUCCESS) {
    d->outputs.assign(out, out + nOut);
    d->inputs.assign(in, in + nIn);
    for (ma_uint32 i = 0; i < nOut; i++) list.push_back({Desktop, std::string("Playing on: ") + out[i].name, (int)i});
    for (ma_uint32 i = 0; i < nIn; i++) list.push_back({Input, std::string("Input: ") + in[i].name, (int)i});
  }
  list.push_back({TestBeat, "Test beat (no sound needed)", -1});
  return list;
}

bool AudioCapture::start(const Source& s) {
  stop();
  error_.clear();
  current_ = s;
  d->idle = 0;
  if (s.kind == TestBeat) return true;
  if (!d->haveContext) return error_ = "No audio system was found.", false;
  bool loopback = s.kind == Desktop;
#ifndef _WIN32
  loopback = false;  // development builds: PulseAudio exposes desktop audio as a "monitor" input
#endif
  ma_device_config c = ma_device_config_init(loopback ? ma_device_type_loopback : ma_device_type_capture);
  auto& list = s.kind == Desktop ? d->outputs : d->inputs;
  if (s.index >= 0 && s.index < (int)list.size()) c.capture.pDeviceID = &list[s.index].id;
  c.capture.format = ma_format_f32;
  c.capture.channels = 2;
  c.sampleRate = 48000;
  c.periodSizeInMilliseconds = 5;
  c.dataCallback = Impl::onAudio;
  c.pUserData = d.get();
  ma_result r = ma_device_init(&d->context, &c, &d->device);
  if (r == MA_SUCCESS) {
    d->running = true;
    d->rate = (int)d->device.sampleRate;
    r = ma_device_start(&d->device);
  }
  if (r != MA_SUCCESS) {
    stop();
    error_ = std::string("Could not listen to this source: ") + ma_result_description(r);
    return false;
  }
  return true;
}

// Kick, hats, bass line and a slow chord at 120 BPM.
static float testSample(double t) {
  auto frac = [](double x) { return (float)(x - std::floor(x)); };
  float b = frac(t * 2) / 2, h = frac(t * 4 + 0.5) / 4, tau = 6.2831853f;
  float kick = std::exp(-b * 12) * std::sin(tau * (50 * b + 5 * (1 - std::exp(-b * 35))));
  static unsigned seed = 1;
  seed = seed * 1664525u + 1013904223u;
  float noise = (seed >> 8) / 8388608.f - 1;
  float hat = std::exp(-h * 45) * noise * 0.25f;
  static const float notes[] = {55, 55, 65.4f, 49};
  int bar = (int)(t / 2) % 4;
  float bass = 0.25f * std::sin(tau * notes[bar] * 2 * (float)std::fmod(t, 2.0)) * (b > 0.12f);
  float lead = 0;
  for (int i : {4, 5, 6}) lead += 0.06f * std::sin(tau * notes[bar] * i * 2 * (float)std::fmod(t, 2.0)) * (0.5f + 0.5f * std::sin((float)std::fmod(t, 16.0) * 1.57f + i));
  return 0.6f * kick + hat + bass + lead;
}

void AudioCapture::latest(float* out, float dt) {
  if (current_.kind == TestBeat) {
    int n = (int)std::lround(std::min(dt, 0.25f) * d->rate);
    std::vector<float> stereo;
    for (int i = 0; i < n; i++) {
      float v = testSample(d->testTime);
      d->push(v), d->testTime += 1.0 / d->rate;
      stereo.push_back(v), stereo.push_back(v);
    }
    if (d->history && n) d->history->write(stereo.data(), n, clockSeconds());
  }
  unsigned w = d->written.load(std::memory_order_acquire);
  // Windows sends nothing at all while nothing plays, so an idle stream means silence.
  d->idle = w == d->lastSeen ? d->idle + dt : 0;
  d->lastSeen = w;
  if (d->idle > 0.1f || w < (unsigned)kFftSize) return void(std::memset(out, 0, sizeof(float) * kFftSize));
  for (int i = 0; i < kFftSize; i++) out[i] = d->ring[(w - kFftSize + i) % kRing].load(std::memory_order_relaxed);
}
}  // namespace pp
