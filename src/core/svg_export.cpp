#include <cstdarg>
#include <cstdio>

#include "graph.h"

namespace pp {
static std::string fmt(const char* f, ...) {
  char b[512];
  va_list a;
  va_start(a, f);
  vsnprintf(b, sizeof b, f, a);
  va_end(a);
  return b;
}
static std::string hex(Color c) {
  auto q = [](float v) { return (int)std::lround(clamp01(v) * 255); };
  return fmt("#%02x%02x%02x", q(c.r), q(c.g), q(c.b));
}

// Writes the current frame. Curves stay curves, gradients stay editable, and
// glow becomes a blur filter, so the file opens cleanly in Illustrator,
// CorelDRAW and Inkscape.
std::string exportSvg(const Graph& g) {
  std::string defs, body;
  int id = 0;
  auto paint = [&](const Paint& p, const Rect& r, const char* attr) -> std::string {
    if (p.kind == Paint::None) return fmt(" %s=\"none\"", attr);
    if (p.kind == Paint::Solid) {
      std::string s = fmt(" %s=\"%s\"", attr, hex(p.a).c_str());
      if (p.a.a < 0.999f) s += fmt(" %s-opacity=\"%.3f\"", attr, clamp01(p.a.a));
      return s;
    }
    GradientLine l = gradientLine(p, r);
    ++id;
    std::string stops;
    auto stop = [&](float at, Color c) { stops += fmt("<stop offset=\"%g\" stop-color=\"%s\" stop-opacity=\"%.3f\"/>", at, hex(c).c_str(), clamp01(c.a)); };
    if (p.stops)
      for (auto& k : p.stops->list) stop(k.at, k.color);
    else stop(0, p.a), stop(1, p.b);
    if (p.kind == Paint::Linear)
      defs += fmt("<linearGradient id=\"g%d\" gradientUnits=\"userSpaceOnUse\" x1=\"%.3f\" y1=\"%.3f\" x2=\"%.3f\" y2=\"%.3f\">", id,
                  l.from.x, l.from.y, l.to.x, l.to.y) + stops + "</linearGradient>\n";
    else if (p.stretched())
      defs += fmt("<radialGradient id=\"g%d\" gradientUnits=\"userSpaceOnUse\" cx=\"0\" cy=\"0\" r=\"1\" gradientTransform=\"matrix(%.5f %.5f %.5f %.5f %.3f %.3f)\">", id,
                  p.place.a, p.place.b, p.place.c, p.place.d, p.place.e, p.place.f) + stops + "</radialGradient>\n";
    else
      defs += fmt("<radialGradient id=\"g%d\" gradientUnits=\"userSpaceOnUse\" cx=\"%.3f\" cy=\"%.3f\" r=\"%.3f\">", id, l.from.x,
                  l.from.y, length(l.to - l.from)) + stops + "</radialGradient>\n";
    return fmt(" %s=\"url(#g%d)\"", attr, id);
  };
  static const char* blends[] = {"", "plus-lighter", "screen", "multiply", "overlay", "difference", "exclusion", "color-dodge"};
  static const char* caps[] = {"butt", "round", "square"};
  static const char* joins[] = {"miter", "round", "bevel"};
  for (auto& it : g.result()->items) {
    std::string d = svgPathData(it.path);
    if (d.empty() || it.opacity <= 0) continue;
    Rect r = bounds(it.path);
    std::string look = paint(it.fill, r, "fill");
    if (it.strokeWidth > 0 && it.stroke.kind != Paint::None)
      look += paint(it.stroke, r, "stroke") + fmt(" stroke-width=\"%.3f\" stroke-linecap=\"%s\" stroke-linejoin=\"%s\"", it.strokeWidth,
                                                 caps[std::clamp(it.cap, 0, 2)], joins[std::clamp(it.join, 0, 2)]);
    std::string blend = it.blend == Blend::Normal ? "" : fmt(" style=\"mix-blend-mode:%s\"", blends[(int)it.blend]);
    if (it.glow > 0.5f && it.glowStrength > 0) {
      ++id;
      float m = it.glow * 1.5f + it.strokeWidth;
      defs += fmt("<filter id=\"g%d\" filterUnits=\"userSpaceOnUse\" x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\">"
                  "<feGaussianBlur stdDeviation=\"%.2f\"/></filter>\n", id, r.min.x - m, r.min.y - m, r.size().x + 2 * m,
                  r.size().y + 2 * m, it.glow / 2);
      body += "<path d=\"" + d + "\"" + look + fmt(" opacity=\"%.3f\" filter=\"url(#g%d)\"", it.opacity * it.glowStrength, id) + blend + "/>\n";
    }
    body += "<path d=\"" + d + "\"" + look + (it.opacity < 0.999f ? fmt(" opacity=\"%.3f\"", it.opacity) : "") + blend + "/>\n";
  }
  Color bg = g.background();
  std::string back;
  if (bg.a > 0) back = fmt("<rect width=\"%g\" height=\"%g\" fill=\"%s\" fill-opacity=\"%.3f\"/>\n", g.width, g.height, hex(bg).c_str(), bg.a);
  return fmt("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%g\" height=\"%g\" viewBox=\"0 0 %g %g\">\n",
             g.width, g.height, g.width, g.height) + (defs.empty() ? "" : "<defs>\n" + defs + "</defs>\n") + back + body + "</svg>\n";
}
}  // namespace pp
