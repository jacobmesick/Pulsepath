#include "palette.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace pp {

static Color hex(unsigned v) { return {(v >> 16 & 255) / 255.f, (v >> 8 & 255) / 255.f, (v & 255) / 255.f, 1}; }
static NamedPalette make(const char* name, std::initializer_list<unsigned> colors) {
  NamedPalette p{name, {}};
  for (unsigned c : colors) p.colors.push_back(hex(c));
  return p;
}
const std::vector<NamedPalette>& readyPalettes() {
  static const std::vector<NamedPalette> all{
      make("Stage", {0xF59E2E, 0xF2643D, 0xD63359, 0xA83279, 0x6B4BD6, 0x3A7BF0, 0x2BB3D9, 0x40C4B8, 0x7ED36B, 0xF2D64B}),
      make("Neon", {0xFF1F6B, 0xFF5A1F, 0xFFE600, 0x6BFF2B, 0x00FFC2, 0x00C8FF, 0x5B3BFF, 0xE02BFF}),
      make("Sunset", {0xFFE3A3, 0xFFB65C, 0xFF7E4F, 0xF0485E, 0xB02E6E, 0x6A2670, 0x2F1F5C}),
      make("Ocean", {0xE3FFF6, 0x8FF0DF, 0x3ACFD0, 0x1B97C4, 0x1C5FA8, 0x1A3478, 0x121C47}),
      make("Embers", {0xFFF2B8, 0xFFC94D, 0xFF8A1F, 0xF04A16, 0xB81E1E, 0x661425}),
      make("Forest", {0xEAF2B6, 0xB7D968, 0x6FB04A, 0x2F7F4F, 0x1F5650, 0xC98B3C, 0x8A4B2A}),
      make("Candy", {0xFFC4DD, 0xFF8FB8, 0xC79BFF, 0x8FB8FF, 0x8FF0E0, 0xFFF0A3, 0xFFB894}),
      make("Aurora", {0xC8FFD4, 0x5CF2A0, 0x23C9A9, 0x2A8FC2, 0x4A55C9, 0x8A3FC4, 0xD64FB0}),
      make("Ultraviolet", {0xF5D9FF, 0xD48CFF, 0xA04DFF, 0x6A22E6, 0x3D14A8, 0xFF3DAE}),
      make("Silver", {0xFFFFFF, 0xD3D7DE, 0xA2A8B3, 0x727884, 0x474C57, 0x262A32}),
  };
  return all;
}

Color samplePalette(const Palette& p, float position, float steps, bool blend) {
  if (p.empty()) return {1, 1, 1, 1};
  const int n = (int)p.size();
  position = clamp01(position);
  float at = blend ? position * (n - 1) + steps : std::min(std::floor(position * n), n - 1.f) + std::floor(steps);
  at -= std::floor(at / n) * n;
  int i = std::clamp((int)at, 0, n - 1);
  return blend ? lerp(p[i], p[(i + 1) % n], clamp01(at - i)) : p[i];
}

std::string writeGpl(const NamedPalette& p) {
  std::string name = p.name;
  std::replace_if(name.begin(), name.end(), [](char c) { return c == '\n' || c == '\r'; }, ' ');
  std::string s = "GIMP Palette\nName: " + name + "\nColumns: 0\n#\n";
  for (Color c : p.colors) {
    auto b = [](float v) { return (int)std::lround(clamp01(v) * 255); };
    char line[64];
    snprintf(line, sizeof line, "%3d %3d %3d\t#%02X%02X%02X\n", b(c.r), b(c.g), b(c.b), b(c.r), b(c.g), b(c.b));
    s += line;
  }
  return s;
}
bool readGpl(const std::string& text, NamedPalette& out) {
  std::istringstream in(text);
  std::string line;
  if (!std::getline(in, line) || line.find("GIMP Palette") == line.npos) return false;
  NamedPalette p;
  while (std::getline(in, line) && p.colors.size() < kMaxPalette) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.rfind("Name:", 0) == 0) {
      size_t b = line.find_first_not_of(" \t", 5);
      p.name = b == line.npos ? "" : line.substr(b);
      continue;
    }
    int r, g, b;
    if (sscanf(line.c_str(), "%d %d %d", &r, &g, &b) != 3) continue;
    auto f = [](int v) { return std::clamp(v, 0, 255) / 255.f; };
    p.colors.push_back({f(r), f(g), f(b), 1});
  }
  if (p.colors.empty()) return false;
  out = std::move(p);
  return true;
}
}  // namespace pp
