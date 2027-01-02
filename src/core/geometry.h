#pragma once
#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace pp {

constexpr float kPi = 3.14159265358979f;
constexpr float kTau = 2.f * kPi;

struct Vec2 {
  float x = 0, y = 0;
};
inline Vec2 operator+(Vec2 a, Vec2 b) { return {a.x + b.x, a.y + b.y}; }
inline Vec2 operator-(Vec2 a, Vec2 b) { return {a.x - b.x, a.y - b.y}; }
inline Vec2 operator*(Vec2 a, float s) { return {a.x * s, a.y * s}; }
inline float dot(Vec2 a, Vec2 b) { return a.x * b.x + a.y * b.y; }
inline float cross(Vec2 a, Vec2 b) { return a.x * b.y - a.y * b.x; }
inline float length(Vec2 a) { return std::sqrt(dot(a, a)); }
inline Vec2 lerp(Vec2 a, Vec2 b, float t) { return a + (b - a) * t; }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
inline Vec2 normalize(Vec2 a) {
  float l = length(a);
  return l > 1e-6f ? a * (1 / l) : Vec2{0, 0};
}

// 2D affine transform. x' = a*x + c*y + e, y' = b*x + d*y + f
struct Mat {
  float a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
  Vec2 apply(Vec2 p) const { return {a * p.x + c * p.y + e, b * p.x + d * p.y + f}; }
  Vec2 applyVector(Vec2 p) const { return {a * p.x + c * p.y, b * p.x + d * p.y}; }
  float det() const { return a * d - b * c; }
  float scale() const { return std::sqrt(std::fabs(det())); }
  bool invertible() const { return std::fabs(det()) > 1e-9f; }
  Mat inverse() const;
  static Mat translate(float x, float y) { return {1, 0, 0, 1, x, y}; }
  static Mat scaling(float x, float y) { return {x, 0, 0, y, 0, 0}; }
  static Mat rotate(float radians);
};
Mat operator*(const Mat& outer, const Mat& inner);  // applies inner first

struct Color {
  float r = 1, g = 1, b = 1, a = 1;
};
Color hsv(float hue01, float s, float v, float a = 1);
void toHsv(Color c, float& h, float& s, float& v);
Color lerp(Color a, Color b, float t);

// A Bezier anchor. Handles are stored relative to the anchor position.
struct Anchor {
  Vec2 p, in, out;
  int id = 0;  // set once the point has a node, and then it never changes
};
struct Contour {
  std::vector<Anchor> pts;
  bool closed = false;
  int segments() const {
    int n = (int)pts.size();
    return n < 2 ? 0 : closed ? n : n - 1;
  }
};
using Path = std::vector<Contour>;

struct Rect {
  Vec2 min{1e30f, 1e30f}, max{-1e30f, -1e30f};
  bool valid() const { return max.x >= min.x && max.y >= min.y; }
  void add(Vec2 p) {
    min = {std::min(min.x, p.x), std::min(min.y, p.y)};
    max = {std::max(max.x, p.x), std::max(max.y, p.y)};
  }
  Vec2 center() const { return (min + max) * 0.5f; }
  Vec2 size() const { return max - min; }
};

// --- Shapes that flow through the wires ---------------------------------
// Any number of colors, for gradients that come from imported art.
struct Stops {
  struct Stop {
    float at;
    Color color;
  };
  std::vector<Stop> list;  // sorted, at least two
};
struct Paint {
  enum Kind { None, Solid, Linear, Radial } kind = None;
  Color a, b;
  float angle = 0;  // degrees, linear only
  // With stops, the gradient stays where the art has it instead of fitting the outline: `place` takes the
  // line from (0,0) to (1,0), or the circle of radius 1 around (0,0), to the canvas.
  std::shared_ptr<const Stops> stops;
  Mat place;
  bool stretched() const;  // a radial one that has become an ellipse
};
// Where a gradient starts and ends on a shape: shared by the screen and SVG.
struct GradientLine {
  Vec2 from, to;
};
GradientLine gradientLine(const Paint& p, const Rect& r);

enum class Blend { Normal, Add, Screen, Multiply, Overlay, Difference, Exclusion, ColorDodge, Count };

