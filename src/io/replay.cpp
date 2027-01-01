#include "replay.h"

#include <cmath>
#include <ctime>
#include <filesystem>

namespace pp {
namespace fs = std::filesystem;

Replay::~Replay() {
  if (saver_.joinable()) saver_.join();
  encoder_.reset();
}
void Replay::stop() {
  if (!encoder_) return;
  encoder_.reset();
  grabber_.release();
  packets_.clear();
  clock_.reset();
  w_ = h_ = 0;
}
bool Replay::due(double now) {
  if (!on || !supported()) return stop(), false;
  if (encoder_ && !encoder_->error().empty()) return false;
  return (frame_ = clock_.next(now)) >= 0;
}
void Replay::picture(unsigned tex, Color bg, int cw, int ch) {
  int w, h;
  replaySize(cw, ch, w, h);
  if (w != w_ || h != h_) {  // a new canvas size: clips cannot change size halfway
    stop();
    encoder_ = std::make_unique<VideoEncoder>(w, h, packets_);
    w_ = w, h_ = h;
  }
  idle();
  if (!grabber_.start(tex, bg, w, h, frame_)) skipped_++;
}
void Replay::idle() {
  if (!encoder_) return;
  for (;;) {
    std::vector<uint8_t> nv12 = encoder_->spare();
    int64_t frame;
    if (!grabber_.fetch(nv12, frame)) break;
    encoder_->push(std::move(nv12), frame);
  }
}

std::string Replay::folder() {
  fs::path p = fs::path((const char8_t*)videosFolder().c_str()) / "PulsePath";
  std::error_code e;
  fs::create_directories(p, e);
  auto u = p.u8string();
  return {u.begin(), u.end()};
}
static std::string newFile() {
  char name[64];
  std::time_t t = std::time(nullptr);
  std::strftime(name, sizeof name, "Replay %Y-%m-%d %H-%M-%S", std::localtime(&t));
  const std::string base = Replay::folder() + "/" + name;
  std::string path = base + ".mp4";
  std::error_code e;
  for (int i = 2; fs::exists(fs::path((const char8_t*)path.c_str()), e); i++) path = base + " (" + std::to_string(i) + ").mp4";
  return path;
}

void Replay::save(double seconds, const std::string& path) {
  if (saving()) return;
  auto job = job_ = std::make_shared<Job>();
  job->asked = seconds;
  auto video = packets_.last(seconds);
  if (video.empty() || !encoder_) {
    job->problem = !on ? "Replay is off. Turn it on in the Replay menu." : !error().empty() ? error() : "Nothing has been recorded yet";
    job->done = true;
    saver_ = std::thread([] {});
    return;
  }
  job->path = path.empty() ? newFile() : path;
  const double from = (double)video.front()->frame / FrameClock::kFps, to = (double)(video.back()->frame + 1) / FrameClock::kFps;
  job->seconds = to - from;
  saver_ = std::thread([job, video = std::move(video), header = encoder_->header(), w = w_, h = h_, from, to, this] {
    job->problem = writeMp4(job->path, video, header, w, h, sound.read(from, to));
    job->done = true;
  });
}
bool Replay::finished(std::string& message) {
  if (!saver_.joinable() || !job_->done) return false;
  saver_.join();
  if (!job_->problem.empty()) return message = "Clip not saved. " + job_->problem, true;
  lastFile_ = job_->path;
  char length[64];
  const bool all = job_->seconds >= job_->asked - 0.5;
  snprintf(length, sizeof length, all ? "the last %.0f seconds" : "%.0f seconds, all there was so far", all ? job_->asked : std::max(1.0, job_->seconds));
  message = std::string("Saved ") + length + ": " + job_->path.substr(job_->path.find_last_of("/\\") + 1);
  return true;
}
}  // namespace pp
