// The drawing canvas: tools, selection handles, and Bezier editing.
#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

#include "app.h"
#include "imgui_internal.h"

namespace pp {
using ui::px;
static ImVec2 iv(Vec2 v) { return {v.x, v.y}; }
static Vec2 vv(ImVec2 v) { return {v.x, v.y}; }

namespace {
struct Overlay {  // maps between the canvas and the selected node's own space
  Node* node = nullptr;
  const Item* own = nullptr;  // as it leaves the node
  Mat toCanvas;               // node output space -> canvas
  Mat local;                  // node local space (before X, Y, Rotation) -> canvas
  bool valid = false;
  bool boxed = false;
  const Item& look() const { return boxed ? box : *own; }
  Item box;  // stands for an imported drawing, which can have thousands of outlines
};
enum class Drag { None, Pan, Move, Corner, Rotate, ManyScale, ManyRotate, SelectBox, Anchor, HandleIn, HandleOut, Marquee, Create, PenHandle };
struct State {
  Drag drag = Drag::None;
  Vec2 start, last;  // canvas space
  int contour = 0, anchor = 0, corner = 0;
  Node before;       // copy of the node when the drag began
  Mat beforeLocal, beforeDown;
  Vec2 fixed;
  bool moved = false;
  Vec2 menuAt;  // where the right-click menu was opened
  int creating = 0;
  struct Part { Node before; Mat toCanvas; };
  std::vector<Part> parts;  // several shapes being resized or turned together
  Rect box;                 // around them when the drag began
} st;

int pinOf(const Node& n, const char* name) { return n.inputIndex(name); }
float get(const Node& n, const char* name) { return n.in[pinOf(n, name)].n; }
bool setNum(App& a, Node& n, const char* name, float v) {
  int i = pinOf(n, name);
  if (i < 0) return false;
  if (a.graph.linkInto(n.id, i)) {
    a.say(std::string(name) + " is driven by a wire. Disconnect it to change it here.");
    return false;
  }
  n.in[i].n = v;
  a.touch();
  return true;
}
// The shapes inside combinations, found again once a frame.
const std::vector<Ingredient>& inside(const App& a) {
  static std::vector<Ingredient> parts;
  static int frame = -1;
  if (std::exchange(frame, ImGui::GetFrameCount()) != ImGui::GetFrameCount()) parts = ingredients(a.graph);
  return parts;
}
std::set<int> combinedWith(const App& a, int id) {  // itself included; empty when it isn't combined
  std::set<int> out;
  for (auto& p : inside(a))
    if (p.item.source == id)
      for (auto& q : inside(a))
        if (q.set == p.set) out.insert(q.item.source);
  return out;
}
void overlayFor(App& a, int id, Overlay& o);
Overlay overlayFor(App& a, int id) {
  Overlay o;
  overlayFor(a, id, o);
  return o;
}
void overlayFor(App& a, int id, Overlay& o) {
  o.node = a.graph.find(id);
  if (!o.node || o.node->def->category != "Objects" || !o.node->out[0].s || o.node->out[0].s->items.empty()) return;
  o.own = &o.node->out[0].s->items[0];
  if (o.node->def->type == "import" && o.node->art) {
    const Rect b = o.node->art->part((int)std::lround(o.node->live[4].n)).box;
    if (!b.valid()) return;
    o.box.path = makeRect(b.center(), b.size().x, b.size().y, 0);
    transform(o.box, o.own->toCanvas);
    o.boxed = true;
  }
  auto at = [&](const Item& it) {
    if (!o.own->toCanvas.invertible() || !it.toCanvas.invertible()) return;
    o.toCanvas = it.toCanvas * o.own->toCanvas.inverse();
    o.local = it.toCanvas;
    o.valid = true;
  };
  for (auto& it : a.graph.result()->items)
    if (it.source == id) return at(it);  // the first copy stands for all of them
  for (auto& p : inside(a))
    if (p.item.source == id) return at(p.item);
}
Rect localBounds(const Overlay& o) {
  Path p = o.look().path;
  transform(p, o.own->toCanvas.inverse());
  return bounds(p);
}
int hitShown(App& a, Vec2 q, float tolerance) {
  auto r = a.graph.result();
  for (size_t i = r->items.size(); i-- > 0;) {
    auto& it = r->items[i];
    if (it.opacity < 0.02f) continue;
    if (it.fill.kind != Paint::None && pointInside(it.path, q)) return it.source;
    int c, s;
    float t, d;
    if (it.stroke.kind != Paint::None && nearestOnPath(it.path, q, c, s, t, d) && d < it.strokeWidth / 2 + tolerance) return it.source;
  }
  return 0;
}
int hitItem(App& a, Vec2 q, float tolerance) {
  const int hit = hitShown(a, q, tolerance);
  // Among combined shapes the smallest one wins, and those that cut can be found in their hole once the rest is selected.
  int best = 0;
  float size = 1e30f;
  for (auto& p : inside(a)) {
    if (!pointInside(p.item.path, q)) continue;
    const auto set = combinedWith(a, p.item.source);
    if (!set.count(hit) && std::none_of(set.begin(), set.end(), [&](int id) { return a.selection.count(id); })) continue;
    if (const Vec2 s = bounds(p.item.path).size(); s.x * s.y < size) size = s.x * s.y, best = p.item.source;
  }
  return best ? best : hit;
}
constexpr ImU32 kEdge = IM_COL32(0, 0, 0, 150);  // around gold lines, so they also show on gold artwork
void drawOutline(ImDrawList* dl, const Path& p, const Mat& m, ImU32 col, float w, bool edge = true) {
  if (edge) drawOutline(dl, p, m, kEdge, w + px(2), false);
  for (auto& c : p)
    for (int i = 0; i < c.segments(); i++) {
      Vec2 q[4];
      segment(c, i, q);
      for (auto& v : q) v = m.apply(v);
      if (length(c.pts[i].out) < 1e-4f && length(c.pts[(i + 1) % c.pts.size()].in) < 1e-4f) dl->AddLine(iv(q[0]), iv(q[3]), col, w);
      else dl->AddBezierCubic(iv(q[0]), iv(q[1]), iv(q[2]), iv(q[3]), col, w);
    }
}
void square(ImDrawList* dl, Vec2 p, float r, bool on) {
  float e = r + px(1.3f);
  dl->AddRectFilled({p.x - e, p.y - e}, {p.x + e, p.y + e}, kEdge);
  dl->AddRectFilled({p.x - r, p.y - r}, {p.x + r, p.y + r}, on ? ui::kAccent : IM_COL32_WHITE);
  dl->AddRect({p.x - r, p.y - r}, {p.x + r, p.y + r}, on ? IM_COL32_WHITE : ui::kAccent, 0, 0, 1.5f);
}
Rect boundsOn(const Overlay& o) {  // on the canvas
  Rect r;
  for (auto& c : o.look().path)
    for (int i = 0; i < c.segments(); i++) {
      Vec2 q[4];
      segment(c, i, q);
      for (int k = 0; k <= 8; k++) {
        float t = k / 8.f, s = 1 - t;
        r.add(o.toCanvas.apply(q[0] * (s * s * s) + q[1] * (3 * s * s * t) + q[2] * (3 * s * t * t) + q[3] * (t * t * t)));
      }
    }
  return r;
}
// What a click on a shape selects: the shape, or the whole closed group or combination it belongs to.
std::set<int> picked(const App& a, int hit, int* group = nullptr) {
  Node* n = a.graph.find(hit);
  if (!n) return {};
  if (group) *group = 0;
  const std::set<int> with = combinedWith(a, hit);
  const int set = with.size() > 1 ? -*with.begin() : 0;  // stands for the combination, as if it were a group
  if (set && a.insideGroup == set) return {hit};
  int whole = 0;
  for (const Group* g = a.graph.findGroup(n->group); g; g = a.graph.findGroup(g->parent)) {
    if (g->id == a.insideGroup) break;
    if (!g->open) whole = g->id;
  }
  if (group) *group = whole;
  if (!whole && set) {
    if (group) *group = set;
    return with;
  }
  if (!whole) return {hit};
  auto m = a.graph.members(whole);
  return {m.begin(), m.end()};
}
Vec2 snapAngle(Vec2 d) {
  float a = std::round(std::atan2(d.y, d.x) / (kPi / 4)) * (kPi / 4);
  return Vec2{std::cos(a), std::sin(a)} * length(d);
}
const char* createType(Tool t) {
  switch (t) {
    case Tool::Rect: return "rect";
    case Tool::Ellipse: return "ellipse";
    case Tool::Polygon: return "polygon";
    case Tool::Star: return "star";
    default: return nullptr;
  }
}
}  // namespace

static void icon(ImDrawList* dl, Tool t, Vec2 c, ImU32 col) {
  float u = px(1);
  auto P = [&](float x, float y) { return ImVec2{c.x + x * u, c.y + y * u}; };
  switch (t) {
    case Tool::Select: {
      ImVec2 p[] = {P(-5, -8), P(6, 3), P(1, 3.4f), P(-1.8f, 8)};
      dl->AddTriangleFilled(p[0], p[1], P(-5, 7), col);
      break;
    }
    case Tool::Node: {
      ImVec2 p[] = {P(-6, -8), P(4, 2), P(-6, 5)};
      dl->AddTriangle(p[0], p[1], p[2], col, 1.5f * u);
      dl->AddRectFilled(P(3, 3), P(8, 8), col);
      break;
    }
    case Tool::Pen:
      dl->AddBezierCubic(P(-8, 7), P(-7, -6), P(4, 6), P(6, -5), col, 1.6f * u);
      dl->AddRectFilled(P(-10, 5), P(-6, 9), col);
      dl->AddRectFilled(P(4, -7), P(8, -3), col);
      break;
    case Tool::Rect: dl->AddRect(P(-7, -5.5f), P(7, 5.5f), col, 0, 0, 1.6f * u); break;
    case Tool::Ellipse: dl->AddCircle(P(0, 0), 7 * u, col, 32, 1.6f * u); break;
    case Tool::Polygon: dl->AddNgon(P(0, 0), 8 * u, col, 6, 1.6f * u); break;
    case Tool::Star: {
      ImVec2 p[10];
      for (int i = 0; i < 10; i++) {
        float a = kPi * i / 5 - kPi / 2, r = i % 2 ? 3.6f : 8.5f;
        p[i] = P(std::cos(a) * r, std::sin(a) * r + 0.5f);
      }
      dl->AddPolyline(p, 10, col, ImDrawFlags_Closed, 1.5f * u);
      break;
    }
    case Tool::Hand:
      dl->AddLine(P(-8, 0), P(8, 0), col, 1.6f * u), dl->AddLine(P(0, -8), P(0, 8), col, 1.6f * u);
      for (auto [x, y] : {std::pair{-8.f, 0.f}, {8.f, 0.f}, {0.f, -8.f}, {0.f, 8.f}}) dl->AddCircleFilled(P(x, y), 2 * u, col);
      break;
  }
}

void drawToolbar(App& a) {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(6), px(8)));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(px(20), px(20)));
  ImGui::Begin("Tools", nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  static const std::pair<Tool, const char*> tools[] = {
      {Tool::Select, "Select and move (V)"}, {Tool::Node, "Edit points (A)\nDouble-click a line to add a point, a point to make it smooth or sharp.\nRight-click selected points to give them nodes."},
      {Tool::Pen, "Pen (P)\nClick for corners, drag for curves. Click the first point to close, Enter to finish."},
      {Tool::Rect, "Rectangle (R)"}, {Tool::Ellipse, "Ellipse (E)"}, {Tool::Polygon, "Polygon (G)"}, {Tool::Star, "Star (S)"}, {Tool::Hand, "Pan (H, or hold Space)"}};
  float w = px(34);
  for (auto& [t, tip] : tools) {
    ImGui::PushID((int)t);
    ImVec2 p = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("t", {w, w})) a.setTool(t);
    bool on = a.tool == t;
    auto* dl = ImGui::GetWindowDrawList();
    if (on || ImGui::IsItemHovered()) dl->AddRectFilled(p, {p.x + w, p.y + w}, on ? ui::gold(70) : IM_COL32(255, 255, 255, 18), px(4));
    icon(dl, t, {p.x + w / 2, p.y + w / 2}, on ? ui::kGoldBright : IM_COL32(188, 187, 184, 255));
    ui::tooltip(tip);
    ImGui::PopID();
  }
  ImGui::Dummy({0, px(6)});
  Value f{a.fill}, s{a.stroke};
  Pin cp;
  cp.type = Type::Color;
  ImGui::TextDisabled("Fill");
  if (ui::valueWidget("fill", cp, f, w, 0, 1, false)) a.fill = f.c;
  ui::tooltip("Fill for the next shape you draw");
  ImGui::TextDisabled("Line");
  if (ui::valueWidget("stroke", cp, s, w, 0, 1, false)) a.stroke = s.c;
  ui::tooltip("Line color for the next open path you draw");
  ImGui::End();
  ImGui::PopStyleVar(2);
}

