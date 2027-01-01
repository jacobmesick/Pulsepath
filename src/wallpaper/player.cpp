// The node engine as it runs inside a wallpaper: the same src/core, built for the browser.
// Each frame it fills a list of numbers that player.js draws.
#include <emscripten/emscripten.h>

#include <algorithm>

#include "core/audio_analysis.h"
#include "core/graph.h"

using namespace pp;
static Graph graph;
static FrameContext frame;
static AudioAnalyzer analyzer;
static float heard[128], bands[kSpectrumBands];
static std::vector<float> list;

static void put(Color c) { list.insert(list.end(), {clamp01(c.r), clamp01(c.g), clamp01(c.b), clamp01(c.a)}); }
static void put(const Paint& p, const Rect& r) {
  GradientLine l = p.kind == Paint::Linear || p.kind == Paint::Radial ? gradientLine(p, r) : GradientLine{};
  list.insert(list.end(), {(float)p.kind, l.from.x, l.from.y, l.to.x, l.to.y});
  list.insert(list.end(), {(float)p.stretched(), p.place.a, p.place.b, p.place.c, p.place.d, p.place.e, p.place.f});
  if (p.kind == Paint::None) return list.push_back(0);
  if (p.stops) {
    list.push_back((float)p.stops->list.size());
    for (auto& s : p.stops->list) list.push_back(clamp01(s.at)), put(s.color);
  } else if (p.kind == Paint::Solid) list.insert(list.end(), {1, 0}), put(p.a);
  else list.insert(list.end(), {2, 0}), put(p.a), list.push_back(1), put(p.b);
}

extern "C" {
EMSCRIPTEN_KEEPALIVE int pp_load(const char* json) {
  frame = {};
  return graph.fromJson(json);
}
EMSCRIPTEN_KEEPALIVE float* pp_audio() { return heard; }  // 64 left then 64 right, low to high
EMSCRIPTEN_KEEPALIVE void pp_reaction(float amount) { analyzer.gain = amount; }
EMSCRIPTEN_KEEPALIVE void pp_number(int node, int pin, float v) {
  if (Node* n = graph.find(node); n && pin >= 0 && pin < (int)n->in.size()) n->in[pin].n = v;
}
EMSCRIPTEN_KEEPALIVE void pp_color(int node, int pin, float r, float g, float b) {
  if (Node* n = graph.find(node); n && pin >= 0 && pin < (int)n->in.size()) n->in[pin].c = {r, g, b, n->in[pin].c.a};
}
// Stands in for a MIDI controller, which cannot reach a wallpaper.
EMSCRIPTEN_KEEPALIVE void pp_midi(int channel, int number, int note, float v) {
  if (channel >= 0 && channel < 16 && number >= 0 && number < 128) (note ? frame.midi.note : frame.midi.cc)[channel][number] = v;
}
// Header: length, width, height, background. Then each item.
EMSCRIPTEN_KEEPALIVE float* pp_frame(float dt) {
  frame.dt = dt, frame.time += dt;
  frame.bpm = graph.bpm, frame.beats += dt * graph.bpm / 60;
  frame.width = graph.width, frame.height = graph.height;
  // The sound arrives about 30 times a second; glide to it so that faster pictures don't step.
  const float k = std::min(1.f, dt / 0.03f);
  for (int i = 0; i < kSpectrumBands; i++) bands[i] += (std::max(heard[i], heard[i + 64]) - bands[i]) * k;
  frame.audio = analyzer.processBands(bands, dt);
  graph.evaluate(frame);

  list.assign(3, 0);
  list[1] = graph.width, list[2] = graph.height;
  put(graph.background());
  auto shape = graph.result();
  for (auto& it : shape->items) {
    const bool fill = it.fill.kind != Paint::None, stroke = it.stroke.kind != Paint::None && it.strokeWidth > 0;
    if (it.opacity <= 0.001f || it.path.empty() || (!fill && !stroke)) continue;
    const Rect r = bounds(it.path);
    if (!r.valid() || !std::isfinite(r.min.x + r.min.y + r.max.x + r.max.y)) continue;
    list.insert(list.end(), {(float)it.blend, it.opacity, it.glow, it.glowStrength, stroke ? it.strokeWidth : 0, (float)it.cap, (float)it.join});
    put(it.fill, r), put(it.stroke, r);
    list.insert(list.end(), {r.min.x, r.min.y, r.max.x, r.max.y});
    const size_t count = list.size();
    list.push_back(0);
    for (auto& c : it.path) {
      if (c.pts.size() < 2) continue;
      list[count]++;
      list.insert(list.end(), {(float)c.segments(), (float)c.closed, c.pts[0].p.x, c.pts[0].p.y});
      for (int i = 0; i < c.segments(); i++) {
        Vec2 q[4];
        segment(c, i, q);
        list.insert(list.end(), {q[1].x, q[1].y, q[2].x, q[2].y, q[3].x, q[3].y});
      }
    }
  }
  list[0] = (float)list.size();
  return list.data();
}
}
