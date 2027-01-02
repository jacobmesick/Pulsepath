// Small self-contained checks for everything that does not need a window.
#include <array>
#include <complex>
#include <random>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "core/arrange.h"
#include "core/edit.h"
#include "core/artwork.h"
#include "core/graph.h"
#include "core/replay.h"
#include "core/wallpaper.h"
#include "import/import.h"
using namespace pp;

static int failures = 0, checks = 0;
#define CHECK(x) (checks++, (x) ? void() : (failures++, void(printf("FAILED %s:%d  %s\n", __FILE__, __LINE__, #x))))
#define NEAR(a, b, tol) (checks++, std::fabs((a) - (b)) <= (tol) ? void() : (failures++, void(printf("FAILED %s:%d  %s = %g, expected %g\n", __FILE__, __LINE__, #a, (double)(a), (double)(b)))))

static std::vector<float> tone(float hz, float amp, int offset = 0) {
  std::vector<float> v(kFftSize);
  for (int i = 0; i < kFftSize; i++) v[i] = amp * std::sin(kTau * hz * (i + offset) / 48000);
  return v;
}

static void geometry() {
  NEAR(contourLength(makeEllipse({}, 200, 200)[0]), kTau * 100, 0.5);
  NEAR(contourLength(makeRect({}, 100, 50, 0)[0]), 300, 1e-3);
  Mat m = Mat::translate(5, 7) * Mat::rotate(0.7f) * Mat::scaling(2, 3);
  Vec2 p = m.inverse().apply(m.apply({3, 4}));
  NEAR(p.x, 3, 1e-4), NEAR(p.y, 4, 1e-4);
  // Adding an anchor must not change the curve.
  Path e = makeEllipse({10, 20}, 300, 120);
  float before = contourLength(e[0]);
  CHECK(insertAnchor(e[0], 1, 0.3f) == 2 && e[0].pts.size() == 5);
  NEAR(contourLength(e[0]), before, 0.3);
  insertAnchor(e[0], (int)e[0].pts.size() - 1, 0.5f);  // closing segment
  NEAR(contourLength(e[0]), before, 0.5);
  int c, s; float t, d;
  CHECK(nearestOnPath(makeRect({}, 100, 100, 0), {0, -60}, c, s, t, d));
  NEAR(d, 10, 1e-2), CHECK(s == 0), NEAR(t, 0.5, 1e-2);
  CHECK(pointInside(e, {10, 20}) && !pointInside(e, {300, 20}));
}
static void direction() {
  Path e = makeEllipse({}, 200, 200);
  NEAR(signedArea(e), kPi * 10000, 400);
  reverse(e);
  NEAR(signedArea(e), -kPi * 10000, 400);
  NEAR(contourLength(e[0]), kTau * 100, 0.5);  // handles swapped correctly
}
static void trimming() {
  Path c = makeEllipse({}, 200, 200);
  float L = contourLength(c[0]);
  NEAR(contourLength(trim(c, 0, 0.5f, 0)[0]), L / 2, 1);
  NEAR(contourLength(trim(c, 0.25f, 0.5f, 0.9f)[0]), L / 4, 1);  // wraps the seam
  CHECK(trim(c, 0.25f, 0.5f, 0.6f).size() == 1);
  CHECK(trim(c, 0.3f, 0.3f, 0).empty());
  CHECK(trim(c, 0, 1, 0.4f)[0].closed);
  Contour line; line.pts = {{{0, 0}}, {{100, 0}}};
  auto w = trim({line}, 0, 0.5f, 0.75f);
  CHECK(w.size() == 2);
  NEAR(contourLength(w[0]) + contourLength(w[1]), 50, 0.3);
}
static void warping() {
  auto same = displace(makeRect({}, 200, 100, 0), 60, [](float, Vec2) { return 0.f; });
  NEAR(contourLength(same[0]), 600, 0.5);  // corners survive resampling
  auto big = displace(makeEllipse({}, 200, 200), 64, [](float, Vec2) { return 50.f; });
  Rect r = bounds(big);
  NEAR(r.size().x, 300, 1.5), NEAR(r.size().y, 300, 1.5);  // positive pushes outwards
  Contour line; line.pts = {{{0, 0}}, {{100, 0}}};
  auto l = displace({line}, 10, [](float u, Vec2) { return u >= 0 && u <= 1 ? 5.f : 999.f; });
  CHECK(l[0].pts.size() == 11 && !l[0].closed);
  NEAR(l[0].pts.back().p.x, 100, 1e-2);
}
static float area(const Path& p) {
  float a = 0;
  for (auto& c : p) { auto f = flatten(c, 0.05f); for (size_t i = 0; i < f.size(); i++) a += cross(f[i], f[(i + 1) % f.size()]) / 2; }
  return std::fabs(a);
}
static void booleans() {
  Path a = makeRect({0, 0}, 100, 100, 0), b = makeRect({50, 0}, 100, 100, 0);
  NEAR(area(booleanOp(a, b, BoolOp::Union)), 15000, 5);
  NEAR(area(booleanOp(a, b, BoolOp::Subtract)), 5000, 5);
  NEAR(area(booleanOp(a, b, BoolOp::Intersect)), 5000, 5);
  NEAR(area(booleanOp(a, b, BoolOp::Exclude)), 10000, 5);
  // Curves stay curves: two overlapping circles join into a handful of points, not hundreds.
  Path c = makeEllipse({0, 0}, 100, 100), d = makeEllipse({60, 0}, 100, 100), joined = booleanOp(c, d, BoolOp::Union);
  size_t points = 0;
  for (auto& k : joined) points += k.pts.size();
  CHECK(joined.size() == 1 && points >= 4 && points < 40);
  // Whatever the position, what two shapes share plus what they cover adds up to both areas.
  int wrong = 0;
  for (int i = 0; i < 300; i++) {
    Path s = makeStar({0, 0}, 100, 45, 5 + i % 4), e = makeEllipse({i * 0.37f - 50, i * 0.11f}, 120, 80);
    transform(s, Mat::rotate(i * 0.021f));
    float sum = area(s) + area(e), un = area(booleanOp(s, e, BoolOp::Union)), in = area(booleanOp(s, e, BoolOp::Intersect));
    float sub = area(booleanOp(s, e, BoolOp::Subtract)), ex = area(booleanOp(s, e, BoolOp::Exclude));
    wrong += std::fabs(un + in - sum) > 30 || std::fabs(sub + in - area(s)) > 30 || std::fabs(ex + in - un) > 30;
  }
  printf("combine: %d of 300 animated positions wrong\n", wrong);
  CHECK(wrong == 0);
  NEAR(area(offsetPath(a, 10, false)), 14400, 10);
  NEAR(area(offsetPath(a, -10, true)), 6400, 10);
}
static void audio() {
  AudioAnalyzer an;
  auto run = [&](float hz, float amp) { AudioAnalyzer a; AudioFrame f; for (int i = 0; i < 30; i++) f = a.process(tone(hz, amp, i * 800).data(), 48000, 1 / 60.f); return f; };
  auto bass = run(70, 0.5f), mid = run(1000, 0.5f), hi = run(8000, 0.5f);
  CHECK(bass.bass > 0.3f && bass.bass > 5 * bass.treble && bass.bass > 2 * bass.mid);
  CHECK(mid.mid > 5 * mid.bass && mid.mid > 5 * mid.treble);
  CHECK(hi.treble > 5 * hi.bass && hi.treble > 5 * hi.mid);
  // Auto level: a quiet stream should move things nearly as much as a loud one.
  NEAR(run(70, 0.05f).bass, bass.bass, 0.05);
  std::vector<float> silence(kFftSize);
  for (int i = 0; i < 60; i++) an.process(silence.data(), 48000, 1 / 60.f);
  CHECK(an.frame().bass == 0 && an.frame().level == 0);
  for (auto& v : silence) v = (rand() / (float)RAND_MAX - .5f) * 2e-5f;  // noise floor
  an.process(silence.data(), 48000, 1 / 60.f);
  CHECK(an.frame().level < 0.05f && an.frame().bass < 0.05f);
}
static int countBeats(float fps, bool hats) {  // 8 s at 120 BPM: 16 kicks
  const int rate = 48000;
  std::vector<float> song(rate * 8 + kFftSize);
  for (size_t i = 0; i < song.size(); i++) {
    float t = std::fmod((float)i / rate, 0.5f), h = std::fmod((float)i / rate, 0.25f);
    song[i] = 0.7f * std::exp(-t * 14) * std::sin(kTau * (55 * t + 6 * (1 - std::exp(-t * 30))));
    song[i] += 0.08f * std::sin(kTau * 220 * i / rate) + 0.06f * std::sin(kTau * 110 * i / rate);
    if (hats) song[i] += 0.1f * std::exp(-h * 60) * (rand() / (float)RAND_MAX - .5f);
  }
  AudioAnalyzer a;
  int beats = 0;
  for (float t = 0; t < 8; t += 1 / fps) beats += a.process(&song[(size_t)(t * rate)], rate, 1 / fps).beat;
  return beats;
}
static void beatDetection() {
  for (float fps : {30.f, 60.f, 144.f}) {
    int n = countBeats(fps, true);
    printf("  beats at %g fps: %d of 16\n", fps, n);
    CHECK(n >= 15 && n <= 17);
  }
}