// A path that copies of an item share until one of them changes it, because most nodes pass
// the outline on untouched and big scenes have a lot of outline.
class SharedPath {
 public:
  SharedPath() = default;
  SharedPath(Path p) : p_(std::make_shared<Path>(std::move(p))) {}
  operator const Path&() const { return p_ ? *p_ : none(); }
  const Path& get() const { return *this; }
  Path& edit() {
    if (!p_ || p_.use_count() > 1) p_ = std::make_shared<Path>(get());
    return *p_;
  }
  bool empty() const { return get().empty(); }
  auto begin() const { return get().begin(); }
  auto end() const { return get().end(); }
  std::shared_ptr<const Path> shared() const { return p_; }

 private:
  static const Path& none() { static const Path p; return p; }
  std::shared_ptr<Path> p_;
};

struct Item {
  SharedPath path;       // in canvas coordinates, all transforms applied
  Mat toCanvas;          // source node space -> canvas, for on-canvas editing
  int source = 0;        // node that made this item
  Paint fill, stroke;
  float strokeWidth = 2;
  int cap = 1, join = 1;  // 0 butt/miter, 1 round, 2 square/bevel
  float opacity = 1;
  float glow = 0;         // blur radius of the glow copy
  float glowStrength = 1;
  Blend blend = Blend::Normal;
};
struct Shape {
  std::vector<Item> items;
};
using ShapePtr = std::shared_ptr<const Shape>;

// --- Path construction and editing ---------------------------------------
Path makeRect(Vec2 center, float w, float h, float cornerRadius);
Path makeEllipse(Vec2 center, float w, float h);
Path makePolygon(Vec2 center, float radius, int sides);
Path makeStar(Vec2 center, float outer, float inner, int points);

void transform(Path& p, const Mat& m);
void transform(Item& it, const Mat& m);
Rect bounds(const Path& p);
Rect bounds(const Shape& s);

Vec2 evalCubic(Vec2 p0, Vec2 p1, Vec2 p2, Vec2 p3, float t);
void segment(const Contour& c, int i, Vec2 out[4]);
// Splits segment `seg` at t, keeping the curve identical. Returns new anchor index.
int insertAnchor(Contour& c, int seg, float t);
std::vector<Vec2> flatten(const Contour& c, float tolerance = 0.25f);
bool nearestOnPath(const Path& p, Vec2 q, int& contour, int& seg, float& t, float& dist);
bool pointInside(const Path& p, Vec2 q);
float contourLength(const Contour& c);
float signedArea(const Path& p);  // positive when it runs clockwise on screen
void reverse(Path& p);

// --- Effects ---------------------------------------------------------------
Path trim(const Path& p, float start, float end, float offset);  // fractions 0..1
// Resamples to `perContour` points and pushes each along its normal by
// fn(fraction around the contour, point). Used by wave/spectrum/roughen.
template <class F> Path displace(const Path& p, int perContour, F&& fn);
struct Sample {
  Vec2 p, normal;
  float u;
  bool corner;
};
std::vector<Sample> resample(const Contour& c, int count);
Contour smoothThrough(const std::vector<Vec2>& pts, const std::vector<char>& corner, bool closed);

enum class BoolOp { Union, Subtract, Intersect, Exclude };
std::optional<Path> skiaBoolean(const Path& a, const Path& b, BoolOp op);  // nothing if Skia gives up
Path booleanOp(const Path& a, const Path& b, BoolOp op);
Path straightBoolean(const Path& a, const Path& b, BoolOp op, bool evenOdd = false);  // turns curves into short lines, and stays quick with very many points
Path offsetPath(const Path& p, float amount, bool round);

template <class F> Path displace(const Path& p, int perContour, F&& fn) {
  Path out;
  for (auto& c : p) {
    if (c.pts.size() < 2) continue;
    auto s = resample(c, perContour);
    std::vector<Vec2> pts;
    std::vector<char> corner;
    pts.reserve(s.size()), corner.reserve(s.size());
    for (auto& q : s) {
      pts.push_back(q.p + q.normal * fn(q.u, q.p));
      corner.push_back(q.corner);
    }
    out.push_back(smoothThrough(pts, corner, c.closed));
  }
  return out;
}

std::string svgPathData(const Path& p);

}  // namespace pp
