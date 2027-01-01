#pragma once
#include <cstdint>
#include <vector>

#include "core/geometry.h"

namespace pp {

// Brings pictures from the graphics card to main memory without making it wait.
// The card also converts them to NV12, the layout video encoders take.
// Needs the OpenGL context to be current.
class FrameGrabber {
 public:
  ~FrameGrabber() { release(); }
  // False when the card is still busy with earlier pictures; that picture is then skipped.
  // `background` shows wherever the picture is see-through.
  bool start(unsigned texture, Color background, int width, int height, int64_t frame);
  // The oldest picture that has arrived, if any: top row first, full brightness plane, then color.
  bool fetch(std::vector<uint8_t>& nv12, int64_t& frame);
  void release();

 private:
  static constexpr int kSlots = 6;
  struct Slot {
    unsigned buffer = 0;
    void* fence = nullptr;
    int64_t frame = 0;
  } slots_[kSlots];
  int head_ = 0, count_ = 0, w_ = 0, h_ = 0;
  unsigned program_ = 0, vao_ = 0, fbo_ = 0, target_ = 0;
};

}  // namespace pp
