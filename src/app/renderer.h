#pragma once
#include <memory>
#include <vector>

#include "core/geometry.h"

namespace pp {

// Draws shapes with the Skia into an OpenGL texture. This is the only
// file pair that knows about Skia's drawing side, so the drawing engine can be swapped here.
class Renderer {
 public:
  Renderer();
  ~Renderer();
  bool init(void* (*getProc)(const char*));
  const char* error() const { return error_; }

  struct View {
    int width = 1, height = 1;     // texture size in pixels
    Mat canvasToPixels;
    Color surround{0.1f, 0.1f, 0.11f, 1};
    bool dimOutside = true;        // fade what hangs over the canvas edge instead of hiding it
  };
  // Returns a GL texture that stays valid until the next call with the same slot.
  unsigned render(int slot, const Shape& shape, Color background, Vec2 canvasSize, const View& view);
  // Reads a slot back as RGBA, top row first.
  std::vector<unsigned char> read(int slot);
  double lastMs = 0;

 private:
  struct Impl;
  std::unique_ptr<Impl> d;
  const char* error_ = "";
};

}  // namespace pp
