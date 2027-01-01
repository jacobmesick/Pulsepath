#pragma once
#include <memory>
#include <string>

namespace pp {

// Shares the live picture with other programs on this PC through Spout.
// Needs the OpenGL context to be current. Does nothing outside Windows.
class SpoutOutput {
 public:
  SpoutOutput();
  ~SpoutOutput();
  static bool supported();
  // False while waiting to try again after a failure, so nothing is drawn for nobody.
  bool ready(double now) const { return now >= retryAt_; }
  bool send(const std::string& name, unsigned texture, int width, int height, double now);
  void stop();

  bool sending() const { return sending_; }
  std::string name() const;  // Spout adds a number when the name is taken
  int width() const { return w_; }
  int height() const { return h_; }
  const std::string& error() const { return error_; }

 private:
  struct Impl;
  std::unique_ptr<Impl> d;
  bool sending_ = false;
  int w_ = 0, h_ = 0;
  double retryAt_ = 0;
  std::string error_;
};

}  // namespace pp
