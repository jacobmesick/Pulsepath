#include "edit.h"

#include <algorithm>
#include <map>
#include <numeric>

#include "nlohmann/json.hpp"

namespace pp {
using json = nlohmann::json;

static bool isType(const Node* n, const char* t) { return n && n->def->type == t; }
static bool givesShape(const Node& n, int pin = 0) { return pin < (int)n.def->out.size() && n.def->out[pin].type == Type::Shape; }

std::set<int> withHelpers(const Graph& g, std::set<int> ids) {
  for (bool grew = true; grew;) {
    grew = false;
    struct Wires { bool uses = false, others = false, fed = false, foreign = false; };
    std::unordered_map<int, Wires> wires;
    for (auto& l : g.links) {
      wires[l.from].uses = true;
      if (!ids.count(l.to)) wires[l.from].others = true;
      if (g.find(l.to)->pin(l.toPin).type == Type::Shape) (ids.count(l.from) ? wires[l.to].fed : wires[l.to].foreign) = true;
    }
    for (auto& n : g.nodes) {
      if (ids.count(n->id) || isType(n.get(), "layers") || isType(n.get(), "output")) continue;
      const Wires& w = wires[n->id];
      if ((w.uses && !w.others) || (w.fed && !w.foreign)) ids.insert(n->id), grew = true;
    }
  }
  return ids;
}

// --- copy and paste ------------------------------------------------------------
std::string copyNodes(const Graph& g, const std::set<int>& ids, bool whole, const std::string& scene) {
  std::set<int> own, all;
  for (int id : ids)
    if (Node* n = g.find(id); n && !isType(n, "output")) own.insert(id);
  if (whole) own = withHelpers(g, own);
  for (int id : std::set<int>(own))
    if (isType(g.find(id), "path"))
      for (Node* p : g.pointNodes(id)) own.insert(p->id);
  std::erase_if(own, [&](int id) { Node* n = g.find(id); return !n->points.empty() && (!g.pathOf(*n) || !own.count(g.pathOf(*n)->id)); });
  if (own.empty()) return "";
  all = own;
  if (whole)
    for (bool grew = true; grew;) {  // whatever drives them, however far back
      grew = false;
      for (auto& l : g.links)
        if (all.count(l.to) && all.insert(l.from).second) grew = true;
    }

  json clip{{"scene", scene}, {"whole", whole}, {"own", own}, {"picked", json::array()}, {"outside", json::array()}, {"shown", json::array()}};
  for (int id : ids)
    if (own.count(id)) clip["picked"].push_back(id);
  std::vector<std::pair<int, std::pair<int, int>>> shown;
  for (auto& l : g.links) {
    Node *a = g.find(l.from), *b = g.find(l.to);
    if (!all.count(l.from) && all.count(l.to)) clip["outside"].push_back({l.from, a->def->type, l.fromPin, l.to, l.toPin});
    if (own.count(l.from) && !all.count(l.to) && givesShape(*a, l.fromPin) && (whole || isType(b, "layers"))) shown.push_back({isType(b, "layers") ? l.toPin : 1 << 20, {l.from, l.fromPin}});
  }
  std::sort(shown.begin(), shown.end());
  std::set<std::pair<int, int>> once;
  for (auto& [slot, pin] : shown)
    if (once.insert(pin).second) clip["shown"].push_back({pin.first, pin.second});

  Graph small;
  if (!small.fromJson(g.toJson())) return "";
  for (auto& n : g.nodes)
    if (!all.count(n->id)) small.remove(n->id);
  small.controls.clear();
  json j = json::parse(small.toJson(true));
  j["copied"] = clip;
  return j.dump();
}
bool isCopy(const std::string& text) { return text.size() > 2 && text[0] == '{' && text.find("\"copied\"") != std::string::npos && text.find("\"Pulsepath\"") != std::string::npos; }

Pasted pasteNodes(Graph& g, const std::string& text, const std::string& scene, std::optional<Vec2> at, float beside) {
  Pasted out;
  Graph from;
  if (!isCopy(text) || !from.fromJson(text)) return out;
  try {
    const json clip = json::parse(text).at("copied");
    const bool same = clip.at("scene") == scene;
    out.whole = clip.at("whole");
    const std::set<int> own = clip.at("own").get<std::set<int>>();
    std::map<int, int> to;
    if (same)
      for (auto& n : from.nodes)
        if (Node* here = g.find(n->id); here && here->def == n->def && !own.count(n->id)) to[n->id] = n->id;
    const std::map<int, int> kept = to;
    const int layers = clip.at("shown").empty() ? 0 : pictureLayers(g);
    float low = 0;
    for (auto& n : g.nodes) low = std::max(low, n->pos.y + 40 + 26.f * (n->in.size() + n->out.size()));
    Rect box;
    for (auto& n : from.nodes)
      if (!kept.count(n->id)) box.add(n->pos);
    const float right = out.whole && layers ? std::min(0.f, g.find(layers)->pos.x - 240 - box.max.x) : 0;  // the picture comes after them
    const Vec2 shift = at ? *at - box.min : out.whole ? Vec2{right, low + 20 - box.min.y} : Vec2{beside, beside};
    g.absorb(from, to, shift);
    for (auto& [a, b] : to)
      if (!kept.count(a)) out.nodes.insert(b);
    for (int id : clip.at("picked"))
      if (to.count(id)) out.picked.insert(to[id]);
    if (same)
      for (auto& l : clip.at("outside")) {
        const int src = l.at(0), dst = l.at(3);
        Node *a = g.find(src), *b = to.count(dst) ? g.find(to[dst]) : nullptr;
        if (!a || !b || a->def->type != l.at(1).get<std::string>()) continue;
        const int pin = l.at(4);
        g.connect(src, l.at(2), b->id, pin >= 0 && b->pin(pin).repeats ? (int)b->in.size() - 1 : pin);
      }
    for (auto& s : clip.at("shown")) {
      if (!to.count(s.at(0))) continue;
      g.connect(to[s.at(0)], s.at(1), layers, (int)g.find(layers)->in.size() - 1);
    }
  } catch (const std::exception&) {  // not ours after all: what was added so far stays valid
  }
  return out;
}

// --- combining -------------------------------------------------------------------
static ShapePtr entering(const Graph& g, const Node& n, int pin) {
  const Link* l = g.linkInto(n.id, pin);
  Node* a = l ? g.find(l->from) : nullptr;
  return a && l->fromPin < (int)a->out.size() ? a->out[l->fromPin].s : nullptr;
}
std::vector<Ingredient> ingredients(const Graph& g) {
  std::vector<Ingredient> out;
  std::vector<Node*> mixers;
  for (auto& n : g.nodes)
    if (isType(n.get(), "boolean") && n->out[0].s && !n->out[0].s->items.empty()) mixers.push_back(n.get());
  if (mixers.empty()) return out;
  std::map<int, int> up;  // union-find over the shapes
  auto root = [&](int i) { while (up.count(i) && up[i] != i) i = up[i]; return i; };
  std::map<int, Mat> placed;
  for (auto& it : g.result()->items) placed.insert({it.source, it.toCanvas});
  std::set<int> done, known;
  for (bool grew = true; grew;) {  // from the picture backwards, through combinations of combinations
    grew = false;
    for (Node* m : mixers) {
      const Item& made = m->out[0].s->items[0];
      if (done.count(m->id) || !placed.count(made.source) || !made.toCanvas.invertible()) continue;
      // A mixer whose result is used by another one has to wait for that one.
      bool waits = false;
      for (auto& l : g.links) {
        Node* k = l.from == m->id ? g.find(l.to) : nullptr;
        waits |= isType(k, "boolean") && !done.count(k->id) && std::find(mixers.begin(), mixers.end(), k) != mixers.end() && placed.count(k->out[0].s->items[0].source);
      }
      if (waits) continue;
      done.insert(m->id), grew = true;
      const Mat down = placed[made.source] * made.toCanvas.inverse();
      for (int pin : {0, 1})
        if (auto s = entering(g, *m, pin))
          for (auto& it : s->items) {
            placed.insert({it.source, down * it.toCanvas});
            const int a = root(it.source), b = root(made.source);
            up[std::max(a, b)] = std::min(a, b), up.insert({std::min(a, b), std::min(a, b)});
            bool deeper = false;  // itself a combination: its own parts are added instead
            for (Node* k : mixers) deeper |= k != m && entering(g, *m, pin) == k->out[0].s;
            if (deeper || !known.insert(it.source).second) continue;
            out.push_back({it, 0});
            transform(out.back().item, down);
          }
    }
  }
  for (auto& p : out) p.set = root(p.item.source);
  return out;
}

static std::set<int> mixersIn(const Graph& g, const std::set<int>& ids) {
  std::set<int> out;
  for (int id : ids)
    if (isType(g.find(id), "boolean")) out.insert(id);
  return out;
}
static std::vector<int> tops(const Graph& g, const std::set<int>& all) {
  std::vector<int> top;
  std::set<int> goesOn;
  for (auto& l : g.links)
    if (all.count(l.from) && all.count(l.to) && g.find(l.to)->pin(l.toPin).type == Type::Shape) goesOn.insert(l.from);
  for (int id : all) {
    Node* n = g.find(id);
    if (!n || !givesShape(*n) || isType(n, "layers") || isType(n, "output")) continue;
    if (!goesOn.count(id)) top.push_back(id);
  }
  // Back to front as drawn, then the ones that don't show, from top to bottom among the nodes.
  std::map<int, int> order;
  const ShapePtr r = g.result();
  for (int i = 0; r && i < (int)r->items.size(); i++) order[r->items[i].source] = i;
  for (auto& p : ingredients(g))
    if (int set = p.set; order.count(set)) order.insert({p.item.source, order[set]});
  auto key = [&](int id) {
    int best = -1;
    if (auto s = g.find(id)->out[0].s)
      for (auto& it : s->items)
        if (auto o = order.find(it.source); o != order.end()) best = std::max(best, o->second);
    return std::pair{best < 0 ? 1 << 30 : best, g.find(id)->pos.y};
  };
  std::stable_sort(top.begin(), top.end(), [&](int a, int b) { return key(a) < key(b); });
  return top;
}
static std::set<int> mixable(const Graph& g, std::set<int> ids) {  // selecting every node takes in what comes after the shapes
  std::erase_if(ids, [&](int id) { Node* n = g.find(id); return !n || isType(n, "layers") || isType(n, "output"); });
  return withHelpers(g, ids);
}
std::vector<int> combinable(const Graph& g, const std::set<int>& ids) {
  const auto all = mixable(g, ids);
  auto top = tops(g, all);
  if (top.size() == 1 && mixersIn(g, all).empty()) top.clear();
  return top;
}
void swapInputs(Graph& g, int id) {
  const Link *a = g.linkInto(id, 0), *b = g.linkInto(id, 1);
  const std::optional<Link> x = a ? std::optional(*a) : std::nullopt, y = b ? std::optional(*b) : std::nullopt;
  g.disconnect(id, 0), g.disconnect(id, 1);
  if (y) g.connect(y->from, y->fromPin, id, 0);
  if (x) g.connect(x->from, x->fromPin, id, 1);
}
int combineShapes(Graph& g, const std::set<int>& ids, Combine how) {
  const BoolOp op = how == Combine::Union ? BoolOp::Union : how == Combine::Intersect ? BoolOp::Intersect : how == Combine::Exclude ? BoolOp::Exclude : BoolOp::Subtract;
  const std::set<int> all = mixable(g, ids);
  auto top = tops(g, all);
  if (top.empty()) return 0;
  if (top.size() == 1) {  // combined already: change how
    auto mixers = mixersIn(g, all);
    if (mixers.empty()) return 0;
    const bool again = op == BoolOp::Subtract && g.find(*mixers.begin())->in[2].n == (float)op;  // asked twice: the other way round
    for (int id : mixers) g.find(id)->in[2].n = (float)op;
    if ((again || how == Combine::BackCuts) && mixers.size() == 1) swapInputs(g, *mixers.begin());
    return *mixers.rbegin();
  }
  if (top.size() > 64) return 0;
  if (how == Combine::BackCuts) std::reverse(top.begin(), top.end());
  const int first = top[0];
  Vec2 at = g.find(first)->pos;
  const int group = g.find(first)->group;
  bool together = true;
  for (int id : top) at.x = std::max(at.x, g.find(id)->pos.x), together &= g.find(id)->group == group;
  int last = first;
  std::vector<int> made;
  for (size_t i = 1; i < top.size(); i++) {
    Node* n = g.add("boolean", at + Vec2{240.f * i, 30.f * (i - 1)});
    n->in[2].n = (float)op, n->group = together ? group : 0;
    const int id = n->id;
    g.connect(last, 0, id, 0);
    g.connect(top[i], 0, id, 1);
    made.push_back(last = id);
  }
  auto inMade = [&](int id) { return std::find(made.begin(), made.end(), id) != made.end(); };
  // The result takes the place of the shape that keeps its colors; the others leave the picture.
  for (auto& l : std::vector<Link>(g.links))
    if (l.from == first && !inMade(l.to)) g.connect(last, 0, l.to, l.toPin);
  for (size_t i = 1; i < top.size(); i++)
    for (bool found = true; found;) {
      found = false;
      for (auto& l : g.links)
        if (l.from == top[i] && !inMade(l.to) && (isType(g.find(l.to), "layers") || isType(g.find(l.to), "output"))) {
          g.disconnect(l.to, l.toPin), found = true;
          break;
        }
    }
  // Make room before the nodes that come after.
  const float need = g.find(last)->pos.x + 240;
  for (auto& l : std::vector<Link>(g.links))
    if (l.from == last)
      if (Node* n = g.find(l.to); n->pos.x < need) {
        const float d = need - n->pos.x;
        std::set<int> move{n->id};
        for (bool grew = true; grew;) {
          grew = false;
          for (auto& k : g.links)
            if (move.count(k.from) && move.insert(k.to).second) grew = true;
        }
        for (int id : move) g.find(id)->pos.x += d;
      }
  return last;
}
}  // namespace pp
