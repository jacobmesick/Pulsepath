// The node library. Each entry is its name, its settings, and what it does.
#include <algorithm>
#include <cmath>

#include "graph.h"

namespace pp {
namespace {

Pin num(const char* n, float def, float lo, float hi, const char* unit = "") {
  Pin p;
  p.name = n, p.def = def, p.min = lo, p.max = hi, p.unit = unit;
  return p;
}
Pin whole(const char* n, float def, float lo, float hi) {
  Pin p = num(n, def, lo, hi);
  p.kind = Pin::Int;
  return p;
}
Pin toggle(const char* n, bool def) {
  Pin p = num(n, def, 0, 1);
  p.kind = Pin::Toggle;
  return p;
}
Pin button(const char* n) {
  Pin p = num(n, 0, 0, 1);
  p.kind = Pin::Button;
  return p;
}
Pin choice(const char* n, std::vector<std::string> o, int def = 0) {
  Pin p = num(n, (float)def, 0, (float)o.size() - 1);
  p.kind = Pin::Choice;
  p.options = std::move(o);
  return p;
}
Pin color(const char* n, Color c) {
  Pin p;
  p.name = n, p.type = Type::Color, p.color = c;
  return p;
}
Pin shape(const char* n = "Shape") {
  Pin p;
  p.name = n, p.type = Type::Shape;
  return p;
}
Pin drawn(const char* n) {
  Pin p = num(n, 0, -2000, 4000, "px");
  p.drawn = true;
  return p;
}
Pin point(const char* n = "Point") {
  Pin p;
  p.name = n, p.type = Type::Point;
  return p;
}
Pin growing(Pin p) {
  p.repeats = true;
  return p;
}

float smoothing(float seconds, float dt) { return seconds > 1e-4f ? 1 - std::exp(-dt / seconds) : 1; }
float follow(float& s, float target, float attack, float release, float dt) {
  return s += (target - s) * smoothing(target > s ? attack : release, dt);
}
bool rising(float& previous, bool now) {
  bool r = now && previous < 0.5f;
  previous = now;
  return r;
}
float hash(int n, int seed) {  // repeatable random 0..1
  unsigned x = (unsigned)n * 374761393u + (unsigned)seed * 668265263u;
  x = (x ^ (x >> 13)) * 1274126177u;
  return ((x ^ (x >> 16)) & 0xffffff) / 16777216.f;
}
float noise(float x, int seed) {  // smooth, -1..1
  int i = (int)std::floor(x);
  float f = x - i;
  f = f * f * (3 - 2 * f);
  return lerp(hash(i, seed), hash(i + 1, seed), f) * 2 - 1;
}
float ease(float t, int kind) {
  t = clamp01(t);
  switch (kind) {
    case 1: return t * t * t;
    case 2: return 1 - std::pow(1 - t, 3.f);
    case 3: return t < .5f ? 4 * t * t * t : 1 - std::pow(-2 * t + 2, 3.f) / 2;
    case 4: {  // overshoot
      float u = t - 1;
      return 1 + 2.70158f * u * u * u + 1.70158f * u * u;
    }
    case 5: {  // bounce
      if (t < 1 / 2.75f) return 7.5625f * t * t;
      if (t < 2 / 2.75f) return t -= 1.5f / 2.75f, 7.5625f * t * t + .75f;
      if (t < 2.5f / 2.75f) return t -= 2.25f / 2.75f, 7.5625f * t * t + .9375f;
      return t -= 2.625f / 2.75f, 7.5625f * t * t + .984375f;
    }
    default: return t;
  }
}
const std::vector<std::string> kEases{"Linear", "Ease in", "Ease out", "Ease both", "Overshoot", "Bounce"};
const std::vector<std::string> kRates{"Free (Hz)", "4 bars", "2 bars", "1 bar", "2 beats", "1 beat", "1/2 beat", "1/4 beat"};
float beatsPer(int rate) {
  static const float b[] = {0, 16, 8, 4, 2, 1, 0.5f, 0.25f};
  return b[std::clamp(rate, 0, 7)];
}
// 0..inf position of a cycle that is either free running or locked to the tempo.
float cycle(const Eval& e, int ratePin, int hzPin, int st) {
  int r = e.integer(ratePin);
  if (r > 0) return (float)std::fmod(e.f.beats / beatsPer(r), 65536.0);
  float& ph = e.state(st);
  ph = std::fmod(ph + e.num(hzPin) * e.f.dt, 65536.f);
  if (ph < 0) ph += 65536.f;
  return ph;
}

Mat placeMat(float x, float y, float degrees, float s = 1) {
  return Mat::translate(x, y) * Mat::rotate(degrees * kPi / 180) * Mat::scaling(s, s);
}
void emit(const Eval& e, Path local, const Mat& m, bool open = false) {
  auto s = std::make_shared<Shape>();
  Item it;
  it.path = std::move(local);
  it.source = e.node.id;
  (open ? it.stroke : it.fill) = Paint{Paint::Solid, {0.9f, 0.9f, 0.92f, 1}, {}, 0};
  it.strokeWidth = 3;
  transform(it, m);
  it.strokeWidth = 3;
  s->items.push_back(std::move(it));
  e.out(0, ShapePtr(s));
}
template <class F> void each(const Eval& e, F&& f) {  // copy the incoming shape and edit every item
  auto s = std::make_shared<Shape>(e.shape(0));
  for (auto& it : s->items) f(it);
  e.out(0, ShapePtr(s));
}
Vec2 pivot(const Eval& e, int choicePin) {
  if (e.integer(choicePin) == 0) {
    Rect r = bounds(e.shape(0));
    if (r.valid()) return r.center();
  }
  return {e.f.width / 2, e.f.height / 2};
}
template <class F> void eachColor(Item& it, F&& f) {
  for (Paint* p : {&it.fill, &it.stroke}) {
    p->a = f(p->a), p->b = f(p->b);
    if (!p->stops) continue;
    auto s = std::make_shared<Stops>(*p->stops);
    for (auto& k : s->list) k.color = f(k.color);
    p->stops = s;
  }
}

constexpr Color kAmber{0.96f, 0.62f, 0.18f, 1};
constexpr Color kTeal{0.16f, 0.72f, 0.68f, 1};
constexpr int kMaxItems = 4000;  // keeps a repeat of a repeat from freezing the show

std::vector<NodeDef> build() {
  std::vector<NodeDef> L;
  auto add = [&](const char* type, const char* label, const char* cat, const char* help, std::vector<Pin> in,
                 std::vector<Pin> out, std::function<void(const Eval&)> fn) {
    L.push_back({type, label, cat, help, std::move(in), std::move(out), std::move(fn)});
  };
  const std::vector<Pin> S{shape()};
  auto value = [](const char* n = "Value") { return std::vector<Pin>{num(n, 0, 0, 1)}; };

  // ---- Objects --------------------------------------------------------------
  add("path", "Pen Path", "Objects", "A path drawn with the Pen tool. Edit its points with the Edit points tool. Right-click points there to give them nodes of their own.",
      {num("X", 0, -2000, 2000, "px"), num("Y", 0, -2000, 2000, "px"), num("Rotation", 0, -360, 360, "deg"),
       num("Scale", 1, 0, 4), growing(point())},
      S, [](const Eval& e) {
        bool moved = false;
        for (size_t i = 4; i < e.node.live.size(); i++) {
          auto& m = e.node.live[i].m;
          if (!m) continue;
          if (!moved) e.node.moved = e.node.path;
          moved = true;
          movePoints(e.node.moved, *m);
        }
        if (!moved) e.node.moved.clear();
        // Turn and scale about the middle of the drawing, not the canvas corner.
        Rect r = bounds(e.node.path);
        Vec2 c = r.valid() ? r.center() : Vec2{};
        bool open = false;
        for (auto& k : e.node.path) open |= !k.closed;
        emit(e, moved ? e.node.moved : e.node.path, placeMat(c.x + e.num(0), c.y + e.num(1), e.num(2), e.num(3)) * Mat::translate(-c.x, -c.y), open);
      });
  auto pointValue = [](const Eval& e, bool curve) {
    PointMove m;
    m.points = e.node.points;
    auto driven = [&](int i) { return e.num(i) - e.node.in[i].n; };  // the drawing already has what was typed in
    m.add = {driven(0) + e.num(2), driven(1) + e.num(3)};
    if (curve) m.in = {driven(4), driven(5)}, m.out = {driven(6), driven(7)}, m.smooth = e.on(8);
    e.out(0, Value(std::make_shared<const PointMove>(std::move(m))));
  };
  const std::vector<Pin> P{point()}, at{drawn("X"), drawn("Y"), num("Move X", 0, -500, 500, "px"), num("Move Y", 0, -500, 500, "px")};
  add("point", "Point", "Points", "One point of a path. X and Y are where it sits; Move X and Move Y push it from there, which suits music and animation.",
      at, P, [=](const Eval& e) { pointValue(e, false); });
  std::vector<Pin> bent = at;
  for (const char* h : {"Handle 1 X", "Handle 1 Y", "Handle 2 X", "Handle 2 Y"}) bent.push_back(drawn(h));
  bent.push_back(toggle("Smooth", true));
  add("curvepoint", "Point", "Points", "One point of a path, with its handles. Handles are measured from the point, so they travel with it. Smooth keeps them in line.",
      bent, P, [=](const Eval& e) { pointValue(e, true); });
  add("points", "Points", "Points", "Several points of a path that move, turn and spread together, around their own middle.",
      {num("Move X", 0, -500, 500, "px"), num("Move Y", 0, -500, 500, "px"), num("Turn", 0, -360, 360, "deg"), num("Spread", 1, 0, 3)}, P, [](const Eval& e) {
        PointMove m;
        m.points = e.node.points;
        m.add = {e.num(0), e.num(1)}, m.turn = e.num(2), m.scale = e.num(3);
        e.out(0, Value(std::make_shared<const PointMove>(std::move(m))));
      });
  add("import", "Import", "Objects", "A drawing from a file. It is kept inside the scene, so the file can move. Part picks one piece of it.",
      {num("X", 960, 0, 1920, "px"), num("Y", 540, 0, 1080, "px"), num("Rotation", 0, -360, 360, "deg"),
       num("Size", 600, 0, 2000, "px"), whole("Part", 0, 0, 50), color("No color", {0.9f, 0.9f, 0.92f, 1})},
      S, [](const Eval& e) {
        Node& n = e.node;
        if (!n.art) return e.out(0, ShapePtr{});
        const Color bare = e.col(5);
        const int part = std::clamp(e.integer(4), 0, (int)n.art->parts.size());
        const std::array<float, 9> key{e.num(0), e.num(1), e.num(2), e.num(3), (float)part, bare.r, bare.g, bare.b, bare.a};
        // A large drawing that stands still costs nothing.
        if (!n.artShape || n.artKey != key || n.artFrom != n.art.get()) {
          const Artwork::Part& p = n.art->part(part);
          const float k = e.num(3) / kArtSize;
          const Vec2 c = p.box.valid() ? p.box.center() : Vec2{};  // a part turns about its own middle
          const Mat m = Mat::translate(key[0], key[1]) * Mat::scaling(k, k) * Mat::translate(c.x, c.y) * Mat::rotate(key[2] * kPi / 180) * Mat::translate(-c.x, -c.y);
          auto s = std::make_shared<Shape>();
          for (int i = p.first; i < p.first + p.count; i++) {
            Item it = n.art->items[i].item;
            if (n.art->items[i].bare) it.fill = Paint{bare.a > 0 ? Paint::Solid : Paint::None, bare, bare, 0};
            it.source = n.id;
            transform(it, m);
            s->items.push_back(std::move(it));
          }
          n.artShape = s, n.artKey = key, n.artFrom = n.art.get();
        }
        e.out(0, n.artShape);
      });
  add("rect", "Rectangle", "Objects", "",
      {num("X", 960, 0, 1920, "px"), num("Y", 540, 0, 1080, "px"), num("Rotation", 0, -360, 360, "deg"),
       num("Width", 300, 0, 1920, "px"), num("Height", 200, 0, 1080, "px"), num("Corner", 0, 0, 200, "px")},
      S, [](const Eval& e) { emit(e, makeRect({}, e.num(3), e.num(4), e.num(5)), placeMat(e.num(0), e.num(1), e.num(2))); });
  add("ellipse", "Ellipse", "Objects", "",
      {num("X", 960, 0, 1920, "px"), num("Y", 540, 0, 1080, "px"), num("Rotation", 0, -360, 360, "deg"),
       num("Width", 300, 0, 1920, "px"), num("Height", 300, 0, 1080, "px")},
      S, [](const Eval& e) { emit(e, makeEllipse({}, e.num(3), e.num(4)), placeMat(e.num(0), e.num(1), e.num(2))); });
  add("polygon", "Polygon", "Objects", "",
      {num("X", 960, 0, 1920, "px"), num("Y", 540, 0, 1080, "px"), num("Rotation", 0, -360, 360, "deg"),
       num("Radius", 160, 0, 1000, "px"), whole("Sides", 6, 3, 24)},
      S, [](const Eval& e) { emit(e, makePolygon({}, e.num(3), e.integer(4)), placeMat(e.num(0), e.num(1), e.num(2))); });
  add("star", "Star", "Objects", "",
      {num("X", 960, 0, 1920, "px"), num("Y", 540, 0, 1080, "px"), num("Rotation", 0, -360, 360, "deg"),
       num("Radius", 180, 0, 1000, "px"), num("Inner", 0.5f, 0, 1), whole("Points", 5, 2, 48)},
      S, [](const Eval& e) {
        emit(e, makeStar({}, e.num(3), e.num(3) * e.num(4), e.integer(5)), placeMat(e.num(0), e.num(1), e.num(2)));
      });

  // ---- Style ------------------------------------------------------------------
  add("style", "Style", "Style", "Fill and outline.",
      {shape(), color("Fill", kAmber), color("Stroke", {1, 1, 1, 0}), num("Width", 3, 0, 60, "px"),
       choice("Ends", {"Flat", "Round", "Square"}, 1)},
      S, [](const Eval& e) {
        each(e, [&](Item& it) {
          auto solid = [](Color c) { return c.a > 0 ? Paint{Paint::Solid, c, c, 0} : Paint{}; };
          it.fill = solid(e.col(1)), it.stroke = solid(e.col(2));
          it.strokeWidth = std::max(0.f, e.num(3));
          it.cap = it.join = e.integer(4);
        });
      });
  add("gradient", "Gradient", "Style", "Blends two colors across each shape.",
      {shape(), color("Color A", kAmber), color("Color B", {0.84f, 0.2f, 0.35f, 1}), choice("Type", {"Linear", "Radial"}),
       num("Angle", 90, -360, 360, "deg"), choice("Apply to", {"Fill", "Stroke"})},
      S, [](const Eval& e) {
        each(e, [&](Item& it) {
          Paint p{e.on(3) ? Paint::Radial : Paint::Linear, e.col(1), e.col(2), e.num(4)};
          (e.on(5) ? it.stroke : it.fill) = p;
        });
      });
  add("glow", "Glow", "Style", "A soft light around the shape.",
      {shape(), num("Size", 30, 0, 200, "px"), num("Strength", 0.8f, 0, 1)}, S, [](const Eval& e) {
        each(e, [&](Item& it) { it.glow = std::max(0.f, e.num(1)), it.glowStrength = clamp01(e.num(2)); });
      });
  add("recolor", "Shift Color", "Style", "Turns hue and changes saturation and brightness.",
      {shape(), num("Hue", 0, -1, 1), num("Saturation", 1, 0, 2), num("Brightness", 1, 0, 2)}, S, [](const Eval& e) {
        each(e, [&](Item& it) {
          eachColor(it, [&](Color c) {
            float h, s, v;
            toHsv(c, h, s, v);
            return hsv(h + e.num(1), clamp01(s * e.num(2)), clamp01(v * e.num(3)), c.a);
          });
        });
      });
  add("color", "Color", "Style", "Makes a color from hue, saturation and brightness.",
      {num("Hue", 0.08f, 0, 1), num("Saturation", 0.8f, 0, 1), num("Brightness", 1, 0, 1), num("Opacity", 1, 0, 1)},
      {color("Color", kAmber)}, [](const Eval& e) {
        e.out(0, hsv(e.num(0), clamp01(e.num(1)), clamp01(e.num(2)), clamp01(e.num(3))));
      });
  add("mixcolor", "Mix Colors", "Style", "Moves from one color to another.",
      {color("A", kTeal), color("B", kAmber), num("Mix", 0.5f, 0, 1)}, {color("Color", kAmber)},
      [](const Eval& e) { e.out(0, lerp(e.col(0), e.col(1), clamp01(e.num(2)))); });
  add("palette", "Palette", "Style", "Colors from the Palette strip. Position runs over all of them: try audio or a MIDI knob. Step moves on by whole colors: try a Counter.",
      {num("Position", 0, 0, 1), num("Step", 0, 0, 16), toggle("Blend", true)},
      {color("Color", kAmber), color("Next", kAmber), color("After next", kAmber)}, [](const Eval& e) {
        for (int i = 0; i < 3; i++) e.out(i, samplePalette(e.palette, e.num(0), e.num(1) + i, e.on(2)));
      });
  add("palettespread", "Palette Spread", "Style", "Gives each shape or copy its own color from the Palette strip. Put it after a Repeat.",
      {shape(), num("Shift", 0, 0, 1), num("Spread", 1, 0, 4), toggle("Blend", true), choice("Apply to", {"Fill", "Stroke", "Both"})},
      S, [](const Eval& e) {
        const float n = (float)std::max<size_t>(1, e.shape(0).items.size()), colors = (float)std::max<size_t>(1, e.palette.size());
        int i = 0;
        each(e, [&](Item& it) {
          Color c = samplePalette(e.palette, 0, (e.num(1) + e.num(2) * i++ / n) * colors, e.on(3));
          Paint p{Paint::Solid, c, c, 0};
          if (e.integer(4) != 1) it.fill = p;
          if (e.integer(4) != 0) it.stroke = p;
        });
      });

  // ---- Effects ------------------------------------------------------------------
  add("transform", "Transform", "Effects", "Moves, turns and scales.",
      {shape(), num("Move X", 0, -1000, 1000, "px"), num("Move Y", 0, -1000, 1000, "px"),
       num("Rotation", 0, -360, 360, "deg"), num("Scale", 1, 0, 4), choice("Around", {"Shape center", "Canvas center"})},
      S, [](const Eval& e) {
        Vec2 c = pivot(e, 5);
        Mat m = placeMat(c.x + e.num(1), c.y + e.num(2), e.num(3), e.num(4)) * Mat::translate(-c.x, -c.y);
        each(e, [&](Item& it) { transform(it, m); });
      });
  add("spectrumwarp", "Spectrum Warp", "Effects", "Pushes the outline out by the music's spectrum. Works on anything you draw.",
      {shape(), num("Amount", 120, -400, 400, "px"), whole("Detail", 96, 8, 400), toggle("Mirror", true),
       num("Start", 0, 0, 1), num("Smooth", 0.06f, 0, 0.5f, "s")},
      S, [](const Eval& e) {
        float level[kSpectrumBands];
        const float up = smoothing(0.005f, e.f.dt), down = smoothing(e.num(5), e.f.dt);
        for (int i = 0; i < kSpectrumBands; i++) {
          float& s = e.state(i);
          level[i] = s += (e.f.audio.spectrum[i] - s) * (e.f.audio.spectrum[i] > s ? up : down);
        }
        auto at = [&](float u) {
          u = u - e.num(4);
          u -= std::floor(u);
          if (e.on(3)) u = 1 - std::fabs(u * 2 - 1);
          float x = u * 0.85f * (kSpectrumBands - 1);  // the very top is mostly empty
          int i = std::min((int)x, kSpectrumBands - 2);
          return lerp(level[i], level[i + 1], x - i);
        };
        each(e, [&](Item& it) {
          it.path = displace(it.path, e.integer(2), [&](float u, Vec2) { return at(u) * e.num(1); });
        });
      });
  add("wave", "Wave Warp", "Effects", "Ripples the outline.",
      {shape(), num("Amount", 20, -200, 200, "px"), num("Waves", 8, 0, 40), num("Speed", 0.5f, -4, 4, "Hz"),
       whole("Detail", 96, 8, 400)},
      S, [](const Eval& e) {
        float& ph = e.state(0);
        ph = std::fmod(ph + e.num(3) * e.f.dt, 1024.f);
        each(e, [&](Item& it) {
          it.path = displace(it.path, e.integer(4), [&](float u, Vec2) { return std::sin((u * e.num(2) - ph) * kTau) * e.num(1); });
        });
      });
  add("roughen", "Roughen", "Effects", "Makes the outline jagged or organic.",
      {shape(), num("Amount", 15, 0, 200, "px"), num("Scale", 40, 2, 400, "px"), num("Speed", 1, 0, 10, "Hz"),
       whole("Detail", 80, 8, 400)},
      S, [](const Eval& e) {
        float& t = e.state(0);
        t = std::fmod(t + e.num(3) * e.f.dt, 4096.f);
        float k = 1 / std::max(1.f, e.num(2));
        each(e, [&](Item& it) {
          it.path = displace(it.path, e.integer(4), [&](float, Vec2 p) {
            return (noise(p.x * k + t, 1) + noise(p.y * k - t, 2)) * 0.5f * e.num(1);
          });
        });
      });
  add("twist", "Twist", "Effects", "Swirls the shape around its middle.",
      {shape(), num("Angle", 90, -720, 720, "deg"), num("Radius", 300, 1, 1500, "px"), choice("Around", {"Shape center", "Canvas center"}),
       whole("Detail", 120, 8, 400)},
      S, [](const Eval& e) {
        Vec2 c = pivot(e, 3);
        each(e, [&](Item& it) {
          Path out;
          for (auto& k : it.path.edit()) {
            std::vector<Vec2> pts;
            std::vector<char> corner;
            for (auto& s : resample(k, e.integer(4))) {
              Vec2 d = s.p - c;
              float f = 1 - clamp01(length(d) / std::max(1.f, e.num(2)));
              pts.push_back(c + Mat::rotate(e.num(1) * kPi / 180 * f * f).applyVector(d));
              corner.push_back(s.corner);
            }
            out.push_back(smoothThrough(pts, corner, k.closed));
          }
          it.path = out;
        });
      });
  add("trim", "Trim Path", "Effects", "Shows part of the outline. Animate End to draw a line on.",
      {shape(), num("Start", 0, 0, 1), num("End", 1, 0, 1), num("Offset", 0, 0, 1)}, S, [](const Eval& e) {
        each(e, [&](Item& it) { it.path = trim(it.path, e.num(1), e.num(2), e.num(3)); });
      });
  add("offset", "Offset Path", "Effects", "Grows or shrinks the outline.",
      {shape(), num("Amount", 20, -200, 200, "px"), choice("Corners", {"Round", "Sharp"})}, S, [](const Eval& e) {
        each(e, [&](Item& it) { it.path = offsetPath(it.path, e.num(1), !e.on(2)); });
      });
  add("boolean", "Combine Shapes", "Effects", "Union, subtract, intersect or exclude two shapes.",
      {shape("A"), shape("B"), choice("Mode", {"Union", "Subtract", "Intersect", "Exclude"})}, S, [](const Eval& e) {
        const Shape &a = e.shape(0), &b = e.shape(1);
        if (a.items.empty()) return e.out(0, e.integer(2) == 1 || e.integer(2) == 2 ? ShapePtr{} : e.shapePtr(1));
        Path pa, pb;
        for (auto& it : a.items) pa.insert(pa.end(), it.path.begin(), it.path.end());
        for (auto& it : b.items) pb.insert(pb.end(), it.path.begin(), it.path.end());
        auto s = std::make_shared<Shape>();
        s->items.push_back(a.items[0]);  // keeps A's colors
        s->items[0].path = booleanOp(pa, pb, (BoolOp)std::clamp(e.integer(2), 0, 3));
        e.out(0, ShapePtr(s));
      });
  add("repeat", "Repeat", "Effects", "Copies in a row, each one stepping further.",
      {shape(), whole("Copies", 5, 1, 64), num("Step X", 80, -500, 500, "px"), num("Step Y", 0, -500, 500, "px"),
       num("Turn", 0, -180, 180, "deg"), num("Step Scale", 1, 0.5f, 1.5f), num("Fade", 0, 0, 1), num("Hue Step", 0, -0.5f, 0.5f),
       num("React", 0, 0, 4)},
      S, [](const Eval& e) {
        auto s = std::make_shared<Shape>();
        const Shape& src = e.shape(0);
        int n = std::clamp(e.integer(1), 1, 512);
        Rect r = bounds(src);
        Vec2 c = r.valid() ? r.center() : Vec2{};
        for (int i = 0; i < n && (int)s->items.size() < kMaxItems; i++) {
          float k = i - (n - 1) / 2.f;  // centred on the original
          float sc = std::pow(std::max(0.01f, e.num(5)), (float)i) * (1 + e.num(8) * e.f.audio.at(n > 1 ? 0.85f * i / (n - 1) : 0));
          Mat m = placeMat(c.x + e.num(2) * k, c.y + e.num(3) * k, e.num(4) * i, sc) * Mat::translate(-c.x, -c.y);
          for (Item it : src.items) {
            transform(it, m);
            it.opacity *= 1 - clamp01(e.num(6)) * (n > 1 ? (float)i / (n - 1) : 0);
            if (e.num(7) != 0) eachColor(it, [&](Color q) { float h, sa, v; toHsv(q, h, sa, v); return hsv(h + e.num(7) * i, sa, v, q.a); });
            s->items.push_back(std::move(it));
          }
        }
        e.out(0, ShapePtr(s));
      });
  add("radial", "Radial Repeat", "Effects", "Copies in a circle. React makes each copy follow part of the spectrum.",
      {shape(), whole("Copies", 12, 1, 128), num("Radius", 250, 0, 1000, "px"), num("Spin", 0, -360, 360, "deg"),
       toggle("Face out", true), num("Hue Step", 0, -0.2f, 0.2f), num("React", 0, 0, 4), toggle("Mirror", true)},
      S, [](const Eval& e) {
        auto s = std::make_shared<Shape>();
        const Shape& src = e.shape(0);
        int n = std::clamp(e.integer(1), 1, 512);
        Rect r = bounds(src);
        Vec2 c = r.valid() ? r.center() : Vec2{};
        for (int i = 0; i < n && (int)s->items.size() < kMaxItems; i++) {
          float u = (float)i / n, a = u * 360 + e.num(3), rad = (a - 90) * kPi / 180;
          float band = e.on(7) ? 1 - std::fabs(u * 2 - 1) : u;
          float sc = 1 + e.num(6) * e.f.audio.at(band * 0.85f);
          Mat m = Mat::translate(c.x + std::cos(rad) * e.num(2), c.y + std::sin(rad) * e.num(2)) *
                  Mat::rotate(e.on(4) ? a * kPi / 180 : 0) * Mat::scaling(sc, sc) * Mat::translate(-c.x, -c.y);
          for (Item it : src.items) {
            transform(it, m);
            if (e.num(5) != 0) eachColor(it, [&](Color q) { float h, sa, v; toHsv(q, h, sa, v); return hsv(h + e.num(5) * i, sa, v, q.a); });
            s->items.push_back(std::move(it));
          }
        }
        e.out(0, ShapePtr(s));
      });
  add("mirror", "Mirror", "Effects", "Adds a flipped copy.",
      {shape(), choice("Axis", {"Left-right", "Up-down", "Both"})}, S, [](const Eval& e) {
        auto s = std::make_shared<Shape>(e.shape(0));
        auto flip = [&](bool x) {
          size_t n = s->items.size();
          Mat m = x ? Mat{-1, 0, 0, 1, e.f.width, 0} : Mat{1, 0, 0, -1, 0, e.f.height};
          for (size_t i = 0; i < n && (int)s->items.size() < kMaxItems; i++) {
            Item it = s->items[i];
            transform(it, m);
            s->items.push_back(std::move(it));
          }
        };
        if (e.integer(1) != 1) flip(true);
        if (e.integer(1) >= 1) flip(false);
        e.out(0, ShapePtr(s));
      });

  // ---- Layers & collections -------------------------------------------------------
  add("layer", "Layer", "Layers", "Visibility, opacity and blending, like a row in a layers panel.",
      {shape(), toggle("Visible", true), num("Opacity", 1, 0, 1),
       choice("Blend", {"Normal", "Add", "Screen", "Multiply", "Overlay", "Difference", "Exclusion", "Color Dodge"})},
      S, [](const Eval& e) {
        if (!e.on(1)) return e.out(0, ShapePtr{});
        each(e, [&](Item& it) {
          it.opacity *= clamp01(e.num(2));
          it.blend = (Blend)std::clamp(e.integer(3), 0, (int)Blend::Count - 1);
        });
      });
  add("layers", "Layers", "Layers", "Stacks shapes. The lowest input is drawn on top. A free slot is always added.",
      {growing(shape("Layer"))}, S, [](const Eval& e) {
        auto s = std::make_shared<Shape>();
        size_t count = 0;
        for (int i = 0; i < (int)e.node.live.size(); i++) count += e.shape(i).items.size();
        s->items.reserve(std::min<size_t>(count, kMaxItems));
        for (int i = 0; i < (int)e.node.live.size(); i++)
          for (auto& it : e.shape(i).items)
            if ((int)s->items.size() < kMaxItems) s->items.push_back(it);
        e.out(0, ShapePtr(s));
      });
  add("pick", "Pick One", "Layers", "Shows one of the connected shapes. Drive Index with a counter or MIDI.",
      {whole("Index", 0, 0, 7), growing(shape("Shape"))}, S, [](const Eval& e) {
        int n = (int)e.node.live.size() - 2;
        if (n < 1) return e.out(0, ShapePtr{});
        e.out(0, e.shapePtr(1 + ((e.integer(0) % n) + n) % n));
      });
  add("pickitem", "Pick Item", "Layers", "Takes one item out of a collection, such as one copy from a Repeat.",
      {shape(), whole("Index", 0, 0, 63)}, {shape(), num("Count", 0, 0, 64)}, [](const Eval& e) {
        const Shape& a = e.shape(0);
        int n = (int)a.items.size();
        auto s = std::make_shared<Shape>();
        if (n) s->items.push_back(a.items[((e.integer(1) % n) + n) % n]);
        e.out(0, ShapePtr(s));
        e.out(1, (float)n);
      });

  // ---- Audio ----------------------------------------------------------------------
  add("audio", "Desktop Audio", "Audio", "What the computer is playing, split into bass, mid and treble.",
      {num("Gain", 1, 0, 4), num("Attack", 0.005f, 0, 0.5f, "s"), num("Release", 0.18f, 0, 2, "s")},
      {num("Bass", 0, 0, 1), num("Mid", 0, 0, 1), num("Treble", 0, 0, 1), num("Level", 0, 0, 1), num("Beat", 0, 0, 1),
       num("Beat Pulse", 0, 0, 1)},
      [](const Eval& e) {
        const AudioFrame& a = e.f.audio;
        float v[] = {a.bass, a.mid, a.treble, a.level};
        for (int i = 0; i < 4; i++) e.out(i, follow(e.state(i), clamp01(v[i] * e.num(0)), e.num(1), e.num(2), e.f.dt));
        e.out(4, a.beat ? 1.f : 0.f);
        e.out(5, a.beatPulse);
      });
  add("band", "Frequency Band", "Audio", "Listens to a range you choose, such as only the hi-hats.",
      {num("Low", 60, 30, 16000, "Hz"), num("High", 120, 30, 16000, "Hz"), num("Gain", 1, 0, 4), num("Attack", 0.005f, 0, 0.5f, "s"),
       num("Release", 0.15f, 0, 2, "s"), num("Threshold", 0.5f, 0, 1)},
      {num("Value", 0, 0, 1), num("Hit", 0, 0, 1)}, [](const Eval& e) {
        float raw = clamp01(e.f.audio.band(e.num(0), e.num(1)) * e.num(2));
        e.out(0, follow(e.state(0), raw, e.num(3), e.num(4), e.f.dt));
        // Must fall 15% below the threshold before it can fire again.
        float& armed = e.state(1);
        bool hit = raw > e.num(5) && armed < 0.5f;
        if (hit) armed = 1;
        if (raw < e.num(5) * 0.85f) armed = 0;
        e.out(1, hit ? 1.f : 0.f);
      });
  add("waveform", "Waveform Line", "Audio", "Draws the sound itself as a line.",
      {num("X", 960, 0, 1920, "px"), num("Y", 540, 0, 1080, "px"), num("Width", 1400, 0, 1920, "px"), num("Height", 300, 0, 1080, "px"),
       whole("Points", 120, 8, 400)},
      S, [](const Eval& e) {
        auto& w = e.f.audio.waveform;
        int n = std::clamp(e.integer(4), 2, 1000);
        std::vector<Vec2> p;
        // Start on a rising zero crossing so the line holds still, like a scope.
        int start = 0, room = (int)w.size() / 3;
        for (int i = 1; i < room; i++)
          if (w[i - 1] <= 0 && w[i] > 0) { start = i; break; }
        for (int i = 0; i < n; i++) {
          float u = (float)i / (n - 1), v = 0;
          if (!w.empty()) v = w[std::min(w.size() - 1, start + (size_t)(u * (w.size() - room - 1)))];
          float gain = std::min(e.f.audio.autoGain * 0.3f, 20.f), fade = std::sin(u * kPi);
          p.push_back({(u - .5f) * e.num(2), -std::clamp(v * gain, -1.f, 1.f) * fade * e.num(3) / 2});
        }
        emit(e, {smoothThrough(p, std::vector<char>(p.size(), 0), false)}, placeMat(e.num(0), e.num(1), 0), true);
      });

  // ---- MIDI ---------------------------------------------------------------------------
  add("midicc", "MIDI Knob", "MIDI", "A knob or fader as a value. For one setting, Learn on the Properties panel is quicker.",
      {whole("Channel", 1, 1, 16), whole("Number", 1, 0, 127), num("Smooth", 0.05f, 0, 1, "s")}, value(), [](const Eval& e) {
        float v = e.f.midi.cc[std::clamp(e.integer(0) - 1, 0, 15)][std::clamp(e.integer(1), 0, 127)];
        e.out(0, e.state(0) += (v - e.state(0)) * smoothing(e.num(2), e.f.dt));
      });
  add("midinote", "MIDI Note", "MIDI", "A key or pad.",
      {whole("Channel", 1, 1, 16), whole("Note", 60, 0, 127)}, {num("Velocity", 0, 0, 1), num("Hit", 0, 0, 1)}, [](const Eval& e) {
        float v = e.f.midi.note[std::clamp(e.integer(0) - 1, 0, 15)][std::clamp(e.integer(1), 0, 127)];
        e.out(0, v);
        e.out(1, rising(e.state(0), v > 0) ? 1.f : 0.f);
      });

  // ---- Animation ----------------------------------------------------------------------
  add("lfo", "LFO", "Animation", "A repeating movement, free or locked to the tempo.",
      {choice("Shape", {"Sine", "Triangle", "Ramp up", "Ramp down", "Square"}), choice("Rate", kRates), num("Hz", 0.5f, 0, 10, "Hz"),
       num("Low", 0, -1000, 1000), num("High", 1, -1000, 1000), num("Phase", 0, 0, 1)},
      value(), [](const Eval& e) {
        float p = cycle(e, 1, 2, 0) + e.num(5), v;
        p -= std::floor(p);
        switch (e.integer(0)) {
          case 1: v = 1 - std::fabs(p * 2 - 1); break;
          case 2: v = p; break;
          case 3: v = 1 - p; break;
          case 4: v = p < .5f; break;
          default: v = .5f - .5f * std::cos(p * kTau);
        }
        e.out(0, lerp(e.num(3), e.num(4), v));
      });
  add("spin", "Spin", "Animation", "An angle that keeps turning. Wire audio into Speed for bursts.",
      {num("Speed", 0.1f, -4, 4, "turns/s")}, {num("Angle", 0, 0, 360, "deg")}, [](const Eval& e) {
        float& a = e.state(0);
        a = std::fmod(a + e.num(0) * 360 * e.f.dt, 360.f);
        e.out(0, a);
      });
  add("envelope", "Envelope", "Animation", "On each trigger, rises then falls. Wire Beat into Trigger.",
      {button("Trigger"), num("Attack", 0.01f, 0, 2, "s"), num("Decay", 0.4f, 0, 4, "s"), choice("Curve", kEases, 1), num("Low", 0, -1000, 1000),
       num("High", 1, -1000, 1000)},
      value(), [](const Eval& e) {
        float &t = e.state(0), &prev = e.state(1), &used = e.state(2);
        if (rising(prev, e.on(0))) t = 0, used = 1;
        else t += e.f.dt;
        float a = std::max(0.f, e.num(1)), d = std::max(0.001f, e.num(2)), v = 0;
        if (used > 0) v = t < a ? t / a : ease(1 - clamp01((t - a) / d), e.integer(3));
        e.out(0, lerp(e.num(4), e.num(5), v));
      });
  add("keyframes", "Keyframes", "Animation", "Moves through up to eight values, then loops or stops.",
      {whole("Keys", 4, 2, 8), choice("Rate", kRates, 3), num("Hz", 0.5f, 0, 10, "Hz"), choice("Move", kEases, 3), num("Hold", 0, 0, 1),
       toggle("Loop", true), button("Restart"), num("Key 1", 0, -1000, 1000), num("Key 2", 1, -1000, 1000), num("Key 3", 0, -1000, 1000),
       num("Key 4", 1, -1000, 1000), num("Key 5", 0, -1000, 1000), num("Key 6", 1, -1000, 1000), num("Key 7", 0, -1000, 1000),
       num("Key 8", 1, -1000, 1000)},
      {num("Value", 0, 0, 1), num("Key", 0, 0, 7)}, [](const Eval& e) {
        int n = std::clamp(e.integer(0), 2, 8);
        float c = cycle(e, 1, 2, 0);
        float &start = e.state(1), &prev = e.state(2);
        if (rising(prev, e.on(6))) start = c;
        float u = c - start;
        if (u < 0) u += 65536;
        u = e.on(5) ? (u - std::floor(u)) * n : clamp01(u) * (n - 1);
        int i = std::min((int)u, n - 1), j = e.on(5) ? (i + 1) % n : std::min(i + 1, n - 1);
        float h = clamp01(e.num(4)), f = h < 1 ? clamp01((u - i - h) / (1 - h)) : 0;
        e.out(0, lerp(e.num(7 + i), e.num(7 + j), ease(f, e.integer(3))));
        e.out(1, (float)i);
      });
  add("wander", "Wander", "Animation", "Smooth random drift.",
      {num("Speed", 0.5f, 0, 10, "Hz"), num("Low", 0, -1000, 1000), num("High", 1, -1000, 1000), whole("Seed", 1, 0, 100)}, value(),
      [](const Eval& e) {
        float& t = e.state(0);
        t = std::fmod(t + e.num(0) * e.f.dt, 65536.f);
        e.out(0, lerp(e.num(1), e.num(2), clamp01(noise(t, e.integer(3)) * .5f + .5f)));
      });
  add("smooth", "Smooth", "Animation", "Softens jumps. Separate times for rising and falling.",
      {num("Input", 0, 0, 1), num("Rise", 0.05f, 0, 2, "s"), num("Fall", 0.3f, 0, 4, "s")}, value(),
      [](const Eval& e) { e.out(0, follow(e.state(0), e.num(0), e.num(1), e.num(2), e.f.dt)); });
  add("spring", "Spring", "Animation", "Follows with weight and overshoot.",
      {num("Input", 0, 0, 1), num("Speed", 3, 0.2f, 12, "Hz"), num("Bounce", 0.6f, 0, 0.98f)}, value(), [](const Eval& e) {
        float &x = e.state(0), &v = e.state(1), w = std::clamp(e.num(1), 0.05f, 30.f) * kTau, z = 1 - std::clamp(e.num(2), 0.f, 0.98f);
        int steps = 1 + (int)(e.f.dt * w * 4);  // small steps keep it stable
        float h = e.f.dt / steps;
        for (int i = 0; i < steps; i++) v += (w * w * (e.num(0) - x) - 2 * z * w * v) * h, x += v * h;
        e.out(0, x);
      });
  add("time", "Time", "Animation", "Seconds and beats since the start.", {num("Speed", 1, -4, 4)},
      {num("Seconds", 0, 0, 1), num("Beats", 0, 0, 1)}, [](const Eval& e) {
        e.out(0, (float)e.f.time * e.num(0));
        e.out(1, (float)e.f.beats * e.num(0));
      });

  // ---- Math ------------------------------------------------------------------------------
  add("math", "Math", "Math", "",
      {num("A", 0, -1000, 1000), choice("Op", {"A + B", "A - B", "A x B", "A / B", "Power", "Min", "Max", "Remainder", "Sine of A", "Absolute A", "Round A"}, 2),
       num("B", 1, -1000, 1000)},
      value(), [](const Eval& e) {
        float a = e.num(0), b = e.num(2), v = 0;
        switch (e.integer(1)) {
          case 0: v = a + b; break;
          case 1: v = a - b; break;
          case 2: v = a * b; break;
          case 3: v = std::fabs(b) > 1e-9f ? a / b : 0; break;
          case 4: v = a < 0 ? -std::pow(-a, b) : std::pow(a, b); break;
          case 5: v = std::min(a, b); break;
          case 6: v = std::max(a, b); break;
          case 7: v = std::fabs(b) > 1e-9f ? a - b * std::floor(a / b) : 0; break;
          case 8: v = std::sin(a * kPi / 180); break;
          case 9: v = std::fabs(a); break;
          case 10: v = std::round(a); break;
        }
        e.out(0, v);
      });
  add("range", "Map Range", "Math", "Turns one range into another: 0..1 audio into 50..300 pixels. Decimals rounds the result.",
      {num("Input", 0, 0, 1), num("From Low", 0, -1000, 1000), num("From High", 1, -1000, 1000), num("To Low", 0, -1000, 1000),
       num("To High", 100, -1000, 1000), toggle("Clamp", true), choice("Curve", kEases),
       choice("Decimals", {"All", "0", "1", "2", "3", "4"})},
      value(), [](const Eval& e) {
        float d = e.num(2) - e.num(1), t = std::fabs(d) > 1e-9f ? (e.num(0) - e.num(1)) / d : 0;
        if (e.on(5) || e.integer(6) > 0) t = ease(t, e.integer(6));
        float v = lerp(e.num(3), e.num(4), t);
        if (int k = std::clamp(e.integer(7), 0, 5)) {
          double scale = std::pow(10.0, k - 1);
          v = (float)(std::round(v * scale) / scale);
        }
        e.out(0, v);
      });
  add("mix", "Mix", "Math", "Crossfades between two values.",
      {num("A", 0, -1000, 1000), num("B", 1, -1000, 1000), num("Mix", 0.5f, 0, 1)}, value(),
      [](const Eval& e) { e.out(0, lerp(e.num(0), e.num(1), e.num(2))); });
  add("number", "Number", "Math", "One value to share between nodes.", {num("Value", 1, -1000, 1000)}, value(),
      [](const Eval& e) { e.out(0, e.num(0)); });
  add("random", "Random", "Math", "A new random value on each trigger.",
      {button("Trigger"), num("Low", 0, -1000, 1000), num("High", 1, -1000, 1000), whole("Seed", 1, 0, 100)}, value(), [](const Eval& e) {
        if (rising(e.state(0), e.on(0))) e.state(1) += 1;
        e.out(0, lerp(e.num(1), e.num(2), hash((int)e.state(1), e.integer(3) + 7)));
      });

  // ---- Logic ------------------------------------------------------------------------------
  add("compare", "Compare", "Logic", "",
      {num("A", 0, 0, 1), choice("Is", {"Greater than", "Less than", "Equal to"}), num("B", 0.5f, 0, 1)}, {num("True", 0, 0, 1)},
      [](const Eval& e) {
        float a = e.num(0), b = e.num(2);
        int k = e.integer(1);
        e.out(0, (k == 0 ? a > b : k == 1 ? a < b : std::fabs(a - b) < 1e-3f) ? 1.f : 0.f);
      });
  add("logic", "Logic", "Logic", "", {num("A", 0, 0, 1), choice("Op", {"And", "Or", "Either, not both", "Not A"}), num("B", 0, 0, 1)},
      {num("True", 0, 0, 1)}, [](const Eval& e) {
        bool a = e.on(0), b = e.on(2);
        int k = e.integer(1);
        e.out(0, (k == 0 ? a && b : k == 1 ? a || b : k == 2 ? a != b : !a) ? 1.f : 0.f);
      });
  add("switch", "Switch", "Logic", "Passes A or B through.", {num("Use B", 0, 0, 1), num("A", 0, -1000, 1000), num("B", 1, -1000, 1000)}, value(),
      [](const Eval& e) { e.out(0, e.on(0) ? e.num(2) : e.num(1)); });
  add("flip", "Flip", "Logic", "Each trigger switches between on and off.", {button("Trigger"), button("Reset")}, {num("On", 0, 0, 1)},
      [](const Eval& e) {
        if (rising(e.state(0), e.on(0))) e.state(1) = e.state(1) < .5f;
        if (e.on(1)) e.state(1) = 0;
        e.out(0, e.state(1));
      });
  add("counter", "Counter", "Logic", "Counts triggers, then starts again. Good with Pick One.",
      {button("Trigger"), whole("Steps", 4, 1, 64), button("Reset")}, {num("Count", 0, 0, 64), num("Wrapped", 0, 0, 1)}, [](const Eval& e) {
        int n = std::max(1, e.integer(1));
        bool wrapped = false;
        if (rising(e.state(0), e.on(0))) {
          e.state(1) += 1;
          if (e.state(1) >= n) e.state(1) = 0, wrapped = true;
        }
        if (e.on(2)) e.state(1) = 0;
        e.out(0, std::min(e.state(1), n - 1.f));
        e.out(1, wrapped ? 1.f : 0.f);
      });

  // ---- Output -------------------------------------------------------------------------------
  add("savereplay", "Save Replay", "Output", "Saves what just happened, with its sound, to your Videos folder. Learn a MIDI pad for Save, or wire a trigger into it.",
      {button("Save"), choice("Length", {"15 s", "30 s", "45 s", "60 s"}, 1)}, {}, [](const Eval& e) {
        if (rising(e.state(0), e.on(0))) e.state(1) = 15.f * (1 + std::clamp(e.integer(1), 0, 3));
      });
  add("output", "Canvas Output", "Output", "What you see, and what gets exported.",
      {shape(), color("Background", {0.055f, 0.058f, 0.07f, 1})}, {}, [](const Eval&) {});
  return L;
}
}  // namespace

const std::vector<NodeDef>& nodeLibrary() {
  static const std::vector<NodeDef> lib = build();
  return lib;
}
const NodeDef* findNodeDef(const std::string& t) {
  for (auto& d : nodeLibrary())
    if (d.type == t) return &d;
  return nullptr;
}

Graph starterScene() {
  Graph g;
  auto set = [&](Node* n, const char* pin, float v) { n->in[n->inputIndex(pin)].n = v; };
  auto setC = [&](Node* n, const char* pin, Color c) { n->in[n->inputIndex(pin)].c = c; };
  auto wire = [&](Node* a, int out, Node* b, const char* pin) { g.connect(a->id, out, b->id, b->inputIndex(pin)); };
  const float c0 = 20, c1 = 250, c2 = 480, c3 = 710, c4 = 940, c5 = 1170;

  // A hand-drawn bloom that follows the whole spectrum.
  Node* audio = g.add("audio", {c0, 20});
  Node* bloom = g.add("path", {c0, 300});
  bloom->name = "Bloom";
  Contour k;
  k.closed = true;
  for (int i = 0; i < 6; i++) {
    float a = kTau * i / 6 - kPi / 2;
    Vec2 d{std::cos(a), std::sin(a)}, t{-d.y, d.x};
    float r = i % 2 ? 150.f : 235.f, h = i % 2 ? 58.f : 96.f;
    k.pts.push_back({Vec2{960, 540} + d * r, t * -h, t * h});
  }
  bloom->path = {k};
  Node* spin = g.add("spin", {c0, 560});
  set(spin, "Speed", 0.03f);
    Node* warp = g.add("spectrumwarp", {c1, 300});
  set(warp, "Amount", 150);
  set(warp, "Detail", 140);
  wire(bloom, 0, warp, "Shape");
  Node* grad = g.add("gradient", {c2, 300});
  setC(grad, "Color A", {1.0f, 0.72f, 0.28f, 1});
  setC(grad, "Color B", {0.80f, 0.13f, 0.30f, 1});
  set(grad, "Type", 1);
  wire(warp, 0, grad, "Shape");
  Node* glow = g.add("glow", {c3, 300});
  Node* glowSize = g.add("range", {c1, 20});
  glowSize->name = "Glow from bass";
  set(glowSize, "To Low", 12);
  set(glowSize, "To High", 90);
  wire(audio, 0, glowSize, "Input");
  wire(grad, 0, glow, "Shape");
  wire(glowSize, 0, glow, "Size");

  // A ring of bars, one per part of the spectrum.
  Node* bar = g.add("rect", {c0, 420});
  bar->name = "Bar";
  set(bar, "Width", 9), set(bar, "Height", 34), set(bar, "Corner", 4.5f);
  Node* barStyle = g.add("style", {c1, 420});
  setC(barStyle, "Fill", {0.16f, 0.72f, 0.68f, 1});
  wire(bar, 0, barStyle, "Shape");
  Node* ring = g.add("radial", {c2, 420});
  ring->name = "Ring";
  set(ring, "Copies", 72), set(ring, "Radius", 440), set(ring, "React", 2.2f);
  wire(barStyle, 0, ring, "Shape");
  wire(spin, 0, ring, "Spin");

  // A core that kicks on the beat.
  Node* core = g.add("polygon", {c0, 720});
  core->name = "Core";
  set(core, "Radius", 72), set(core, "Sides", 3);
  Node* coreStyle = g.add("style", {c1, 720});
  setC(coreStyle, "Fill", {0.07f, 0.07f, 0.09f, 1});
  wire(core, 0, coreStyle, "Shape");
  Node* kick = g.add("transform", {c3, 720});
  Node* env = g.add("envelope", {c2, 590});
  env->name = "Kick";
  set(env, "Low", 1), set(env, "High", 1.9f), set(env, "Decay", 0.35f);
  wire(audio, 4, env, "Trigger");
  wire(coreStyle, 0, kick, "Shape");
  wire(env, 0, kick, "Scale");

  Node* layers = g.add("layers", {c4, 400});
  Node* out = g.add("output", {c5, 400});
  g.connect(ring->id, 0, layers->id, 0);
  g.connect(glow->id, 0, layers->id, 1);
  g.connect(kick->id, 0, layers->id, 2);
  wire(layers, 0, out, "Shape");

  for (Node* n : {bloom, spin, warp, grad, glow, glowSize, bar, barStyle, ring, core, coreStyle, kick, env}) n->collapsed = true;

  auto pin = [&](Node* n, const char* p, const char* label, float lo, float hi) {
    Control* c = g.expose(n->id, n->inputIndex(p));
    c->label = label, c->min = lo, c->max = hi;
  };
  pin(warp, "Amount", "Bloom reach", 0, 300);
  pin(ring, "React", "Ring reaction", 0, 5);
  pin(ring, "Copies", "Ring bars", 8, 120);
  pin(spin, "Speed", "Spin speed", -0.5f, 0.5f);
  pin(barStyle, "Fill", "Ring color", 0, 1);
  return g;
}

}  // namespace pp