// Where a wire holds a point or handle, so that dragging would do nothing.
static std::pair<bool, bool> heldByWire(const App& a, int path, int anchorId, const char* x, const char* y) {
  std::pair<bool, bool> held{false, false};
  if (!anchorId) return held;
  for (Node* n : a.graph.pointNodes(path, anchorId)) {
    const int i = n->inputIndex(x), k = n->inputIndex(y);
    held.first |= i >= 0 && a.graph.linkInto(n->id, i), held.second |= k >= 0 && a.graph.linkInto(n->id, k);
  }
  return held;
}
static void dragAnchors(App& a, Overlay& o, Vec2 m) {
  // Work in the path's own coordinates, where the anchors are stored.
  Mat inv = st.beforeLocal.inverse();
  Vec2 d = inv.apply(m) - inv.apply(st.start);
  if (ImGui::GetIO().KeyShift) d = snapAngle(d);
  for (auto [c, i] : a.anchors)
    if (c < (int)o.node->path.size() && i < (int)o.node->path[c].pts.size()) {
      Anchor& q = o.node->path[c].pts[i];
      auto [x, y] = heldByWire(a, o.node->id, q.id, "X", "Y");
      if (x || y) a.say(std::string("A wire sets ") + (x && y ? "X and Y" : x ? "X" : "Y") + " of this point. Wire Move X or Move Y instead to keep dragging it.");
      q.p = st.before.path[c].pts[i].p + Vec2{x ? 0 : d.x, y ? 0 : d.y};
    }
  a.touch();
}

static void pointMenu(App& a, int path, const std::set<int>& noded) {
  if (!ImGui::BeginPopup("points")) return;
  Node* n = a.graph.find(path);
  const int count = (int)a.anchors.size();
  int without = 0, one = 0;
  for (auto [c, i] : a.anchors)
    if (c < (int)n->path.size() && i < (int)n->path[c].pts.size()) one = n->path[c].pts[i].id, without += !one || !noded.count(one);
  if (!count) ImGui::TextDisabled("Click a point first, or drag a box around several.");
  else if (count == 1) {
    if (without && ImGui::MenuItem("Add point as a node")) a.pointsToNodes(false);
    if (without) ui::tooltip("Gives this point its own X, Y and handles in the nodes, to wire up or learn with MIDI");
    if (!without && ImGui::MenuItem("Show its node"))
      if (auto v = a.graph.pointNodes(path, one); !v.empty()) a.select(v[0]->id), a.reveal = v[0]->id;
  } else {
    if (ImGui::MenuItem(("Add " + std::to_string(count) + " points as nodes").c_str(), nullptr, false, without > 0)) a.pointsToNodes(false);
    ui::tooltip("One node for each point, with its own X, Y and handles");
    if (ImGui::MenuItem(("Add " + std::to_string(count) + " points as one node").c_str())) a.pointsToNodes(true);
    ui::tooltip("One node that moves, turns and spreads them together");
  }
  ImGui::Separator();
  if (ImGui::MenuItem("Make smooth", nullptr, false, count > 0)) a.smoothPoints(true);
  if (ImGui::MenuItem("Make sharp", nullptr, false, count > 0)) a.smoothPoints(false);
  if (ImGui::MenuItem("Select all points", "Ctrl+A")) a.graphFocused = false, a.selectAll();
  ImGui::Separator();
  if (ImGui::MenuItem(count == 1 ? "Delete point" : "Delete points", "Del", false, count > 0)) a.deletePoints();
  ImGui::EndPopup();
}

