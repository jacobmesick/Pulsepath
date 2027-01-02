#include "arrange.h"
#include "edit.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>

namespace pp {
namespace {
bool across(Arrange h) { return h == Arrange::Left || h == Arrange::Center || h == Arrange::Right || h == Arrange::SpaceAcross; }
float lo(const Rect& r, bool x) { return x ? r.min.x : r.min.y; }
float hi(const Rect& r, bool x) { return x ? r.max.x : r.max.y; }

// What each object draws on the canvas, copies included.
// A shape that went into a combination counts with its own outline in `all`; `seen` has only what shows.
std::map<int, Rect> drawn(Graph& g, std::map<int, Rect>* seen = nullptr) {
  FrameContext f;
  f.dt = 0, f.width = g.width, f.height = g.height;
  g.evaluate(f);
  std::map<int, Rect> all;
  if (auto r = g.result())
    for (auto& it : r->items)
      if (Rect q = bounds(it.path); q.valid()) all[it.source].add(q.min), all[it.source].add(q.max);
  if (seen) *seen = all;
  for (auto& p : ingredients(g))
    if (Rect q = bounds(p.item.path); q.valid()) all[p.item.source] = q;
  return all;
}
// An object's X or Y, when it can be set by hand.
Value* place(Graph& g, int id, const char* name) {
  Node* n = g.find(id);
  int i = n ? n->inputIndex(name) : -1;
  return i < 0 || g.linkInto(id, i) ? nullptr : &n->in[i];
}
}  // namespace

std::vector<Vec2> arrangeMoves(const std::vector<Rect>& b, Rect canvas, Arrange how, const ArrangeOptions& o, const Rect* key) {
  std::vector<Vec2> out(b.size());
  if (b.empty()) return out;
  const bool x = across(how);
  Rect all;
  for (auto& r : b) all.add(r.min), all.add(r.max);
  const bool spacing = how == Arrange::SpaceAcross || how == Arrange::SpaceDown;
  const Rect& in = o.toCanvas ? canvas : key && !spacing ? *key : all;
  auto set = [&](size_t i, float d) { (x ? out[i].x : out[i].y) = d; };

  if (!spacing) {
    for (size_t i = 0; i < b.size(); i++) {
      if (how == Arrange::Left || how == Arrange::Top) set(i, lo(in, x) - lo(b[i], x));
      else if (how == Arrange::Right || how == Arrange::Bottom) set(i, hi(in, x) - hi(b[i], x));
      else set(i, (lo(in, x) + hi(in, x) - lo(b[i], x) - hi(b[i], x)) / 2);
    }
    return out;
  }
  std::vector<size_t> order(b.size());
  std::iota(order.begin(), order.end(), 0);
  std::stable_sort(order.begin(), order.end(), [&](size_t p, size_t q) { return lo(b[p], x) + hi(b[p], x) < lo(b[q], x) + hi(b[q], x); });
  float filled = 0;
  for (auto& r : b) filled += hi(r, x) - lo(r, x);
  const int gaps = (int)b.size() - 1;
  float gap = o.gap, at = lo(b[order[0]], x);
  if (!o.exact) {  // the outer two stay, or go to the edges of the canvas
    at = lo(in, x);
    gap = gaps ? (hi(in, x) - lo(in, x) - filled) / gaps : 0;
    if (!gaps) at += (hi(in, x) - lo(in, x) - filled) / 2;
  } else if (o.toCanvas) {  // the whole row sits in the middle of the canvas
    at = (lo(in, x) + hi(in, x) - filled - gap * gaps) / 2;
  }
  for (size_t i : order) {
    set(i, at - lo(b[i], x));
    at += hi(b[i], x) - lo(b[i], x) + gap;
  }
  return out;
}

namespace {
// Finds out how far X and Y have to change to move objects by a distance on the canvas.
struct Measured {
  std::map<int, Rect> seen, base;
  std::map<int, Vec2> move[2];
  Measured(const Graph& g, const std::vector<std::set<int>>& units);
  bool solve(int id, Vec2 d, Vec2& change) const;
  void shift(Graph& g, int id, Vec2 d) const {
    Vec2 c;
    if (!solve(id, d, c)) return;
    if (Value* v = place(g, id, "X")) v->n += c.x;
    if (Value* v = place(g, id, "Y")) v->n += c.y;
  }
};
Measured::Measured(const Graph& g, const std::vector<std::set<int>>& units) {
  Graph rest;
  if (!rest.fromJson(g.toJson())) return;
  base = drawn(rest, &seen);

  // Effects, repeats and transforms sit between an object and the canvas, so measure what a nudge of X and of Y does.
  constexpr float kNudge = 16;
  const char* names[2] = {"X", "Y"};
  for (int k = 0; k < 2; k++) {
    std::vector<Value*> nudged;
    for (auto& u : units)
      for (int id : u)
        if (base.count(id))
          if (Value* v = place(rest, id, names[k])) v->n += kNudge, nudged.push_back(v);
    auto now = drawn(rest);
    for (Value* v : nudged) v->n -= kNudge;
    for (auto& [id, r] : now)
      if (base.count(id) && place(rest, id, names[k])) move[k][id] = (r.center() - base[id].center()) * (1 / kNudge);
  }
}
// The change of X and Y that moves an object by d on the canvas.
bool Measured::solve(int id, Vec2 d, Vec2& change) const {
  auto of = [&](int k) { auto i = move[k].find(id); return i == move[k].end() ? Vec2{} : i->second; };
  const Vec2 a = of(0), b = of(1);
  const float det = a.x * b.y - a.y * b.x, aa = dot(a, a), bb = dot(b, b);
  if (std::fabs(det) > 1e-4f) change = {(d.x * b.y - d.y * b.x) / det, (a.x * d.y - a.y * d.x) / det};
  else if (aa >= bb && aa > 1e-6f) change = {dot(a, d) / aa, 0};
  else if (bb > 1e-6f) change = {0, dot(b, d) / bb};
  else return false;
  return length(a * change.x + b * change.y - d) <= 0.01f * length(d) + 0.01f;
}
}  // namespace

Vec2 moveShapes(Graph& g, const std::set<int>& ids, std::optional<Vec2> to, Vec2 by) {
  const Measured m(g, {ids});
  if (to) {
    Rect box;
    for (int id : ids)
      if (auto r = m.seen.find(id); r != m.seen.end()) box.add(r->second.min), box.add(r->second.max);
    if (!box.valid()) return {};
    by = *to - box.center();
  }
  for (int id : ids) m.shift(g, id, by);
  return by;
}

ArrangeResult arrange(Graph& g, const std::vector<std::set<int>>& units, Arrange how, const ArrangeOptions& o) {
  ArrangeResult res;
  Measured m(g, units);
  auto &seen = m.seen, &base = m.base;

  std::vector<Rect> boxes, fixed;
  std::vector<std::vector<int>> objects;
  const Vec2 along = across(how) ? Vec2{1, 0} : Vec2{0, 1};
  for (auto& u : units) {
    Rect box;
    std::vector<int> ids;
    bool free = true;
    const bool shows = std::any_of(u.begin(), u.end(), [&](int id) { return seen.count(id); });
    for (int id : u) {
      if (!base.count(id)) continue;
      Vec2 change;
      if (const Rect& r = shows ? seen[id] : base[id]; r.valid()) box.add(r.min), box.add(r.max);
      ids.push_back(id);
      free &= m.solve(id, along, change);
    }
    if (ids.empty() || !free) {
      res.held++;
      if (!ids.empty()) fixed.push_back(box);
    }
    else boxes.push_back(box), objects.push_back(ids);
  }
  Rect canvas;
  canvas.add({0, 0}), canvas.add({g.width, g.height});
  auto moves = arrangeMoves(boxes, canvas, how, o, fixed.empty() ? nullptr : &fixed[0]);
  for (size_t i = 0; i < moves.size(); i++, res.placed++)
    for (int id : objects[i]) m.shift(g, id, moves[i]);
  return res;
}
}  // namespace pp
