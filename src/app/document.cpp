// Everything that changes the scene as a whole: undo, files, and edit commands.
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <sstream>

#include "app.h"
#include "core/wallpaper.h"
#include "wallpaper_engine_js.h"
#include "glad/gl.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "stb_image_write.h"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace pp {
namespace fs = std::filesystem;
static fs::path utf8(const std::string& s) { return fs::path((const char8_t*)s.c_str()); }

void App::settleUndo(bool busy) {
  if (!edited || busy) return;
  edited = false;
  std::string now = graph.toJson();
  if (now == snapshot) return;
  undo.push_back(std::move(snapshot));
  if (undo.size() > 200) undo.pop_front();
  redo.clear();
  snapshot = std::move(now);
  unsaved = true;
}
static void step(App& a, std::deque<std::string>& from, std::deque<std::string>& to) {
  if (from.empty()) return;
  to.push_back(a.graph.toJson());
  a.graph.fromJson(from.back());
  a.snapshot = std::move(from.back());
  from.pop_back();
  a.edited = false;
  a.unsaved = true;
  a.anchors.clear();
  std::erase_if(a.selection, [&](int id) { return !a.graph.find(id); });
}
void App::doUndo() { settleUndo(false), step(*this, undo, redo); }
void App::doRedo() { step(*this, redo, undo); }
void App::resetHistory() {
  undo.clear(), redo.clear();
  snapshot = graph.toJson();
  edited = unsaved = false;
}