static void graphRules() {
  Graph g;
  Node *a = g.add("number"), *b = g.add("math"), *c = g.add("math"), *r = g.add("rect");
  CHECK(g.connect(a->id, 0, b->id, 0));
  CHECK(g.connect(b->id, 0, c->id, 0));
  CHECK(!g.connect(c->id, 0, b->id, 2));  // loop
  {  // a wire dropped on a used input takes its place
    Graph h;
    int p = h.add("number")->id, q = h.add("number")->id, t = h.add("math")->id;
    CHECK(h.connect(p, 0, t, 0) && h.connect(q, 0, t, 0));
    CHECK(h.links.size() == 1 && h.linkInto(t, 0)->from == q);
  }
  CHECK(!g.connect(r->id, 0, b->id, 2));  // a shape is not a number
  CHECK(!g.connect(a->id, 0, a->id, 0));
  a->in[0].n = 6, b->in[2].n = 7, c->in[1].n = 0, c->in[2].n = 0.5f;
  FrameContext f;
  g.evaluate(f);
  NEAR(c->out[0].n, 42.5, 1e-4);
  CHECK(g.connect(a->id, 0, c->id, 0) && g.links.size() == 2);  // replaces the old wire
  Node* y = g.add("layers");
  Node *s1 = g.add("star"), *s2 = g.add("ellipse");
  CHECK(y->in.size() == 1);
  g.connect(s1->id, 0, y->id, 0), g.connect(s2->id, 0, y->id, 1);
  CHECK(y->in.size() == 3);
  g.remove(s1->id);
  CHECK(y->in.size() == 2 && g.linkInto(y->id, 0)->from == s2->id);
  g.evaluate(f);
  CHECK(y->out[0].s->items.size() == 1);
}
static void everyNodeSurvives() {
  FrameContext f;
  f.audio.waveform.assign(1024, 0.2f);
  for (auto& v : f.audio.spectrum) v = 0.5f;
  for (auto& d : nodeLibrary()) {
    Graph g;
    Node* src = placeObject(g, "star", {1, 1, 1, 1}, {1, 1, 1, 1}, 2);
    Node* n = g.add(d.type);
    for (size_t i = 0; i < d.in.size(); i++)
      if (d.in[i].type == Type::Shape) g.connect(src->id, 0, n->id, (int)i);
    for (float x : {0.5f, 0.f, 1.f, -3.f, 1e9f, NAN}) {  // defaults first, then ends, then nonsense
      for (size_t i = 0; i < n->in.size(); i++)
        if (n->pin((int)i).type == Type::Number)
          n->in[i].n = x == 0.5f ? n->pin((int)i).def : x == 0 ? n->pin((int)i).min : x == 1 ? n->pin((int)i).max : x;
      for (int k = 0; k < 3; k++) f.time += f.dt, f.beats += f.dt * 2, g.evaluate(f);
      for (auto& o : n->out) {
        if (o.type == Type::Number) CHECK(std::isfinite(o.n));
        if (o.s && x >= 0 && x <= 1)
          for (auto& it : o.s->items) { Rect b = bounds(it.path); CHECK(!b.valid() || std::isfinite(b.min.x + b.max.y)); }
      }
    }
  }
}
static void openingScene() {
  // The opening picture must never show a six-pointed star, which carries a meaning of its own.
  Graph g = starterScene();
  for (auto& n : g.nodes) CHECK(n->def->type != "star" || int(n->in[n->inputIndex("Points")].n) != 6);
  const NodeDef* star = findNodeDef("star");
  CHECK(star && star->in.back().def != 6);
}
static void saveAndLoad() {
  Graph g = starterScene(), h;
  std::string err;
  CHECK(h.fromJson(g.toJson(), &err));
  CHECK(h.toJson() == g.toJson());
  CHECK(h.nodes.size() == g.nodes.size() && h.links.size() == g.links.size() && h.controls.size() == 5);
  std::string before = h.toJson();
  CHECK(!h.fromJson("{\"app\":\"other\"}", &err) && !h.fromJson("not json", &err));
  CHECK(!h.fromJson("{\"app\":\"Pulsepath\",\"canvas\":[1,2]}", &err));
  CHECK(h.toJson() == before);  // a bad file leaves the scene alone
}
static void midiLearn() {
  Graph g = starterScene();
  Control& c = g.controls[0];
  Node* n = g.find(c.node);
  float start = n->in[c.pin].n;
  FrameContext f;
  g.midiMessage(0, 21, 0.9f, false);
  g.evaluate(f);
  NEAR(n->in[c.pin].n, start, 1e-6);  // not learned yet
  g.learning = 0;
  g.midiMessage(2, 21, 1, false);
  CHECK(g.learning == -1 && c.midiChannel == 2 && c.midiNumber == 21);
  g.evaluate(f);
  CHECK(n->in[c.pin].n > start && n->in[c.pin].n < c.max);  // glides, no jump
  for (int i = 0; i < 120; i++) g.evaluate(f);
  NEAR(n->in[c.pin].n, c.max, 1e-2);
  g.midiMessage(0, 21, 0, false);  // other channel
  for (int i = 0; i < 60; i++) g.evaluate(f);
  NEAR(n->in[c.pin].n, c.max, 1e-2);
  Graph h;
  CHECK(h.fromJson(g.toJson()) && h.controls[0].midiNumber == 21 && h.controls[0].midiChannel == 2);
}
static void decimals() {
  CHECK(shownDecimals(0.125f, 2000) == 3 && shownDecimals(0.5f, 2000) == 1 && shownDecimals(300, 2000) == 0 && shownDecimals(0, 1000) == 0);
  CHECK(shownDecimals(-12.75f, 2000) == 2 && shownDecimals(999.25f, 2000) == 2 && shownDecimals(0.0001f, 2000) == 4);
  CHECK(shownDecimals(153.28471f, 300) == 0 && shownDecimals(0, 2000, true) == 2 && shownDecimals(0.3f, 1) == 3);
  Graph g, h;
  Node* n = g.add("range");
  FrameContext f;
  auto run = [&](float in, int choice) { n->in[0].n = in, n->in[7].n = (float)choice; g.evaluate(f); return n->out[0].n; };
  n->in[3].n = 0.25f, n->in[4].n = 1.75f;
  NEAR(run(0.123456f, 0), 0.435184f, 1e-5);  // nothing rounded unless asked
  NEAR(run(0.123456f, 1), 0, 0);
  NEAR(run(0.123456f, 2), 0.4f, 1e-6);
  NEAR(run(0.123456f, 3), 0.44f, 1e-6);
  NEAR(run(0.123456f, 4), 0.435f, 1e-6);
  CHECK(h.fromJson(g.toJson()) && h.nodes[0]->in[3].n == 0.25f && h.nodes[0]->in[7].n == 4);
}
static void replay() {
  // Frames: even at any screen rate, 60 a second at most.
  for (double hz : {60.0, 59.94, 75.0, 144.0, 240.0}) {
    FrameClock c;
    int n = 0, gaps = 0;
    int64_t before = -1;
    double t = 5;
    for (int i = 0; i < hz * 10; i++) {
      t += 1 / hz;
      int64_t k = c.next(t + 0.003 * std::sin(i * 2.7));  // with wobble
      if (k < 0) continue;
      if (before >= 0 && k != before + 1) gaps++;
      CHECK(k > before);
      before = k, n++;
    }
    CHECK(n >= 595 && n <= 602 && gaps <= 2);
  }
  FrameClock slow;  // fewer pictures than 60: real times are kept
  int64_t a = slow.next(2), b = slow.next(2.1);
  CHECK(b - a == 6);

  // Packets: a clip starts at a key picture, covers what was asked, and old ones go.
  PacketRing r;
  for (int i = 0; i < 90 * 60; i++) r.add({std::vector<uint8_t>(100), i, i % 30 == 7});
  CHECK(r.seconds() >= 60 && r.seconds() <= 60.6 && r.bytes() < 3640 * 100);
  for (double s : {15.0, 30.0, 45.0, 60.0}) {
    auto p = r.last(s);
    double len = (p.back()->frame + 1 - p.front()->frame) / 60.0;
    CHECK(p.front()->key && len >= s && len <= s + 0.55);
  }
  PacketRing few;
  few.add({{}, 1, false});
  CHECK(few.last(15).empty());
  few.add({{}, 2, true}), few.add({{}, 3, false});
  CHECK(few.last(15).size() == 2);

  // Sound: in place, with gaps kept silent.
  AudioHistory h;
  std::vector<float> chunk(960, 0.5f);
  double t = 10;
  for (int i = 0; i < 100; i++) t += 0.01, h.write(chunk.data(), 480, t + 0.008 * std::sin(i * 1.3));
  t += 2;  // nothing playing
  for (int i = 0; i < 100; i++) t += 0.01, h.write(chunk.data(), 480, t);
  auto s = h.read(9.5, 14.5);
  CHECK(s.size() == 5 * 48000 * 2);
  auto at = [&](double sec) { return s[(size_t)((sec - 9.5) * 48000) * 2]; };
  CHECK(at(9.8) == 0 && at(10.1) > 16000 && at(10.9) > 16000 && at(12) == 0 && at(12.9) == 0 && at(13.1) > 16000 && at(13.9) > 16000 && at(14.2) == 0);
  for (int i = 0; i < 9000; i++) t += 0.01, h.write(chunk.data(), 480, t);  // more than fits
  s = h.read(t - 60, t);
  int silent = 0;
  for (auto v : s) silent += v == 0;
  CHECK(silent == 0);
  CHECK(h.read(1, 2).size() == 96000 && h.read(1, 2)[500] == 0);

  int w, e;
  replaySize(1920, 1080, w, e); CHECK(w == 1920 && e == 1080);
  replaySize(7680, 4320, w, e); CHECK(w == 3840 && e == 2160);
  replaySize(1081, 1921, w, e); CHECK(w % 2 == 0 && e % 2 == 0 && w >= 1080 && w <= 1082);
  replaySize(16, 16, w, e); CHECK(w == 256 && e == 256);
  replaySize(8192, 16, w, e); CHECK(w == 3840 && e >= 64);

  std::vector<uint8_t> au{0, 0, 0, 1, 9, 16, 0, 0, 0, 1, 0x67, 1, 2, 3, 0, 0, 0, 1, 0x68, 4, 5, 0, 0, 1, 0x65, 9, 9, 9};
  CHECK((h264Header(au) == std::vector<uint8_t>{0, 0, 0, 1, 0x67, 1, 2, 3, 0, 0, 0, 1, 0x68, 4, 5}));
  CHECK(h264Header({0, 0, 1, 0x65, 1}).empty() && h264Header({}).empty());
}
static void arranging() {
  auto near = [](float a, float b) { return std::fabs(a - b) < 0.2f; };
  Graph g;
  Node *a = g.add("rect"), *b = g.add("rect"), *c = g.add("rect"), *lay = g.add("layers"), *out = g.add("output");
  auto set = [](Node* n, const char* p, float v) { n->in[n->inputIndex(p)].n = v; };
  auto at = [](Node* n, const char* p) { return n->in[n->inputIndex(p)].n; };
  auto put = [&](Node* n, float x, float y, float w) { set(n, "X", x), set(n, "Y", y), set(n, "Width", w), set(n, "Height", 100); };
  auto reset = [&] { put(a, 200, 300, 100), put(b, 500, 400, 200), put(c, 1000, 700, 300); };
  Node* turn = g.add("transform");  // c reaches the canvas turned a quarter and pushed by the music
  Node* music = g.add("audio");
  reset();
  CHECK(g.connect(a->id, 0, lay->id, 0) && g.connect(b->id, 0, lay->id, 1) && g.connect(c->id, 0, turn->id, 0) && g.connect(turn->id, 0, lay->id, 2));
  CHECK(g.connect(lay->id, 0, out->id, 0) && g.connect(music->id, 0, turn->id, turn->inputIndex("Move X")));
  std::vector<std::set<int>> all{{a->id}, {b->id}, {c->id}};
  ArrangeOptions o;
  auto r = arrange(g, all, Arrange::Left, o);
  CHECK(r.placed == 3 && !r.held && near(at(a, "X"), 200) && near(at(b, "X"), 250) && near(at(c, "X"), 300) && near(at(b, "Y"), 400));
  reset(), arrange(g, all, Arrange::Bottom, o);
  CHECK(near(at(a, "Y"), 700) && near(at(b, "Y"), 700) && near(at(a, "X"), 200));
  reset(), arrange(g, all, Arrange::SpaceAcross, o);  // 150..1150 less 600 leaves two gaps of 200
  CHECK(near(at(a, "X"), 200) && near(at(b, "X"), 550) && near(at(c, "X"), 1000));
  o.exact = true, o.gap = 10;
  reset(), arrange(g, all, Arrange::SpaceAcross, o);
  CHECK(near(at(b, "X"), 360) && near(at(c, "X"), 620));
  o = {}, o.toCanvas = true;
  reset(), arrange(g, {{a->id, b->id}}, Arrange::Center, o);  // a group keeps its inner spacing
  CHECK(near(at(b, "X") - at(a, "X"), 300) && near((at(a, "X") - 50 + at(b, "X") + 100) / 2, 960));
  reset(), arrange(g, all, Arrange::Top, o);
  CHECK(near(at(a, "Y"), 50) && near(at(c, "Y"), 50));
  set(turn, "Rotation", 90), o = {};
  reset(), arrange(g, all, Arrange::Top, o);
  g.evaluate({});
  float top[3] = {1e9f, 1e9f, 1e9f};
  for (auto& it : g.result()->items)
    for (int k = 0; k < 3; k++)
      if (all[k].count(it.source)) top[k] = std::min(top[k], bounds(it.path).min.y);
  CHECK(near(top[0], top[1]) && near(top[1], top[2]));
  // A wired X can't be set, so the others go to it.
  Node* knob = g.add("number");
  knob->in[0].n = 600;
  CHECK(g.connect(knob->id, 0, b->id, b->inputIndex("X")));
  reset();
  r = arrange(g, {{a->id}, {b->id}}, Arrange::Left, o);
  CHECK(r.placed == 1 && r.held == 1 && near(at(a, "X"), 550));
  r = arrange(g, {{a->id}, {b->id}}, Arrange::Top, o);
  CHECK(r.placed == 2 && !r.held);
  // A ring of copies moves as the ring.
  Graph s = starterScene();
  int bar = 0;
  for (auto& n : s.nodes)
    if (n->title() == "Bar") bar = n->id;
  o.toCanvas = true;
  r = arrange(s, {{bar}}, Arrange::Left, o);
  s.evaluate({});
  Rect ring;
  for (auto& it : s.result()->items)
    if (it.source == bar) ring.add(bounds(it.path).min), ring.add(bounds(it.path).max);
  CHECK(r.placed == 1 && std::fabs(ring.min.x) < 1 && ring.size().x > 800);
}
static void bigScenes() {  // many nodes run on several threads and are found through an index
  Graph one, many;
  auto stroke = [](Graph& g, int out, int i) {
    Node* s = g.add("star", {0, i * 50.f});
    s->in[0].n = 100.f + i % 7;
    Node* w = g.add("wave", {200, i * 50.f});
    g.connect(s->id, 0, w->id, 0), g.connect(w->id, 0, out, i);
    return w->id;
  };
  int a = one.add("layers")->id, b = many.add("layers")->id;
  for (int i = 0; i < 7; i++) stroke(one, a, i);
  std::vector<int> ids;
  for (int i = 0; i < 400; i++) ids.push_back(stroke(many, b, i));
  FrameContext f;
  for (int k = 0; k < 50; k++) one.evaluate(f), many.evaluate(f);
  auto &x = one.find(a)->out[0].s->items, &y = many.find(b)->out[0].s->items;
  CHECK(x.size() == 7 && y.size() == 400);
  bool same = true;
  for (size_t i = 0; i < y.size(); i++) same &= bounds(x[i % 7].path).min.x == bounds(y[i].path).min.x && bounds(x[i % 7].path).max.y == bounds(y[i].path).max.y;
  CHECK(same);
  CHECK(many.linkInto(b, 399) && many.linkInto(b, 399)->from == ids[399] && !many.linkInto(b, 400) && many.wired(ids[3], 0) && !many.wired(b, 0));
  Graph copy;
  CHECK(copy.fromJson(many.toJson()));
  many.remove(ids[3]);
  CHECK(!many.find(ids[3]) && many.find(ids[4])->id == ids[4] && many.linkInto(b, 3)->from == ids[4] && !many.linkInto(b, 399));
  many.evaluate(f), copy.evaluate(f);
  CHECK(many.find(b)->out[0].s->items.size() == 399 && copy.find(b)->out[0].s->items.size() == 400);

  // Items share an outline until one changes it.
  Item p;
  p.path = makeRect({0, 0}, 10, 10, 0);
  Item q = p;
  transform(q, Mat::translate(50, 0));
  CHECK(bounds(p.path).max.x == 5 && bounds(q.path).max.x == 55);
}
// Stands in for Wallpaper Engine: adds up everything inside each of its bands, scaled so that pink noise gives what people measured.
struct WallpaperEars {
  std::array<float, kSpectrumBands> scale;
  WallpaperEars() {
    scale.fill(1);
    std::array<double, kSpectrumBands> sum{};
    std::mt19937 rng(1);
    std::uniform_real_distribution<float> phase(0, 6.2831853f);
    for (int n = 0; n < 60; n++) {
      std::vector<float> x(kFftSize);
      for (int f = 1; f < 700; f++) {  // pink noise: each step of 23.4 Hz weaker than the one before
        const float p = phase(rng), a = 0.02f / std::sqrt((float)f);
        for (int i = 0; i < kFftSize; i++) x[i] += a * std::sin(6.2831853f * f * i / kFftSize + p);
      }
      auto v = hear(x.data());
      for (int b = 0; b < kSpectrumBands; b++) sum[b] += v[b] / 60;
    }
    for (int b = 0; b < kSpectrumBands; b++) scale[b] = kWallpaperPink[b] / (float)sum[b];
  }
  std::array<float, kSpectrumBands> hear(const float* x) const {
    std::array<float, kSpectrumBands> v{};
    constexpr int kUsed = 1600;  // a thirtieth of a second
    static const auto wave = [] {
      std::vector<std::complex<float>> w(kFftSize);
      for (int i = 0; i < kFftSize; i++) w[i] = std::polar(1.f, -6.2831853f * i / kFftSize);
      return w;
    }();
    for (int b = 0; b < kSpectrumBands; b++)
      for (int f = (int)std::lround(wallpaperBandFrequency((float)b) / 23.4375f), e = (int)std::lround(wallpaperBandFrequency(b + 1.f) / 23.4375f); f < e; f++) {
        std::complex<float> c = 0;
        for (int i = 0; i < kUsed; i++) c += wave[(size_t)f * i % kFftSize] * (x[kFftSize - kUsed + i] * (0.5f - 0.5f * std::cos(6.2831853f * i / kUsed)));
        v[b] += std::abs(c) * scale[b];
      }
    return v;
  }
};
// The same music must move a wallpaper as much as it moves PulsePath, loud or quiet.
static void wallpaperSound() {
  const WallpaperEars ears;
  std::vector<float> hiss(600 * 800 + kFftSize);  // hi-hats
  std::mt19937 rng(2);
  for (auto& v : hiss) v = 0.1f * ((float)rng() / 4294967296.f - 0.5f);
  for (float volume : {1.f, 0.1f}) {
    AudioAnalyzer full, bands;
    float sum[2][4] = {};
    int beats[2] = {};
    constexpr int kFrames = 600;
    std::array<float, kSpectrumBands> heard{};
    std::vector<float> x(kFftSize);
    double t = 0;
    for (int i = 0; i < kFrames; i++, t += 1 / 60.) {
      for (int k = 0; k < kFftSize; k++) {
        const double s = t + (k - kFftSize) / 48000.0, since = s < 0 ? 9 : std::fmod(s, 0.5), hat = std::fmod(s + 1, 0.25);
        x[k] = volume * (float)(0.6 * std::sin(6.2832 * 60 * since) * std::exp(-since * 14) + 0.08 * std::sin(6.2832 * 440 * s) + hiss[(size_t)(i * 800 + k)] * std::exp(-hat * 30));
      }
      if (i % 2 == 0) heard = ears.hear(x.data());  // 30 times a second
      auto& a = full.process(x.data(), 48000, 1 / 60.f);
      auto& c = bands.processBands(heard.data(), 1 / 60.f);
      int w = 0;
      for (auto* q : {&a, &c}) sum[w][0] += q->bass, sum[w][1] += q->mid, sum[w][2] += q->treble, sum[w][3] += q->level, beats[w++] += q->beat;
    }
    printf("  PulsePath and wallpaper: bass %.2f %.2f  mid %.2f %.2f  treble %.2f %.2f  level %.2f %.2f  beats %d %d\n", sum[0][0] / kFrames, sum[1][0] / kFrames, sum[0][1] / kFrames,
           sum[1][1] / kFrames, sum[0][2] / kFrames, sum[1][2] / kFrames, sum[0][3] / kFrames, sum[1][3] / kFrames, beats[0], beats[1]);
    CHECK(std::abs(beats[0] - beats[1]) <= 2 && beats[0] > 17);
    for (int k = 0; k < 4; k++) CHECK(sum[1][k] > sum[0][k] * 0.7f && sum[1][k] < sum[0][k] * 1.5f);
    CHECK(bands.frame().waveform.size() == full.frame().waveform.size());
  }
}
static void wallpaper() {
  Graph g = starterScene();
  auto f = wallpaperFiles(g, "A \"quoted\" <name>", "ENGINE");
  CHECK(f.size() == 4 && f["engine.js"] == "ENGINE" && f["index.html"].find("&lt;name>") != std::string::npos);
  const std::string& p = f["project.json"];
  CHECK(p.find("\"supportsaudioprocessing\": true") != std::string::npos && p.find("A \\\"quoted\\\"") != std::string::npos);
  CHECK(!g.controls.empty());
  for (auto& c : g.controls) CHECK(p.find("\"" + wallpaperKey(c) + "\"") != std::string::npos && p.find("\"" + c.label + "\"") != std::string::npos);

  // MIDI nodes become settings, once for each knob, starting where the knob stands.
  Node *k1 = g.add("midicc"), *k2 = g.add("midicc"), *pad = g.add("midinote");
  k1->in[1].n = k2->in[1].n = 21, k1->name = "Filter", pad->in[1].n = 36;
  MidiState m;
  m.cc[0][21] = 0.5f;
  auto q = wallpaperFiles(g, "x", "", m);
  const std::string& s = q["project.json"];
  CHECK(s.find("\"cc0_21\"") != std::string::npos && s.find("\"cc0_21\"") == s.rfind("\"cc0_21\"") && s.find("\"Filter\"") != std::string::npos && s.find("\"note0_36\"") != std::string::npos);
  CHECK(s.find("\"Background\"") != std::string::npos && q["scene.js"].find("\"midi\":[0,21,0,0.5]") != std::string::npos);

  CHECK(s.find("\"value\": 100") != std::string::npos && wallpaperFiles(g, "x", "", m, 1.5f)["project.json"].find("\"value\": 150") != std::string::npos);
  wallpaperSound();
}
static void grouping() {
  Graph g = starterScene();
  FrameContext f;
  f.audio.bass = 1;
  std::vector<int> id;
  for (auto& n : g.nodes) id.push_back(n->id);
  Group* a = g.groupNodes({id[0], id[1], id[2]});
  const int A = a->id;
  a->name = "First", a->open = true;
  a->shown = {{id[1], 0}};
  CHECK(g.members(A).size() == 3 && g.groupOf({id[0], id[1], id[2]}) == A && !g.groupOf({id[0], id[1]}));
  const int B = g.groupNodes({id[0], id[1]})->id;  // inside
  CHECK(g.findGroup(B)->parent == A && g.members(A).size() == 3 && g.find(id[2])->group == A);
  const int C = g.groupNodes({id[0], id[1], id[2], id[3]})->id;  // around
  CHECK(g.findGroup(A)->parent == C && !g.findGroup(C)->parent && g.isInside(B, C) && !g.isInside(C, B) && g.find(id[3])->group == C);
  const int D = g.groupNodes({id[0], id[1], id[2]})->id;  // around a whole group again
  CHECK(g.findGroup(A)->parent == D && g.findGroup(D)->parent == C);
  g.ungroup(D);
  CHECK(g.findGroup(A)->parent == C && g.groups.size() == 3);
  Graph plain = starterScene(), grouped;
  CHECK(grouped.fromJson(g.toJson()));
  plain.evaluate(f), grouped.evaluate(f);
  CHECK(exportSvg(plain) == exportSvg(grouped));  // grouping never changes the picture

  Graph h;
  CHECK(h.fromJson(g.toJson()) && h.toJson() == g.toJson() && h.groups.size() == 3 && h.findGroup(A)->name == "First" && h.findGroup(A)->open);
  CHECK(h.findGroup(A)->shown.size() == 1 && h.add("star")->id > C);

  // Copies of a whole group form a group of their own.
  std::map<int, int> copies;
  for (int i : {0, 1, 2}) copies[id[i]] = h.add(h.find(id[i])->def->type)->id;
  h.copyGroups(copies);
  CHECK(h.groups.size() == 5 && h.find(copies[id[0]])->group != h.find(id[0])->group && h.members(A).size() == 3);
  const int outer = h.findGroup(h.find(copies[id[0]])->group)->parent;
  CHECK(h.members(outer).size() == 3 && h.findGroup(outer)->shown[0].first == copies[id[1]] && h.findGroup(outer)->parent == C);

  // Taking nodes from a group, and groups that run empty.
  g.groupNodes({id[0], id[1], id[5]});
  CHECK(g.members(A).size() == 1);
  g.remove(id[2]);
  CHECK(!g.findGroup(A));
  CHECK(!g.groupNodes({}) && !g.groupNodes({99999}));
  // A file with groups that hold each other still loads.
  CHECK(h.fromJson(R"({"app":"Pulsepath","canvas":[100,100],"nodes":[{"id":1,"type":"star","pos":[0,0],"values":{},"group":7},{"id":2,"type":"star","pos":[0,0],"values":{},"group":99}],"wires":[],"groups":[{"id":7,"parent":8},{"id":8,"parent":7},{"id":9,"parent":55}]})"));
  CHECK(h.nodes[1]->group == 0 && !h.groups.empty());
  h.members(7), h.groupOf({1});
}
static void palettes() {
  Palette p{{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}};
  NEAR(samplePalette(p, 0, 0, true).r, 1, 0);
  NEAR(samplePalette(p, 1, 0, true).b, 1, 0);
  NEAR(samplePalette(p, 1, 0, false).b, 1, 0);
  NEAR(samplePalette(p, 0.25f, 0, true).g, 0.5f, 1e-4);
  NEAR(samplePalette(p, 0, 4, false).g, 1, 0);    // wraps round
  NEAR(samplePalette(p, 0, -1, false).b, 1, 0);
  NEAR(samplePalette(p, 0, 2.5f, true).r, 0.5f, 1e-4);  // last blends into first
  samplePalette({}, 0.5f, 3, true);

  NamedPalette q;
  CHECK(readGpl(writeGpl({"My palette", p}), q) && q.name == "My palette" && q.colors.size() == 3 && q.colors[1].g == 1);
  CHECK(readGpl("GIMP Palette\r\nName: X\r\nColumns: 2\r\n# note\r\n255 128 0 Orange\r\n\r\n  0   0   0\tBlack\r\n", q) && q.colors.size() == 2 && q.name == "X");
  CHECK(!readGpl("not a palette", q) && !readGpl("", q) && !readGpl("GIMP Palette\n#\n", q));

  // The palette is part of the scene, and nodes read it live.
  Graph g, h;
  g.palette = p;
  Node* n = g.add("palette");
  FrameContext f;
  n->in[0].n = 1, g.evaluate(f);
  CHECK(n->out[0].c.b == 1 && n->out[1].c.r == 1);
  g.palette[2] = {1, 1, 0, 1}, g.evaluate(f);
  CHECK(n->out[0].c.r == 1 && n->out[0].c.b == 0);
  CHECK(h.fromJson(g.toJson()) && h.palette.size() == 3 && h.palette[2].g == 1);
  CHECK(h.fromJson(R"({"app":"Pulsepath","canvas":[100,100],"nodes":[],"wires":[]})") && h.palette.size() == readyPalettes()[0].colors.size());

  // Which color a click changes.
  Graph s;
  int star = placeObject(s, "star", {1, 1, 1, 1}, {1, 1, 1, 1}, 2)->id, rect = placeObject(s, "rect", {1, 1, 1, 1}, {1, 1, 1, 1}, 2)->id;
  ColorTarget a = colorTarget(s, star), b = colorTarget(s, rect);
  CHECK(a.node && b.node && a.node != b.node && s.find(a.node)->def->type == "style" && a.fill == 1 && a.outline == 2);
  CHECK(colorTarget(s, a.node).node == a.node);
  int layers = s.find(s.links[0].to)->id;
  for (auto& l : s.links) if (s.find(l.to)->def->type == "layers") layers = l.to;
  CHECK(!colorTarget(s, layers).node && !colorTarget(s, 0).node);
  CHECK(colorTarget(s, s.output()->id).fill == 1);  // the background
  int spin = s.add("transform")->id;  // an effect after the style: found by looking back
  s.connect(a.node, 0, spin, 0);
  CHECK(colorTarget(s, spin).node == a.node);

  // Spread gives copies different colors.
  Graph r;
  r.palette = p;
  int src = placeObject(r, "star", {1, 1, 1, 1}, {1, 1, 1, 1}, 2)->id, rep = r.add("radial")->id, spread = r.add("palettespread")->id;
  r.connect(colorTarget(r, src).node, 0, rep, 0), r.connect(rep, 0, spread, 0);
  r.evaluate(f);
  auto& items = r.find(spread)->out[0].s->items;
  CHECK(items.size() == 12 && items[0].fill.a.r == 1 && items[4].fill.a.g > 0.9f && items[8].fill.a.b > 0.9f);
}
static void triggers() {
  Graph g;
  Node* k = g.add("counter");
  FrameContext f;
  for (int i = 0; i < 3; i++) k->in[0].n = 1, g.evaluate(f), g.evaluate(f);  // a click lasts one frame
  NEAR(k->out[0].n, 3, 0);
  k->in[0].n = 1, g.evaluate(f);
  NEAR(k->out[0].n, 0, 0);
  Node* e = g.add("envelope");
  g.evaluate(f);
  NEAR(e->out[0].n, 0, 0);
  e->in[0].n = 1;
  for (int i = 0; i < 2; i++) g.evaluate(f);
  CHECK(e->out[0].n > 0.8f);
  for (int i = 0; i < 60; i++) g.evaluate(f);
  NEAR(e->out[0].n, 0, 1e-3);
}
static void svg() {
  Graph g = starterScene();
  FrameContext f;
  f.audio.bass = 1;
  g.evaluate(f);
  std::string s = exportSvg(g);
  CHECK(s.find("<svg") != s.npos && s.find("radialGradient") != s.npos && s.find("feGaussianBlur") != s.npos);
  CHECK(s.find("nan") == s.npos && s.find("inf") == s.npos);
  FILE* o = fopen("test_export.svg", "wb");
  fwrite(s.data(), 1, s.size(), o), fclose(o);
}

