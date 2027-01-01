// Points of a drawn path as nodes of their own. Each point gets a number that stays with it, so its
// node still means the same point after others are added or deleted.
#include <algorithm>

#include "graph.h"

namespace pp {
static bool sameValue(float a, float b) { return std::fabs(a - b) <= 1e-4f * std::max(1.f, std::fabs(a)); }
static bool oneLine(Vec2 in, Vec2 out) { return length(in) > 1e-3f && length(out) > 1e-3f && dot(normalize(in), normalize(out)) < -0.995f; }
static Anchor* byId(Path& p, int id) {
  for (auto& c : p)
    for (auto& a : c.pts)
      if (a.id == id) return &a;
  return nullptr;
}
static std::array<float*, 6> parts(Anchor& a) { return {&a.p.x, &a.p.y, &a.in.x, &a.in.y, &a.out.x, &a.out.y}; }
static int pinFor(int part) { return part < 2 ? part : part + 2; }  // Move X and Move Y sit in between
static bool curved(const Node& n) { return n.def->type == "curvepoint"; }

bool movePoints(Path& path, const PointMove& m) {
  std::vector<Anchor*> at;
  for (int id : m.points)
    if (Anchor* a = byId(path, id)) at.push_back(a);
  if (at.empty()) return false;
  Vec2 mid;
  for (Anchor* a : at) mid = mid + a->p;
  mid = mid * (1.f / at.size());
  const Mat turn = Mat::rotate(m.turn * kPi / 180) * Mat::scaling(m.scale, m.scale);
  for (Anchor* a : at) {
    if (at.size() > 1) a->p = mid + turn.applyVector(a->p - mid);
    a->in = turn.applyVector(a->in), a->out = turn.applyVector(a->out);
    a->p = a->p + m.add;
    const bool in = length(m.in) > 1e-4f, out = length(m.out) > 1e-4f;
    a->in = a->in + m.in, a->out = a->out + m.out;
    if (m.smooth && in != out) {  // the handle that isn't driven stays in line with the one that is
      Vec2 &led = in ? a->out : a->in, by = in ? a->in : a->out;
      if (length(by) > 1e-3f) led = normalize(by) * -length(led);
    }
  }
  return true;
}

// Which path a Point node belongs to: the one its wire goes to.
Node* Graph::pathOf(const Node& point) const {
  for (auto& l : links)
    if (l.from == point.id)
      if (Node* n = find(l.to); n && n->def->type == "path") return n;
  return nullptr;
}
std::vector<Node*> Graph::pointNodes(int path, int anchor) const {
  std::vector<Node*> out;
  for (auto& l : links)
    if (l.to == path)
      if (Node* n = find(l.from); n && !n->points.empty() && (!anchor || std::count(n->points.begin(), n->points.end(), anchor))) out.push_back(n);
  return out;
}

// The drawn point and the numbers on its node are the same thing, so whichever was changed since the
// last look is copied to the other.
void Graph::syncPoints() {
  for (auto& n : nodes) {
    if (n->points.size() != 1 || n->def->category != "Points" || n->def->type == "points") continue;
    Node* path = pathOf(*n);
    Anchor* a = path ? byId(path->path, n->points[0]) : nullptr;
    if (!a) continue;
    if (!curved(*n) && length(a->in) + length(a->out) > 1e-3f) {  // it has become a curve: offer the handles too
      n->def = findNodeDef("curvepoint");
      for (size_t i = n->in.size(); i < n->def->in.size(); i++) n->in.push_back(n->def->in[i].def), n->live.push_back(n->in.back());
      n->in.back().n = oneLine(a->in, a->out);
      index_.linksOk = false;
    }
    auto at = parts(*a);
    const int count = curved(*n) ? 6 : 2;
    bool typed[6] = {};
    for (int i = 0; i < count; i++) {
      float& set = n->in[pinFor(i)].n;
      if (!std::isfinite(set)) set = *at[i];
      if (!sameValue(*at[i], n->seen[i])) set = *at[i];
      else if (!sameValue(set, n->seen[i])) *at[i] = set, typed[i] = true;
    }
    const bool in = typed[2] || typed[3], out = typed[4] || typed[5];
    if (count == 6 && in != out && n->in.back().n >= 0.5f) {
      Vec2 &led = in ? a->out : a->in, by = in ? a->in : a->out;
      if (length(by) > 1e-3f && length(led) > 1e-3f) led = normalize(by) * -length(led);
      for (int i = 2; i < 6; i++) n->in[pinFor(i)].n = *at[i];
    }
    for (int i = 0; i < 6; i++) n->seen[i] = *at[i];
  }
}
void Graph::meetPoint(Node& n) {  // starts out agreeing with the drawing
  Node* path = pathOf(n);
  Anchor* a = path && n.points.size() == 1 ? byId(path->path, n.points[0]) : nullptr;
  if (!a) return;
  auto at = parts(*a);
  for (int i = 0; i < 6; i++) n.seen[i] = *at[i];
}

std::vector<int> Graph::addPointNodes(int pathId, const std::set<std::pair<int, int>>& anchors, bool together) {
  std::vector<int> made;
  Node* path = find(pathId);
  if (!path || path->def->type != "path") return made;
  int next = 1;
  for (auto& c : path->path)
    for (auto& a : c.pts) next = std::max(next, a.id + 1);
  std::vector<std::pair<int, std::string>> ids;  // with the number a person would count to
  int count = 0;
  for (int c = 0; c < (int)path->path.size(); c++)
    for (int i = 0; i < (int)path->path[c].pts.size(); i++) {
      count++;
      if (!anchors.count({c, i})) continue;
      Anchor& a = path->path[c].pts[i];
      if (!a.id) a.id = next++;
      if (!together && std::any_of(nodes.begin(), nodes.end(), [&](auto& n) { return n->points == std::vector<int>{a.id} && pathOf(*n) == path; })) continue;  // it has one
      ids.push_back({a.id, std::to_string(count)});
    }
  if (ids.empty()) return made;
  // In a column left of the path, under what is there already.
  const Vec2 base = path->pos - Vec2{250, 0};
  float y = base.y;
  for (auto& n : nodes)
    if (std::fabs(n->pos.x - base.x) < 200) y = std::max(y, n->pos.y + 40 + 26.f * (n->collapsed ? 2 : n->in.size() + n->out.size()));
  const int group = path->group;
  auto place = [&](const char* type, const std::string& name) {
    Node* n = add(type, {base.x, y});
    n->name = name, n->group = group;
    y += 40 + 26.f * (n->in.size() + n->out.size());
    made.push_back(n->id);
    return n;
  };
  if (together) {
    Node* n = place("points", ids.size() == 1 ? "Point " + ids[0].second : std::to_string(ids.size()) + " points");
    for (auto& i : ids) n->points.push_back(i.first);
    connect(n->id, 0, pathId, (int)find(pathId)->in.size() - 1);
    return made;
  }
  for (auto& [id, number] : ids) {
    Anchor a = *byId(find(pathId)->path, id);
    const bool handles = length(a.in) + length(a.out) > 1e-3f;
    Node* n = place(handles ? "curvepoint" : "point", "Point " + number);
    n->points = {id};
    auto at = parts(a);
    for (int i = 0; i < (handles ? 6 : 2); i++) n->in[pinFor(i)].n = *at[i];
    if (handles) n->in.back().n = oneLine(a.in, a.out);
    connect(n->id, 0, pathId, (int)find(pathId)->in.size() - 1);
    meetPoint(*find(made.back()));
  }
  return made;
}

int Graph::forgetLostPoints() {
  std::vector<int> gone;
  for (auto& n : nodes) {
    if (n->points.empty()) continue;
    Node* path = pathOf(*n);
    if (!path) continue;  // unplugged by hand, so it may be plugged in again
    std::erase_if(n->points, [&](int id) { return !byId(path->path, id); });
    if (n->points.empty()) gone.push_back(n->id);
  }
  for (int id : gone) remove(id);
  return (int)gone.size();
}
}  // namespace pp