void App::setTool(Tool t) {
  if (t == tool) return;
  if (!pen.pts.empty()) finishPen(false);
  tool = t;
  anchors.clear();
}
void App::finishPen(bool closed) {
  if (pen.pts.size() >= 2) {
    pen.closed = closed;
    // A closed path starts filled; an open one starts as a line.
    Color f = fill, s = stroke;
    if (closed && f.a > 0) s.a = 0;
    else f.a = 0, s.a = std::max(s.a, 1.f);
    Node* n = placeObject(graph, "path", f, s, strokeWidth);
    n->path = {pen};
    select(n->id);
    reveal = n->id;
    touch();
  }
  pen = {};
}
void App::deleteSelection() {
  for (int id : selection) graph.remove(id);
  selection.clear();
  anchors.clear();
  touch();
}
Node* App::editedPath() const {
  Node* n = graph.find(primary());
  if (n && !n->points.empty()) n = graph.pathOf(*n);  // a point's node was picked
  return n && n->def->type == "path" ? n : nullptr;
}
void App::pointsToNodes(bool together) {
  Node* n = editedPath();
  if (!n || anchors.empty()) return;
  if (!together && anchors.size() > 60) return say("That would make " + std::to_string(anchors.size()) + " nodes. Pick up to 60 points, or add them as one node.");
  const int path = n->id, was = (int)graph.pointNodes(path).size();
  auto made = graph.addPointNodes(path, anchors, together);
  if (made.empty()) return say(anchors.size() == 1 ? "This point has a node already" : "These points have nodes already");
  if (made.size() > 4) {  // keeps a long column tidy
    if (Group* g = graph.groupNodes({made.begin(), made.end()})) g->name = "Points of " + graph.find(path)->title(), g->open = true;
  }
  select(made.size() == 1 ? made[0] : path);  // either way the points stay in view and selected
  reveal = made[0];
  touch();
  const int added = (int)graph.pointNodes(path).size() - was;
  say(together ? "Added one node that moves " + std::to_string(anchors.size()) + " points together" : added == 1 ? "Added a node for this point" : "Added " + std::to_string(added) + " nodes, one for each point");
}
void App::deletePoints() {
  Node* n = editedPath();
  if (!n || anchors.empty()) return;
  Path& p = n->path;
  for (auto it = anchors.rbegin(); it != anchors.rend(); ++it)
    if (it->first < (int)p.size() && it->second < (int)p[it->first].pts.size()) p[it->first].pts.erase(p[it->first].pts.begin() + it->second);
  std::erase_if(p, [](auto& c) { return c.pts.size() < 2; });
  anchors.clear();
  if (p.empty()) {
    select(n->id);
    return deleteSelection();
  }
  const int id = n->id, controls = (int)graph.controls.size(), gone = graph.forgetLostPoints();
  if (gone) {
    if (!graph.find(primary())) select(id);
    const int knobs = controls - (int)graph.controls.size();
    say("Deleted " + std::string(gone == 1 ? "the point's node" : std::to_string(gone) + " point nodes") + (knobs ? " and " + std::to_string(knobs) + (knobs == 1 ? " control" : " controls") : "") + " too. Ctrl+Z brings everything back.");
  }
  touch();
}
void App::smoothPoints(bool smooth) {
  Node* n = editedPath();
  if (!n) return;
  for (auto [c, i] : anchors) {
    if (c >= (int)n->path.size() || i >= (int)n->path[c].pts.size()) continue;
    auto& k = n->path[c].pts;
    Anchor& q = k[i];
    if (!smooth) {
      q.in = q.out = {};
      continue;
    }
    const int count = (int)k.size();
    Vec2 prev = k[(i + count - 1) % count].p, next = k[(i + 1) % count].p, d = normalize(next - prev);
    q.in = d * (-length(prev - q.p) / 3), q.out = d * (length(next - q.p) / 3);
  }
  touch();
}
void App::duplicateSelection() {
  std::map<int, int> copy;
  const std::set<int> chosen = selection;
  for (int id : chosen)
    if (Node* n = graph.find(id); n && n->def->type == "path")
      for (Node* p : graph.pointNodes(id)) selection.insert(p->id);  // the copy gets its own
  for (int id : selection) {
    Node* n = graph.find(id);
    if (!n || n->def->type == "output") continue;
    Node* c = graph.add(n->def->type, n->pos + Vec2{40, 40});
    c->in = n->in, c->path = n->path, c->points = n->points, c->seen = n->seen, c->art = n->art, c->name = n->name, c->collapsed = n->collapsed;
    if (n->def->in.size() && n->def->in.back().repeats) c->in.resize(n->def->in.size());
    c->live = c->in;
    copy[id] = c->id;
  }
  auto old = graph.links;
  for (auto& l : old) {
    if (!copy.count(l.to)) continue;  // incoming wires are kept, from the copy if it was copied too
    int from = copy.count(l.from) ? copy[l.from] : l.from;
    graph.connect(from, l.fromPin, copy[l.to], l.toPin);
  }
  graph.copyGroups(copy);
  // A lone object should show up on the canvas, so feed it into the same Layers.
  for (auto& l : old)
    if (copy.count(l.from) && !copy.count(l.to))
      if (Node* t = graph.find(l.to); t->def->type == "layers") graph.connect(copy[l.from], l.fromPin, t->id, (int)t->in.size() - 1);
  selection.clear();
  for (auto& [a, b] : copy)
    if (chosen.count(a)) selection.insert(b);
  touch();
}
std::string App::newSceneId() {
  std::random_device r;
  return std::to_string(r()) + "-" + std::to_string(r());
}
bool App::copySelection() {
  if (selection.empty()) return say(graphFocused ? "Select the nodes to copy first" : "Select the shapes to copy first"), false;
  const std::string text = copyNodes(graph, selection, !graphFocused, sceneId);
  if (text.empty()) return say("There is nothing here to copy"), false;
  ImGui::SetClipboardText(text.c_str());
  lastCopy = text, pastes = 1;
  say(selection.size() == 1 ? "Copied " + graph.find(*selection.begin())->title() : "Copied " + std::to_string(selection.size()) + (graphFocused ? " nodes" : " shapes"));
  return true;
}
void App::cutSelection() {
  if (!copySelection()) return;
  pastes = 0;  // the first one goes back to where it was
  status.replace(0, 6, "Cut");  // not "Copied"
  if (!graphFocused) selection = withHelpers(graph, selection);
  deleteSelection();
}
void App::paste(PasteAs how, std::optional<Vec2> canvas, std::optional<Vec2> nodes) {
  const char* held = ImGui::GetClipboardText();
  const std::string text = held ? held : "";
  if (const size_t at = text.find_first_not_of(" \t\r\n\xEF\xBB\xBF"); at != text.npos && text[at] == '<' && text.find("<svg") != text.npos)
    return importText("Pasted drawing.svg", text, {0, canvas, nodes});  // copied in Illustrator, Inkscape or a browser
  if (!isCopy(text)) return say("There is nothing from PulsePath to paste. Copy shapes, nodes or an SVG drawing first.");
  if (text != lastCopy) lastCopy = text, pastes = 0;
  const int step = how == PasteAs::Beside ? pastes++ : 0;
  Pasted made = pasteNodes(graph, text, sceneId, nodes, 40.f * (float)step);
  if (made.nodes.empty()) return say("That could not be pasted");
  selection = made.picked.empty() ? made.nodes : made.picked;
  anchors.clear(), insideGroup = 0;
  if (made.whole) {
    if (how == PasteAs::At && canvas) moveShapes(graph, selection, canvas);
    else if (step) moveShapes(graph, selection, {}, Vec2{20.f, 20.f} * (float)step);
  }
  reveal = *selection.begin();
  touch();
  say("Pasted " + (selection.size() == 1 ? graph.find(*selection.begin())->title() : std::to_string(selection.size()) + (made.whole ? " shapes" : " nodes")));
}
void App::combineSelection(Combine how) {
  auto top = combinable(graph, selection);
  if (top.empty()) return say("Select two or more shapes to combine");
  const bool again = top.size() == 1;
  if (top.size() > 64) return say("That is more than 64 shapes. Combine some of them first.");
  const int id = combineShapes(graph, selection, how);
  if (!id) return;
  if (graphFocused) select(id);
  reveal = id, insideGroup = 0;
  touch();
  static const char* did[] = {"Joined", "Subtracted", "Subtracted", "Kept what overlaps", "Kept what does not overlap"};
  say(std::string(again ? "Changed the combination." : did[(int)how] + std::string(".")) + " The shapes stay editable: double-click one to reach it.");
}
void App::groupSelection() {
  std::set<int> ids = selection;
  if (!graphFocused) ids = withHelpers(graph, ids);  // shapes picked on the canvas bring along the nodes that serve only them
  Group* g = graph.groupNodes(ids);
  if (!g) return say("Select the nodes or shapes to group first");
  g->name = "Group " + std::to_string(graph.groups.size());
  auto m = graph.members(g->id);
  selection = {m.begin(), m.end()};
  reveal = m[0];
  touch();
  say("Grouped. Double-click its title to open it.");
}
void App::ungroupSelection() {
  int id = graph.groupOf(selection);
  if (!id) return say("Select a whole group first");
  graph.ungroup(id);
  touch();
}
void App::convertToPath() {
  Node* n = graph.find(primary());
  if (n && importToPaths(n->id)) return;
  if (!n || n->def->category != "Objects" || n->def->type == "path" || n->out[0].s == nullptr || n->out[0].s->items.empty()) return;
  Path p = n->out[0].s->items[0].path;
  Node* q = graph.add("path", n->pos);
  q->path = p;
  q->name = n->title();
  q->group = n->group;
  int qid = q->id, nid = n->id;
  auto old = graph.links;
  for (auto& l : old)
    if (l.from == nid) graph.connect(qid, 0, l.to, l.toPin);
  graph.remove(nid);
  select(qid);
  setTool(Tool::Node);
  touch();
  say("Converted to an editable path");
}

