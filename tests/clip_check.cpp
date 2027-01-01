// Plays a saved clip back with Windows' own decoder and checks it. Made for tests/clip.pulse:
// a red left half, and a right half whose brightness follows the sound.
// usage: clip_check <clip.mp4> <seconds>
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

static int fail(const char* what, HRESULT hr = 0) {
  printf("FAIL: %s (0x%08lx)\n", what, (unsigned long)hr);
  return 1;
}

int main(int argc, char** argv) {
  if (argc < 3) return fail("usage: clip_check <clip.mp4> <seconds>");
  const double wanted = atof(argv[2]);
  HRESULT hr;
  if (FAILED(hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED)) || FAILED(hr = MFStartup(MF_VERSION, MFSTARTUP_FULL))) return fail("Media Foundation", hr);
  IMFAttributes* options = nullptr;
  MFCreateAttributes(&options, 1);
  options->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
  std::string name = argv[1];
  std::wstring file(name.begin(), name.end());
  IMFSourceReader* reader = nullptr;
  if (FAILED(hr = MFCreateSourceReaderFromURL(file.c_str(), options, &reader))) return fail("could not open the clip", hr);

  const DWORD V = (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, A = (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM;
  auto ask = [&](DWORD stream, const GUID& major, const GUID& sub) {
    IMFMediaType* t = nullptr;
    MFCreateMediaType(&t);
    t->SetGUID(MF_MT_MAJOR_TYPE, major), t->SetGUID(MF_MT_SUBTYPE, sub);
    HRESULT r = reader->SetCurrentMediaType(stream, nullptr, t);
    t->Release();
    return r;
  };
  if (FAILED(hr = ask(V, MFMediaType_Video, MFVideoFormat_RGB32))) return fail("no video that can be played", hr);
  if (FAILED(hr = ask(A, MFMediaType_Audio, MFAudioFormat_PCM))) return fail("no sound that can be played", hr);
  IMFMediaType* t = nullptr;
  UINT32 w = 0, h = 0, rate = 0, channels = 0;
  UINT64 size = 0;
  reader->GetCurrentMediaType(V, &t);
  t->GetUINT64(MF_MT_FRAME_SIZE, &size), w = (UINT32)(size >> 32), h = (UINT32)size;
  INT32 stride = (INT32)MFGetAttributeUINT32(t, MF_MT_DEFAULT_STRIDE, w * 4);
  t->Release();
  reader->GetCurrentMediaType(A, &t);
  t->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate), t->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
  t->Release();

  struct Frame { double time, bright; };
  std::vector<Frame> frames;
  std::vector<float> sound;
  double red[3] = {}, soundStart = -1;
  for (DWORD stream : {V, A})
    for (;;) {
      DWORD flags = 0;
      LONGLONG time = 0;
      IMFSample* s = nullptr;
      if (FAILED(hr = reader->ReadSample(stream, 0, nullptr, &flags, &time, &s))) return fail("could not decode", hr);
      if (s) {
        IMFMediaBuffer* b = nullptr;
        BYTE* p = nullptr;
        DWORD n = 0;
        s->ConvertToContiguousBuffer(&b), b->Lock(&p, nullptr, &n);
        if (stream == V) {
          auto at = [&](double x, double y) {
            long row = (long)(y * h);
            return p + (stride > 0 ? row * (long)stride : ((long)h - 1 - row) * (long)-stride) + (long)(x * w) * 4;
          };
          auto* l = at(0.25, 0.5);
          for (int c = 0; c < 3; c++) red[c] += l[2 - c];
          frames.push_back({time / 1e7, at(0.75, 0.5)[1] / 255.0});
        } else {
          if (soundStart < 0) soundStart = time / 1e7;
          auto* x = (const short*)p;
          for (DWORD i = 0; i + channels <= n / 2; i += channels) sound.push_back(x[i] / 32768.f);
        }
        b->Unlock(), b->Release(), s->Release();
      }
      if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
    }
  if (frames.size() < 2 || sound.empty()) return fail("empty");

  double longest = 0;
  for (size_t i = 1; i < frames.size(); i++) longest = std::max(longest, frames[i].time - frames[i - 1].time);
  for (double& c : red) c /= (double)frames.size();
  const double length = frames.back().time - frames[0].time, heard = (double)sound.size() / rate;
  printf("video %ux%u, %zu pictures, %.2f s, longest gap %.0f ms\n", w, h, frames.size(), length, longest * 1000);
  printf("sound %u Hz, %u channels, %.2f s, starts at %.3f s\n", rate, channels, heard, soundStart);
  printf("left half: %.0f %.0f %.0f\n", red[0], red[1], red[2]);

  // How loud it is around each picture, at different shifts: the best match says how far apart they are.
  double best = -2, lag = 0;
  for (int ms = -300; ms <= 300; ms += 5) {
    double sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0, n = 0;
    for (auto& f : frames) {
      long c = (long)((f.time - ms / 1000.0 - soundStart) * rate), r = (long)rate / 60;
      if (c - r < 0 || c + r >= (long)sound.size()) continue;
      double e = 0;
      for (long i = c - r; i < c + r; i++) e += sound[i] * sound[i];
      e = std::sqrt(e / (2 * r));
      sx += e, sy += f.bright, sxx += e * e, syy += f.bright * f.bright, sxy += e * f.bright, n++;
    }
    double d = std::sqrt(std::max(1e-12, (sxx - sx * sx / n) * (syy - sy * sy / n))), k = (sxy - sx * sy / n) / d;
    if (k > best) best = k, lag = ms;
  }
  printf("the picture follows the sound by %.0f ms (match %.2f)\n", lag, best);

  int bad = 0;
  auto check = [&](bool ok, const char* what) { if (!ok) bad = fail(what); };
  check(length > wanted - 0.3 && length < wanted + 0.8, "the clip has the wrong length");
  check(std::fabs(heard - length) < 0.25, "picture and sound have different lengths");
  check(frames.size() > wanted * 20, "too few pictures");
  check(red[0] > 235 && red[1] < 20 && red[2] < 20, "the colors are wrong");
  check(best > 0.5, "the picture does not move with the sound");
  check(lag > -60 && lag < 120, "picture and sound are out of step");
  if (!bad) printf("OK\n");
  return bad;
}