static void interact(App& a, ImDrawList* dl, Vec2 origin, bool hovered) {
  ImGuiIO& io = ImGui::GetIO();
  Mat view = Mat::translate(origin.x + a.pan.x, origin.y + a.pan.y) * Mat::scaling(a.zoom, a.zoom);
  Mat unview = view.inverse();
  Vec2 mouse = vv(io.MousePos), m = unview.apply(mouse);
  float grab = px(7);
  bool click = hovered && ImGui::IsMouseClicked(0), dbl = hovered && ImGui::IsMouseDoubleClicked(0);
  bool panKey = ImGui::IsKeyDown(ImGuiKey_Space) && !io.WantTextInput;

  // --- zoom and pan ---
  if (hovered && io.MouseWheel != 0) {
    float z = std::clamp(a.zoom * std::pow(1.15f, io.MouseWheel), 0.05f, 40.f);
    Vec2 rel = mouse - origin - a.pan;
    a.pan = a.pan + rel * (1 - z / a.zoom);
    a.zoom = z;
  }
  if (st.drag == Drag::None && hovered && (ImGui::IsMouseClicked(2) || (click && (a.tool == Tool::Hand || panKey)))) st.drag = Drag::Pan, click = false;
  if (st.drag == Drag::Pan) a.pan = a.pan + vv(io.MouseDelta);
  if (a.tool == Tool::Hand || panKey || st.drag == Drag::Pan) {
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    click = dbl = false;
  }

  int sel = a.primary();
  if (Node* n = a.graph.find(sel); n && a.tool == Tool::Node && !n->points.empty()) {  // a point's node is picked: show its path
    if (Node* p = a.graph.pathOf(*n)) {
      static int shown = 0;
      if (std::exchange(shown, sel) != sel || a.anchors.empty()) {
        a.anchors.clear();
        for (int c = 0; c < (int)p->path.size(); c++)
          for (int i = 0; i < (int)p->path[c].pts.size(); i++)
            if (std::count(n->points.begin(), n->points.end(), p->path[c].pts[i].id)) a.anchors.insert({c, i});
      }
      sel = p->id;
    }
  }
  Overlay o = overlayFor(a, sel);
  auto begin = [&](Drag k) {
    st.drag = k, st.start = st.last = m, st.moved = false;
    if (o.node) st.before = *o.node, st.beforeLocal = o.local, st.beforeDown = o.toCanvas;
  };

  // --- outlines for everything selected ---
  for (int id : a.selection)
    if (Overlay q = overlayFor(a, id); q.valid) drawOutline(dl, q.look().path, view * q.toCanvas, ui::kAccent, px(1.3f));
  if (o.valid && !a.selection.count(sel)) drawOutline(dl, o.look().path, view * o.toCanvas, ui::kAccent, px(1.3f));

  // A ring around the points whose nodes are selected.
  for (int id : a.selection)
    if (Node* n = a.graph.find(id); n && !n->points.empty())
      if (Node* p = a.graph.pathOf(*n))
        if (Overlay q = overlayFor(a, p->id); q.valid)
          for (auto& c : p->moved.empty() ? p->path : p->moved)
            for (auto& k : c.pts)
              if (std::count(n->points.begin(), n->points.end(), k.id)) {
                Vec2 at = (view * q.local).apply(k.p);
                dl->AddCircle(iv(at), px(9), kEdge, 0, px(4)), dl->AddCircle(iv(at), px(9), ui::kGoldBright, 0, px(2));
              }

  // ================= Select tool =================
  if (a.tool == Tool::Select) {
    Vec2 corner[4], rot{};
    bool handles = o.valid && o.own;
    Rect lb;
    if (handles) {
      lb = localBounds(o);
      Mat lv = view * o.local;
      corner[0] = lv.apply(lb.min), corner[1] = lv.apply({lb.max.x, lb.min.y}), corner[2] = lv.apply(lb.max), corner[3] = lv.apply({lb.min.x, lb.max.y});
      Vec2 top = (corner[0] + corner[1]) * 0.5f;
      rot = top + normalize(top - (corner[2] + corner[3]) * 0.5f) * px(22);
      for (int i = 0; i < 4; i++) dl->AddLine(iv(corner[i]), iv(corner[(i + 1) % 4]), kEdge, px(2.4f)), dl->AddLine(iv(corner[i]), iv(corner[(i + 1) % 4]), ui::gold(190), 1);
      dl->AddLine(iv(top), iv(rot), kEdge, px(2.4f)), dl->AddLine(iv(top), iv(rot), ui::gold(190), 1);
      for (auto& c : corner) square(dl, c, px(4), false);
      dl->AddCircleFilled(iv(rot), px(5.8f), kEdge), dl->AddCircleFilled(iv(rot), px(4.5f), IM_COL32_WHITE);
      dl->AddCircle(iv(rot), px(4.5f), ui::kAccent, 0, 1.5f);
    }
    // Several shapes, or a group: one box that moves, resizes and turns them together.
    Rect many;
    Vec2 manyCorner[4], manyRot{};
    if (a.selection.size() > 1)
      for (int id : a.selection)
        if (Overlay q = overlayFor(a, id); q.valid)
          if (Rect r = boundsOn(q); r.valid()) many.add(r.min), many.add(r.max);
    const bool boxed = many.valid() && a.selection.size() > 1;
    if (boxed) {
      Vec2 k[4] = {many.min, {many.max.x, many.min.y}, many.max, {many.min.x, many.max.y}};
      for (int i = 0; i < 4; i++) manyCorner[i] = view.apply(k[i]);
      Vec2 top = (manyCorner[0] + manyCorner[1]) * 0.5f;
      manyRot = top - Vec2{0, px(22)};
      for (int pass = 0; pass < 2; pass++) {
        ImU32 col = pass ? ui::gold(190) : kEdge;
        float w = pass ? 1.f : px(2.4f);
        dl->AddRect(iv(manyCorner[0]), iv(manyCorner[2]), col, 0, 0, w), dl->AddLine(iv(top), iv(manyRot), col, w);
      }
      for (auto& c : manyCorner) square(dl, c, px(4), false);
      dl->AddCircleFilled(iv(manyRot), px(5.8f), kEdge), dl->AddCircleFilled(iv(manyRot), px(4.5f), IM_COL32_WHITE);
      dl->AddCircle(iv(manyRot), px(4.5f), ui::kAccent, 0, 1.5f);
    }
    bool reachedIn = false;
    if (click) {
      bool took = false;
      if (boxed) {
        auto grabAll = [&](Drag k) {
          begin(k), took = true, st.box = many, st.parts.clear();
          for (int id : a.selection)
            if (Overlay q = overlayFor(a, id); q.valid) st.parts.push_back({*q.node, q.toCanvas});
        };
        if (length(mouse - manyRot) < grab) grabAll(Drag::ManyRotate);
        for (int i = 0; i < 4 && !took; i++)
          if (length(mouse - manyCorner[i]) < grab) grabAll(Drag::ManyScale), st.fixed = unview.apply(manyCorner[(i + 2) % 4]);
      }
      if (handles) {
        if (length(mouse - rot) < grab) begin(Drag::Rotate), took = true;
        for (int i = 0; i < 4 && !took; i++)
          if (length(mouse - corner[i]) < grab) {
            begin(Drag::Corner), st.corner = i, took = true;
            Vec2 pts[4] = {lb.min, {lb.max.x, lb.min.y}, lb.max, {lb.min.x, lb.max.y}};
            st.fixed = pts[(i + 2) % 4];
          }
      }
      if (!took) {
        int hit = hitItem(a, m, 4 / a.zoom), group = 0;
        if (Node* n = a.graph.find(hit); !n || (a.insideGroup > 0 && !a.graph.isInside(n->group, a.insideGroup)) || (a.insideGroup < 0 && !combinedWith(a, hit).count(-a.insideGroup))) a.insideGroup = 0;
        std::set<int> pick = picked(a, hit, &group);
        if (dbl && group) {  // reach into the group, one level at a time
          a.insideGroup = group, reachedIn = true;
          pick = picked(a, hit);
          a.selection = pick;
        }
        if (io.KeyShift && hit) {
          bool all = std::all_of(pick.begin(), pick.end(), [&](int id) { return a.selection.count(id); });
          for (int id : pick) all ? (void)a.selection.erase(id) : (void)a.selection.insert(id);
        } else if (!hit) {  // drag from an empty spot to pick everything inside a box
          if (!io.KeyShift) a.selection.clear();
          begin(Drag::SelectBox);
        } else {
          if (!a.selection.count(hit)) a.selection = pick;
          o = overlayFor(a, hit), begin(Drag::Move);
        }
      }
    }
    if (dbl && !reachedIn && o.valid && o.node->def->type == "path") a.setTool(Tool::Node);
    bool isDrag = st.moved || length(m - st.start) * a.zoom >= px(3);  // otherwise it is still a click
    if (st.drag == Drag::Move && isDrag && length(m - st.last) > 0) {
      Vec2 d = st.moved ? m - st.last : m - st.start;
      st.moved = true;
      for (int id : a.selection)
        if (Overlay q = overlayFor(a, id); q.valid) {
          Vec2 s = q.toCanvas.inverse().applyVector(d);
          setNum(a, *q.node, "X", get(*q.node, "X") + s.x);
          setNum(a, *q.node, "Y", get(*q.node, "Y") + s.y);
        }
      st.last = m;
    }
    if (st.drag == Drag::SelectBox && isDrag) {
      st.moved = true;
      Rect box;
      box.add(st.start), box.add(m);
      dl->AddRectFilled(iv(view.apply(box.min)), iv(view.apply(box.max)), ui::gold(24));
      dl->AddRect(iv(view.apply(box.min)), iv(view.apply(box.max)), ui::gold(200));
      if (ImGui::IsMouseReleased(0)) {
        std::map<int, Rect> all;  // what each object drew, copies included
        for (auto& it : a.graph.result()->items)
          if (Rect q = bounds(it.path); q.valid() && it.opacity >= 0.02f) all[it.source].add(q.min), all[it.source].add(q.max);
        for (auto& [id, q] : all)
          if (q.min.x >= box.min.x && q.min.y >= box.min.y && q.max.x <= box.max.x && q.max.y <= box.max.y)
            for (int k : picked(a, id)) a.selection.insert(k);
      }
    }
    if ((st.drag == Drag::ManyScale || st.drag == Drag::ManyRotate) && isDrag) {
      st.moved = true;
      float k = 1, deg = 0;
      Mat t;
      if (st.drag == Drag::ManyScale) {
        Vec2 was = st.start - st.fixed;
        k = std::clamp(dot(m - st.fixed, was) / std::max(1e-3f, dot(was, was)), 0.01f, 100.f);
        t = Mat::translate(st.fixed.x, st.fixed.y) * Mat::scaling(k, k) * Mat::translate(-st.fixed.x, -st.fixed.y);
      } else {
        Vec2 c = st.box.center(), p0 = st.start - c, p1 = m - c;
        deg = (std::atan2(p1.y, p1.x) - std::atan2(p0.y, p0.x)) * 180 / kPi;
        if (io.KeyShift) deg = std::round(deg / 15) * 15;
        t = Mat::translate(c.x, c.y) * Mat::rotate(deg * kPi / 180) * Mat::translate(-c.x, -c.y);
      }
      for (auto& part : st.parts) {
        Node* n = a.graph.find(part.before.id);
        if (!n || !part.toCanvas.invertible()) continue;
        // Each shape's own middle travels with the group; its size and angle follow.
        Vec2 at{get(part.before, "X"), get(part.before, "Y")}, mid = at;
        if (n->def->type == "path") mid = mid + bounds(part.before.path).center();
        Vec2 own;  // from X, Y to the middle, where that grows along
        if (n->def->type == "import" && n->art)
          if (const Rect& b = n->art->part((int)std::lround(part.before.live[4].n)).box; b.valid()) own = b.center() * (get(part.before, "Size") / kArtSize);
        mid = mid + own;
        Vec2 d = part.toCanvas.inverse().apply(t.apply(part.toCanvas.apply(mid))) - mid - own * (k - 1);
        setNum(a, *n, "X", at.x + d.x), setNum(a, *n, "Y", at.y + d.y);
        const bool flipped = part.toCanvas.a * part.toCanvas.d - part.toCanvas.b * part.toCanvas.c < 0;
        if (deg != 0) setNum(a, *n, "Rotation", std::remainder(get(part.before, "Rotation") + (flipped ? -deg : deg), 360.f));
        if (k != 1)
          for (const char* size : {"Width", "Height", "Radius", "Corner", "Scale", "Size"})
            if (pinOf(*n, size) >= 0) setNum(a, *n, size, get(part.before, size) * k);
      }
    }
    if (st.drag == Drag::Rotate && o.node) {
      // Measure in the node's output space, so transforms further along don't matter.
      Mat down = st.beforeDown.inverse();
      Mat own = down * st.beforeLocal;
      Vec2 c = own.apply(lb.center()), p0 = down.apply(st.start) - c, p1 = down.apply(m) - c;
      float deg = (std::atan2(p1.y, p1.x) - std::atan2(p0.y, p0.x)) * 180 / kPi + get(st.before, "Rotation");
      if (io.KeyShift) deg = std::round(deg / 15) * 15;
      deg = std::remainder(deg, 360.f);
      setNum(a, *o.node, "Rotation", deg);
    }
    if (st.drag == Drag::Corner && o.node) {
      Vec2 q = st.beforeLocal.inverse().apply(m);
      const std::string& type = o.node->def->type;
      if (type == "rect" || type == "ellipse") {
        Vec2 size{std::fabs(q.x - st.fixed.x), std::fabs(q.y - st.fixed.y)};
        float w0 = get(st.before, "Width"), h0 = get(st.before, "Height");
        if (io.KeyShift && w0 > 0 && h0 > 0) {
          float k = std::max(size.x / w0, size.y / h0);
          q = st.fixed + Vec2{std::copysign(w0 * k, q.x - st.fixed.x), std::copysign(h0 * k, q.y - st.fixed.y)};
          size = {w0 * k, h0 * k};
        }
        Vec2 mid = (st.beforeDown.inverse() * st.beforeLocal).apply((q + st.fixed) * 0.5f);
        if (setNum(a, *o.node, "Width", size.x) && setNum(a, *o.node, "Height", size.y))
          setNum(a, *o.node, "X", mid.x), setNum(a, *o.node, "Y", mid.y);
      } else {  // sized from the middle
        Vec2 c = type == "path" ? bounds(st.before.path).center() : Vec2{};
        float was = length(st.beforeLocal.inverse().apply(st.start) - c), now = length(q - c);
        const char* name = type == "path" ? "Scale" : "Radius";
        if (type == "waveform") name = "Width";
        if (type == "import") name = "Size";
        if (was > 1e-3f) setNum(a, *o.node, name, std::max(0.01f, get(st.before, name) * now / was));
      }
    }
  }

  // ================= Node tool =================
  if (a.tool == Tool::Node) {
    bool path = o.valid && o.node->def->type == "path";
    if (!path && click) {
      int hit = hitItem(a, m, 4 / a.zoom);
      if (hit != sel) a.select(hit), a.anchors.clear();
      if (Node* n = a.graph.find(hit); n && n->def->type != "path") a.say("This is a live shape. Press Ctrl+Shift+C to turn it into an editable path.");
    } else if (path) {
      Mat lv = view * o.local;
      auto& P = o.node->path;
      // What is on screen, with the path's Point nodes at work.
      bool same = o.node->moved.size() == P.size();
      for (size_t c = 0; same && c < P.size(); c++) same = o.node->moved[c].pts.size() == P[c].pts.size();
      const Path L = same ? o.node->moved : P;
      std::set<int> noded;
      for (Node* n : a.graph.pointNodes(o.node->id)) noded.insert(n->points.begin(), n->points.end());
      struct Hit { Drag k; int c, i; } hit{Drag::None, 0, 0};
      float best = grab;
      auto test = [&](Vec2 p, Drag k, int c, int i) {
        float d = length(mouse - p);
        if (d < best) best = d, hit = {k, c, i};
      };
      for (int c = 0; c < (int)P.size(); c++)
        for (int i = 0; i < (int)P[c].pts.size(); i++) {
          auto& q = L[c].pts[i];
          bool on = a.anchors.count({c, i});
          Vec2 s = lv.apply(q.p);
          if (on) {
            for (bool out : {false, true}) {
              Vec2 h = out ? q.out : q.in;
              if (length(h) < 1e-3f) continue;
              Vec2 e = lv.apply(q.p + h);
              dl->AddLine(iv(s), iv(e), ui::gold(190), 1);
              dl->AddCircleFilled(iv(e), px(3.6f), IM_COL32_WHITE);
              dl->AddCircle(iv(e), px(3.6f), ui::kAccent, 0, 1.5f);
              test(e, out ? Drag::HandleOut : Drag::HandleIn, c, i);
            }
          }
          if (q.id && noded.count(q.id)) dl->AddCircle(iv(s), px(7.5f), kEdge, 0, px(3)), dl->AddCircle(iv(s), px(7.5f), ui::kGoldBright, 0, px(1.4f));
          square(dl, s, px(3.6f), on);
        }
      for (int c = 0; c < (int)P.size(); c++)  // anchors win over handles
        for (int i = 0; i < (int)P[c].pts.size(); i++)
          if (float d = length(mouse - lv.apply(L[c].pts[i].p)); d < grab && (hit.k == Drag::None || d <= best + 1)) hit = {Drag::Anchor, c, i}, best = d;

      if (dbl && hit.k == Drag::Anchor) {  // sharp <-> smooth
        auto& q = P[hit.c].pts[hit.i];
        a.anchors = {{hit.c, hit.i}};
        a.smoothPoints(length(q.in) + length(q.out) <= 1e-3f);
        st.drag = Drag::None;
      } else if (dbl) {
        int c, s;
        float t, d;
        Vec2 q = o.local.inverse().apply(m);
        if (nearestOnPath(L, q, c, s, t, d) && d * o.local.scale() * a.zoom < grab) {
          int i = insertAnchor(P[c], s, t);
          a.anchors = {{c, i}};
          a.touch();
        }
      } else if (click) {
        if (hit.k != Drag::None) {
          if (hit.k == Drag::Anchor) {
            if (io.KeyShift) {
              if (!a.anchors.erase({hit.c, hit.i})) a.anchors.insert({hit.c, hit.i});
            } else if (!a.anchors.count({hit.c, hit.i}) || a.anchors.size() == 1) {
              a.anchors = {{hit.c, hit.i}};
              int show = o.node->id;  // its own settings in Properties, if it has a node
              if (const int id = P[hit.c].pts[hit.i].id)
                for (Node* n : a.graph.pointNodes(show, id))
                  if (n->points.size() == 1) show = n->id;
              a.select(show);
            }
          }
          begin(hit.k), st.contour = hit.c, st.anchor = hit.i;
        } else {
          int other = hitItem(a, m, 4 / a.zoom);
          int c, s;
          float t, d = 1e9f;
          nearestOnPath(L, o.local.inverse().apply(m), c, s, t, d);
          bool near = d * o.local.scale() * a.zoom < grab;
          if (near) {
            int n = (int)P[c].pts.size();
            a.anchors = {{c, s}, {c, (s + 1) % n}};
            begin(Drag::Anchor);
          } else if (other && other != sel) a.select(other), a.anchors.clear();
          else {
            if (!io.KeyShift) a.anchors.clear();
            begin(Drag::Marquee);
          }
        }
      }
      if (st.drag == Drag::Anchor && length(m - st.start) * a.zoom > px(2)) dragAnchors(a, o, m);
      if ((st.drag == Drag::HandleIn || st.drag == Drag::HandleOut) && st.contour < (int)P.size() && st.anchor < (int)P[st.contour].pts.size()) {
        auto& q = P[st.contour].pts[st.anchor];
        auto& was = st.before.path[st.contour].pts[st.anchor];
        bool out = st.drag == Drag::HandleOut;
        // Measured from where things show, less what its node adds.
        const Anchor& now = L[st.contour].pts[st.anchor];
        Vec2 h = o.local.inverse().apply(m) - now.p - (out ? now.out - q.out : now.in - q.in);
        if (io.KeyShift) h = snapAngle(h);
        Vec2 &mine = out ? q.out : q.in, &other = out ? q.in : q.out, wm = out ? was.out : was.in, wo = out ? was.in : was.out;
        mine = h;
        // A smooth point stays smooth; hold Alt to break it into a corner.
        bool smooth = length(wm) > 1e-3f && length(wo) > 1e-3f && dot(normalize(wm), normalize(wo)) < -0.995f;
        if (smooth && !io.KeyAlt) other = normalize(h) * -length(wo);
        else if (!smooth || io.KeyAlt)
          for (Node* n : a.graph.pointNodes(o.node->id, q.id))
            if (int k = n->inputIndex("Smooth"); k >= 0) n->in[k].n = 0;
        if (auto [x, y] = heldByWire(a, o.node->id, q.id, out ? "Handle 2 X" : "Handle 1 X", out ? "Handle 2 Y" : "Handle 1 Y"); x || y) {
          if (x) mine.x = wm.x;
          if (y) mine.y = wm.y;
          a.say("A wire sets this handle. Disconnect it to drag the handle here.");
        }
        a.touch();
      }
      if (st.drag == Drag::Marquee) {
        Vec2 s = view.apply(st.start);
        ImVec2 lo{std::min(s.x, mouse.x), std::min(s.y, mouse.y)}, hi{std::max(s.x, mouse.x), std::max(s.y, mouse.y)};
        dl->AddRectFilled(lo, hi, ui::gold(30)), dl->AddRect(lo, hi, ui::kAccent);
        for (int c = 0; c < (int)P.size(); c++)
          for (int i = 0; i < (int)P[c].pts.size(); i++) {
            Vec2 q = lv.apply(L[c].pts[i].p);
            if (q.x > lo.x && q.x < hi.x && q.y > lo.y && q.y < hi.y) a.anchors.insert({c, i});
          }
      }
      if (hovered && ImGui::IsMouseClicked(1)) {
        if (hit.k == Drag::Anchor && !a.anchors.count({hit.c, hit.i})) a.anchors = {{hit.c, hit.i}};
        ImGui::OpenPopup("points");
      }
      pointMenu(a, o.node->id, noded);
      if (!a.anchors.empty() && !io.WantTextInput && !a.graphFocused && (ImGui::IsKeyPressed(ImGuiKey_Delete) || ImGui::IsKeyPressed(ImGuiKey_Backspace))) a.deletePoints();
    }
  }

  // ================= Pen =================
  if (a.tool == Tool::Pen) {
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_None), dl->AddLine({mouse.x - px(7), mouse.y}, {mouse.x + px(7), mouse.y}, IM_COL32_WHITE, 1.5f), dl->AddLine({mouse.x, mouse.y - px(7)}, {mouse.x, mouse.y + px(7)}, IM_COL32_WHITE, 1.5f);
    auto& k = a.pen.pts;
    Vec2 at = m;
    if (io.KeyShift && !k.empty() && st.drag == Drag::None) at = k.back().p + snapAngle(m - k.back().p);
    bool overFirst = k.size() > 1 && length(mouse - view.apply(k[0].p)) < grab;
    if (click) {
      if (overFirst) {
        st.contour = 1;  // closing: dragging now shapes the last curve
        begin(Drag::PenHandle);
      } else {
        k.push_back({at, {}, {}});
        st.contour = 0;
        begin(Drag::PenHandle);
      }
    }
    if (st.drag == Drag::PenHandle && !k.empty()) {
      Anchor& q = st.contour ? k[0] : k.back();
      Vec2 h = m - q.p;
      if (io.KeyShift) h = snapAngle(h);
      if (length(h) * a.zoom > px(4)) {
        if (st.contour) q.in = h * -1;
        else q.out = h, q.in = h * -1;
      }
      if (!ImGui::IsMouseDown(0)) {
        st.drag = Drag::None;
        if (st.contour) a.finishPen(true);
      }
    } else if (!k.empty() && hovered && !overFirst) {
      Vec2 q[4] = {k.back().p, k.back().p + k.back().out, at, at};
      for (auto& v : q) v = view.apply(v);
      dl->AddBezierCubic(iv(q[0]), iv(q[1]), iv(q[2]), iv(q[3]), ui::gold(120), px(1.3f));
    }
    if (!k.empty()) {
      drawOutline(dl, {a.pen}, view, ui::kAccent, px(1.6f));
      for (auto& q : k) square(dl, view.apply(q.p), px(3.6f), false);
      Anchor& q = k.back();
      if (length(q.out) > 0) {
        Vec2 s = view.apply(q.p), e1 = view.apply(q.p + q.out), e2 = view.apply(q.p + q.in);
        dl->AddLine(iv(e1), iv(e2), ui::gold(190), 1);
        dl->AddCircleFilled(iv(e1), px(3.4f), IM_COL32_WHITE), dl->AddCircleFilled(iv(e2), px(3.4f), IM_COL32_WHITE);
        square(dl, s, px(3.6f), true);
      }
      if (overFirst) dl->AddCircle(iv(view.apply(k[0].p)), px(8), IM_COL32_WHITE, 0, 1.5f);
      if (!io.WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_Escape)) a.finishPen(false);
        else if (ImGui::IsKeyPressed(ImGuiKey_Backspace)) k.pop_back();
      }
    }
  }

  // ================= Shape tools: drag out a box =================
  if (const char* type = createType(a.tool)) {
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    if (click) st.drag = Drag::Create, st.start = m, st.creating = 0;
    if (st.drag == Drag::Create) {
      Vec2 d = m - st.start;
      if (!st.creating && length(d) * a.zoom > px(4)) {
        Color line = a.stroke;
        line.a = 0;
        st.creating = placeObject(a.graph, type, a.fill, line, a.strokeWidth)->id;
        a.select(st.creating);
        a.reveal = st.creating;
      }
      if (Node* n = a.graph.find(st.creating)) {
        bool radial = a.tool == Tool::Polygon || a.tool == Tool::Star;
        if (io.KeyShift && !radial) {
          float s = std::max(std::fabs(d.x), std::fabs(d.y));
          d = {std::copysign(s, d.x), std::copysign(s, d.y)};
        }
        Vec2 c = radial || io.KeyAlt ? st.start : st.start + d * 0.5f;
        float k = io.KeyAlt && !radial ? 2.f : 1.f;
        setNum(a, *n, "X", c.x), setNum(a, *n, "Y", c.y);
        if (radial) setNum(a, *n, "Radius", length(d));
        else setNum(a, *n, "Width", std::fabs(d.x) * k), setNum(a, *n, "Height", std::fabs(d.y) * k);
      }
      if (!ImGui::IsMouseDown(0) && st.creating) a.setTool(Tool::Select);
    }
  }
  if (!ImGui::IsMouseDown(0) && !ImGui::IsMouseDown(2)) st.drag = Drag::None;
}