// --- files -------------------------------------------------------------------
bool writeFile(const std::string& path, const std::string& data) {
  // Write next to the target first, so a crash or full disk cannot ruin a good file.
  fs::path target = utf8(path), temp = target;
  temp += ".tmp";
  {
    std::ofstream o(temp, std::ios::binary);
    o.write(data.data(), (std::streamsize)data.size());
    o.flush();
    if (!o) return false;
  }
  std::error_code ec;
  fs::rename(temp, target, ec);
  if (ec) fs::remove(temp, ec);
  return !ec || fs::exists(target);
}
std::string readFile(const std::string& path) {
  std::ifstream i(utf8(path), std::ios::binary);
  std::stringstream ss;
  ss << i.rdbuf();
  return i ? ss.str() : "";
}
void App::newScene(bool starter) {
  graph = starter ? starterScene() : Graph();
  if (!starter) graph.add("output", {520, 120});
  file.clear(), sceneId = newSceneId();
  selection.clear(), anchors.clear(), cancelPen();
  fitCanvas = fitGraph = true;
  resetHistory();
}
bool App::open(const std::string& path) {
  std::ifstream i(utf8(path), std::ios::binary);
  std::stringstream ss;
  ss << i.rdbuf();
  std::string err;
  if (!i || !graph.fromJson(ss.str(), &err)) {
    say("Could not open that file. " + err);
    return false;
  }
  file = path, sceneId = newSceneId();
  selection.clear(), anchors.clear(), cancelPen();
  fitCanvas = fitGraph = true;
  resetHistory();
  return true;
}
bool App::save(const std::string& path) {
  if (!writeFile(path, graph.toJson(true))) return say("Could not save to that location"), false;
  file = path;
  unsaved = false;
  say("Saved");
  return true;
}
bool App::exportSvgFile(const std::string& path) {
  bool ok = writeFile(path, exportSvg(graph));
  say(ok ? "Exported this moment as SVG" : "Could not write the SVG there");
  return ok;
}
static std::string encodePng(const unsigned char* px, int w, int h) {
  std::string data;
  stbi_write_png_to_func([](void* c, void* d, int n) { ((std::string*)c)->append((char*)d, n); }, &data, w, h, 4, px, w * 4);
  return data;
}
void saveWindowPng(const char* path, int w, int h) {
  std::vector<unsigned char> a((size_t)w * h * 4), b(a.size());
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, a.data());
  for (int y = 0; y < h; y++) std::copy_n(&a[(size_t)(h - 1 - y) * w * 4], w * 4, &b[(size_t)y * w * 4]);
  for (size_t i = 3; i < b.size(); i += 4) b[i] = 255;
  writeFile(path, encodePng(b.data(), w, h));
}
void App::sendPicture() {
  const bool toSpout = spoutOn && SpoutOutput::supported() && spout.ready(frame.time);
  if (!spoutOn) spout.stop();
  const bool toReplay = replay.due(clockSeconds());
  for (auto& n : graph.nodes)
    if (n->def->type == "savereplay" && n->state[1] > 0) saveReplay(n->state[1]), n->state[1] = 0;
  if (std::string m; replay.finished(m)) say(m);
  if (!toReplay) replay.idle();
  if (!toSpout && !toReplay) return;
  Renderer::View v;
  v.width = (int)graph.width, v.height = (int)graph.height;
  v.surround = {0, 0, 0, 0};
  Color bg = toSpout && spoutTransparent ? Color{0, 0, 0, 0} : graph.background();
  unsigned tex = renderer.render(1, *graph.result(), bg, {graph.width, graph.height}, v);
  if (toSpout) spout.send(kAppName, tex, v.width, v.height, frame.time);
  if (toReplay) replay.picture(tex, graph.background(), v.width, v.height);
}
void App::saveReplay(double seconds) {
  if (replay.saving()) return say("Still saving the last clip");
  say("Saving the clip...");
  replay.save(seconds);
}
void App::addReplayButton() {
  Node* n = nullptr;
  for (auto& k : graph.nodes)
    if (k->def->type == "savereplay") n = k.get();
  if (!n) {
    Node* out = graph.output();
    n = graph.add("savereplay", out ? out->pos + Vec2{0, 150} : Vec2{});
  }
  Control* c = graph.expose(n->id, 0);
  c->label = "Save replay";
  graph.learning = (int)(c - graph.controls.data());
  select(n->id);
  reveal = n->id;
  touch();
  say("Press a pad or button on your controller");
}
void App::openClips() {
#ifdef _WIN32
  ShellExecuteW(nullptr, L"open", utf8(Replay::folder()).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#endif
}
bool App::exportWallpaper(std::string folder) {
  auto text = [](const fs::path& p) { auto u = p.u8string(); return std::string((const char*)u.data(), u.size()); };
  std::string title = file.empty() ? "PulsePath scene" : text(utf8(file).stem()), safe;
  for (char c : title) safe += strchr("<>:\"/\\|?*", c) || (unsigned char)c < 32 ? '_' : c;
  while (!safe.empty() && (safe.back() == '.' || safe.back() == ' ')) safe.pop_back();
  const bool direct = folder.empty();
  if (direct) folder = wallpaperProjects();
  if (folder.empty()) return false;
  const fs::path dir = utf8(folder) / utf8("PulsePath " + (title == "PulsePath scene" ? "scene" : safe));
  std::error_code e;
  // Only ever replace a wallpaper this program made.
  if (fs::exists(dir, e) && !fs::is_empty(dir, e) && !fs::exists(dir / "engine.js", e)) return say("A folder with that name is already there. Save the scene under another name first."), false;
  fs::create_directories(dir, e);
  auto files = wallpaperFiles(graph, title, std::string((const char*)wallpaper_engine_js, wallpaper_engine_js_size), frame.midi, analyzer.autoLevel ? analyzer.gain : 1);
  Renderer::View v;  // a square picture from the middle
  v.width = v.height = 512;
  const float k = 512 / std::max(1.f, std::min(graph.width, graph.height));
  v.canvasToPixels = Mat::translate((512 - graph.width * k) / 2, (512 - graph.height * k) / 2) * Mat::scaling(k, k);
  v.surround = {0, 0, 0, 1}, v.dimOutside = false;
  renderer.render(1, *graph.result(), graph.background(), {graph.width, graph.height}, v);
  auto px = renderer.read(1);
  stbi_write_jpg_to_func([](void* c, void* d, int n) { ((std::string*)c)->append((char*)d, n); }, &files["preview.jpg"], 512, 512, 4, px.data(), 90);
  bool ok = true;
  for (auto& [name, data] : files) ok &= writeFile(text(dir / name), data);
  say(!ok ? "Could not write the wallpaper there" : direct ? "Added to Wallpaper Engine. Look for \"" + title + "\" in its Installed list." : "Exported the wallpaper to " + text(dir));
  return ok;
}
bool App::exportPng(const std::string& path) {
  Renderer::View v;
  v.width = (int)graph.width, v.height = (int)graph.height;
  v.surround = {0, 0, 0, 0};
  renderer.render(1, *graph.result(), graph.background(), {graph.width, graph.height}, v);
  auto px = renderer.read(1);
  std::string data = encodePng(px.data(), v.width, v.height);
  bool ok = !data.empty() && writeFile(path, data);
  say(ok ? "Exported this moment as PNG" : "Could not write the PNG there");
  return ok;
}
}  // namespace pp
