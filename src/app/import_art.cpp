// Bringing drawings in from files, and taking them apart.
#include <atomic>
#include <filesystem>
#include <thread>
#include <utility>

#include "app.h"
#include "import/import.h"

namespace pp {
struct App::Reading {
  Place where;
  ImportResult result;
  std::atomic<bool> done{false};
};
static std::string extension(const std::string& path) {
  size_t dot = path.find_last_of('.');
  std::string e = dot == std::string::npos ? "" : path.substr(dot + 1);
  for (char& c : e) c = (char)tolower((unsigned char)c);
  return e;
}
static std::string count(size_t n, const char* what) { return std::to_string(n) + " " + what + (n == 1 ? "" : "s"); }

void App::chooseArt(Place where) {
  std::string all;
  for (auto* e = kImportExtensions; *e; e++) all += (all.empty() ? "" : ";") + std::string(*e);
  if (auto f = askOpenFile("Drawings", all.c_str()); !f.empty()) importArt(f, where);
}
static void read(App& a, const std::string& name, std::function<std::string()> data, App::Place where);
void App::importArt(const std::string& path, Place where) {
  const std::string e = extension(path);
  if (e == kSceneExtension) {
    if (unsaved) return say("Save this scene first, then open the other one.");
    return (void)open(path);
  }
  bool known = false;
  for (auto* k = kImportExtensions; *k; k++) known |= e == *k;
  if (!known) return say("PulsePath can't import that kind of file.");
  read(*this, path.substr(path.find_last_of("/\\") + 1), [path] { return readFile(path); }, where);
}
void App::importText(const std::string& name, const std::string& data, Place where) {
  read(*this, name, [data] { return data; }, where);
}
static void read(App& a, const std::string& name, std::function<std::string()> data, App::Place where) {
  auto r = std::make_shared<App::Reading>();
  r->where = where;
  a.reading = r;  // one that was still being read is forgotten
  a.say("Reading the drawing...");
  std::thread([r, name, data] {
    try {
      r->result = importFile(name, data());
    } catch (const std::exception&) {  // out of memory, most likely
      r->result.error = "This drawing could not be read.";
    }
    r->done = true;
  }).detach();
}
void App::finishImport() {
  if (!dropped.empty()) {  // let go outside the canvas and the nodes
    importArt(dropped[0]);
    dropped.clear();
  }
  if (!reading || !reading->done) return;
  auto r = std::exchange(reading, nullptr);
  if (!r->result.error.empty()) return say(r->result.error);
  const Place& to = r->where;
  Node* n = graph.find(to.node);
  if (to.node && (!n || n->def->type != "import")) return;  // deleted meanwhile
  ArtPtr art = keepArtwork(std::move(r->result.art));
  auto stem = [](const std::string& f) { return f.substr(0, f.find_last_of('.')); };
  if (!n) {
    n = placeObject(graph, "import");
    const Vec2 size = art->whole.box.size(), room{graph.width * 0.7f, graph.height * 0.7f};
    auto set = [&](const char* pin, float v) { n->in[n->inputIndex(pin)].n = v; };
    set("Size", std::round(kArtSize * std::min(room.x / std::max(1.f, size.x), room.y / std::max(1.f, size.y))));
    const Vec2 at = to.canvas ? *to.canvas : Vec2{graph.width / 2, graph.height / 2};
    set("X", std::round(at.x)), set("Y", std::round(at.y));
    if (to.graph) n->pos = *to.graph;
  }
  if (n->name.empty() || (n->art && n->name == stem(n->art->name))) n->name = stem(art->name);
  if (!n->art || n->art->parts.size() != art->parts.size()) n->in[n->inputIndex("Part")].n = 0;
  n->art = art;
  select(n->id);
  reveal = n->id;
  touch();
  say("Imported " + art->name + ": " + count(art->items.size(), "shape") + (art->parts.empty() ? "." : ", " + count(art->parts.size(), "part") + ".") + (art->left.empty() ? "" : " " + art->left));
}

// Puts `made` in the place of a node: stacked in a Layers node that takes over its wires, all in one group.
static void replace(App& a, int old, const std::vector<int>& shapes, std::set<int> made) {
  Graph& g = a.graph;
  Node* n = g.find(old);
  const std::string name = n->title();
  const Vec2 pos = n->pos;
  Node* layers = g.add("layers", pos);
  const int id = layers->id;
  for (int s : shapes) g.connect(s, 0, id, (int)g.find(id)->in.size() - 1);
  made.insert(id);
  for (int k : made) g.find(k)->group = n->group;
  auto links = g.links;
  for (auto& l : links)
    if (l.from == old) g.connect(id, 0, l.to, l.toPin);
  g.remove(old);
  if (Group* k = g.groupNodes(made)) k->name = name, k->open = made.size() < 30;
  a.selection = made;
  a.anchors.clear();
  a.fitGraph = true;
  a.touch();
}
void App::splitImport() {
  Node* n = graph.find(primary());
  if (!n || n->def->type != "import" || !n->art || n->art->parts.empty()) return say("Select an imported drawing with more than one part.");
  const ArtPtr art = n->art;
  if (art->parts.size() > 60) return say("This drawing has " + count(art->parts.size(), "part") + ", too many for a node each. Use the Part setting to pick one.");
  const auto values = n->in;
  const auto wires = graph.links;
  const int id = n->id;
  const Vec2 pos = n->pos;
  std::vector<int> made;
  for (int i = 0; i < (int)art->parts.size(); i++) {
    Node* k = graph.add("import", pos + Vec2{-260, i * 40.f});
    k->art = art, k->in = values, k->in[4].n = (float)i + 1, k->name = art->parts[i].name, k->collapsed = true;
    made.push_back(k->id);
    for (auto& l : wires)
      if (l.to == id && l.toPin != 4) graph.connect(l.from, l.fromPin, made.back(), l.toPin);
  }
  replace(*this, id, made, {made.begin(), made.end()});
  say("Split into " + count(made.size(), "part") + ". Each one is an Import node of its own.");
}
bool App::importToPaths(int id) {
  Node* n = graph.find(id);
  if (!n || n->def->type != "import" || !n->out[0].s || n->out[0].s->items.empty()) return false;
  const ShapePtr shape = n->out[0].s;
  if (shape->items.size() > 100) return say("That would make " + count(shape->items.size(), "path") + ". Split it into parts first, or pick one with the Part setting."), true;
  const Vec2 pos = n->pos;
  std::vector<int> top;
  std::set<int> made;
  bool simpler = false;
  float y = 0;
  for (auto& it : shape->items) {
    Node* p = graph.add("path", pos + Vec2{-760, y});
    p->path = it.path, p->collapsed = true;
    int last = p->id;
    made.insert(last);
    auto then = [&](const char* type) {
      Node* q = graph.add(type, {graph.find(last)->pos.x + 240, pos.y + y});
      q->collapsed = true;
      graph.connect(last, 0, q->id, 0);
      made.insert(last = q->id);
      return q;
    };
    auto faded = [&](Color c) { return c.a *= it.blend == Blend::Normal ? it.opacity : 1, c; };
    const bool graded = it.fill.kind == Paint::Linear || it.fill.kind == Paint::Radial;
    Node* s = then("style");
    s->in[1].c = it.fill.kind == Paint::None ? Color{0, 0, 0, 0} : faded(it.fill.a);
    s->in[2].c = it.stroke.kind == Paint::None ? Color{0, 0, 0, 0} : faded(it.stroke.a), s->in[3].n = it.strokeWidth;
    s->in[4].n = (float)(it.cap ? it.cap : it.join == 1 ? 1 : 0);  // one setting for ends and corners
    if (graded) {
      const GradientLine l = gradientLine(it.fill, bounds(it.path));
      Node* q = then("gradient");
      q->in[1].c = faded(it.fill.a), q->in[2].c = faded(it.fill.b), q->in[3].n = it.fill.kind == Paint::Radial;
      q->in[4].n = std::atan2(l.to.y - l.from.y, l.to.x - l.from.x) * 180 / kPi;
      simpler = true;
    }
    if (it.blend != Blend::Normal) {
      Node* q = then("layer");
      q->in[2].n = it.opacity, q->in[3].n = (float)it.blend;
    }
    top.push_back(last);
    y += 60;
  }
  replace(*this, id, top, made);
  say("Converted to " + count(top.size(), "path") + "." + (simpler ? " Gradients keep two of their colors." : ""));
  return true;
}
}  // namespace pp
