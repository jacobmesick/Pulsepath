#include "artwork.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

#include "nlohmann/json.hpp"

namespace pp {
using json = nlohmann::ordered_json;

bool Artwork::hasBare() const {
  for (auto& p : items)
    if (p.bare) return true;
  return false;
}

static json colorText(Color c) {
  auto q = [](float v) { return (int)std::lround(clamp01(v) * 255); };
  char b[16];
  snprintf(b, sizeof b, "%02x%02x%02x%02x", q(c.r), q(c.g), q(c.b), q(c.a));
  return b;
}
static Color colorFrom(const json& j) {
  const unsigned long v = strtoul(j.get<std::string>().c_str(), nullptr, 16);
  return {(v >> 24 & 255) / 255.f, (v >> 16 & 255) / 255.f, (v >> 8 & 255) / 255.f, (v & 255) / 255.f};
}
static json paintJson(const Paint& p) {
  if (!p.stops) return colorText(p.a);
  json stops = json::array();
  for (auto& s : p.stops->list) stops.push_back({s.at, colorText(s.color)});
  return {{"round", p.kind == Paint::Radial}, {"place", {p.place.a, p.place.b, p.place.c, p.place.d, p.place.e, p.place.f}}, {"stops", stops}};
}
static Paint paintFrom(const json& j) {
  Paint p;
  if (j.is_string()) return p.kind = Paint::Solid, p.a = p.b = colorFrom(j), p;
  p.kind = j.at("round") ? Paint::Radial : Paint::Linear;
  auto& m = j.at("place");
  p.place = {m.at(0), m.at(1), m.at(2), m.at(3), m.at(4), m.at(5)};
  auto s = std::make_shared<Stops>();
  for (auto& k : j.at("stops")) s->list.push_back({k.at(0), colorFrom(k.at(1))});
  if (s->list.size() < 2) throw std::runtime_error("A gradient in an imported drawing is damaged.");
  p.a = s->list.front().color, p.b = s->list.back().color;
  p.stops = s;
  return p;
}

std::string writeArtwork(const Artwork& a) {
  json j{{"name", a.name}, {"left", a.left}, {"parts", json::array()}, {"items", json::array()}};
  for (auto& p : a.parts) j["parts"].push_back({p.name, p.first, p.count});
  for (auto& p : a.items) {
    const Item& it = p.item;
    json k{{"d", svgPathData(it.path)}};
    if (it.fill.kind != Paint::None) k["fill"] = paintJson(it.fill);
    if (it.stroke.kind != Paint::None) k["stroke"] = paintJson(it.stroke), k["width"] = it.strokeWidth, k["cap"] = it.cap, k["join"] = it.join;
    if (it.opacity != 1) k["opacity"] = it.opacity;
    if (it.blend != Blend::Normal) k["blend"] = (int)it.blend;
    if (p.bare) k["bare"] = true;
    j["items"].push_back(k);
  }
  return j.dump(-1, ' ', false, json::error_handler_t::replace);  // names may hold broken text
}
Artwork readArtwork(const std::string& text) {
  json j = json::parse(text);
  Artwork a;
  a.name = j.value("name", ""), a.left = j.value("left", "");
  for (auto& k : j.at("items")) {
    Artwork::Piece p;
    Item& it = p.item;
    it.path = parsePathData(k.at("d"));
    if (k.contains("fill")) it.fill = paintFrom(k["fill"]);
    if (k.contains("stroke")) it.stroke = paintFrom(k["stroke"]), it.strokeWidth = k.value("width", 1.f), it.cap = std::clamp(k.value("cap", 0), 0, 2), it.join = std::clamp(k.value("join", 0), 0, 2);
    it.opacity = clamp01(k.value("opacity", 1.f));
    it.blend = (Blend)std::clamp(k.value("blend", 0), 0, (int)Blend::Count - 1);
    p.bare = k.value("bare", false);
    a.items.push_back(std::move(p));
  }
  for (auto& k : j.at("parts")) {
    Artwork::Part p{k.at(0), k.at(1), k.at(2), {}};
    if (p.first < 0 || p.count < 0 || p.first > (int)a.items.size() || p.count > (int)a.items.size() - p.first) throw std::runtime_error("An imported drawing is damaged.");
    a.parts.push_back(p);
  }
  return a;
}

static std::map<std::string, ArtPtr>& kept() {
  static std::map<std::string, ArtPtr> m;
  return m;
}
ArtPtr keepArtwork(Artwork a) {
  unsigned long long h = 14695981039346656037ull;
  for (unsigned char c : writeArtwork(a)) h = (h ^ c) * 1099511628211ull;
  char id[20];
  snprintf(id, sizeof id, "%016llx", h);
  a.id = id;
  a.whole = {a.name, 0, (int)a.items.size(), {}};
  auto measure = [&](Artwork::Part& p) {
    for (int i = p.first; i < p.first + p.count; i++)
      if (Rect b = bounds(a.items[i].item.path); b.valid()) p.box.add(b.min), p.box.add(b.max);
  };
  measure(a.whole);
  for (auto& p : a.parts) measure(p);
  auto& slot = kept()[a.id];
  if (!slot) slot = std::make_shared<const Artwork>(std::move(a));
  return slot;
}
ArtPtr findArtwork(const std::string& id) {
  auto i = kept().find(id);
  return i == kept().end() ? nullptr : i->second;
}

// --- path data ----------------------------------------------------------------
static void arcTo(Contour& c, Vec2 from, float rx, float ry, float turn, bool large, bool sweep, Vec2 to) {
  rx = std::fabs(rx), ry = std::fabs(ry);
  if (rx < 1e-6f || ry < 1e-6f || length(to - from) < 1e-9f) return c.pts.push_back({to, {}, {}});
  // The center of the ellipse, from the SVG specification, appendix B.2.4. In doubles, because flat arcs lose a lot.
  const double a = turn * kPi / 180, cs = std::cos(a), sn = std::sin(a);
  const double dx = (from.x - to.x) / 2., dy = (from.y - to.y) / 2., x = cs * dx + sn * dy, y = -sn * dx + cs * dy;
  double Rx = rx, Ry = ry;
  const double grow = x * x / (Rx * Rx) + y * y / (Ry * Ry);
  if (grow > 1) Rx *= std::sqrt(grow), Ry *= std::sqrt(grow);
  const double den = Rx * Rx * y * y + Ry * Ry * x * x;
  const double k = (large == sweep ? -1 : 1) * std::sqrt(std::max(0., (Rx * Rx * Ry * Ry - den) / den));
  const double cx = k * Rx * y / Ry, cy = -k * Ry * x / Rx;
  const double start = std::atan2((y - cy) / Ry, (x - cx) / Rx);
  double span = std::atan2((-y - cy) / Ry, (-x - cx) / Rx) - start;
  if (sweep && span < 0) span += 2 * kPi;
  if (!sweep && span > 0) span -= 2 * kPi;
  const int n = std::clamp((int)std::ceil(std::fabs(span) / (kPi / 2) - 1e-4), 1, 4);
  const double step = span / n, h = 4 / 3. * std::tan(step / 4);
  const Mat m = Mat::translate((from.x + to.x) / 2, (from.y + to.y) / 2) * Mat::rotate((float)a) * Mat::translate((float)cx, (float)cy) * Mat::scaling((float)Rx, (float)Ry);
  for (int i = 1; i <= n; i++) {
    const double t0 = start + step * (i - 1), t1 = start + step * i;
    c.pts.back().out = m.applyVector({(float)(-std::sin(t0) * h), (float)(std::cos(t0) * h)});
    const Vec2 p = i == n ? to : m.apply({(float)std::cos(t1), (float)std::sin(t1)});
    c.pts.push_back({p, m.applyVector({(float)(std::sin(t1) * h), (float)(-std::cos(t1) * h)}), {}});
  }
}

Path parsePathData(const std::string& d, size_t maxPoints) {
  Path out;
  Contour c;
  const char* s = d.c_str();
  auto space = [&] { while (*s == ' ' || *s == ',' || *s == '\t' || *s == '\n' || *s == '\r') s++; };
  auto number = [&](float& v) {
    space();
    if (!*s || !strchr("+-.0123456789", *s)) return false;
    char* end;
    v = strtof(s, &end);
    if (end == s || !std::isfinite(v)) return false;
    s = end;
    return true;
  };
  auto flag = [&](bool& v) {  // may stand against the next number: "a1 1 0 01.5.5"
    space();
    if (*s != '0' && *s != '1') return false;
    return v = *s++ == '1', true;
  };
  size_t points = 0;
  Vec2 at, start, lastCubic, lastQuad;
  char cmd = 0, before = 0;
  bool open = false;
  auto finish = [&](bool closed) {
    if (c.pts.size() > 1) {
      c.closed = closed;
      if (closed && c.pts.size() > 2 && length(c.pts.back().p - c.pts[0].p) < 1e-4f) c.pts[0].in = c.pts.back().in, c.pts.pop_back();
      out.push_back(std::move(c));
    }
    c = {}, open = false;
  };
  auto begin = [&] { if (!open) c.pts = {{at, {}, {}}}, start = at, open = true; };
  auto cubic = [&](Vec2 a, Vec2 b, Vec2 p) { begin(), c.pts.back().out = a - at, c.pts.push_back({p, b - p, {}}), at = p; };
  for (;;) {
    space();
    if (!*s) break;
    if (strchr(cmd ? "MmLlHhVvCcSsQqTtAaZz" : "Mm", *s)) cmd = *s++;
    else if (!cmd || cmd == 'Z' || cmd == 'z') break;
    const bool rel = cmd >= 'a';
    const Vec2 o = rel ? at : Vec2{};
    float v[7];
    auto read = [&](int n) {
      for (int i = 0; i < n; i++)
        if (!number(v[i])) return false;
      return true;
    };
    const char up = rel ? cmd - 32 : cmd;
    bool ok = true;
    if (up == 'Z') {
      if (open) at = start;
      finish(true);
    } else if (up == 'M') {
      if ((ok = read(2))) finish(false), at = o + Vec2{v[0], v[1]}, begin(), cmd = rel ? 'l' : 'L';
    } else if (up == 'L') {
      if ((ok = read(2))) begin(), at = o + Vec2{v[0], v[1]}, c.pts.push_back({at, {}, {}});
    } else if (up == 'H' || up == 'V') {
      if ((ok = read(1))) begin(), (up == 'H' ? at.x : at.y) = v[0] + (up == 'H' ? o.x : o.y), c.pts.push_back({at, {}, {}});
    } else if (up == 'C') {
      if ((ok = read(6))) lastCubic = o + Vec2{v[2], v[3]}, cubic(o + Vec2{v[0], v[1]}, lastCubic, o + Vec2{v[4], v[5]});
    } else if (up == 'S') {
      if ((ok = read(4))) {
        const Vec2 a = before == 'C' || before == 'S' ? at * 2 - lastCubic : at;
        lastCubic = o + Vec2{v[0], v[1]}, cubic(a, lastCubic, o + Vec2{v[2], v[3]});
      }
    } else if (up == 'Q' || up == 'T') {
      if ((ok = read(up == 'Q' ? 4 : 2))) {
        const Vec2 q = up == 'Q' ? o + Vec2{v[0], v[1]} : before == 'Q' || before == 'T' ? at * 2 - lastQuad : at;
        const Vec2 p = o + (up == 'Q' ? Vec2{v[2], v[3]} : Vec2{v[0], v[1]});
        lastQuad = q, cubic(lerp(at, q, 2 / 3.f), lerp(p, q, 2 / 3.f), p);
      }
    } else if (up == 'A') {
      bool large = false, sweep = false;
      if ((ok = read(3) && flag(large) && flag(sweep) && number(v[3]) && number(v[4]))) begin(), arcTo(c, at, v[0], v[1], v[2], large, sweep, o + Vec2{v[3], v[4]}), at = o + Vec2{v[3], v[4]};
    }
    if (!ok || ++points > maxPoints) break;
    before = up;
  }
  finish(false);
  return out;
}
}  // namespace pp