static ImportResult readSvg(const std::string& inside, const char* head = "viewBox=\"0 0 100 100\"") { return importFile("t.svg", "<?xml version=\"1.0\"?><svg xmlns=\"http://www.w3.org/2000/svg\" " + std::string(head) + ">" + inside + "</svg>"); }
static void pathData() {
  Path p = parsePathData("M10 10h20v20H10z m50,0 l10-10.5.5.5");
  CHECK(p.size() == 2 && p[0].closed && p[0].pts.size() == 4 && !p[1].closed && p[1].pts.size() == 3);
  NEAR(p[1].pts[0].p.x, 60, 1e-3), NEAR(p[1].pts[2].p.x, 70.5, 1e-3), NEAR(p[1].pts[2].p.y, 0, 1e-3);
  Path arc = parsePathData("M0 50A50 50 0 01100 50");  // flags without spaces
  NEAR(contourLength(arc[0]), kPi * 50, 0.2);
  CHECK(parsePathData("M0 0L10 10 L oops 5 5")[0].pts.size() == 2);
  CHECK(parsePathData("").empty() && parsePathData("L5 5").empty());
}
static void importing() {
  auto near = [](Color c, float r, float g, float b) { return std::fabs(c.r - r) < 0.01f && std::fabs(c.g - g) < 0.01f && std::fabs(c.b - b) < 0.01f; };
  // Style sheets, groups, and a shape without a color.
  auto r = readSvg("<style>.a{fill:#f00} #b{fill:rgb(0,255,0)}</style><g transform=\"translate(10 0)\"><rect class=\"a\" width=\"40\" height=\"20\"/></g><circle id=\"b\" cx=\"80\" cy=\"10\" r=\"10\"/><rect y=\"50\" width=\"10\" height=\"10\"/>");
  CHECK(r.error.empty() && r.art.items.size() == 3 && r.art.left.empty());
  CHECK(near(r.art.items[0].item.fill.a, 1, 0, 0) && near(r.art.items[1].item.fill.a, 0, 1, 0) && r.art.items[2].bare && !r.art.items[0].bare);
  NEAR(bounds(r.art.items[0].item.path).size().x, 40 * kArtSize / 90, 0.5);

  // Holes by the even-odd rule, clipping and plain masks.
  auto area = [](const ImportResult& r, size_t i = 0) { return std::fabs(signedArea(r.art.items.at(i).item.path)) * std::pow(r.toPage.scale(), 2); };
  NEAR(area(readSvg("<path fill-rule=\"evenodd\" d=\"M0 0h90v90h-90zM30 30h30v30h-30z\"/>")), 7200, 5);
  NEAR(area(readSvg("<clipPath id=\"c\"><rect width=\"20\" height=\"20\"/></clipPath><rect clip-path=\"url(#c)\" width=\"90\" height=\"10\"/>")), 200, 1);
  NEAR(area(readSvg("<mask id=\"m\"><rect width=\"50\" height=\"50\" fill=\"#fff\"/><rect width=\"10\" height=\"50\"/></mask><rect mask=\"url(#m)\" width=\"90\" height=\"10\"/>")), 400, 1);

  // Gradients with many colors, and everything that can't come along is named.
  r = readSvg("<linearGradient id=\"g\"><stop stop-color=\"red\"/><stop offset=\".5\" stop-color=\"lime\"/><stop offset=\"1\" stop-color=\"blue\"/></linearGradient><rect width=\"10\" height=\"10\" fill=\"url(#g)\"/><text>hi</text><image/><image/>");
  CHECK(r.art.items.at(0).item.fill.kind == Paint::Linear && r.art.items[0].item.fill.stops && r.art.items[0].item.fill.stops->list.size() == 3);
  CHECK(r.art.left.find("text") != r.art.left.npos && r.art.left.find("2 pictures") != r.art.left.npos);

  // Broken and hostile files.
  CHECK(!readSvg("<use id=\"a\" href=\"#a\"/><g id=\"b\"><use href=\"#b\"/></g>").error.empty());
  CHECK(!readSvg("").error.empty() && !importFile("a.svg", "").error.empty() && !importFile("a.svg", "MZ\x90 nonsense").error.empty());
  std::string deep;
  for (int i = 0; i < 20000; i++) deep += "<g>";
  readSvg(deep + "<rect width=\"1\" height=\"1\"/>");
  std::string bomb = "<g id=\"u0\"><rect width=\"9\" height=\"9\"/></g>";
  for (int i = 1; i < 30; i++) bomb += "<g id=\"u" + std::to_string(i) + "\"><use href=\"#u" + std::to_string(i - 1) + "\"/><use href=\"#u" + std::to_string(i - 1) + "\"/></g>";
  CHECK(!readSvg(bomb).error.empty());
  CHECK(importFile("x.svg", "<!DOCTYPE svg [<!ENTITY a \"x\"><!ENTITY b \"&a;&a;&a;\">]><svg viewBox=\"0 0 9 9\"><title>&b;</title><rect width=\"9\" height=\"9\"/></svg>").error.empty());
  std::string tangle = "<path fill-rule=\"evenodd\" d=\"M0 0";
  srand(3);
  for (int i = 0; i < 9000; i++) tangle += "L" + std::to_string(rand() % 1000) + " " + std::to_string(rand() % 1000);
  CHECK(readSvg(tangle + "z\"/>").art.left.find("tangled") != std::string::npos);

  // In a scene: kept inside the file, one part at a time, and undo only names it.
  r = readSvg("<g id=\"one\"><rect width=\"40\" height=\"40\" fill=\"#00f\"/></g><g id=\"two\"><rect x=\"60\" width=\"40\" height=\"20\"/></g>");
  CHECK(r.art.parts.size() == 2 && r.art.parts[1].name == "two");
  Graph g;
  Node* n = placeObject(g, "import", {1, 1, 1, 1}, {1, 1, 1, 1}, 2);
  auto art = keepArtwork(std::move(r.art));
  n->art = art;
  const int id = n->id;
  FrameContext f;
  g.evaluate(f);
  CHECK(g.find(id)->out[0].s->items.size() == 2);
  CHECK(g.toJson().size() < 4000 && g.toJson().find(art->id) != std::string::npos);
  for (bool whole : {false, true}) {
    Graph back;
    CHECK(back.fromJson(g.toJson(whole), nullptr));
    back.find(id)->in[4].n = 2;
    back.evaluate(f);
    CHECK(back.find(id)->out[0].s->items.size() == 1);
  }
}

