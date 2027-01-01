// A few threads that share out a loop, for work that has to fit inside one frame.
#pragma once
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace pp {
class Workers {
 public:
  explicit Workers(int threads) {
    for (int i = 0; i < threads; i++) threads_.emplace_back([this] { run(); });
  }
  ~Workers() {
    {
      std::lock_guard lock(m_);
      quit_ = true;
    }
    wake_.notify_all();
    for (auto& t : threads_) t.join();
  }
  // Calls fn(i) for 0 <= i < count, on this thread and the others, and waits for all of them.
  void each(int count, const std::function<void(int)>& fn) {
    {
      std::lock_guard lock(m_);
      fn_ = &fn, count_ = count, next_ = 0, busy_ = (int)threads_.size(), round_++;
    }
    wake_.notify_all();
    work();
    std::unique_lock lock(m_);
    done_.wait(lock, [&] { return busy_ == 0; });
  }

 private:
  void work() {
    constexpr int kBatch = 8;
    for (int i; (i = next_.fetch_add(kBatch)) < count_;)
      for (int k = i; k < std::min(i + kBatch, count_); k++) (*fn_)(k);
  }
  void run() {
    for (unsigned seen = 0;;) {
      std::unique_lock lock(m_);
      wake_.wait(lock, [&] { return quit_ || round_ != seen; });
      if (quit_) return;
      seen = round_;
      lock.unlock();
      work();
      lock.lock();
      if (--busy_ == 0) done_.notify_one();
    }
  }
  std::vector<std::thread> threads_;
  std::mutex m_;
  std::condition_variable wake_, done_;
  const std::function<void(int)>* fn_ = nullptr;
  std::atomic<int> next_{0};
  int count_ = 0, busy_ = 0;
  unsigned round_ = 0;
  bool quit_ = false;
};
}  // namespace pp
