#pragma once
// What the PDF and PostScript readers share: print colors, gradients made by functions, and unpacking.
#include <functional>
#include <string>

#include "import.h"

namespace pp {
Color fromCmyk(float c, float m, float y, float k);  // as it looks when printed
Color fromLab(float l, float a, float b);
// Samples `color` from 0 to 1 and keeps only the places where the gradient bends. `edges` are where it may jump.
std::shared_ptr<const Stops> sampleStops(const std::function<Color(float)>& color, const std::vector<float>& edges, bool before, bool after);
// A round gradient between two circles, as far as PulsePath can show it: around one middle.
Paint roundGradient(const Mat& m, Vec2 c0, float r0, Vec2 c1, float r1, const std::function<Color(float)>& color, std::vector<float> edges, bool before, bool after, ArtBuilder& b);
Paint straightGradient(const Mat& m, Vec2 p0, Vec2 p1, const std::function<Color(float)>& color, const std::vector<float>& edges, bool before, bool after);
// Unpack data, keeping what came out before any damage. Never more than `most` bytes.
std::string inflate(const std::string& in, size_t most, bool header = true, size_t* used = nullptr);  // `used`: how much of `in` it took
std::string unpackLzw(const std::string& in, size_t most, bool early = true, size_t* used = nullptr);
std::string unpackAscii85(const std::string& in);
std::string unpackHex(const std::string& in);
std::string unpackRuns(const std::string& in, size_t most);
}  // namespace pp
