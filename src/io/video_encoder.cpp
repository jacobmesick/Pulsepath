#include "video_encoder.h"

#ifdef _WIN32
#include <windows.h>
#include <codecapi.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mftransform.h>
#include <shlobj.h>
#include <strmif.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <thread>

namespace pp {
namespace {
// A few Windows editions come without Media Foundation, so it is looked up instead of linked:
// PulsePath must start there too.
struct MediaFoundation {
  decltype(&MFStartup) startup = nullptr;
  decltype(&MFShutdown) shutdown = nullptr;
  decltype(&MFTEnumEx) enumerate = nullptr;
  decltype(&MFCreateMediaType) mediaType = nullptr;
  decltype(&MFCreateSample) sample = nullptr;
  decltype(&MFCreateMemoryBuffer) buffer = nullptr;
  decltype(&MFCreateAttributes) attributes = nullptr;
  decltype(&MFCreateSinkWriterFromURL) sinkWriter = nullptr;
  bool ok = false;
  MediaFoundation() {
    HMODULE plat = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE rw = LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!plat || !rw) return;
    auto get = [](HMODULE m, const char* n, auto& f) { f = (std::decay_t<decltype(f)>)(void*)GetProcAddress(m, n); return f != nullptr; };
    ok = get(plat, "MFStartup", startup) && get(plat, "MFShutdown", shutdown) && get(plat, "MFTEnumEx", enumerate) &&
         get(plat, "MFCreateMediaType", mediaType) && get(plat, "MFCreateSample", sample) && get(plat, "MFCreateMemoryBuffer", buffer) &&
         get(plat, "MFCreateAttributes", attributes) && get(rw, "MFCreateSinkWriterFromURL", sinkWriter);
  }
};
const MediaFoundation& mf() {
  static const MediaFoundation m;
  return m;
}
struct Session {  // one per thread that uses Media Foundation
  bool com, ok;
  Session() : com(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))), ok(mf().ok && SUCCEEDED(mf().startup(MF_VERSION, MFSTARTUP_LITE))) {}
  ~Session() {
    if (ok) mf().shutdown();
    if (com) CoUninitialize();
  }
};
template <class T> struct Ref {
  T* p = nullptr;
  Ref() = default;
  Ref(const Ref&) = delete;
  Ref& operator=(const Ref&) = delete;
  ~Ref() { reset(); }
  void reset() { if (p) p->Release(), p = nullptr; }
  T** put() { return reset(), &p; }
  T* operator->() const { return p; }
  explicit operator bool() const { return p; }
};
std::string utf8(const wchar_t* w) {
  int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
  std::string s(std::max(1, n), 0);
  WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
  s.resize(s.size() - 1);
  return s;
}
std::wstring wide(const std::string& s) {
  std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0), 0);
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), (int)w.size());
  return w;
}
std::string failure(const char* what, HRESULT hr) {
  char b[160];
  snprintf(b, sizeof b, "%s (0x%08lX)", what, (unsigned long)hr);
  return b;
}
// Spelled out because mingw has no record of it.
const GUID kCodecApi{0x901db4c7, 0x31ce, 0x41a2, {0x85, 0xdc, 0x8f, 0xa0, 0xbf, 0x41, 0xb8, 0xda}};
constexpr LONGLONG kSecond = 10000000;
LONGLONG timeOf(int64_t frame) { return frame * kSecond / FrameClock::kFps; }
UINT32 bitrateFor(int w, int h) { return (UINT32)std::clamp(w * (double)h * FrameClock::kFps * 0.19, 4e6, 80e6); }

HRESULT videoType(Ref<IMFMediaType>& t, const GUID& format, int w, int h) {
  HRESULT hr = mf().mediaType(t.put());
  if (FAILED(hr)) return hr;
  t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  t->SetGUID(MF_MT_SUBTYPE, format);
  t->SetUINT64(MF_MT_FRAME_SIZE, (UINT64)(UINT32)w << 32 | (UINT32)h);
  t->SetUINT64(MF_MT_FRAME_RATE, (UINT64)FrameClock::kFps << 32 | 1);
  t->SetUINT64(MF_MT_PIXEL_ASPECT_RATIO, (UINT64)1 << 32 | 1);
  t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
  t->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
  t->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
  t->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
  return t->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
}
HRESULT sampleFrom(Ref<IMFSample>& s, const void* data, size_t size, LONGLONG time, LONGLONG duration) {
  Ref<IMFMediaBuffer> b;
  HRESULT hr = mf().buffer((DWORD)size, b.put());
  if (FAILED(hr)) return hr;
  BYTE* p = nullptr;
  if (FAILED(hr = b->Lock(&p, nullptr, nullptr))) return hr;
  memcpy(p, data, size);
  b->Unlock();
  b->SetCurrentLength((DWORD)size);
  if (FAILED(hr = mf().sample(s.put()))) return hr;
  s->AddBuffer(b.p);
  s->SetSampleTime(time);
  return s->SetSampleDuration(duration);
}
}  // namespace