// Puts a PDF together around one page of drawing. The tables at its end may be missing: reading doesn't need them.
static ImportResult readPdf(const std::string& page, const std::string& resources = "", const std::string& more = "") {
  return importFile("a.ai", "%PDF-1.5\n1 0 obj <</Type/Catalog/Pages 2 0 R>> endobj\n2 0 obj <</Type/Pages/Count 1/Kids[3 0 R]>> endobj\n"
    "3 0 obj <</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R/Resources<<" + resources + ">>>> endobj\n"
    "4 0 obj <</Length " + std::to_string(page.size()) + ">> stream\n" + page + "\nendstream endobj\n" + more + "trailer <</Root 1 0 R>>\n%%EOF");
}
static void importingPdf() {
  auto near = [](Color c, float r, float g, float b) { return std::fabs(c.r - r) < 0.02f && std::fabs(c.g - g) < 0.02f && std::fabs(c.b - b) < 0.02f; };
  auto form = [](int id, const std::string& s, const std::string& group) {
    return std::to_string(id) + " 0 obj <</Type/XObject/Subtype/Form/BBox[0 0 200 100]" + group + "/Length " + std::to_string(s.size()) + ">> stream\n" + s + "\nendstream endobj\n";
  };
  auto r = readPdf("1 0 0 rg 0 0 100 50 re f q 2 0 0 2 0 0 cm 0 1 0 RG 3 w 10 10 m 50 40 l S Q BT (hi) Tj ET");
  CHECK(r.error.empty() && r.art.items.size() == 2 && r.art.left.find("text") != r.art.left.npos);
  CHECK(near(r.art.items.at(0).item.fill.a, 1, 0, 0) && near(r.art.items.at(1).item.stroke.a, 0, 1, 0));
  NEAR(r.art.items.at(1).item.strokeWidth * r.toPage.scale(), 6, 0.01);
  CHECK(bounds(r.art.items[0].item.path).center().y > bounds(r.art.items[1].item.path).center().y - 200);  // a page counts from its bottom

  // Layers become parts, a hidden one stays away, and a group fades as a whole.
  r = readPdf("/OC /A BDC 0 0 10 10 re f EMC /OC /B BDC 0 0 50 50 re f EMC /OC /C BDC /G gs /F Do EMC", "/Properties<</A 5 0 R/B 6 0 R/C 8 0 R>>/ExtGState<</G<</ca 0.5>>>>/XObject<</F 7 0 R>>",
    "5 0 obj <</Type/OCG/Name(Sky)>> endobj 6 0 obj <</Type/OCG/Name(Hidden)>> endobj 8 0 obj <</Type/OCG/Name(Sea)>> endobj\n" + form(7, "20 20 10 10 re f", "/Group<</S/Transparency>>") +
    "1 0 obj <</Type/Catalog/Pages 2 0 R/OCProperties<</OCGs[5 0 R 6 0 R 8 0 R]/D<</OFF[6 0 R]>>>>>> endobj\n");
  CHECK(r.error.empty() && r.art.items.size() == 2 && r.art.parts.size() == 2 && r.art.parts[0].name == "Sky");
  NEAR(r.art.items.at(1).item.opacity * r.art.items[1].item.fill.a.a, 0.5, 0.01);

  // Shapes that knock each other out don't add up.
  std::string steps;
  for (int i = 0; i < 400; i++) steps += "/G gs " + std::to_string(i * 0.1) + " 0 100 100 re f ";
  r = readPdf("/F Do", "/XObject<</F 7 0 R>>", form(7, steps, "/Group<</S/Transparency/K true>>/Resources<</ExtGState<</G<</ca 0.3>>>>>>"));
  CHECK(r.error.empty() && r.art.items.size() == 1);
  NEAR(bounds(r.art.items.at(0).item.path).size().x * r.toPage.scale(), 139.9, 1);

  // Cut off anywhere, or with numbers that make no sense, it never breaks.
  const std::string whole = "%PDF-1.4\n1 0 obj <</Type/Page/MediaBox[0 0 9 9]/Contents 2 0 R>> endobj 2 0 obj <</Length 40>> stream\n1 0 0 rg 0 0 9 9 re f 99999999999 J\nendstream endobj";
  CHECK(importFile("a.pdf", whole).art.items.size() == 1);
  for (size_t i = 0; i < whole.size(); i++) importFile("a.pdf", whole.substr(0, i));
  CHECK(!importFile("a.ai", "%PDF-1.4 nothing").error.empty());

  // Combining survives numbers far off the canvas.
  straightBoolean(makeRect({0, 0}, 1e20f, 5, 0), makeRect({3, 3}, 1e7f, 1e30f, 0), BoolOp::Union);
}
// A CorelDRAW file is made of named blocks inside each other.
static std::string le(long long v, int n) {
  std::string s;
  for (int i = 0; i < n; i++) s += char(v >> 8 * i & 255);
  return s;
}
static std::string block(const std::string& name, const std::string& data) { return name + le((long long)data.size(), 4) + data; }
static std::string listOf(const std::string& kind, const std::string& data) { return block("LIST", kind + data); }
static std::string corelRect(double x, double y, double w, double h, int fill, int holds = 0) {  // in inches, from its bottom left
  auto inches = [](double v) { return le((long long)(v * 254000), 4); };
  const int args = holds ? 3 : 2, data = 20 + args * 8;
  std::string loda = le(data + 16 + (holds ? 4 : 0), 4) + le(args, 4) + le(20, 4) + le(20 + args * 4, 4) + le(1, 4);
  for (int i = 0; i < args; i++) loda += le(data + (i ? 12 + (i - 1) * 4 : 0), 4);
  if (holds) loda += le(0x1f45, 4);
  loda += le(0x14, 4) + le(0x1e, 4) + inches(w) + inches(h) + inches(0) + le(fill, 4);
  if (holds) loda += le(holds, 4);
  std::string trfd = le(72, 4) + le(1, 4) + le(12, 4) + le(16, 4) + le(8, 2) + le(0, 6);
  for (double v : {1., 0., x * 254000, 0., 1., y * 254000}) trfd.append((const char*)&v, 8);
  return listOf("obj ", block("loda", loda) + block("trfd", trfd));
}
static void importingCdr() {
  auto color = [](int id, int r, int g, int b) { return block("fill", le(id, 4) + le(1, 2) + le(0, 2) + le(5, 2) + le(0, 6) + le(b | g << 8 | r << 16, 4)); };
  const std::string inside = listOf("clpt", listOf("grp ", block("spnd", le(7, 4)) + corelRect(0, 0, 4, 4, 2)));
  const std::string body = color(1, 255, 0, 0) + color(2, 0, 0, 255) + inside + listOf("page", block("flgs", le(0, 4)) + corelRect(1, 1, 2, 1, 1, 7) + corelRect(-3, 0, 1, 1, 2) + corelRect(50, 0, 1, 1, 1));
  const std::string file = block("RIFF", "CDR6" + body);
  auto r = importFile("a.cdr", file);
  // The one behind, the red one, and the part of the blue one that shows inside it. What lies beside the page is left out.
  CHECK(r.error.empty() && r.art.items.size() == 3 && r.art.left.find("beside the page") != r.art.left.npos);
  if (r.art.items.size() == 3) {
    const Item &back = r.art.items[0].item, &red = r.art.items[1].item, &blue = r.art.items[2].item;
    CHECK(back.fill.a.b == 1 && red.fill.a.r == 1 && blue.fill.a.b == 1 && blue.fill.a.r == 0);
    const float k = r.toPage.scale() / 72;
    NEAR(bounds(red.path).size().x * k, 2, 0.01);
    NEAR(bounds(red.path).size().y * k, 1, 0.01);
    NEAR(bounds(blue.path).size().x * k, 2, 0.01);
    NEAR((bounds(red.path).min.x - bounds(back.path).min.x) * k, 4, 0.01);
    NEAR((bounds(back.path).max.y - bounds(red.path).max.y) * k, 1, 0.01);
  }
  for (size_t i = 0; i < file.size(); i += 3) importFile("a.cdr", file.substr(0, i));
  CHECK(!importFile("a.cdr", "RIFF....WAVE").error.empty() && !importFile("a.cdr", "PK\3\4 something else").error.empty());
}
static ImportResult readPs(const std::string& program) { return importFile("a.eps", "%!PS-Adobe-3.0 EPSF-3.0\n%%BoundingBox: 0 0 200 100\n" + program); }
static void importingPs() {
  auto near = [](Color c, float r, float g, float b) { return std::fabs(c.r - r) < 0.02f && std::fabs(c.g - g) < 0.02f && std::fabs(c.b - b) < 0.02f; };
  // A fill and a line around it stay one shape, and words made by the file itself work.
  auto r = readPs("/box { 4 2 roll moveto 1 index 0 rlineto 0 exch rlineto neg 0 rlineto closepath } bind def 1 0 0 setrgbcolor 10 10 100 50 box gsave fill grestore 0 setgray 4 setlinewidth stroke showpage 0 0 9 9 rectfill");
  CHECK(r.error.empty() && r.art.items.size() == 1 && r.art.left.empty());
  CHECK(near(r.art.items.at(0).item.fill.a, 1, 0, 0) && near(r.art.items.at(0).item.stroke.a, 0, 0, 0));
  NEAR(r.art.items.at(0).item.strokeWidth * r.toPage.scale(), 4, 0.01);
  NEAR(bounds(r.art.items.at(0).item.path).size().x * r.toPage.scale(), 100, 0.01);

  // Loops, clips, packed data and gradients. Pictures and text are named.
  r = readPs("0 1 3 { 30 mul 0 20 20 rectfill } for gsave 0 50 50 50 rectclip << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 50 0] /Function << /FunctionType 2 /Domain [0 1] /C0 [1 0 0] /C1 [0 0 1] /N 1 >> >> shfill grestore\n"
    "/Helvetica findfont 12 scalefont setfont 10 10 moveto (hi) show\n2 2 8 [2 0 0 2 0 0] currentfile /ASCIIHexDecode filter image\n00ff00ff>\n0 1 0 setrgbcolor 150 50 20 20 rectfill");
  CHECK(r.error.empty() && r.art.items.size() == 6 && r.art.left.find("text") != r.art.left.npos && r.art.left.find("picture") != r.art.left.npos);
  CHECK(r.art.items.at(4).item.fill.kind == Paint::Linear && near(r.art.items.at(5).item.fill.a, 0, 1, 0));

  // Illustrator before version 9 leaves its own words unexplained.
  r = importFile("old.ai", "%!PS-Adobe-3.0\n%%Creator: Adobe Illustrator(R) 8.0\n%%BoundingBox: 0 0 200 100\n%AI5_FileFormat 4.0\n%%EndProlog\nAdobe_Illustrator_AI5 /initialize get exec\n0 1 1 0 k\n10 10 m\n60 10 L\n60 60 L\nf\n"
    "*u\n0 0 1 0 (Spot) 0.5 x\n100 10 m\n150 10 L\n150 60 L\n100 60 L\nf\n110 20 m\n110 50 L\n140 50 L\n140 20 L\nf\n*U\n0 To\n(x y) Tx\nTO\n%%Trailer");
  CHECK(r.error.empty() && r.art.items.size() == 2 && r.art.items.at(1).item.path.get().size() == 2 && r.art.left.find("text") != r.art.left.npos);

  // A file that goes wrong or never ends gives what it drew, and one cut off anywhere never breaks.
  r = readPs("0 0 10 10 rectfill nonsense 20 20 10 10 rectfill");
  CHECK(r.error.empty() && r.art.items.size() == 1 && r.art.left.find("error") != r.art.left.npos);
  CHECK(readPs("/a { a a } def 0 0 10 10 rectfill a").art.items.size() == 1);
  CHECK(readPs("0 0 10 10 rectfill { 100000 string pop } loop").art.items.size() == 1);
  const std::string whole = "%!PS\n/f { dup mul } def [1 2 (a\\051) <ff> << /a 1 >>] pop 3 f 0 0 9 9 rectfill currentfile eexec d9d66f633b846a98";
  CHECK(importFile("a.ps", whole).art.items.size() == 1);
  for (size_t i = 5; i < whole.size(); i++) importFile("a.ps", whole.substr(0, i));
}

