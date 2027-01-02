#include "graph.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <tuple>

#include "nlohmann/json.hpp"
#ifndef __EMSCRIPTEN__
#include "workers.h"
#endif

namespace pp {
using json = nlohmann::json;

Value Value::as(Type t) const {
  if (t == type) return *this;
  if (t == Type::Color && type == Type::Number) {
    float v = clamp01(n);
    return Color{v, v, v, 1};
  }
  if (t == Type::Number && type == Type::Color) return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b;
  if (t == Type::Shape) return ShapePtr{};
  if (t == Type::Point) return std::shared_ptr<const PointMove>{};
  return 0.f;
}

int shownDecimals(float v, float range, bool fine) {
  if (range <= 50) return range > 5 ? 2 : 3;
  float size = std::fabs(v);
  int rough = size < 10 ? 2 : size < 100 ? 1 : 0, d = 0;
  bool exact = false;
  for (float scale = 1; d <= 4 && size * scale < 2e5f; d++, scale *= 10)  // beyond that a float has no digits left to check
    if ((exact = std::fabs(v * scale - std::round(v * scale)) <= 1e-6f + size * scale * 2e-7f)) break;
  if (!exact) return rough;  // a moving value rather than a typed one
  return fine ? std::max(d, rough) : d;
}

static const Shape kEmpty;
static const ShapePtr kEmptyPtr = std::make_shared<Shape>();
float Eval::num(int i) const { return node.live[i].n; }
int Eval::integer(int i) const { return (int)std::lround(std::clamp(num(i), -1e6f, 1e6f)); }
bool Eval::on(int i) const { return num(i) >= 0.5f; }
Color Eval::col(int i) const { return node.live[i].c; }
ShapePtr Eval::shapePtr(int i) const { return node.live[i].s ? node.live[i].s : kEmptyPtr; }
const Shape& Eval::shape(int i) const { return node.live[i].s ? *node.live[i].s : kEmpty; }
float& Eval::state(int i) const {
  return node.state.at(i);  // fixed size, so references stay valid
}
void Eval::out(int i, Value v) const {
  if (v.type == Type::Number && !std::isfinite(v.n)) v.n = 0;  // never let NaN spread
  node.out[i] = std::move(v);
}

int Node::inputIndex(const std::string& s) const {
  for (size_t i = 0; i < def->in.size(); i++)
    if (def->in[i].name == s) return (int)i;
  return -1;
}

static Value defaultFor(const Pin& p) {
  if (p.type == Type::Number) return p.def;
  if (p.type == Type::Color) return p.color;
  if (p.type == Type::Point) return std::shared_ptr<const PointMove>{};
  return ShapePtr{};
}

Node* Graph::add(const std::string& type, Vec2 pos) {
  const NodeDef* d = findNodeDef(type);
  if (!d) return nullptr;
  auto n = std::make_unique<Node>();
  n->id = nextId_++;
  n->def = d;
  n->pos = pos;
  for (auto& p : d->in) n->in.push_back(defaultFor(p));
  n->live = n->in;
  n->state.assign(kSpectrumBands + 8, 0.f);
  for (auto& p : d->out) n->out.push_back(defaultFor(p));
  nodes.push_back(std::move(n));
  index_.nodesOk = index_.linksOk = false;
  return nodes.back().get();
}
Node* Graph::find(int id) const {
  if (id <= 0) return nullptr;
  auto& at = nodeIndex().node;
  auto it = at.find(id);
  return it == at.end() ? nullptr : nodes[it->second].get();
}
const Graph::Index& Graph::nodeIndex() const {
  if (!index_.nodesOk || index_.node.size() != nodes.size()) {
    index_.node.clear();
    for (size_t i = 0; i < nodes.size(); i++) index_.node.emplace(nodes[i]->id, (int)i);
    index_.nodesOk = true;
  }
  return index_;
}
const Graph::Index& Graph::linkIndex() const {
  Index& x = index_;
  if (x.linksOk && x.into.size() == links.size()) return x;
  x.into.resize(links.size()), x.out.clear(), x.steps.clear(), x.sources.clear(), x.groups.clear();
  for (size_t i = 0; i < links.size(); i++) x.into[i] = (int)i, x.out.push_back({links[i].from, links[i].fromPin});
  std::sort(x.into.begin(), x.into.end(), [&](int a, int b) { return std::tie(links[a].to, links[a].toPin) < std::tie(links[b].to, links[b].toPin); });
  std::sort(x.out.begin(), x.out.end());
  auto& at = nodeIndex().node;
  std::vector<int> depth(nodes.size());  // how many nodes come before it on its longest wire
  for (Node* n : order()) {
    Index::Step s{at.at(n->id), (int)x.sources.size(), 0};
    auto l = std::lower_bound(x.into.begin(), x.into.end(), n->id, [&](int a, int id) { return links[a].to < id; });
    for (; l != x.into.end() && links[*l].to == n->id; ++l)
      if (auto src = at.find(links[*l].from); src != at.end()) x.sources.push_back({src->second, links[*l].fromPin, links[*l].toPin}), depth[s.node] = std::max(depth[s.node], depth[src->second] + 1);
    s.last = (int)x.sources.size();
    x.steps.push_back(s);
  }
  std::stable_sort(x.steps.begin(), x.steps.end(), [&](auto& a, auto& b) { return depth[a.node] < depth[b.node]; });
  for (size_t i = 0; i < x.steps.size(); i++)
    if (i + 1 == x.steps.size() || depth[x.steps[i].node] != depth[x.steps[i + 1].node]) x.groups.push_back((int)i + 1);
  x.linksOk = true;
  return x;
}
bool Graph::wired(int from, int pin) const {
  auto& out = linkIndex().out;
  return std::binary_search(out.begin(), out.end(), std::pair{from, pin});
}
Node* Graph::output() const {
  for (auto& n : nodes)
    if (n->def->type == "output") return n.get();
  return nullptr;
}
void Graph::remove(int id) {
  if (Node* n = find(id); n && n->def->type == "path")  // its points go with it
    for (Node* p : pointNodes(id))
      if (pathOf(*p) == n) remove(p->id);
  std::vector<int> touched;
  for (auto& l : links)
    if (l.from == id) touched.push_back(l.to);
  std::erase_if(links, [&](const Link& l) { return l.from == id || l.to == id; });
  std::erase_if(controls, [&](const Control& c) { return c.node == id; });
  std::erase_if(nodes, [&](auto& n) { return n->id == id; });
  index_.nodesOk = index_.linksOk = false;
  for (auto& g : groups) std::erase_if(g.shown, [&](auto& s) { return s.first == id; });
  pruneGroups();
  learning = -1;
  for (int t : touched)
    if (Node* n = find(t)) normalizeRepeats(*n);
}
const Link* Graph::linkInto(int to, int pin) const {
  auto& into = linkIndex().into;
  auto it = std::lower_bound(into.begin(), into.end(), std::pair{to, pin}, [&](int a, std::pair<int, int> b) { return std::pair{links[a].to, links[a].toPin} < b; });
  return it != into.end() && links[*it].to == to && links[*it].toPin == pin ? &links[*it] : nullptr;
}
bool Graph::canConnect(int from, int fp, int to, int tp) const {
  Node *a = find(from), *b = find(to);
  if (!a || !b || a == b || fp < 0 || tp < 0 || fp >= (int)a->out.size() || tp >= (int)b->in.size())
    return false;
  const Type ta = a->def->out[fp].type, tb = b->pin(tp).type;
  if (ta != tb && (wireOnly(ta) || wireOnly(tb))) return false;  // numbers and colors convert, the rest does not
  // Would `from` end up depending on itself?
  std::vector<int> stack{to};
  std::set<int> seen;
  while (!stack.empty()) {
    int n = stack.back();
    stack.pop_back();
    if (n == from) return false;
    if (!seen.insert(n).second) continue;
    for (auto& l : links)
      if (l.from == n) stack.push_back(l.to);
  }
  return true;
}
// Keeps exactly one free slot at the end of a growing input list.
void Graph::normalizeRepeats(Node& n) {
  index_.linksOk = false;
  if (n.def->in.empty() || !n.def->in.back().repeats) return;
  int first = (int)n.def->in.size() - 1, next = first;
  std::vector<Link*> in;
  for (auto& l : links)
    if (l.to == n.id && l.toPin >= first) in.push_back(&l);
  std::sort(in.begin(), in.end(), [](Link* a, Link* b) { return a->toPin < b->toPin; });
  for (Link* l : in) l->toPin = next++;
  n.in.resize(next + 1, defaultFor(n.def->in.back()));
  n.live.resize(next + 1, defaultFor(n.def->in.back()));
}
bool Graph::connect(int from, int fp, int to, int tp) {
  if (!canConnect(from, fp, to, tp)) return false;
  std::erase_if(links, [&](const Link& l) { return l.to == to && l.toPin == tp; });
  links.push_back({from, fp, to, tp});
  index_.linksOk = false;
  normalizeRepeats(*find(to));
  return true;
}
void Graph::disconnect(int to, int tp) {
  std::erase_if(links, [&](const Link& l) { return l.to == to && l.toPin == tp; });
  index_.linksOk = false;
  if (Node* n = find(to)) normalizeRepeats(*n);
}

// --- groups ------------------------------------------------------------------
Group* Graph::findGroup(int id) {
  for (auto& g : groups)
    if (g.id == id) return &g;
  return nullptr;
}
bool Graph::isInside(int group, int ancestor) const {
  for (size_t hops = 0; group && hops <= groups.size(); hops++) {
    if (group == ancestor) return true;
    const Group* g = findGroup(group);
    group = g ? g->parent : 0;
  }
  return false;
}
std::vector<int> Graph::members(int group) const {
  std::vector<int> out;
  for (auto& n : nodes)
    if (isInside(n->group, group)) out.push_back(n->id);
  return out;
}
int Graph::groupOf(const std::set<int>& ids) const {
  for (auto& g : groups) {  // the outermost, when one holds nothing but another
    auto m = members(g.id);
    if (m.size() != ids.size() || !std::equal(ids.begin(), ids.end(), std::set<int>(m.begin(), m.end()).begin())) continue;
    int id = g.id;
    for (const Group* p = findGroup(g.parent); p && members(p->id).size() == ids.size(); p = findGroup(p->parent)) id = p->id;
    return id;
  }
  return 0;
}
Group* Graph::groupNodes(const std::set<int>& ids) {
  std::set<int> in;
  for (int id : ids)
    if (find(id)) in.insert(id);
  if (in.empty()) return nullptr;
  auto whole = [&](int group) {  // everything in it was picked
    for (int id : members(group))
      if (!in.count(id)) return false;
    return true;
  };
  // The new group goes into the deepest group that holds all of them, and around groups picked whole.
  int parent = find(*in.begin())->group;
  auto holdsAll = [&](int g) { return std::all_of(in.begin(), in.end(), [&](int id) { return isInside(find(id)->group, g); }); };
  while (parent && (!holdsAll(parent) || whole(parent))) parent = findGroup(parent)->parent;
  Group made;
  made.id = nextId_++, made.parent = parent;
  for (auto& g : groups)
    if (g.parent == parent && !members(g.id).empty() && whole(g.id)) g.parent = made.id;
  for (int id : in) {
    Node* n = find(id);
    bool kept = false;  // already came along inside a whole group
    for (auto& g : groups) kept |= g.parent == made.id && isInside(n->group, g.id);
    if (!kept) n->group = made.id;
  }
  groups.push_back(made);
  pruneGroups();
  return findGroup(made.id);
}
void Graph::ungroup(int id) {
  Group* g = findGroup(id);
  if (!g) return;
  const int up = g->parent;
  for (auto& n : nodes)
    if (n->group == id) n->group = up;
  for (auto& k : groups)
    if (k.parent == id) k.parent = up;
  std::erase_if(groups, [&](const Group& k) { return k.id == id; });
}
void Graph::moveToGroup(const std::set<int>& ids, int group) {
  if (group && !findGroup(group)) return;
  for (int id : ids)
    if (Node* n = find(id)) n->group = group;
  pruneGroups();
}
void Graph::pruneGroups() {
  for (auto& g : groups) std::erase_if(g.shown, [&](auto& s) { Node* n = find(s.first); return !n || !isInside(n->group, g.id); });
  std::erase_if(groups, [&](const Group& g) { return members(g.id).empty(); });  // outer ones are empty too if inner ones are
}
void Graph::copyGroups(const std::map<int, int>& copies) {
  std::map<int, int> made;
  const size_t before = groups.size();
  for (size_t i = 0; i < before; i++) {
    auto m = members(groups[i].id);
    std::erase_if(m, [&](int id) { return std::any_of(copies.begin(), copies.end(), [&](auto& c) { return c.second == id; }); });
    if (m.empty() || !std::all_of(m.begin(), m.end(), [&](int id) { return copies.count(id); })) continue;
    Group g = groups[i];
    made[g.id] = nextId_;
    g.id = nextId_++;
    for (auto& s : g.shown) s.first = copies.at(s.first);
    groups.push_back(g);
  }
  for (size_t i = before; i < groups.size(); i++)
    if (auto p = made.find(groups[i].parent); p != made.end()) groups[i].parent = p->second;
  for (auto& [from, to] : copies) {
    Node *a = find(from), *b = find(to);
    if (!a || !b) continue;
    auto g = made.find(a->group);
    b->group = g == made.end() ? a->group : g->second;
  }
}

void Graph::absorb(const Graph& from, std::map<int, int>& ids, Vec2 shift) {
  const std::map<int, int> kept = ids;
  for (auto& n : from.nodes) {
    if (ids.count(n->id)) continue;
    Node* c = add(n->def->type, n->pos + shift);
    c->in = n->in, c->path = n->path, c->points = n->points, c->seen = n->seen, c->art = n->art, c->name = n->name, c->collapsed = n->collapsed;
    if (n->def->in.size() && n->def->in.back().repeats) c->in.resize(n->def->in.size());
    c->live = c->in;
    ids[n->id] = c->id;
  }
  auto wires = from.links;  // growing inputs fill up in this order
  std::sort(wires.begin(), wires.end(), [](const Link& a, const Link& b) { return std::tie(a.to, a.toPin) < std::tie(b.to, b.toPin); });
  for (auto& l : wires) {
    if (kept.count(l.to)) continue;
    Node* to = find(ids.at(l.to));
    connect(ids.at(l.from), l.fromPin, to->id, to->pin(l.toPin).repeats ? (int)to->in.size() - 1 : l.toPin);
  }
  std::map<int, int> made;
  const size_t before = groups.size();
  for (Group g : from.groups) {
    auto m = from.members(g.id);
    if (std::any_of(m.begin(), m.end(), [&](int id) { return kept.count(id); })) continue;
    const int id = nextId_++;
    made[g.id] = id, g.id = id;
    for (auto& s : g.shown) s.first = ids.at(s.first);
    groups.push_back(g);
  }
  for (size_t i = before; i < groups.size(); i++) groups[i].parent = made.count(groups[i].parent) ? made[groups[i].parent] : 0;
  for (auto& n : from.nodes)
    if (!kept.count(n->id) && made.count(n->group)) find(ids[n->id])->group = made[n->group];
}

std::vector<Node*> Graph::order() const {
  std::map<int, int> waiting;
  std::multimap<int, int> feeds;
  for (auto& n : nodes) waiting[n->id] = 0;
  for (auto& l : links) waiting[l.to]++, feeds.insert({l.from, l.to});
  std::vector<Node*> out;
  for (auto& n : nodes)
    if (!waiting[n->id]) out.push_back(n.get());
  for (size_t i = 0; i < out.size(); i++) {
    auto [a, b] = feeds.equal_range(out[i]->id);
    for (; a != b; ++a)
      if (--waiting[a->second] == 0) out.push_back(find(a->second));
  }
  return out;
}

void Graph::evaluate(const FrameContext& f) {
  auto t0 = std::chrono::steady_clock::now();
  stepControls(f.dt);
  syncPoints();
  const Index& x = linkIndex();
  auto run = [&](int at) {
    auto& step = x.steps[at];
    Node* n = nodes[step.node].get();
    for (size_t i = 0; i < n->in.size(); i++) n->live[i] = n->in[i];
    for (int i = step.first; i < step.last; i++) {
      auto& s = x.sources[i];
      n->live[s.to] = nodes[s.node]->out[s.pin].as(n->pin(s.to).type);
    }
    for (auto& v : n->live)  // nodes never have to worry about broken numbers
      v.n = std::isfinite(v.n) ? std::clamp(v.n, -1e6f, 1e6f) : 0.f;
    n->def->eval(Eval{*n, f, palette});
  };
  int from = 0;
  for (int to : x.groups) {
#ifndef __EMSCRIPTEN__
    // A node only writes to itself, so nodes that don't feed each other can run at the same time.
    if (to - from >= 48) {
      static Workers workers(std::clamp((int)std::thread::hardware_concurrency() / 2 - 1, 0, 6));
      workers.each(to - from, [&](int i) { run(from + i); });
      from = to;
      continue;
    }
#endif
    for (; from < to; from++) run(from);
  }
  // Buttons fire for a single frame.
  for (auto& n : nodes)
    for (size_t i = 0; i < n->in.size(); i++)
      if (n->pin((int)i).kind == Pin::Button) n->in[i].n = 0;
  evalMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}
ShapePtr Graph::result() const {
  Node* o = output();
  return o && o->live[0].s ? o->live[0].s : kEmptyPtr;
}
Color Graph::background() const {
  Node* o = output();
  return o ? o->live[1].c : Color{0, 0, 0, 1};
}

// --- Properties panel ----------------------------------------------------
Control* Graph::controlFor(int node, int pin) {
  for (auto& c : controls)
    if (c.node == node && c.pin == pin) return &c;
  return nullptr;
}
Control* Graph::expose(int node, int pin) {
  if (Control* c = controlFor(node, pin)) return c;
  Node* n = find(node);
  if (!n || pin < 0 || pin >= (int)n->in.size() || wireOnly(n->pin(pin).type)) return nullptr;
  Control c;
  c.node = node, c.pin = pin;
  c.label = n->title() + " " + n->pin(pin).name;
  c.min = n->pin(pin).min, c.max = n->pin(pin).max;
  if (n->pin(pin).drawn) c.min = std::round(n->in[pin].n) - 200, c.max = c.min + 400;  // around where it is
  controls.push_back(c);
  return &controls.back();
}
void Graph::unexpose(int node, int pin) {
  std::erase_if(controls, [&](const Control& c) { return c.node == node && c.pin == pin; });
  learning = -1;
}
void Graph::midiMessage(int ch, int num, float v, bool note) {
  if (learning >= 0 && learning < (int)controls.size() && (!note || v > 0)) {
    Control& c = controls[learning];
    c.midiChannel = ch, c.midiNumber = num, c.midiNote = note;
    learning = -1;
  }
  for (auto& c : controls) {
    if (c.midiNumber != num || c.midiChannel != ch || c.midiNote != note) continue;
    Node* n = find(c.node);
    if (!n) continue;
    const Pin& p = n->pin(c.pin);
    Value& slot = n->in[c.pin];
    if (p.type == Type::Color) {  // a knob on a color turns its hue
      float h, s, val;
      toHsv(slot.c, h, s, val);
      slot.c = hsv(v * 0.999f, std::max(s, 0.05f), std::max(val, 0.05f), slot.c.a);
      continue;
    }
    bool press = note && v > 0;
    if (p.kind == Pin::Button) {
      if (press || (!note && v >= 0.5f)) slot.n = 1;
    } else if (p.kind == Pin::Toggle) {
      if (note) { if (press) slot.n = slot.n >= 0.5f ? 0.f : 1.f; }
      else slot.n = v >= 0.5f;
    } else if (p.kind == Pin::Choice || p.kind == Pin::Int) {
      if (!note || press) slot.n = std::round(lerp(c.min, c.max, v));
    } else {
      c.target = lerp(c.min, c.max, v);
      c.gliding = true;
    }
  }
}
void Graph::stepControls(float dt) {
  for (auto& c : controls) {
    if (!c.gliding) continue;
    Node* n = find(c.node);
    if (!n) continue;
    float& v = n->in[c.pin].n;
    float k = c.glide > 0.001f ? 1 - std::exp(-dt / c.glide) : 1;
    v += (c.target - v) * k;
    if (std::fabs(c.target - v) <= 1e-4f * std::max(1e-3f, std::fabs(c.max - c.min))) v = c.target, c.gliding = false;
  }
}

// --- files -----------------------------------------------------------------
static json colorJson(Color c) { return json::array({c.r, c.g, c.b, c.a}); }
std::string Graph::toJson(bool withArt) const {
  json j;
  j["app"] = "Pulsepath";
  j["version"] = 1;
  j["canvas"] = {width, height};
  j["bpm"] = bpm;
  j["palette"] = json::array();
  for (Color c : palette) j["palette"].push_back(colorJson(c));
  j["nodes"] = json::array();
  for (auto& n : nodes) {
    json k{{"id", n->id}, {"type", n->def->type}, {"pos", {n->pos.x, n->pos.y}}};
    if (!n->name.empty()) k["name"] = n->name;
    if (n->collapsed) k["collapsed"] = true;
    if (n->group) k["group"] = n->group;
    json v = json::object();
    for (size_t i = 0; i < n->def->in.size(); i++) {
      const Pin& p = n->def->in[i];
      if (p.type == Type::Number && p.kind != Pin::Button) v[p.name] = n->in[i].n;
      if (p.type == Type::Color) v[p.name] = colorJson(n->in[i].c);
    }
    k["values"] = v;
    if (!n->path.empty()) {
      json pj = json::array();
      for (auto& c : n->path) {
        json a = json::array();
        for (auto& q : c.pts) {
          a.push_back({q.p.x, q.p.y, q.in.x, q.in.y, q.out.x, q.out.y});
          if (q.id) a.back().push_back(q.id);
        }
        pj.push_back({{"closed", c.closed}, {"anchors", a}});
      }
      k["path"] = pj;
    }
    if (!n->points.empty()) k["points"] = n->points;
    if (n->art) {
      k["art"] = n->art->id;
      if (withArt && !j["art"].contains(n->art->id)) j["art"][n->art->id] = json::parse(writeArtwork(*n->art));
    }
    j["nodes"].push_back(k);
  }
  j["wires"] = json::array();
  auto sorted = links;  // growing inputs are reloaded in this order
  std::sort(sorted.begin(), sorted.end(), [](const Link& a, const Link& b) {
    return a.to != b.to ? a.to < b.to : a.toPin < b.toPin;
  });
  for (auto& l : sorted) {
    Node *a = find(l.from), *b = find(l.to);
    json w{{"from", l.from}, {"out", a->def->out[l.fromPin].name}, {"to", l.to}, {"in", b->pin(l.toPin).name}};
    if (b->pin(l.toPin).repeats) w["slot"] = l.toPin - (int)b->def->in.size() + 1;
    j["wires"].push_back(w);
  }
  if (!groups.empty()) j["groups"] = json::array();
  for (auto& g : groups) {
    json k{{"id", g.id}, {"name", g.name}, {"open", g.open}, {"tint", g.tint}};
    if (g.parent) k["parent"] = g.parent;
    for (auto [n, p] : g.shown) k["shown"].push_back({{"node", n}, {"in", find(n)->pin(p).name}});
    j["groups"].push_back(k);
  }
  j["panel"] = json::array();
  for (auto& c : controls) {
    Node* n = find(c.node);
    j["panel"].push_back({{"node", c.node}, {"in", n->pin(c.pin).name}, {"label", c.label},
                          {"min", c.min}, {"max", c.max}, {"glide", c.glide},
                          {"midi", {{"channel", c.midiChannel}, {"number", c.midiNumber}, {"note", c.midiNote}}}});
  }
  return j.dump(1);
}

bool Graph::fromJson(const std::string& text, std::string* error) {
  try {
    json j = json::parse(text);
    if (j.value("app", "") != "Pulsepath") throw std::runtime_error("This is not a Pulsepath scene.");
    Graph g;
    g.width = std::clamp(j.at("canvas").at(0).get<float>(), 16.f, 8192.f);
    g.height = std::clamp(j.at("canvas").at(1).get<float>(), 16.f, 8192.f);
    g.bpm = std::clamp(j.value("bpm", 120.f), 20.f, 400.f);
    if (j.contains("palette")) {  // scenes from before 0.3 have none and get the standard one
      g.palette.clear();
      for (auto& c : j["palette"])
        if (g.palette.size() < kMaxPalette) g.palette.push_back({c.at(0), c.at(1), c.at(2), c.at(3)});
    }
    std::map<std::string, ArtPtr> art;
    if (j.contains("art"))
      for (auto& [id, a] : j["art"].items()) art[id] = keepArtwork(readArtwork(a.dump()));
    int maxId = 0;
    for (auto& k : j.at("nodes")) {
      Node* n = g.add(k.at("type").get<std::string>(), {k.at("pos").at(0), k.at("pos").at(1)});
      if (!n) continue;  // made by a newer version: skip it, keep the rest
      n->id = k.at("id");
      g.index_.nodesOk = false;
      maxId = std::max(maxId, n->id);
      n->name = k.value("name", "");
      n->collapsed = k.value("collapsed", false);
      n->group = k.value("group", 0);
      for (auto& [key, v] : k.at("values").items()) {
        int i = n->inputIndex(key);
        if (i < 0) continue;
        if (v.is_array()) n->in[i] = Value(Color{v.at(0), v.at(1), v.at(2), v.at(3)});
        else n->in[i].n = v.get<float>();
      }
      if (k.contains("path"))
        for (auto& c : k["path"]) {
          Contour o;
          o.closed = c.at("closed");
          for (auto& q : c.at("anchors"))
            o.pts.push_back({{q.at(0), q.at(1)}, {q.at(2), q.at(3)}, {q.at(4), q.at(5)}, q.size() > 6 ? q.at(6).get<int>() : 0});
          n->path.push_back(o);
        }
      if (k.contains("points") && n->def->category == "Points") n->points = k["points"].get<std::vector<int>>();
      if (k.contains("art")) {
        const std::string id = k["art"];
        n->art = art.count(id) ? art[id] : findArtwork(id);
      }
      // Keep running state (LFO phase, smoothing) across undo.
      if (Node* old = find(n->id); old && old->def == n->def) n->state = old->state;
    }
    for (auto& k : j.value("groups", json::array())) {
      Group q;
      q.id = k.at("id"), q.parent = k.value("parent", 0);
      q.name = k.value("name", q.name), q.open = k.value("open", false), q.tint = k.value("tint", 0);
      for (auto& s : k.value("shown", json::array()))
        if (Node* n = g.find(s.at("node")))
          if (int i = n->inputIndex(s.at("in")); i >= 0) q.shown.push_back({n->id, i});
      maxId = std::max(maxId, q.id);
      g.groups.push_back(q);
    }
    for (auto& n : g.nodes)
      if (!g.findGroup(n->group)) n->group = 0;
    for (auto& q : g.groups) {  // never trust a file: no missing parents, no circles
      int up = q.parent;
      for (size_t hops = 0; up && up != q.id && hops <= g.groups.size(); hops++) up = g.findGroup(up) ? g.findGroup(up)->parent : 0;
      if (up || !g.findGroup(q.parent)) q.parent = 0;
    }
    g.pruneGroups();
    g.nextId_ = maxId + 1;
    for (auto& w : j.at("wires")) {
      Node *a = g.find(w.at("from")), *b = g.find(w.at("to"));
      if (!a || !b) continue;
      int fp = -1, tp = b->inputIndex(w.at("in"));
      for (size_t i = 0; i < a->def->out.size(); i++)
        if (a->def->out[i].name == w.at("out").get<std::string>()) fp = (int)i;
      if (tp >= 0 && b->pin(tp).repeats) tp = (int)b->in.size() - 1;  // stored in order
      g.connect(a->id, fp, b->id, tp);
    }
    for (auto& n : g.nodes) g.meetPoint(*n);
    for (auto& c : j.value("panel", json::array())) {
      Node* n = g.find(c.at("node"));
      if (!n) continue;
      Control* k = g.expose(n->id, n->inputIndex(c.at("in")));
      if (!k) continue;
      k->label = c.value("label", k->label);
      k->min = c.value("min", k->min), k->max = c.value("max", k->max);
      k->glide = c.value("glide", k->glide);
      if (c.contains("midi")) {
        k->midiChannel = c["midi"].value("channel", -1);
        k->midiNumber = c["midi"].value("number", -1);
        k->midiNote = c["midi"].value("note", false);
      }
    }
    *this = std::move(g);
    return true;
  } catch (const std::exception& e) {
    if (error) *error = e.what();
    return false;
  }
}

// --- building blocks the canvas tools use -------------------------------------
int pictureLayers(Graph& g) {
  Node* out = g.output();
  if (!out) out = g.add("output", {900, 120});
  int outId = out->id;
  int layersId = 0;
  if (auto* l = g.linkInto(outId, 0)) {
    Node* up = g.find(l->from);
    if (up->def->type == "layers") layersId = up->id;
    else {  // something else feeds the output: put a Layers node in between
      Link old = *l;
      layersId = g.add("layers", out->pos - Vec2{230, 0})->id;
      g.connect(old.from, old.fromPin, layersId, 0);
      g.connect(layersId, 0, outId, 0);
    }
  } else {
    layersId = g.add("layers", out->pos - Vec2{230, 0})->id;
    g.connect(layersId, 0, outId, 0);
  }
  return layersId;
}
static Node* place(Graph& g, const std::string& type, bool styled, Color fill, Color stroke, float sw) {
  const int layersId = pictureLayers(g);
  Node* layers = g.find(layersId);
  int slot = (int)layers->in.size() - 1;
  // Below everything already in the graph, so new nodes never overlap.
  float y = layers->pos.y;
  if (slot > 0)
    for (auto& n : g.nodes) y = std::max(y, n->pos.y + 40 + 26.f * (n->in.size() + n->out.size()));
  Vec2 base{layers->pos.x, y};
  if (!styled) {
    const int id = g.add(type, base - Vec2{250, 0})->id;
    g.find(id)->group = g.find(layersId)->group;
    g.connect(id, 0, layersId, slot);
    return g.find(id);
  }
  Node* style = g.add("style", base - Vec2{250, 0});
  style->in[1].c = fill, style->in[2].c = stroke, style->in[3].n = sw;
  int styleId = style->id;
  int shapeId = g.add(type, base - Vec2{500, 0})->id;
  for (int id : {styleId, shapeId}) g.find(id)->group = g.find(layersId)->group;
  g.connect(shapeId, 0, styleId, 0);
  g.connect(styleId, 0, layersId, slot);
  return g.find(shapeId);
}

Node* placeObject(Graph& g, const std::string& type, Color fill, Color stroke, float sw) {
  if (fill.a <= 0 && stroke.a <= 0) stroke = {1, 1, 1, 1};  // never place something invisible
  return place(g, type, true, fill, stroke, sw);
}
Node* placeObject(Graph& g, const std::string& type) { return place(g, type, false, {}, {}, 0); }

static ColorTarget ownColors(const Node& n) {
  ColorTarget t{n.id};
  if (n.def->type == "import" && !(n.art && n.art->hasBare())) return t;  // its one color would change nothing
  for (int i = 0; i < (int)n.def->in.size(); i++)
    if (n.def->in[i].type == Type::Color) (t.fill < 0 ? t.fill : t.outline) = i;
  return t;
}
ColorTarget colorTarget(const Graph& g, int id) {
  Node* start = g.find(id);
  if (!start) return {};
  if (ColorTarget own = ownColors(*start); own.fill >= 0) return own;
  // Towards the picture first, then back towards the source. Never past a Layers node,
  // because what lies beyond it belongs to other shapes too.
  for (bool down : {true, false}) {
    std::vector<int> queue{id};
    for (size_t i = 0; i < queue.size(); i++) {
      if (g.find(queue[i])->def->type == "layers") continue;
      for (auto& l : g.links) {
        if ((down ? l.from : l.to) != queue[i]) continue;
        Node* n = g.find(down ? l.to : l.from);
        if (g.find(l.to)->pin(l.toPin).type != Type::Shape || n->def->type == "output") continue;
        if (std::find(queue.begin(), queue.end(), n->id) != queue.end()) continue;
        if (ColorTarget t = ownColors(*n); t.fill >= 0) return t;
        queue.push_back(n->id);
      }
    }
  }
  return {};
}

}  // namespace pp