struct VideoEncoder::Impl {
  struct Picture {
    std::vector<uint8_t> nv12;
    int64_t frame;
  };
  const int w, h;
  PacketRing& out;
  mutable std::mutex lock;
  std::condition_variable wake;
  std::deque<Picture> queue;
  std::vector<std::vector<uint8_t>> spares;
  std::string name, error;
  std::vector<uint8_t> header;
  std::atomic<int> dropped{0};
  bool stop = false;

  // --- the encoder in use; only the worker touches these ---
  Ref<IMFTransform> mft;
  Ref<IMFMediaEventGenerator> events;  // graphics card encoders say when they want a picture
  DWORD in = 0, o = 0;
  int wanted = 0;
  long fed = 0, made = 0;

  std::thread thread;  // last, so that everything it uses is ready before it starts

  Impl(int w, int h, PacketRing& r) : w(w), h(h), out(r), thread([this] { run(); }) {}
  ~Impl() {
    { std::lock_guard g(lock); stop = true; }
    wake.notify_all();
    thread.join();
  }

  void run() {
    Session session;
    std::string why = "This Windows has no video encoding. The Media Feature Pack adds it.";
    if (session.ok) {
      const MFT_REGISTER_TYPE_INFO h264{MFMediaType_Video, MFVideoFormat_H264};
      for (UINT32 flags : {UINT32(MFT_ENUM_FLAG_HARDWARE), UINT32(MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_LOCALMFT)}) {
        IMFActivate** list = nullptr;
        UINT32 n = 0;
        mf().enumerate(MFT_CATEGORY_VIDEO_ENCODER, flags | MFT_ENUM_FLAG_SORTANDFILTER, nullptr, &h264, &list, &n);
        bool finished = false;
        for (UINT32 i = 0; i < n; i++) {
          if (!finished) finished = use(list[i], why);
          list[i]->Release();
        }
        CoTaskMemFree(list);
        if (finished) return;
      }
    }
    std::lock_guard g(lock);
    name.clear(), error = why, queue.clear();
  }