static unsigned renderView(App& a, int slot, Vec2 size, bool dim, Color surround) {
  Renderer::View v;
  v.width = (int)size.x, v.height = (int)size.y;
  v.canvasToPixels = Mat::translate(a.pan.x, a.pan.y) * Mat::scaling(a.zoom, a.zoom);
  v.dimOutside = dim;
  v.surround = surround;
  Color bg = a.graph.background();
  return a.renderer.render(slot, *a.graph.result(), bg, {a.graph.width, a.graph.height}, v);
}
static void fit(App& a, Vec2 size, float margin) {
  a.zoom = std::max(0.02f, std::min((size.x - margin * 2) / a.graph.width, (size.y - margin * 2) / a.graph.height));
  a.pan = (size - Vec2{a.graph.width, a.graph.height} * a.zoom) * 0.5f;
}

void App::selectAll() {
  const Node* n = editedPath();
  if (!graphFocused && tool == Tool::Node && n) {  // every point of the path being edited
    for (int c = 0; c < (int)n->path.size(); c++)
      for (int i = 0; i < (int)n->path[c].pts.size(); i++) anchors.insert({c, i});
    return;
  }
  selection.clear(), anchors.clear();
  if (graphFocused) {
    for (auto& k : graph.nodes) selection.insert(k->id);
    return;
  }
  insideGroup = 0;
  for (auto& it : graph.result()->items)
    for (int id : picked(*this, it.source)) selection.insert(id);
}
void App::deselectAll() { selection.clear(), anchors.clear(), insideGroup = 0; }

