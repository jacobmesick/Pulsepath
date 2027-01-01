#include "replay.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace pp {

double clockSeconds() {
  static const auto start = std::chrono::steady_clock::now();
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() + 1;
}

void AudioHistory::write(const float* x, int n, double arrived) {
  if (n <= 0 || n > kLength) return;
  const int64_t start = std::llround(arrived * kRate) - n;
  const int64_t slack = kRate * 6 / 100;  // arrival times wobble by a few buffers
  std::lock_guard g(lock_);
  if (ring_.empty()) ring_.assign(kLength * 2, 0);
  if (end_ < 0) end_ = start;
  if (start > end_ + slack) {  // Windows sends nothing while nothing plays: keep the silence
    for (int64_t i = std::max(end_, start - kLength); i < start; i++) {
      size_t k = (size_t)(((i % kLength) + kLength) % kLength) * 2;
      ring_[k] = ring_[k + 1] = 0;
    }
    end_ = start;
  } else if (start < end_ - kRate / 4) return;  // far ahead of the clock: let it catch up
  for (int i = 0; i < n; i++) {
    size_t k = (size_t)((((end_ + i) % kLength) + kLength) % kLength) * 2;
    for (int c = 0; c < 2; c++) ring_[k + c] = (int16_t)std::lround(std::clamp(x[i * 2 + c], -1.f, 1.f) * 32767);
  }
  end_ += n;
}
std::vector<int16_t> AudioHistory::read(double from, double to) const {
  const int64_t a = std::llround(from * kRate), b = std::max(a, (int64_t)std::llround(to * kRate));
  std::vector<int16_t> out((size_t)(b - a) * 2, 0);
  std::lock_guard g(lock_);
  if (ring_.empty()) return out;
  for (int64_t i = std::max(a, end_ - kLength); i < std::min(b, end_); i++) {
    size_t k = (size_t)(((i % kLength) + kLength) % kLength) * 2, o = (size_t)(i - a) * 2;
    out[o] = ring_[k], out[o + 1] = ring_[k + 1];
  }
  return out;
}

int64_t FrameClock::next(double now) {
  const double x = now * kFps;
  if (last_ < 0 || x - (last_ + 1) > 1) return last_ = std::llround(x);  // first, or pictures were missed
  if (last_ + 1 - x > 1) return -1;
  return ++last_;
}

void PacketRing::add(VideoPacket p) {
  std::lock_guard g(lock_);
  if (q_.empty() && !p.key) return;
  bytes_ += p.data.size();
  const int64_t keepFrom = p.frame - (int64_t)(kReplaySeconds * FrameClock::kFps);
  q_.push_back(std::make_shared<VideoPacket>(std::move(p)));
  // Drop the oldest group of pictures once the group after it covers the whole minute.
  for (;;) {
    size_t k = 1;
    while (k < q_.size() && !q_[k]->key) k++;
    if (k >= q_.size() || q_[k]->frame > keepFrom) break;
    for (; k; k--) bytes_ -= q_.front()->data.size(), q_.pop_front();
  }
}
void PacketRing::clear() {
  std::lock_guard g(lock_);
  q_.clear(), bytes_ = 0;
}
std::vector<VideoPacketPtr> PacketRing::last(double seconds) const {
  std::lock_guard g(lock_);
  if (q_.empty()) return {};
  const int64_t from = q_.back()->frame + 1 - (int64_t)std::llround(seconds * FrameClock::kFps);
  size_t start = 0;
  for (size_t i = 0; i < q_.size() && q_[i]->frame <= from; i++)
    if (q_[i]->key) start = i;
  return {q_.begin() + (long)start, q_.end()};
}
double PacketRing::seconds() const {
  std::lock_guard g(lock_);
  return q_.empty() ? 0 : (double)(q_.back()->frame + 1 - q_.front()->frame) / FrameClock::kFps;
}
size_t PacketRing::bytes() const {
  std::lock_guard g(lock_);
  return bytes_;
}

void replaySize(int cw, int ch, int& w, int& h) {
  const double most = 3840, least = 256;
  double k = std::min(1.0, most / std::max({cw, ch, 1}));
  k = std::max(k, std::min(least / std::max(1, std::min(cw, ch)), most / std::max({cw, ch, 1})));
  auto even = [&](int v) { return std::clamp((int)std::lround(v * k / 2) * 2, 64, (int)most); };
  w = even(cw), h = even(ch);
}

std::vector<uint8_t> h264Header(const std::vector<uint8_t>& d) {
  std::vector<uint8_t> out;
  auto startCode = [&](size_t i) { return i + 3 <= d.size() && d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1; };
  size_t i = 0;
  while (i < d.size() && !startCode(i)) i++;
  while (i + 3 < d.size()) {
    const size_t body = i + 3;
    size_t next = body;
    while (next < d.size() && !startCode(next)) next++;
    size_t end = next;
    while (next < d.size() && end > body && d[end - 1] == 0) end--;  // the next start code may be four bytes long
    const int type = d[body] & 31;
    if (type == 7 || type == 8) {
      for (uint8_t b : {0, 0, 0, 1}) out.push_back(b);
      out.insert(out.end(), d.begin() + (long)body, d.begin() + (long)end);
    } else if (type == 1 || type == 5) break;  // the picture itself
    i = next;
  }
  return out;
}
}  // namespace pp