static void copyAndCombine() {
  Graph g;
  FrameContext f;
  const int a = placeObject(g, "rect", {1, 0, 0, 1}, {0, 0, 0, 0}, 2)->id, b = placeObject(g, "ellipse", {0, 0, 1, 1}, {0, 0, 0, 0}, 2)->id;
  auto pin = [&](Graph& k, int n, const char* name) -> float& { return k.find(n)->in[k.find(n)->inputIndex(name)].n; };
  const int lfo = g.add("lfo")->id;  // drives both
  g.connect(lfo, 0, a, g.find(a)->inputIndex("Rotation")), g.connect(lfo, 0, b, g.find(b)->inputIndex("Rotation"));
  g.expose(a, g.find(a)->inputIndex("X"))->midiNumber = 7;
  g.evaluate(f);
  const size_t nodes = g.nodes.size(), shows = g.result()->items.size();
  CHECK(shows == 2);

  // A shape brings its Style; the shared driver is wired again in the same scene, and copied into another one.
  const std::string text = copyNodes(g, {a}, true, "one");
  CHECK(isCopy(text) && !isCopy("{}") && !isCopy("hello") && copyNodes(g, {}, true, "one").empty());
  auto made = pasteNodes(g, text, "one");
  CHECK(made.nodes.size() == 2 && made.picked.size() == 1 && g.nodes.size() == nodes + 2 && g.controls.size() == 1 && g.controls[0].node == a);
  g.evaluate(f);
  CHECK(g.result()->items.size() == 3);
  moveShapes(g, made.picked, Vec2{300, 200});
  g.evaluate(f);
  NEAR(bounds(g.result()->items[2].path).center().x, 300, 0.1), NEAR(bounds(g.result()->items[2].path).center().y, 200, 0.1);
  for (int id : made.nodes) g.remove(id);
  Graph other;
  made = pasteNodes(other, text, "two");
  other.evaluate(f);
  CHECK(made.nodes.size() == 3 && other.controls.empty() && other.result()->items.size() == 1);
  CHECK(pasteNodes(other, "{\"app\":\"Pulsepath\",\"copied\":3}", "two").nodes.empty());

  // As nodes: only those, with the wires they had.
  made = pasteNodes(g, copyNodes(g, {a}, false, "one"), "one", Vec2{5, 6});
  CHECK(made.nodes.size() == 1 && g.linkInto(*made.nodes.begin(), g.find(a)->inputIndex("Rotation")) && g.find(*made.nodes.begin())->pos.x == 5);
  g.remove(*made.nodes.begin());

  // The one in front cuts the one behind, which keeps its colors and its place. Both can still be found.
  g.disconnect(a, g.find(a)->inputIndex("Rotation")), g.disconnect(b, g.find(b)->inputIndex("Rotation"));
  for (int n : {a, b}) pin(g, n, "X") = 500, pin(g, n, "Y") = 500, pin(g, n, "Width") = pin(g, n, "Height") = 200;
  pin(g, b, "X") = 600;
  const int third = placeObject(g, "rect", {0, 1, 0, 1}, {0, 0, 0, 0}, 2)->id;
  pin(g, third, "X") = 1500;
  g.evaluate(f);
  const std::string before = g.toJson();
  CHECK(combinable(g, {a}).empty() && combinable(g, {a, b}).size() == 2);
  std::set<int> every;
  for (auto& n : g.nodes) every.insert(n->id);
  CHECK(combinable(g, every).size() == 3);
  auto area = [&](size_t i = 0) { g.evaluate(f); return std::fabs(signedArea(g.result()->items.at(i).path)); };
  const float half = kPi * 100 * 100 / 2;
  const int mix = combineShapes(g, {a, b}, Combine::FrontCuts);
  NEAR(area(), 40000 - half, 250);
  CHECK(mix && g.result()->items.size() == 2 && g.result()->items[0].source == a && g.result()->items[0].fill.a.r == 1);
  auto in = ingredients(g);
  CHECK(in.size() == 2 && in[0].set == in[1].set);
  for (auto& p : in) NEAR(bounds(p.item.path).center().x, p.item.source == a ? 500 : 600, 0.5);
  // Asked again it cuts the other way round; another mode replaces it.
  CHECK(combinable(g, {a, b}).size() == 1 && combineShapes(g, {a, b}, Combine::FrontCuts) == mix);
  NEAR(area(), half, 250);
  combineShapes(g, {a, b}, Combine::Union);
  NEAR(area(), 40000 + half, 250);
  // Both move together, and a combination can be combined further.
  const float x = pin(g, a, "X");
  moveShapes(g, {a, b}, {}, {50, 0});
  NEAR(pin(g, a, "X"), x + 50, 0.1), NEAR(pin(g, b, "X"), 650, 0.1);
  NEAR(area(), 40000 + half, 250);
  pin(g, third, "X") = 550, pin(g, third, "Y") = 500, pin(g, third, "Width") = 50, pin(g, third, "Height") = 50;
  g.evaluate(f);
  CHECK(combineShapes(g, {a, b, third}, Combine::FrontCuts));
  NEAR(area(), 40000 + half - 2500, 250);
  CHECK(g.result()->items.size() == 1 && ingredients(g).size() == 3);
  // Copied whole, with the nodes that combine them.
  made = pasteNodes(g, copyNodes(g, {a, b, third}, true, "one"), "one");
  CHECK(made.picked.size() == 3);
  NEAR(area(1), 40000 + half - 2500, 250);

  g.fromJson(before), g.evaluate(f);
  combineShapes(g, {a, b}, Combine::BackCuts);
  g.evaluate(f);
  CHECK(g.result()->items.at(0).source == b && g.result()->items.size() == 2);
  NEAR(area(), half, 250);
}