// The selected objects, with a closed group as one.
static std::vector<std::set<int>> selectedUnits(const App& a) {
  std::vector<std::set<int>> units;
  std::set<int> seen;
  for (int id : a.selection) {
    Node* n = a.graph.find(id);
    if (!n || n->def->category != "Objects" || seen.count(id)) continue;
    std::set<int> u;
    for (int k : picked(a, id))
      if (Node* m = a.graph.find(k); m && m->def->category == "Objects") u.insert(k);
    seen.insert(u.begin(), u.end());
    units.push_back(u);
  }
  return units;
}
void App::arrangeSelection(Arrange how) {
  auto units = selectedUnits(*this);
  ArrangeOptions o = arrangeBy;
  const bool spacing = how == Arrange::SpaceAcross || how == Arrange::SpaceDown;
  if (spacing) lastSpacing = how;
  if (units.empty()) return say("Select the shapes to line up first");
  if (units.size() == 1) o.toCanvas = true, o.exact = false;  // nothing else to line up with
  if (spacing && units.size() == 2 && !o.exact && !o.toCanvas) return say("Even gaps need three shapes. For two, switch to an exact gap.");
  auto r = arrange(graph, units, how, o);
  if (r.placed) touch();
  if (!r.held) return;
  std::string who = r.held == 1 ? "1 shape" : std::to_string(r.held) + " shapes";
  if (!r.placed) say(who + " stayed: a wire sets the position. Disconnect X or Y to move it here.");
  else if (spacing || o.toCanvas) say(who + " stayed: a wire sets the position.");
  else say("A wire sets the position of " + who + ", so the rest lined up with it.");
}