  // Encodes with one encoder until asked to stop. False when it does not work, to try the next.
  bool use(IMFActivate* a, std::string& why) {
    wchar_t* text = nullptr;
    UINT32 len = 0;
    std::string label = "video encoder";
    if (SUCCEEDED(a->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute, &text, &len))) label = utf8(text), CoTaskMemFree(text);
    const char* step = "";
    HRESULT hr = open(a, step);
    if (SUCCEEDED(hr)) {
      { std::lock_guard g(lock); name = label; }
      hr = encode(step);
      if (mft) mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
    }
    events.reset(), mft.reset();
    a->ShutdownObject();
    if (hr == S_OK) return true;
    why = failure((label + ": " + step).c_str(), hr);
    fprintf(stderr, "replay: %s\n", why.c_str());
    return false;
  }

  HRESULT open(IMFActivate* a, const char*& step) {
    wanted = 0, fed = made = 0, in = o = 0;
    HRESULT hr;
    step = "could not start";
    if (FAILED(hr = a->ActivateObject(IID_PPV_ARGS(mft.put())))) return hr;
    Ref<IMFAttributes> attr;
    if (SUCCEEDED(mft->GetAttributes(attr.put()))) {
      UINT32 async = 0;
      attr->GetUINT32(MF_TRANSFORM_ASYNC, &async);
      if (async) {
        attr->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE);
        if (FAILED(hr = mft->QueryInterface(IID_PPV_ARGS(events.put())))) return hr;
      }
      attr->SetUINT32(MF_LOW_LATENCY, TRUE);
    }
    if (FAILED(mft->GetStreamIDs(1, &in, 1, &o))) in = o = 0;

    Ref<ICodecAPI> codec;
    if (SUCCEEDED(mft->QueryInterface(kCodecApi, (void**)codec.put()))) {  // each of these may be unknown to an encoder
      auto set = [&](const GUID& k, UINT32 v) {
        VARIANT x;
        VariantInit(&x);
        x.vt = VT_UI4, x.ulVal = v;
        codec->SetValue(&k, &x);
      };
      set(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_UnconstrainedVBR);
      set(CODECAPI_AVEncCommonMeanBitRate, bitrateFor(w, h));
      set(CODECAPI_AVEncMPVGOPSize, FrameClock::kFps / 2);  // a clip can start every half second
      set(CODECAPI_AVEncMPVDefaultBPictureCount, 0);
    }
    Ref<IMFMediaType> t;
    step = "does not make this size of H.264";
    for (UINT32 profile : {eAVEncH264VProfile_High, eAVEncH264VProfile_Main}) {
      if (FAILED(hr = videoType(t, MFVideoFormat_H264, w, h))) return hr;
      t->SetUINT32(MF_MT_AVG_BITRATE, bitrateFor(w, h));
      t->SetUINT32(MF_MT_MPEG2_PROFILE, profile);
      if (SUCCEEDED(hr = mft->SetOutputType(o, t.p, 0))) break;
    }
    if (FAILED(hr)) return hr;
    step = "does not take NV12 pictures";
    if (FAILED(hr = videoType(t, MFVideoFormat_NV12, w, h))) return hr;
    t->SetUINT32(MF_MT_DEFAULT_STRIDE, (UINT32)w);
    if (FAILED(hr = mft->SetInputType(in, t.p, 0))) return hr;
    step = "could not begin";
    mft->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
    if (FAILED(hr = mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0))) return hr;
    return mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
  }

  HRESULT encode(const char*& step) {
    for (;;) {
      HRESULT hr;
      if (events) {
        for (;;) {
          Ref<IMFMediaEvent> e;
          hr = events->GetEvent(MF_EVENT_FLAG_NO_WAIT, e.put());
          if (hr == MF_E_NO_EVENTS_AVAILABLE) break;
          step = "stopped";
          if (FAILED(hr)) return hr;
          MediaEventType type = MEUnknown;
          e->GetType(&type);
          if (type == METransformNeedInput) wanted++;
          else if (type == METransformHaveOutput) {
            if (FAILED(hr = take(step)) && hr != MF_E_TRANSFORM_NEED_MORE_INPUT) return hr;
          } else if (type == MEError) {
            HRESULT s = E_FAIL;
            e->GetStatus(&s);
            return FAILED(s) ? s : E_FAIL;
          }
        }
      }
      step = "takes pictures but returns no video";
      if (fed - made > 240) return E_FAIL;
      Picture p;
      {
        std::unique_lock g(lock);
        const bool room = !events || wanted > 0;
        // While the graphics card works there is no signal to wait for, so look again shortly.
        if (!stop && (queue.empty() || !room)) wake.wait_for(g, std::chrono::milliseconds(events && fed > made ? 1 : 5));
        if (stop) return S_OK;
        if (queue.empty() || !room) continue;
        p = std::move(queue.front());
        queue.pop_front();
      }
      Ref<IMFSample> s;
      step = "refused a picture";
      if (FAILED(hr = sampleFrom(s, p.nv12.data(), p.nv12.size(), timeOf(p.frame), timeOf(1)))) return hr;
      if (FAILED(hr = mft->ProcessInput(in, s.p, 0))) return hr;
      fed++, wanted--;
      {
        std::lock_guard g(lock);
        if (spares.size() < 4) spares.push_back(std::move(p.nv12));
      }
      if (!events)
        while (SUCCEEDED(hr = take(step))) {}
      if (!events && hr != MF_E_TRANSFORM_NEED_MORE_INPUT) return hr;
    }
  }

  // Collects one encoded picture.
  HRESULT take(const char*& step) {
    step = "could not return video";
    for (int tries = 0; tries < 3; tries++) {
      MFT_OUTPUT_STREAM_INFO info{};
      HRESULT hr = mft->GetOutputStreamInfo(o, &info);
      if (FAILED(hr)) return hr;
      Ref<IMFSample> own;
      if (!(info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES))) {
        Ref<IMFMediaBuffer> b;
        if (FAILED(hr = mf().buffer(std::max<DWORD>(info.cbSize, (DWORD)(w * h * 3 / 2)), b.put())) || FAILED(hr = mf().sample(own.put()))) return hr;
        own->AddBuffer(b.p);
      }
      MFT_OUTPUT_DATA_BUFFER data{o, own.p, 0, nullptr};
      DWORD status = 0;
      hr = mft->ProcessOutput(0, 1, &data, &status);
      if (data.pEvents) data.pEvents->Release();
      Ref<IMFSample> theirs;
      if (!own) theirs.p = data.pSample;
      if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
        Ref<IMFMediaType> t;
        if (FAILED(hr = mft->GetOutputAvailableType(o, 0, t.put())) || FAILED(hr = mft->SetOutputType(o, t.p, 0))) return hr;
        continue;
      }
      if (FAILED(hr)) return hr;
      return own ? keep(own.p) : theirs ? keep(theirs.p) : S_OK;
    }
    return E_FAIL;
  }
  HRESULT keep(IMFSample* s) {
    Ref<IMFMediaBuffer> b;
    HRESULT hr = s->ConvertToContiguousBuffer(b.put());
    if (FAILED(hr)) return hr;
    BYTE* p = nullptr;
    DWORD n = 0;
    if (FAILED(hr = b->Lock(&p, nullptr, &n))) return hr;
    VideoPacket v;
    v.data.assign(p, p + n);
    b->Unlock();
    LONGLONG t = 0;
    s->GetSampleTime(&t);
    v.frame = (t * FrameClock::kFps + kSecond / 2) / kSecond;
    UINT32 clean = 0;
    s->GetUINT32(MFSampleExtension_CleanPoint, &clean);
    v.key = clean;
    if (!made++) {
      Ref<IMFMediaType> type;
      UINT8* blob = nullptr;
      UINT32 size = 0;
      if (SUCCEEDED(mft->GetOutputCurrentType(o, type.put())) && SUCCEEDED(type->GetAllocatedBlob(MF_MT_MPEG_SEQUENCE_HEADER, &blob, &size))) {
        std::lock_guard g(lock);
        header.assign(blob, blob + size);
        CoTaskMemFree(blob);
      }
    }
    if (n) out.add(std::move(v));
    return S_OK;
  }
};

