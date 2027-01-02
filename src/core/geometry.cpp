#include "geometry.h"

#include <cstdio>

#include "clipper2/clipper.h"

namespace pp {

Mat Mat::rotate(float r) {
  float c = std::cos(r), s = std::sin(r);
  return {c, s, -s, c, 0, 0};
}
Mat operator*(const Mat& o, const Mat& i) {
  return {o.a * i.a + o.c * i.b,       o.b * i.a + o.d * i.b,
          o.a * i.c + o.c * i.d,       o.b * i.c + o.d * i.d,
          o.a * i.e + o.c * i.f + o.e, o.b * i.e + o.d * i.f + o.f};
}
Mat Mat::inverse() const {
  float k = det();
  if (std::fabs(k) < 1e-12f) return {};
  k = 1 / k;
  return {d * k, -b * k, -c * k, a * k, (c * f - d * e) * k, (b * e - a * f) * k};
}

Color hsv(float h, float s, float v, float a) {
  h = (h - std::floor(h)) * 6;
  int i = (int)h;
  float f = h - i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
  switch (i % 6) {
    case 0: return {v, t, p, a};
    case 1: return {q, v, p, a};
    case 2: return {p, v, t, a};
    case 3: return {p, q, v, a};
    case 4: return {t, p, v, a};
    default: return {v, p, q, a};
  }
}
void toHsv(Color c, float& h, float& s, float& v) {
  float mx = std::max({c.r, c.g, c.b}), mn = std::min({c.r, c.g, c.b}), d = mx - mn;
  v = mx;
  s = mx > 0 ? d / mx : 0;
  if (d <= 0) h = 0;
  else if (mx == c.r) h = (c.g - c.b) / d / 6;
  else if (mx == c.g) h = ((c.b - c.r) / d + 2) / 6;
  else h = ((c.r - c.g) / d + 4) / 6;
  h -= std::floor(h);
}
Color lerp(Color a, Color b, float t) {
  return {lerp(a.r, b.r, t), lerp(a.g, b.g, t), lerp(a.b, b.b, t), lerp(a.a, b.a, t)};
}

bool Paint::stretched() const {
  Vec2 u{place.a, place.b}, v{place.c, place.d};
  const float n = std::max(dot(u, u), dot(v, v));
  return stops && kind == Radial && (std::fabs(dot(u, v)) > n * 0.01f || std::fabs(dot(u, u) - dot(v, v)) > n * 0.01f);
}
GradientLine gradientLine(const Paint& p, const Rect& r) {
  if (p.stops) {
    const Vec2 from{p.place.e, p.place.f}, u{p.place.a, p.place.b}, v{p.place.c, p.place.d};
    if (p.kind == Paint::Radial) return {from, from + Vec2{std::max(0.01f, p.place.scale()), 0}};
    // The colors run along `u` but their bands lie along `v`, which a stretch may have tilted.
    const Vec2 n{v.y, -v.x};
    const float nn = dot(n, n);
    return {from, from + (nn > 1e-12f ? n * (dot(u, n) / nn) : u)};
  }
  Vec2 c = r.center(), h = r.size() * 0.5f;
  if (p.kind == Paint::Radial) return {c, c + Vec2{std::max(1.f, std::max(h.x, h.y)), 0}};
  float a = p.angle * kPi / 180;
  Vec2 d{std::cos(a), std::sin(a)};
  float reach = std::max(0.5f, std::fabs(d.x) * h.x + std::fabs(d.y) * h.y);
  return {c - d * reach, c + d * reach};
}

// --- construction ---------------------------------------------------------
static constexpr float kCircle = 0.5522847498f;

Path makeRect(Vec2 c, float w, float h, float r) {
  float x = w / 2, y = h / 2;
  r = std::clamp(r, 0.f, std::min(std::fabs(x), std::fabs(y)));
  Contour k;
  k.closed = true;
  if (r < 0.01f) {
    for (Vec2 p : {Vec2{-x, -y}, {x, -y}, {x, y}, {-x, y}}) k.pts.push_back({c + p, {}, {}});
  } else {
    float q = r * kCircle;
    k.pts = {{{-x + r, -y}, {-q, 0}, {}}, {{x - r, -y}, {}, {q, 0}}, {{x, -y + r}, {0, -q}, {}},
             {{x, y - r}, {}, {0, q}},    {{x - r, y}, {q, 0}, {}},  {{-x + r, y}, {}, {-q, 0}},
             {{-x, y - r}, {0, q}, {}},   {{-x, -y + r}, {}, {0, -q}}};
    for (auto& a : k.pts) a.p = a.p + c;
  }
  return {k};
}
Path makeEllipse(Vec2 c, float w, float h) {
  float x = w / 2, y = h / 2, qx = x * kCircle, qy = y * kCircle;
  Contour k;
  k.closed = true;
  k.pts = {{c + Vec2{0, -y}, {-qx, 0}, {qx, 0}},
           {c + Vec2{x, 0}, {0, -qy}, {0, qy}},
           {c + Vec2{0, y}, {qx, 0}, {-qx, 0}},
           {c + Vec2{-x, 0}, {0, qy}, {0, -qy}}};
  return {k};
}
Path makePolygon(Vec2 c, float r, int n) {
  n = std::clamp(n, 3, 256);
  Contour k;
  k.closed = true;
  for (int i = 0; i < n; i++) {
    float a = kTau * i / n - kPi / 2;
    k.pts.push_back({c + Vec2{std::cos(a), std::sin(a)} * r, {}, {}});
  }
  return {k};
}
Path makeStar(Vec2 c, float ro, float ri, int n) {
  n = std::clamp(n, 2, 256);
  Contour k;
  k.closed = true;
  for (int i = 0; i < n * 2; i++) {
    float a = kPi * i / n - kPi / 2;
    k.pts.push_back({c + Vec2{std::cos(a), std::sin(a)} * (i % 2 ? ri : ro), {}, {}});
  }
  return {k};
}

void transform(Path& p, const Mat& m) {
  for (auto& c : p)
    for (auto& a : c.pts) {
      a.p = m.apply(a.p);
      a.in = m.applyVector(a.in);
      a.out = m.applyVector(a.out);
    }
}
void transform(Item& it, const Mat& m) {
  transform(it.path.edit(), m);
  it.toCanvas = m * it.toCanvas;
  it.strokeWidth *= m.scale();
  it.glow *= m.scale();
  for (Paint* p : {&it.fill, &it.stroke})
    if (p->stops) p->place = m * p->place;
}

// --- measuring --------------------------------------------------------------
Vec2 evalCubic(Vec2 p0, Vec2 p1, Vec2 p2, Vec2 p3, float t) {
  float s = 1 - t;
  return p0 * (s * s * s) + p1 * (3 * s * s * t) + p2 * (3 * s * t * t) + p3 * (t * t * t);
}
static Vec2 cubicTangent(const Vec2 q[4], float t) {
  float s = 1 - t;
  Vec2 d = (q[1] - q[0]) * (s * s) + (q[2] - q[1]) * (2 * s * t) + (q[3] - q[2]) * (t * t);
  if (length(d) < 1e-5f) d = q[3] - q[0];
  return normalize(d);
}
void segment(const Contour& c, int i, Vec2 out[4]) {
  const Anchor& a = c.pts[i];
  const Anchor& b = c.pts[(i + 1) % c.pts.size()];
  out[0] = a.p;
  out[1] = a.p + a.out;
  out[2] = b.p + b.in;
  out[3] = b.p;
}
Rect bounds(const Path& p) {
  Rect r;
  for (auto& c : p) {
    for (auto& a : c.pts) r.add(a.p);
    for (int i = 0; i < c.segments(); i++) {
      Vec2 q[4];
      segment(c, i, q);
      auto inside = [&](Vec2 v) { return v.x >= r.min.x && v.x <= r.max.x && v.y >= r.min.y && v.y <= r.max.y; };
      if (inside(q[1]) && inside(q[2])) continue;  // a curve never leaves the box around its handles
      for (int k = 1; k < 12; k++) r.add(evalCubic(q[0], q[1], q[2], q[3], k / 12.f));
    }
  }
  return r;
}
Rect bounds(const Shape& s) {
  Rect r;
  for (auto& it : s.items) {
    Rect b = bounds(it.path);
    if (b.valid()) r.add(b.min), r.add(b.max);
  }
  return r;
}

int insertAnchor(Contour& c, int seg, float t) {
  Vec2 q[4];
  segment(c, seg, q);
  size_t next = (seg + 1) % c.pts.size();
  Vec2 ab = lerp(q[0], q[1], t), bc = lerp(q[1], q[2], t), cd = lerp(q[2], q[3], t);
  Vec2 abc = lerp(ab, bc, t), bcd = lerp(bc, cd, t), mid = lerp(abc, bcd, t);
  c.pts[seg].out = ab - q[0];
  c.pts[next].in = cd - q[3];
  c.pts.insert(c.pts.begin() + seg + 1, Anchor{mid, abc - mid, bcd - mid});
  return seg + 1;
}

static int stepsFor(const Vec2 q[4], float tol) {
  Vec2 d1 = q[0] - q[1] * 2 + q[2], d2 = q[1] - q[2] * 2 + q[3];
  float m = std::max(length(d1), length(d2));
  const float n = std::ceil(std::sqrt(0.75f * m / tol));
  return n < 64 ? std::max((int)n, 1) : 64;  // Wang's formula
}
std::vector<Vec2> flatten(const Contour& c, float tol) {
  std::vector<Vec2> out;
  if (c.pts.empty()) return out;
  out.push_back(c.pts[0].p);
  for (int i = 0; i < c.segments(); i++) {
    Vec2 q[4];
    segment(c, i, q);
    int n = stepsFor(q, tol);
    for (int k = 1; k <= n; k++) out.push_back(evalCubic(q[0], q[1], q[2], q[3], (float)k / n));
  }
  if (c.closed && out.size() > 1) out.pop_back();
  return out;
}
bool nearestOnPath(const Path& p, Vec2 q, int& bc, int& bs, float& bt, float& bd) {
  bd = 1e30f;
  for (int ci = 0; ci < (int)p.size(); ci++)
    for (int s = 0; s < p[ci].segments(); s++) {
      Vec2 k[4];
      segment(p[ci], s, k);
      float lt = 0, ld = 1e30f;
      for (int i = 0; i <= 24; i++) {
        float d = length(evalCubic(k[0], k[1], k[2], k[3], i / 24.f) - q);
        if (d < ld) ld = d, lt = i / 24.f;
      }
      for (float h = 1 / 48.f; h > 1e-4f; h *= 0.5f)
        for (float t : {lt - h, lt + h}) {
          t = clamp01(t);
          float d = length(evalCubic(k[0], k[1], k[2], k[3], t) - q);
          if (d < ld) ld = d, lt = t;
        }
      if (ld < bd) bd = ld, bc = ci, bs = s, bt = lt;
    }
  return bd < 1e29f;
}
bool pointInside(const Path& p, Vec2 q) {  // non-zero winding
  int w = 0;
  for (auto& c : p) {
    auto pts = flatten(c, 0.5f);
    for (size_t i = 0, n = pts.size(); i < n; i++) {
      Vec2 a = pts[i], b = pts[(i + 1) % n];
      if (a.y <= q.y && b.y > q.y && cross(b - a, q - a) > 0) w++;
      if (a.y > q.y && b.y <= q.y && cross(b - a, q - a) < 0) w--;
    }
  }
  return w != 0;
}

float signedArea(const Path& p) {
  float a = 0;
  for (auto& c : p) {
    auto f = flatten(c, 1);
    for (size_t i = 0; i < f.size(); i++) a += cross(f[i], f[(i + 1) % f.size()]) / 2;
  }
  return a;
}
void reverse(Path& p) {
  for (auto& c : p) {
    std::reverse(c.pts.begin(), c.pts.end());
    for (auto& a : c.pts) std::swap(a.in, a.out);
  }
}

// Cumulative length table: kLut samples per segment.
static constexpr int kLut = 16;
static std::vector<float> lengthTable(const Contour& c) {
  std::vector<float> t;
  t.reserve(c.segments() * kLut + 1);
  t.push_back(0);
  for (int s = 0; s < c.segments(); s++) {
    Vec2 q[4];
    segment(c, s, q);
    Vec2 prev = q[0];
    for (int i = 1; i <= kLut; i++) {
      Vec2 n = evalCubic(q[0], q[1], q[2], q[3], (float)i / kLut);
      t.push_back(t.back() + length(n - prev));
      prev = n;
    }
  }
  return t;
}
float contourLength(const Contour& c) { return lengthTable(c).back(); }
static void locate(const std::vector<float>& lut, float len, int& seg, float& t) {
  auto it = std::upper_bound(lut.begin(), lut.end(), len);
  int i = std::clamp((int)(it - lut.begin()) - 1, 0, (int)lut.size() - 2);
  float d = lut[i + 1] - lut[i];
  float f = d > 1e-9f ? clamp01((len - lut[i]) / d) : 0;
  seg = i / kLut;
  t = ((i % kLut) + f) / kLut;
}

static bool isCorner(const Anchor& a, Vec2 prevDir, Vec2 nextDir) {
  Vec2 i = length(a.in) > 1e-4f ? normalize(a.in * -1) : prevDir;
  Vec2 o = length(a.out) > 1e-4f ? normalize(a.out) : nextDir;
  return dot(i, o) < 0.94f;  // turns by more than about 20 degrees
}

std::vector<Sample> resample(const Contour& c, int count) {
  std::vector<Sample> out;
  auto lut = lengthTable(c);
  float total = lut.back();
  int segs = c.segments();
  if (total < 1e-4f || segs == 0) return out;
  count = std::clamp(count, 2, 2000);
  out.reserve(count + c.pts.size() + 1);
  auto tangentAt = [&](int s, float t) {
    Vec2 q[4];
    segment(c, s, q);
    return cubicTangent(q, t);
  };
  // Split the contour at its corners so they survive, and share points by length.
  std::vector<float> stops;
  int n = (int)c.pts.size();
  for (int i = 0; i < n; i++) {
    bool end = !c.closed && (i == 0 || i == n - 1);
    Vec2 before = end && i == 0 ? Vec2{} : tangentAt((i - 1 + segs) % segs, 1);
    Vec2 after = end && i == n - 1 ? Vec2{} : tangentAt(i % segs, 0);
    if (end || isCorner(c.pts[i], before, after)) stops.push_back(i == segs ? total : lut[i * kLut]);
  }
  bool hasCorners = !stops.empty();
  if (!hasCorners) stops.push_back(0);
  if (c.closed) stops.push_back(stops[0] + total);
  for (size_t k = 0; k + 1 < stops.size(); k++) {
    float a = stops[k], b = stops[k + 1];
    int m = std::max(1, (int)std::lround(count * (b - a) / total));
    for (int i = 0; i < m + (!c.closed && k + 2 == stops.size()); i++) {
      float len = lerp(a, b, (float)i / m);
      bool corner = hasCorners && (i == 0 || i == m);
      int s;
      float t;
      locate(lut, std::fmod(len, c.closed ? total : total * 2), s, t);
      Vec2 q[4];
      segment(c, s, q);
      Vec2 tan = cubicTangent(q, t);
      if (corner && (c.closed || (i == 0 && k > 0))) {  // average both sides of the corner
        int prev = (s - 1 + segs) % segs;
        if (t < 0.5f) tan = tangentAt(prev, 1) + tangentAt(s, 0);
        else tan = tangentAt(s, 1) + tangentAt((s + 1) % segs, 0);
        tan = normalize(tan);
      }
      out.push_back({evalCubic(q[0], q[1], q[2], q[3], t), {tan.y, -tan.x}, len / total, corner});
    }
  }
  for (auto& s : out) s.u -= std::floor(s.u - 1e-6f * (s.u == 1));
  return out;
}
Contour smoothThrough(const std::vector<Vec2>& p, const std::vector<char>& corner, bool closed) {
  Contour c;
  c.closed = closed;
  int n = (int)p.size();
  c.pts.reserve(n);
  for (int i = 0; i < n; i++) {
    Vec2 prev = i ? p[i - 1] : closed ? p[n - 1] : p[0];
    Vec2 next = i + 1 < n ? p[i + 1] : closed ? p[0] : p[n - 1];
    Anchor a{p[i], {}, {}};
    if (corner[i]) {
      a.in = (prev - p[i]) * (1 / 3.f);
      a.out = (next - p[i]) * (1 / 3.f);
    } else {
      Vec2 d = normalize(next - prev);
      a.in = d * (-length(p[i] - prev) / 3);
      a.out = d * (length(next - p[i]) / 3);
    }
    c.pts.push_back(a);
  }
  return c;
}

// --- trim -------------------------------------------------------------------
static void splitRange(Vec2 q[4], float t0, float t1) {
  auto cut = [](const Vec2 k[4], float t, Vec2 l[4], Vec2 r[4]) {
    Vec2 ab = lerp(k[0], k[1], t), bc = lerp(k[1], k[2], t), cd = lerp(k[2], k[3], t);
    Vec2 abc = lerp(ab, bc, t), bcd = lerp(bc, cd, t), m = lerp(abc, bcd, t);
    l[0] = k[0], l[1] = ab, l[2] = abc, l[3] = m;
    r[0] = m, r[1] = bcd, r[2] = cd, r[3] = k[3];
  };
  Vec2 l[4], r[4], x[4];
  cut(q, t1, l, r);
  cut(l, t1 > 1e-6f ? t0 / t1 : 0, x, r);
  for (int i = 0; i < 4; i++) q[i] = r[i];
}
static Contour extract(const Contour& c, const std::vector<float>& lut, float from, float to) {
  Contour out;
  float total = lut.back();
  int segs = c.segments();
  for (int lap = 0; lap < 2; lap++)
    for (int s = 0; s < segs; s++) {
      float a = lap * total + lut[s * kLut], b = lap * total + lut[(s + 1) * kLut];
      float lo = std::max(a, from), hi = std::min(b, to);
      if (hi - lo < 1e-4f) continue;
      int x;
      float t0 = 0, t1 = 1;
      if (lo > a) locate(lut, lo - lap * total, x, t0);
      if (hi < b) locate(lut, hi - lap * total, x, t1);
      Vec2 q[4];
      segment(c, s, q);
      splitRange(q, t0, t1);
      if (out.pts.empty()) out.pts.push_back({q[0], {}, {}});
      out.pts.back().out = q[1] - q[0];
      out.pts.push_back({q[3], q[2] - q[3], {}});
    }
  return out;
}
Path trim(const Path& p, float start, float end, float offset) {
  if (start > end) std::swap(start, end);
  start = clamp01(start), end = clamp01(end);
  if (end - start >= 0.9999f) return p;
  Path out;
  if (end - start < 1e-4f) return out;
  float o = offset - std::floor(offset);
  for (auto& c : p) {
    if (!c.segments()) continue;
    auto lut = lengthTable(c);
    float L = lut.back(), a = (start + o) * L, b = (end + o) * L;
    if (L < 1e-4f) continue;
    if (a >= L) a -= L, b -= L;
    if (c.closed) {
      out.push_back(extract(c, lut, a, b));
    } else {  // an open path cannot wrap through its gap
      out.push_back(extract(c, lut, a, std::min(b, L)));
      if (b > L) out.push_back(extract(c, lut, 0, b - L));
    }
  }
  return out;
}

// --- combining and growing shapes ---
// Skia keeps true curves but gives up on some tangled input. Clipper2 never does,
// at the price of turning curves into fine straight pieces, so it is the backup.
namespace c2 = Clipper2Lib;
static double fits(float v) { return std::isnan(v) ? 0 : std::clamp(v, -1.5e6f, 1.5e6f); }  // it fails on larger ones
static c2::PathsD toClipper(const Path& p) {
  c2::PathsD out;
  for (auto& c : p) {
    c2::PathD k;
    for (Vec2 v : flatten(c, 0.05f)) k.push_back({fits(v.x), fits(v.y)});
    if (k.size() > 2) out.push_back(std::move(k));
  }
  return out;
}
static Path fromClipper(const c2::PathsD& p) {
  Path out;
  for (auto& k : p) {
    Contour c;
    c.closed = true;
    for (auto& v : k) c.pts.push_back({{(float)v.x, (float)v.y}, {}, {}});
    out.push_back(std::move(c));
  }
  return out;
}
Path booleanOp(const Path& a, const Path& b, BoolOp op) {
#ifndef PULSEPATH_NO_SKIA  // the wallpaper player leaves Skia out to stay small
  if (auto p = skiaBoolean(a, b, op)) return *p;
#endif
  return straightBoolean(a, b, op);
}
Path straightBoolean(const Path& a, const Path& b, BoolOp op, bool evenOdd) {
  c2::ClipType t = op == BoolOp::Union       ? c2::ClipType::Union
                   : op == BoolOp::Subtract  ? c2::ClipType::Difference
                   : op == BoolOp::Intersect ? c2::ClipType::Intersection
                                             : c2::ClipType::Xor;
  return fromClipper(c2::BooleanOp(t, evenOdd ? c2::FillRule::EvenOdd : c2::FillRule::NonZero, toClipper(a), toClipper(b), 3));
}
Path offsetPath(const Path& p, float amount, bool round) {
  if (std::fabs(amount) < 0.01f) return p;
  auto solid = c2::Union(toClipper(p), c2::FillRule::NonZero, 3);
  return fromClipper(c2::InflatePaths(solid, amount, round ? c2::JoinType::Round : c2::JoinType::Miter,
                                      c2::EndType::Polygon, 4, 3, 0.1));
}

// --- svg --------------------------------------------------------------------
std::string svgPathData(const Path& p) {
  std::string s;
  auto num = [&](float v) {
    char b[32];
    snprintf(b, sizeof b, "%.3f", v);
    std::string t = b;
    while (t.back() == '0') t.pop_back();
    if (t.back() == '.') t.pop_back();
    if (t == "-0") t = "0";
    s += t;
  };
  auto pt = [&](Vec2 v) { num(v.x), s += ' ', num(v.y); };
  for (auto& c : p) {
    if (c.pts.size() < 2) continue;
    s += "M", pt(c.pts[0].p);
    for (int i = 0; i < c.segments(); i++) {
      Vec2 q[4];
      segment(c, i, q);
      if (length(q[1] - q[0]) < 1e-4f && length(q[2] - q[3]) < 1e-4f) {
        if (c.closed && i == c.segments() - 1) break;  // Z draws it
        s += "L", pt(q[3]);
      } else {
        s += "C", pt(q[1]), s += ' ', pt(q[2]), s += ' ', pt(q[3]);
      }
    }
    if (c.closed) s += "Z";
  }
  return s;
}

}  // namespace pp