struct ArrangeItem { Arrange how; const char *name, *tip; };
static const ArrangeItem kArrange[] = {
    {Arrange::Left, "Align left", "Align left edges"},         {Arrange::Center, "Align center", "Align centers across"},
    {Arrange::Right, "Align right", "Align right edges"},      {Arrange::Top, "Align top", "Align top edges"},
    {Arrange::Middle, "Align middle", "Align middles up and down"}, {Arrange::Bottom, "Align bottom", "Align bottom edges"},
    {Arrange::SpaceAcross, "Space across", "Equal gaps from left to right"}, {Arrange::SpaceDown, "Space down", "Equal gaps from top to bottom"}};

void arrangeMenu(App& a) {
  if (!ImGui::BeginMenu("Align and space", !a.selection.empty())) return;
  for (auto& k : kArrange) {
    if (k.how == Arrange::SpaceAcross) ImGui::Separator();
    if (ImGui::MenuItem(k.name)) a.arrangeSelection(k.how);
  }
  ImGui::Separator();
  if (ImGui::MenuItem("To each other", nullptr, !a.arrangeBy.toCanvas)) a.arrangeBy.toCanvas = false;
  if (ImGui::MenuItem("To the canvas", nullptr, a.arrangeBy.toCanvas)) a.arrangeBy.toCanvas = true;
  ImGui::EndMenu();
}

