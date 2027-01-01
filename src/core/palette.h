#pragma once
#include <string>
#include <vector>

#include "geometry.h"

namespace pp {

using Palette = std::vector<Color>;
inline constexpr size_t kMaxPalette = 256;

struct NamedPalette {
  std::string name;
  Palette colors;
};
const std::vector<NamedPalette>& readyPalettes();  // the first one is what a new scene starts with

// Position 0..1 runs over the whole palette; steps move on by whole colors and wrap around.
Color samplePalette(const Palette& p, float position, float steps, bool blend);

// The .gpl palette format, shared with Inkscape, GIMP and Krita.
std::string writeGpl(const NamedPalette& p);
bool readGpl(const std::string& text, NamedPalette& out);

}  // namespace pp