static void pointNodes() {
  Graph g;
  const int path = placeObject(g, "path", {1, 1, 1, 1}, {1, 1, 1, 1}, 2)->id;
  auto P = [&]() -> Path& { return g.find(path)->path; };
  P() = makeEllipse({500, 500}, 200, 200);
  P().push_back(makeRect({900, 500}, 100, 100, 0)[0]);
  FrameContext f;
  auto drawn = [&](int c, int i) { g.evaluate(f); return g.find(path)->out[0].s->items[0].path.get()[c].pts[i]; };
  auto made = g.addPointNodes(path, {{0, 1}, {1, 2}}, false);
  CHECK(made.size() == 2 && g.find(made[0])->def->type == "curvepoint" && g.find(made[1])->def->type == "point");
  CHECK(g.addPointNodes(path, {{0, 1}}, false).empty());  // one each is enough
  auto pin = [&](int n, const char* name) -> float& { return g.find(n)->in[g.find(n)->inputIndex(name)].n; };
  const Vec2 was = P()[0].pts[1].p, in = P()[0].pts[1].in;
  NEAR(pin(made[0], "X"), was.x, 1e-3);
  NEAR(drawn(0, 1).p.x, was.x, 1e-3);

  // Typing a number moves the drawn point; moving the drawn point changes the number.
  pin(made[0], "X") = was.x + 40;
  NEAR(drawn(0, 1).p.x, was.x + 40, 1e-3), NEAR(P()[0].pts[1].p.x, was.x + 40, 1e-3), NEAR(length(drawn(0, 1).in - in), 0, 1e-3);
  P()[0].pts[1].p.x = was.x;
  NEAR(drawn(0, 1).p.x, was.x, 1e-3), NEAR(pin(made[0], "X"), was.x, 1e-3);

  // A wire moves it without changing the drawing, and a smooth point stays smooth.
  const int lfo = g.add("number") ? g.nodes.back()->id : 0;
  CHECK(lfo);
  g.find(lfo)->in[0].n = 60;
  CHECK(g.connect(lfo, 0, made[0], g.find(made[0])->inputIndex("Move Y")));
  NEAR(drawn(0, 1).p.y, was.y + 60, 1e-3), NEAR(P()[0].pts[1].p.y, was.y, 1e-3);
  pin(made[0], "Handle 1 X") = -70, pin(made[0], "Handle 1 Y") = 10;
  Anchor q = drawn(0, 1);
  NEAR(dot(normalize(q.in), normalize(q.out)), -1, 1e-3), NEAR(q.in.x, -70, 1e-3);
  CHECK(!g.connect(made[0], 0, lfo, 0) && !g.connect(lfo, 0, path, 4));  // points only go into paths

  // Several together spread around their own middle.
  auto all = g.addPointNodes(path, {{1, 0}, {1, 1}, {1, 2}, {1, 3}}, true);
  CHECK(all.size() == 1);
  pin(all[0], "Spread") = 2;
  NEAR(drawn(1, 0).p.x, 800, 1e-2);
  pin(all[0], "Spread") = 1;

  // MIDI on a point.
  g.learning = (int)(g.expose(made[0], 0) - g.controls.data());
  g.midiMessage(0, 7, 1, false);
  for (int i = 0; i < 60; i++) g.evaluate(f);
  NEAR(drawn(0, 1).p.x, std::round(was.x) + 200, 0.5);
  g.expose(made[1], 0);

  // Deleting a point takes its node, its wires and its control. Others keep theirs, and undo restores it.
  const std::string before = g.toJson();
  const size_t nodes = g.nodes.size(), wires = g.links.size();
  P()[0].pts.erase(P()[0].pts.begin() + 1);
  CHECK(g.forgetLostPoints() == 1 && !g.find(made[0]) && g.find(made[1]) && g.find(lfo));
  CHECK(g.nodes.size() == nodes - 1 && g.links.size() == wires - 2 && g.controls.size() == 1 && g.controls[0].node == made[1]);
  P()[1].pts.erase(P()[1].pts.begin());  // the other node still means the same point
  CHECK(g.forgetLostPoints() == 0 && g.find(all[0])->points.size() == 3);
  pin(made[1], "Y") = 777;
  NEAR(drawn(1, 1).p.y, 777, 1e-3);
  CHECK(g.fromJson(before, nullptr) && g.nodes.size() == nodes && g.links.size() == wires && g.controls.size() == 2);
  NEAR(drawn(0, 1).p.x, std::round(was.x) + 200, 0.5);
  pin(made[0], "X") = 321;  // straight after loading too
  NEAR(drawn(0, 1).p.x, 321, 1e-3);

  // A sharp point that becomes a curve gets handle settings.
  P()[1].pts[2].in = {-20, 0}, P()[1].pts[2].out = {20, 0};
  g.evaluate(f);
  CHECK(g.find(made[1])->def->type == "curvepoint"), NEAR(pin(made[1], "Handle 2 X"), 20, 1e-3);
  g.remove(path);
  CHECK(!g.find(made[0]) && !g.find(made[1]) && !g.find(all[0]) && g.find(lfo));
}

int main() {
  geometry(), direction(), trimming(), warping(), booleans(), audio(), beatDetection(), graphRules(), everyNodeSurvives(), openingScene(), saveAndLoad(), midiLearn(), decimals(), replay(), grouping(), arranging(), bigScenes(), wallpaper(), palettes(), triggers(), svg(), pathData(), importing(), importingPdf(), importingPs(), importingCdr(), copyAndCombine(), pointNodes();
  printf("%d node types. %d checks, %d failed\n", (int)nodeLibrary().size(), checks, failures);
  return failures != 0;
}