static bool arrangeButton(const ArrangeItem& k) {
  const float s = ImGui::GetFrameHeight();
  ImGui::PushID(k.name);
  ImVec2 p = ImGui::GetCursorScreenPos();
  bool hit = ImGui::Button("##a", {s + px(2), s});
  ui::tooltip(k.tip);
  ImGui::PopID();
  auto* dl = ImGui::GetWindowDrawList();
  const ImU32 line = ImGui::GetColorU32(ui::kGold), bar = ImGui::GetColorU32(ui::kText);
  const bool down = k.how == Arrange::Top || k.how == Arrange::Middle || k.how == Arrange::Bottom || k.how == Arrange::SpaceDown;
  const float u = s / 16;
  p.x += px(1);
  // Drawn for the "across" kinds; the others swap x and y.
  auto box = [&](float x0, float y0, float x1, float y1, ImU32 c) {
    if (down) std::swap(x0, y0), std::swap(x1, y1);
    dl->AddRectFilled({std::round(p.x + x0 * u), std::round(p.y + y0 * u)}, {std::round(p.x + x1 * u), std::round(p.y + y1 * u)}, c);
  };
  if (k.how == Arrange::SpaceAcross || k.how == Arrange::SpaceDown) {
    box(3, 3, 4, 13, line), box(12, 3, 13, 13, line), box(6.5f, 5, 9.5f, 11, bar);
    return hit;
  }
  const int side = (int)k.how % 3;  // start, middle, end
  const float at = side == 0 ? 3.f : side == 1 ? 7.5f : 12.f;
  for (auto [len, y] : {std::pair{9.f, 4.f}, {5.f, 9.f}}) {
    float x = side == 0 ? 4.5f : side == 1 ? 8 - len / 2 : 11.5f - len;
    box(x, y, x + len, y + 3, bar);
  }
  box(at, 2, at + 1, 14, line);
  return hit;
}

static const struct { Combine how; const char *name, *tip; } kCombine[] = {
    {Combine::Union, "Union", "Union: join the shapes into one"}, {Combine::FrontCuts, "Subtract", "Subtract: the shape in front cuts the one behind it. Click again to cut the other way round."},
    {Combine::Intersect, "Intersect", "Intersect: keep only where they overlap"}, {Combine::Exclude, "Exclude", "Exclude: keep only where they do not overlap"}};
static std::string shapeName(const App& a, int node) {  // after the object it starts with, not its last effect
  const Node* n = a.graph.find(node);
  for (int hop = 0; n && hop < 64 && n->def->category != "Objects"; hop++) {
    const Link* l = n->in.empty() || n->pin(0).type != Type::Shape ? nullptr : a.graph.linkInto(n->id, 0);
    if (!l) break;
    n = a.graph.find(l->from);
  }
  return n ? n->title() : "";
}
void combineMenu(App& a) {
  const auto top = combinable(a.graph, a.selection);
  const bool two = top.size() == 2, any = !top.empty();
  std::string back = two ? shapeName(a, top[0]) : "", front = two ? shapeName(a, top[1]) : "";
  if (back == front) back = front = "";
  auto item = [&](const std::string& text, const char* tip, Combine how) {
    if (ImGui::MenuItem(text.c_str(), nullptr, false, any)) a.combineSelection(how);
    ui::tooltip(tip);
  };
  item("Union", kCombine[0].tip, Combine::Union);
  if (top.size() == 1) item("Subtract", "Choose it again to cut the other way round", Combine::FrontCuts);
  else {
    item(front.empty() ? "Subtract: front cuts back" : "Subtract: " + front + " cuts " + back, "The one behind stays and keeps its colors", Combine::FrontCuts);
    item(front.empty() ? "Subtract: back cuts front" : "Subtract: " + back + " cuts " + front, "The one in front stays and keeps its colors", Combine::BackCuts);
  }
  item("Intersect", kCombine[2].tip, Combine::Intersect);
  item("Exclude", kCombine[3].tip, Combine::Exclude);
}
static bool combineButton(int k) {
  const float s = ImGui::GetFrameHeight(), u = s / 16;
  ImGui::PushID(kCombine[k].name);
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const bool hit = ImGui::Button("##c", {s + px(2), s});
  ui::tooltip(kCombine[k].tip);
  ImGui::PopID();
  auto* dl = ImGui::GetWindowDrawList();
  const ImU32 line = ImGui::GetColorU32(ui::kGold), fill = ImGui::GetColorU32(ui::kText);
  auto box = [&](float x0, float y0, float x1, float y1, ImU32 c) { dl->AddRectFilled({std::round(p.x + px(1) + x0 * u), std::round(p.y + y0 * u)}, {std::round(p.x + px(1) + x1 * u), std::round(p.y + y1 * u)}, c); };
  auto frame = [&](float x0, float y0, float x1, float y1) { box(x0, y0, x1, y0 + 1, line), box(x0, y1 - 1, x1, y1, line), box(x0, y0, x0 + 1, y1, line), box(x1 - 1, y0, x1, y1, line); };
  // Two overlapping squares: what stays is filled.
  if (k == 0) box(3, 3, 10, 10, fill), box(6, 6, 13, 13, fill);
  if (k == 1) box(3, 3, 10, 6, fill), box(3, 6, 6, 10, fill), frame(6, 6, 13, 13);
  if (k == 2) frame(3, 3, 10, 10), frame(6, 6, 13, 13), box(6, 6, 10, 10, fill);
  if (k == 3) box(3, 3, 10, 6, fill), box(3, 6, 6, 10, fill), box(10, 6, 13, 13, fill), box(6, 10, 10, 13, fill);
  return hit;
}

// Right-click on the picture with any tool but Edit points and Pen.
static void shapeMenu(App& a) {
  static Vec2 at;
  if (!ImGui::BeginPopup("shapes")) return;
  if (ImGui::IsWindowAppearing()) at = st.menuAt;
  const bool any = !a.selection.empty();
  if (ImGui::MenuItem("Cut", "Ctrl+X", false, any)) a.cutSelection();
  if (ImGui::MenuItem("Copy", "Ctrl+C", false, any)) a.copySelection();
  if (ImGui::MenuItem("Paste here")) a.paste(App::PasteAs::At, at);
  if (ImGui::MenuItem("Paste in place", "Ctrl+Shift+V")) a.paste(App::PasteAs::InPlace);
  if (ImGui::MenuItem("Duplicate", "Ctrl+D", false, any)) a.duplicateSelection();
  if (ImGui::MenuItem("Delete", "Del", false, any)) a.deleteSelection();
  ImGui::Separator();
  combineMenu(a);
  ImGui::Separator();
  arrangeMenu(a);
  if (ImGui::MenuItem("Group", "Ctrl+G", false, any)) a.groupSelection();
  if (ImGui::MenuItem("Ungroup", "Ctrl+Shift+G", false, a.graph.groupOf(a.selection) != 0)) a.ungroupSelection();
  if (Node* n = a.graph.find(a.primary()); n && n->def->type == "path") {
    if (ImGui::MenuItem("Edit points", "A")) a.setTool(Tool::Node);
  } else if (ImGui::MenuItem("Convert to path", "Ctrl+Shift+C", false, n != nullptr)) a.convertToPath();
  ImGui::Separator();
  if (ImGui::MenuItem("Select all", "Ctrl+A")) a.graphFocused = false, a.selectAll();
  ImGui::EndPopup();
}