VideoEncoder::VideoEncoder(int w, int h, PacketRing& out) : d(new Impl(w, h, out)) {}
bool VideoEncoder::supported() { return true; }
void VideoEncoder::push(std::vector<uint8_t>&& nv12, int64_t frame) {
  {
    std::lock_guard g(d->lock);
    if (!d->error.empty()) return;
    if (d->queue.size() >= 12) return void(d->dropped++);
    d->queue.push_back({std::move(nv12), frame});
  }
  d->wake.notify_one();
}
std::vector<uint8_t> VideoEncoder::spare() {
  std::lock_guard g(d->lock);
  if (d->spares.empty()) return {};
  auto v = std::move(d->spares.back());
  d->spares.pop_back();
  return v;
}
std::string VideoEncoder::name() const { std::lock_guard g(d->lock); return d->name; }
std::string VideoEncoder::error() const { std::lock_guard g(d->lock); return d->error; }
std::vector<uint8_t> VideoEncoder::header() const { std::lock_guard g(d->lock); return d->header; }
int VideoEncoder::dropped() const { return d->dropped; }

static HRESULT write(const std::wstring& path, const std::vector<VideoPacketPtr>& video, const std::vector<uint8_t>& header, int w, int h,
                     const std::vector<int16_t>& sound, const char*& step) {
  HRESULT hr;
  Ref<IMFAttributes> options;
  mf().attributes(options.put(), 2);
  options->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
  options->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);
  Ref<IMFSinkWriter> writer;
  step = "Could not create the file";
  if (FAILED(hr = mf().sinkWriter(path.c_str(), nullptr, options.p, writer.put()))) return hr;

  DWORD v = 0, a = 0;
  Ref<IMFMediaType> t;
  step = "Could not set up the video";
  if (FAILED(hr = videoType(t, MFVideoFormat_H264, w, h))) return hr;
  t->SetUINT32(MF_MT_AVG_BITRATE, bitrateFor(w, h));
  if (!header.empty()) t->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER, header.data(), (UINT32)header.size());
  if (FAILED(hr = writer->AddStream(t.p, &v)) || FAILED(hr = writer->SetInputMediaType(v, t.p, nullptr))) return hr;  // the same type: copied, not encoded again

  step = "Could not set up the sound";
  auto audioType = [&](const GUID& format, UINT32 bytesPerSecond) {
    HRESULT r = mf().mediaType(t.put());
    if (FAILED(r)) return r;
    t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    t->SetGUID(MF_MT_SUBTYPE, format);
    t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    t->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, AudioHistory::kRate);
    t->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
    return t->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, bytesPerSecond);
  };
  if (FAILED(hr = audioType(MFAudioFormat_AAC, 24000)) || FAILED(hr = writer->AddStream(t.p, &a))) return hr;
  if (FAILED(hr = audioType(MFAudioFormat_PCM, AudioHistory::kRate * 4))) return hr;
  t->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
  if (FAILED(hr = writer->SetInputMediaType(a, t.p, nullptr))) return hr;

  step = "Could not write the clip";
  if (FAILED(hr = writer->BeginWriting())) return hr;
  const int64_t first = video.front()->frame;
  const size_t total = sound.size() / 2, chunk = AudioHistory::kRate / 10;
  size_t done = 0;
  auto soundUntil = [&](LONGLONG time) {
    while (done < total && (LONGLONG)done * kSecond / AudioHistory::kRate <= time) {
      size_t n = std::min(chunk, total - done);
      Ref<IMFSample> s;
      LONGLONG at = (LONGLONG)done * kSecond / AudioHistory::kRate, next = (LONGLONG)(done + n) * kSecond / AudioHistory::kRate;
      HRESULT r = sampleFrom(s, &sound[done * 2], n * 4, at, next - at);
      if (FAILED(r) || FAILED(r = writer->WriteSample(a, s.p))) return r;
      done += n;
    }
    return S_OK;
  };
  for (size_t i = 0; i < video.size(); i++) {
    const LONGLONG at = timeOf(video[i]->frame - first), next = i + 1 < video.size() ? timeOf(video[i + 1]->frame - first) : at + timeOf(1);
    if (FAILED(hr = soundUntil(at))) return hr;
    Ref<IMFSample> s;
    if (FAILED(hr = sampleFrom(s, video[i]->data.data(), video[i]->data.size(), at, next - at))) return hr;
    if (video[i]->key) s->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
    if (FAILED(hr = writer->WriteSample(v, s.p))) return hr;
  }
  if (FAILED(hr = soundUntil(MAXLONGLONG))) return hr;
  step = "Could not finish the file";
  return writer->Finalize();
}
std::string writeMp4(const std::string& path, const std::vector<VideoPacketPtr>& video, std::vector<uint8_t> header, int w, int h,
                     const std::vector<int16_t>& sound) {
  if (video.empty()) return "Nothing has been recorded yet";
  Session session;
  if (!session.ok) return "This Windows has no video support";
  if (auto own = h264Header(video.front()->data); !own.empty()) header = own;
  const char* step = "";
  const std::wstring file = wide(path);
  HRESULT hr = write(file, video, header, w, h, sound, step);
  if (SUCCEEDED(hr)) return "";
  DeleteFileW(file.c_str());  // a half-written MP4 does not play
  return failure(step, hr);
}
std::string videosFolder() {
  PWSTR p = nullptr;
  std::string s;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Videos, KF_FLAG_CREATE, nullptr, &p))) s = utf8(p);
  CoTaskMemFree(p);
  return s;
}
}  // namespace pp
#else
namespace pp {
struct VideoEncoder::Impl {};
VideoEncoder::VideoEncoder(int, int, PacketRing&) {}
bool VideoEncoder::supported() { return false; }
void VideoEncoder::push(std::vector<uint8_t>&&, int64_t) {}
std::vector<uint8_t> VideoEncoder::spare() { return {}; }
std::string VideoEncoder::name() const { return ""; }
std::string VideoEncoder::error() const { return "The replay buffer needs Windows"; }
std::vector<uint8_t> VideoEncoder::header() const { return {}; }
int VideoEncoder::dropped() const { return 0; }
std::string writeMp4(const std::string&, const std::vector<VideoPacketPtr>&, std::vector<uint8_t>, int, int, const std::vector<int16_t>&) { return "The replay buffer needs Windows"; }
std::string videosFolder() { return "."; }
}  // namespace pp
#endif

namespace pp {
VideoEncoder::~VideoEncoder() = default;
}