// The row above the picture.
static void arrangeBar(App& a) {
  auto& style = ImGui::GetStyle();
  const float right = ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - px(6);
  auto next = [&](float width, float space) {  // wraps in a narrow panel
    ImGui::SameLine(0, space);
    if (ImGui::GetCursorScreenPos().x + width > right) ImGui::NewLine(), ImGui::SetCursorPosX(px(8));
  };
  auto wide = [&](const char* t) { return ImGui::CalcTextSize(t).x + style.FramePadding.x * 2; };
  const float s = ImGui::GetFrameHeight() + px(2), g = px(3), gap = px(12);
  ImGui::SetCursorPos({px(8), ImGui::GetCursorPosY() + px(5)});
  if (ui::smallButton("Select all", "Every shape (Ctrl+A)")) a.graphFocused = false, a.selectAll();
  next(wide("Deselect"), g);
  ImGui::BeginDisabled(a.selection.empty());
  if (ui::smallButton("Deselect", "Ctrl+Shift+A, or Esc")) a.deselectAll();
  ImGui::EndDisabled();
  next(s * 6 + g * 7 + wide("To the canvas"), gap);
  const bool any = !a.selection.empty();
  if (ui::smallButton(a.arrangeBy.toCanvas ? "To the canvas###by" : "To each other###by", "What the shapes line up with. Click to switch.", a.arrangeBy.toCanvas)) a.arrangeBy.toCanvas = !a.arrangeBy.toCanvas;
  for (auto& k : kArrange) {
    if (k.how == Arrange::SpaceAcross) next(s * 2 + g * 2 + wide("Even gaps") + px(70), gap);
    else ImGui::SameLine(0, k.how == Arrange::Top ? px(8) : g);
    ImGui::BeginDisabled(!any);
    if (arrangeButton(k)) a.arrangeSelection(k.how);
    ImGui::EndDisabled();
  }
  ImGui::SameLine(0, g);
  if (ui::smallButton(a.arrangeBy.exact ? "Gap###gap" : "Even gaps###gap", "Share the room evenly, or keep an exact gap. Click to switch.", a.arrangeBy.exact)) a.arrangeBy.exact = !a.arrangeBy.exact;
  if (a.arrangeBy.exact) {
    ImGui::SameLine(0, g);
    ImGui::SetNextItemWidth(px(66));
    if (ImGui::DragFloat("##px", &a.arrangeBy.gap, 1, -2000, 2000, "%.4g px") && selectedUnits(a).size() > 1) a.arrangeSelection(a.lastSpacing);
  }
  next(s * 4 + g * 3, gap);
  ImGui::BeginDisabled(a.selection.size() < 2 && !(a.primary() && combinedWith(a, a.primary()).size() > 1));
  for (int k = 0; k < 4; k++) {
    if (k) ImGui::SameLine(0, g);
    if (combineButton(k)) a.graphFocused = false, a.combineSelection(kCombine[k].how);
  }
  ImGui::EndDisabled();
  ImGui::SetCursorPosY(ImGui::GetCursorPosY() + px(1));
}

void drawCanvas(App& a) {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::Begin("Canvas", nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar();
  if (ImGui::GetFrameCount() < 5) ImGui::SetWindowFocus(), a.graphFocused = false;  // keys start out meaning the canvas
  if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows)) a.graphFocused = false;
  arrangeBar(a);
  Vec2 size = vv(ImGui::GetContentRegionAvail()), origin = vv(ImGui::GetCursorScreenPos());
  size = {std::max(16.f, std::floor(size.x)), std::max(16.f, std::floor(size.y))};
  static Vec2 lastSize;
  static bool stayFitted = false;
  if (a.fitCanvas || (stayFitted && length(size - lastSize) > 0)) fit(a, size, px(20)), stayFitted = true;
  a.fitCanvas = false;
  lastSize = size;
  float z = a.zoom;
  Vec2 p = a.pan;
  unsigned tex = renderView(a, 0, size, true, {0.055f, 0.055f, 0.058f, 1});
  ImGui::InvisibleButton("surface", iv(size), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
  bool hovered = ImGui::IsItemHovered() || (ImGui::IsItemActive() && ImGui::IsMouseHoveringRect(iv(origin), iv(origin + size)));
  if (ImGui::IsItemActivated()) ImGui::SetWindowFocus();
  auto* dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(iv(origin), iv(origin + size), true);
  dl->AddImage((ImTextureID)(intptr_t)tex, iv(origin), iv(origin + size), {0, 1}, {1, 0});
  Vec2 c0 = origin + a.pan, c1 = c0 + Vec2{a.graph.width, a.graph.height} * a.zoom;
  dl->AddRect(iv(c0), iv(c1), IM_COL32(255, 255, 255, 40));
  interact(a, dl, origin, hovered);
  if (hovered && ImGui::IsMouseClicked(1) && a.tool != Tool::Pen && (a.tool != Tool::Node || !a.editedPath())) {
    st.menuAt = (vv(ImGui::GetIO().MousePos) - origin - a.pan) * (1 / a.zoom);
    const int hit = hitItem(a, st.menuAt, 4 / a.zoom);
    if (hit && !a.selection.count(hit)) a.selection = picked(a, hit);
    a.graphFocused = false;
    ImGui::SetWindowFocus(), ImGui::OpenPopup("shapes");
  }
  shapeMenu(a);
  if (a.zoom != z || length(a.pan - p) > 0) stayFitted = false;
  if (Vec2 q = a.droppedAt - origin; !a.dropped.empty() && q.x >= 0 && q.y >= 0 && q.x < size.x && q.y < size.y) {
    a.importArt(a.dropped[0], {0, (q - a.pan) * (1 / a.zoom), {}});
    a.dropped.clear();
  }

  char info[64];
  snprintf(info, sizeof info, "%.0f x %.0f   %.0f%%", a.graph.width, a.graph.height, a.zoom * 100);
  dl->AddText({origin.x + px(10), origin.y + size.y - px(24)}, ui::kDim, info);
  if (a.graph.result()->items.empty() && a.pen.pts.empty()) {
    const char* hint = "Pick the Pen or a shape on the left and draw here.";
    ImVec2 t = ImGui::CalcTextSize(hint);
    dl->AddText({(c0.x + c1.x - t.x) / 2, (c0.y + c1.y - t.y) / 2}, ui::kDim, hint);
  }
  dl->PopClipRect();
  ImGui::End();
}

void drawOutputOnly(App& a) {
  const ImGuiViewport* vp = ImGui::GetMainViewport();
  float z = a.zoom;
  Vec2 p = a.pan, size = vv(vp->Size);
  fit(a, size, 0);
  unsigned tex = renderView(a, 2, size, false, {0, 0, 0, 1});
  a.zoom = z, a.pan = p;
  ImGui::GetBackgroundDrawList()->AddImage((ImTextureID)(intptr_t)tex, vp->Pos, {vp->Pos.x + size.x, vp->Pos.y + size.y}, {0, 1}, {1, 0});
  ImGui::SetMouseCursor(ImGuiMouseCursor_None);
}
}  // namespace pp
