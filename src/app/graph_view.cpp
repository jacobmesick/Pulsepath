// The node graph, drawn beside the canvas.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <utility>

#include "app.h"
#include "imgui_internal.h"

namespace pp {
using ui::px;
static ImVec2 iv(Vec2 v) { return {v.x, v.y}; }
static Vec2 vv(ImVec2 v) { return {v.x, v.y}; }

namespace {
constexpr float kWidth = 210, kTitle = 27, kRow = 25;
struct PinRef {
  int node = 0, pin = 0;
  bool out = false;
  bool operator==(const PinRef&) const = default;
};
struct PinHash {
  size_t operator()(const PinRef& p) const { return std::hash<uint64_t>()((uint64_t)(uint32_t)p.node << 32 | (uint32_t)p.pin << 1 | p.out); }
};
struct State {
  std::unordered_map<PinRef, Vec2, PinHash> pins;  // screen positions this frame
  std::unordered_map<PinRef, ImRect, PinHash> rows;  // the whole line of each pin, which also takes a dropped wire
  PinRef wire;                  // being dragged; node 0 means none
  bool marquee = false, moving = false, panning = false;
  Vec2 marqueeStart, addAt;
  PinRef addFrom;
  char search[64] = "";
  bool openAdd = false;
} st;

bool inputShown(const App& a, const Node& n, int i) {
  return !n.collapsed || n.pin(i).type == Type::Shape || a.graph.linkInto(n.id, i);
}
float heightOf(const App& a, const Node& n) {
  int rows = (int)n.out.size();
  for (int i = 0; i < (int)n.in.size(); i++) rows += inputShown(a, n, i);
  return kTitle + rows * kRow + 6;
}

// --- groups: where things are, and what a closed one shows ---
Group* closedOver(App& a, const Node& n) {  // the outermost closed group that hides this node
  Group* hit = nullptr;
  for (Group* g = a.graph.findGroup(n.group); g; g = a.graph.findGroup(g->parent))
    if (!g->open) hit = g;
  return hit;
}
struct BoxRows {
  std::vector<std::pair<int, int>> out, in;  // (node, pin)
};
BoxRows rowsOf(const App& a, const Group& g) {
  const Graph& k = a.graph;
  BoxRows r;
  auto m = k.members(g.id);
  std::set<int> in(m.begin(), m.end());
  auto add = [](auto& v, std::pair<int, int> p) { if (std::find(v.begin(), v.end(), p) == v.end()) v.push_back(p); };
  for (int id : m) {
    Node* n = k.find(id);
    for (int i = 0; i < (int)n->out.size(); i++) {
      bool used = false, leaves = false;
      for (auto& l : k.links)
        if (l.from == id && l.fromPin == i) used = true, leaves |= !in.count(l.to);
      if (leaves || (!used && n->def->out[i].type == Type::Shape)) add(r.out, {id, i});
    }
    for (int i = 0; i < (int)n->in.size(); i++) {
      const Link* l = k.linkInto(id, i);
      if (l ? !in.count(l->from) : n->pin(i).type == Type::Shape) add(r.in, {id, i});
    }
  }
  for (auto& s : g.shown)
    if (const Link* l = k.linkInto(s.first, s.second); !l || !in.count(l->from)) add(r.in, s);
  return r;
}
Rect boxRect(const App& a, const Group& g) {
  Vec2 at{1e9f, 1e9f};  // where its leftmost node is, so it never lands on a node outside the group
  for (int id : a.graph.members(g.id))
    if (Vec2 p = a.graph.find(id)->pos; p.x < at.x || (p.x == at.x && p.y < at.y)) at = p;
  BoxRows r = rowsOf(a, g);
  Rect q;
  q.add(at), q.add(at + Vec2{kWidth, kTitle + (r.out.size() + r.in.size()) * kRow + 6});
  return q;
}
Rect rectOf(App& a, const Node& n) {  // of the node, or of the closed group it is in
  if (Group* g = closedOver(a, n)) return boxRect(a, *g);
  Rect q;
  q.add(n.pos), q.add(n.pos + Vec2{kWidth, heightOf(a, n)});
  return q;
}
Rect frameRect(App& a, const Group& g) {
  Rect q;
  for (int id : a.graph.members(g.id)) {
    Node& n = *a.graph.find(id);
    Rect k = rectOf(a, n);
    int depth = 1;  // room for the frames in between
    for (Group* p = a.graph.findGroup(n.group); p && p->id != g.id; p = a.graph.findGroup(p->parent)) depth += p->open;
    float pad = 14.f * depth;
    q.add(k.min - Vec2{pad, pad + (kTitle + 4) * depth}), q.add(k.max + Vec2{pad, pad});
  }
  return q;
}
bool visibleGroup(App& a, const Group& g) {
  for (Group* p = a.graph.findGroup(g.parent); p; p = a.graph.findGroup(p->parent))
    if (!p->open) return false;
  return true;
}

ImU32 categoryColor(const std::string& c) {
  if (c == "Audio" || c == "MIDI") return IM_COL32(112, 54, 42, 255);
  if (c == "Animation") return IM_COL32(50, 72, 104, 255);
  if (c == "Math" || c == "Logic") return IM_COL32(70, 70, 73, 255);
  if (c == "Style") return IM_COL32(98, 54, 76, 255);
  if (c == "Output") return IM_COL32(98, 96, 92, 255);
  return IM_COL32(32, 84, 80, 255);  // things that carry shapes
}
float bend(Vec2 a, Vec2 b, float zoom) { return std::clamp(std::fabs(b.x - a.x) * 0.5f, px(25) * zoom, px(140) * zoom); }
void bezier(ImDrawList* dl, Vec2 a, Vec2 b, ImU32 col, float w, float zoom) {
  float k = bend(a, b, zoom);
  ImRect box(std::min(a.x, b.x - k) - w, std::min(a.y, b.y) - w, std::max(a.x + k, b.x) + w, std::max(a.y, b.y) + w);
  if (!box.Overlaps({dl->GetClipRectMin(), dl->GetClipRectMax()})) return;
  dl->AddBezierCubic(iv(a), iv(a + Vec2{k, 0}), iv(b - Vec2{k, 0}), iv(b), col, w);
}
void pinMenu(App& a, Node& n, int i) {
  const Pin& p = n.pin(i);
  if (wireOnly(p.type)) return;
  if (!ImGui::BeginPopup("pinmenu", ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings)) return;
  ImGui::PushFont(nullptr, ui::kFontSize);
  bool on = a.graph.controlFor(n.id, i);
  if (ImGui::MenuItem(on ? "Remove from Properties panel" : "Put on Properties panel")) {
    on ? a.graph.unexpose(n.id, i) : (void)a.graph.expose(n.id, i);
    a.touch();
  }
  if (ImGui::MenuItem("Learn MIDI")) {
    Control* c = a.graph.expose(n.id, i);
    a.graph.learning = (int)(c - a.graph.controls.data());
    a.touch();
  }
  if (n.group && ImGui::BeginMenu("Show on group")) {
    for (Group* g = a.graph.findGroup(n.group); g; g = a.graph.findGroup(g->parent)) {
      std::pair<int, int> me{n.id, i};
      bool on = std::find(g->shown.begin(), g->shown.end(), me) != g->shown.end();
      if (ImGui::MenuItem((g->name + "##" + std::to_string(g->id)).c_str(), nullptr, on)) on ? (void)std::erase(g->shown, me) : g->shown.push_back(me), a.touch();
    }
    ImGui::EndMenu();
  }
  if (!p.drawn && ImGui::MenuItem("Reset to default")) n.in[i] = p.type == Type::Color ? Value(p.color) : Value(p.def), a.touch();
  if (a.graph.linkInto(n.id, i) && ImGui::MenuItem("Disconnect wire")) a.graph.disconnect(n.id, i), a.touch();
  ImGui::PopFont();
  ImGui::EndPopup();
}

// Returns the type to create, or null. Filters to nodes that can take the dragged wire.
const NodeDef* addMenu(App& a) {
  const NodeDef* chosen = nullptr;
  ImGui::SetNextWindowSizeConstraints({px(230), 0}, {px(230), px(440)});
  if (!ImGui::BeginPopup("addnode")) return nullptr;
  if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere(), st.search[0] = 0;
  ImGui::SetNextItemWidth(-1);
  bool enter = ImGui::InputTextWithHint("##s", "Find a node", st.search, sizeof st.search, ImGuiInputTextFlags_EnterReturnsTrue);
  auto fits = [&](const NodeDef& d) {
    if (d.category == "Points") return false;  // these come from the canvas, where the points are
    Node* n = a.graph.find(st.addFrom.node);
    if (!n) return true;
    Type t = st.addFrom.out ? n->def->out[st.addFrom.pin].type : n->pin(st.addFrom.pin).type;
    for (auto& p : st.addFrom.out ? d.in : d.out)
      if (p.type == t || (!wireOnly(p.type) && !wireOnly(t))) return true;
    return false;
  };
  auto item = [&](const NodeDef& d) {
    if (ImGui::MenuItem(d.label.c_str())) chosen = &d;
    ui::tooltip(d.help.c_str());
  };
  if (!st.search[0] && !st.addFrom.node) {
    if (ImGui::MenuItem("Paste", "Ctrl+V")) a.paste(App::PasteAs::At, {}, st.addAt), ImGui::CloseCurrentPopup();
    ImGui::Separator();
  }
  auto found = [&](const NodeDef& d) {
    for (const std::string& t : {d.label, d.category, std::string(d.type == "boolean" ? "boolean pathfinder union subtract intersect exclude weld trim merge cut" : "")})
      if (ImStristr(t.c_str(), nullptr, st.search, nullptr)) return true;
    return false;
  };
  if (st.search[0]) {
    bool first = true;
    for (auto& d : nodeLibrary()) {
      if (!fits(d) || !found(d)) continue;
      if (enter && first) chosen = &d;
      first = false;
      item(d);
    }
    if (first) ImGui::TextDisabled("No node matches");
  } else {
    std::vector<std::string> cats;
    for (auto& d : nodeLibrary())
      if (fits(d) && std::find(cats.begin(), cats.end(), d.category) == cats.end()) cats.push_back(d.category);
    for (auto& c : cats)
      if (ImGui::BeginMenu(c.c_str())) {
        for (auto& d : nodeLibrary())
          if (d.category == c && fits(d)) item(d);
        ImGui::EndMenu();
      }
  }
  if (chosen) ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
  return chosen;
}
}  // namespace

namespace {
// Draws the title and the rows of one box: a node, or a closed group showing rows of several nodes.
struct Box {
  App& a;
  ImDrawList* dl;
  Vec2 p;
  float u, w, h;
  bool onScreen, detail;

  Box(App& a, ImDrawList* dl, Vec2 origin, Rect r) : a(a), dl(dl), p(origin + a.graphPan + r.min * px(a.graphZoom)), u(px(a.graphZoom)), w(r.size().x * u), h(r.size().y * u) {
    onScreen = ImRect(dl->GetClipRectMin(), dl->GetClipRectMax()).Overlaps({iv(p), {p.x + w, p.y + h}});
    detail = a.graphZoom > 0.42f && onScreen;
  }
  float middle(float y, float height) const { return y + (height * u - ImGui::GetFontSize()) / 2; }
  void back(ImU32 title, bool selected, bool stacked) const {
    if (!onScreen) return;
    const float r = 5 * u;
    if (stacked)  // closed groups look like a small pile
      for (int k : {2, 1}) {
        ImVec2 q0{p.x + 5 * k * u, p.y + 5 * k * u}, q1{p.x + w + 5 * k * u, p.y + h + 5 * k * u};
        dl->AddRectFilled(q0, q1, IM_COL32(34, 34, 36, 255), r), dl->AddRect(q0, q1, selected ? ui::gold(150) : IM_COL32(12, 12, 13, 255), r);
      }
    else dl->AddRectFilled({p.x + 2 * u, p.y + 4 * u}, {p.x + w + 2 * u, p.y + h + 4 * u}, IM_COL32(0, 0, 0, 70), r);
    dl->AddRectFilled(iv(p), {p.x + w, p.y + h}, IM_COL32(41, 41, 43, 255), r);
    dl->AddRectFilled(iv(p), {p.x + w, p.y + kTitle * u}, title, r, ImDrawFlags_RoundCornersTop);
    dl->AddRect(iv(p), {p.x + w, p.y + h}, selected ? ui::kAccent : IM_COL32(12, 12, 13, 255), r, 0, selected ? 2.f : 1.f);
  }
  void title(const char* text, bool closed) const {
    if (!onScreen) return;
    Vec2 c = p + Vec2{13 * u, kTitle * u / 2};
    float q = 3.6f * u;
    if (closed) dl->AddTriangleFilled({c.x - q * .6f, c.y - q}, {c.x + q, c.y}, {c.x - q * .6f, c.y + q}, IM_COL32(255, 255, 255, 170));
    else dl->AddTriangleFilled({c.x - q, c.y - q * .6f}, {c.x + q, c.y - q * .6f}, {c.x, c.y + q}, IM_COL32(255, 255, 255, 170));
    dl->PushClipRect(iv(p), {p.x + w - 4 * u, p.y + h}, true);
    if (detail) dl->AddText({p.x + 24 * u, middle(p.y, kTitle)}, IM_COL32(244, 245, 247, 255), text);
    else dl->AddText(nullptr, px(12), {p.x + 7 * u, p.y + kTitle * u + 2}, IM_COL32(232, 234, 238, 255), text);  // far out: names only
    dl->PopClipRect();
  }
  void pin(Vec2 at, PinRef ref, Type t, bool wired) const {
    st.pins[ref] = at;
    st.rows[ref] = ImRect(p.x, at.y - kRow * u / 2, p.x + w, at.y + kRow * u / 2);
    float d = 5 * u, hit = 9 * u;
    ImGui::SetCursorScreenPos({at.x - hit, at.y - hit});
    ImGui::PushID(ref.out ? 1000 + ref.pin : ref.pin);
    ImGui::InvisibleButton("pin", {hit * 2, hit * 2});
    bool hot = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    if (ImGui::IsItemActivated()) {
      if (!ref.out && wired) {  // pick the wire up from this end
        const Link l = *a.graph.linkInto(ref.node, ref.pin);
        st.wire = {l.from, l.fromPin, true};
        a.graph.disconnect(ref.node, ref.pin);
        a.touch();
      } else st.wire = ref;
    }
    ImGui::PopID();
    if (!onScreen) return;
    if (hot) d *= 1.35f;
    if (wired || ref.out) dl->AddCircleFilled(iv(at), d, ui::typeColor(t));
    else dl->AddCircleFilled(iv(at), d, IM_COL32(28, 28, 30, 255));
    dl->AddCircle(iv(at), d, ui::typeColor(t), 0, 1.5f * u);
  }
  void meter(const Node& n, const Value& v, float x, float y, float mw) const {
    // A tiny live readout, so you can see the signal on every pin.
    if (v.type == Type::Color) dl->AddRectFilled({x, y + 7 * u}, {x + mw, y + kRow * u - 7 * u}, ui::color(v.c), 2 * u);
    else if (v.type == Type::Number) {
      char b[24];
      float size = std::fabs(v.n);
      int digits = size >= 1000 ? 0 : size >= 100 ? 1 : 2;
      if (int k = n.inputIndex("Decimals"); k >= 0 && n.live[k].n >= 1) digits = std::min(4, (int)n.live[k].n - 1);
      snprintf(b, sizeof b, "%.*f", digits, v.n);
      float tw = ImGui::CalcTextSize(b).x;
      dl->AddText({x + mw - tw, y + (kRow * u - ImGui::GetFontSize()) / 2}, ui::typeColor(Type::Number), b);
    }
  }
  void output(Node& n, int i, float y, const std::string& label) const {
    const Pin& q = n.def->out[i];
    const bool wired = a.graph.wired(n.id, i);
    if (detail) {
      dl->PushClipRect({p.x + (wireOnly(q.type) ? 8 : 70) * u, p.y}, {p.x + w, p.y + h}, true);
      dl->AddText({p.x + w - 13 * u - ImGui::CalcTextSize(label.c_str()).x, middle(y, kRow)}, ui::kText, label.c_str());
      dl->PopClipRect();
      if (!wireOnly(q.type)) meter(n, n.out[i], p.x + 12 * u, y, 56 * u);
    }
    pin({p.x + w, y + kRow * u / 2}, {n.id, i, true}, q.type, wired);
  }
  void input(Node& n, int i, float y, const std::string& label) const {
    const Pin& q = n.pin(i);
    const Link* l = a.graph.linkInto(n.id, i);
    if (detail) {
      ImGui::PushID(i);
      float fieldW = 92 * u, fx = p.x + w - fieldW - 10 * u;
      ImGui::SetCursorScreenPos({p.x + 10 * u, y});
      ImGui::SetNextItemAllowOverlap();
      ImGui::InvisibleButton("row", {fx - p.x - 12 * u, kRow * u}, ImGuiButtonFlags_MouseButtonRight);
      ImGui::OpenPopupOnItemClick("pinmenu", ImGuiPopupFlags_MouseButtonRight);
      if (a.graph.controlFor(n.id, i)) dl->AddCircleFilled({p.x + w - 4.5f * u, y + kRow * u / 2}, 2.2f * u, ui::kLearn);
      dl->PushClipRect(iv(p), {wireOnly(q.type) ? p.x + w : fx - 3 * u, p.y + h}, true);
      dl->AddText({p.x + 13 * u, middle(y, kRow)}, l || !wireOnly(q.type) ? ui::kText : ui::kDim, label.c_str());
      dl->PopClipRect();
      if (!wireOnly(q.type)) {
        if (l) meter(n, n.live[i], fx, y, fieldW - 2 * u);
        else {
          ImGui::SetCursorScreenPos({fx, y + (kRow * u - ImGui::GetFrameHeight()) / 2});
          if (ui::valueWidget("v", q, n.in[i], fieldW, q.min, q.max, false)) a.touch();
          ImGui::OpenPopupOnItemClick("pinmenu", ImGuiPopupFlags_MouseButtonRight);
        }
      }
      pinMenu(a, n, i);
      ImGui::PopID();
    }
    pin({p.x, y + kRow * u / 2}, {n.id, i, false}, q.type, l);
  }
  void pushFields() const {
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(5 * u, 1.5f * u));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 3 * u);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(29, 29, 31, 255));
    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(58, 58, 60, 255));
  }
  void popFields() const { ImGui::PopStyleColor(2), ImGui::PopStyleVar(2); }
};
std::string inputName(const Node& n, int i) {
  const Pin& q = n.pin(i);
  return q.repeats ? q.name + " " + std::to_string(i - (int)n.def->in.size() + 2) : q.name;
}
// Press to select, drag to move everything selected.
void selectAndMove(App& a, const std::vector<int>& ids) {
  auto& io = ImGui::GetIO();
  if (ImGui::IsItemActivated()) {
    bool all = std::all_of(ids.begin(), ids.end(), [&](int id) { return a.selection.count(id); });
    if (io.KeyShift || io.KeyCtrl)
      for (int id : ids) all ? (void)a.selection.erase(id) : (void)a.selection.insert(id);
    else if (!all) a.selection = {ids.begin(), ids.end()};
    a.anchors.clear();
  }
  if (ImGui::IsItemActive() && ImGui::IsMouseDragging(0, 2)) {
    Vec2 d = vv(io.MouseDelta) * (1 / px(a.graphZoom));
    for (int id : a.selection)
      if (Node* k = a.graph.find(id)) k->pos = k->pos + d;
    if (length(d) > 0) a.touch();
  }
}
bool allSelected(const App& a, const std::vector<int>& ids) {
  return std::all_of(ids.begin(), ids.end(), [&](int id) { return a.selection.count(id); });
}
// Right-click menu of a group's title. Returns false when the group is gone.
bool groupMenu(App& a, int id) {
  if (!ImGui::BeginPopupContextItem("groupmenu")) return true;
  Group& g = *a.graph.findGroup(id);
  auto m = a.graph.members(id);
  if (!allSelected(a, m)) a.selection = {m.begin(), m.end()};
  ImGui::PushFont(nullptr, ui::kFontSize);
  char name[64];
  snprintf(name, sizeof name, "%s", g.name.c_str());
  ImGui::SetNextItemWidth(px(190));
  if (ImGui::InputText("##name", name, sizeof name)) g.name = name, a.touch();
  if (ui::tintPicker(g.tint)) a.touch();
  ImGui::Separator();
  if (ImGui::MenuItem(g.open ? "Close" : "Open")) g.open = !g.open, a.touch();
  bool kept = true;
  if (ImGui::MenuItem("Ungroup")) a.graph.ungroup(id), a.touch(), kept = false;
  ImGui::Separator();
  a.graphFocused = true;
  if (ImGui::MenuItem("Cut", "Ctrl+X")) a.cutSelection(), kept = false;
  if (ImGui::MenuItem("Copy", "Ctrl+C")) a.copySelection();
  if (ImGui::MenuItem("Duplicate", "Ctrl+D")) a.duplicateSelection();
  if (kept && ImGui::MenuItem("Delete", "Del")) a.deleteSelection(), kept = false;
  ImGui::PopFont();
  ImGui::EndPopup();
  return kept;
}
}  // namespace

static void drawFrame(App& a, int id, ImDrawList* dl, Vec2 origin) {  // an open group, behind its nodes
  Group& g = *a.graph.findGroup(id);
  auto m = a.graph.members(id);
  Box b(a, dl, origin, frameRect(a, g));
  const bool selected = allSelected(a, m);
  const float r = 7 * b.u;
  ImU32 tint = ui::groupTint(g.tint);
  if (b.onScreen) {
    dl->AddRectFilled(iv(b.p), {b.p.x + b.w, b.p.y + b.h}, (tint & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 62), r);
    dl->AddRectFilled(iv(b.p), {b.p.x + b.w, b.p.y + kTitle * b.u}, tint, r, ImDrawFlags_RoundCornersTop);
    dl->AddRect(iv(b.p), {b.p.x + b.w, b.p.y + b.h}, selected ? ui::kAccent : tint, r, 0, selected ? 2.f : 1.f);
  }
  ImGui::PushID(id);
  ImGui::PushFont(nullptr, std::max(4.f, ui::kFontSize * a.graphZoom));
  b.title(g.name.c_str(), false);
  ImGui::SetCursorScreenPos(iv(b.p));
  ImGui::SetNextItemAllowOverlap();
  ImGui::InvisibleButton("frame", {b.w, kTitle * b.u});
  selectAndMove(a, m);
  ui::tooltip("Double-click to close this group");
  if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) g.open = false, a.touch();
  groupMenu(a, id);
  ImGui::PopFont();
  ImGui::PopID();
}

static void drawClosed(App& a, int id, ImDrawList* dl, Vec2 origin) {
  Group& g = *a.graph.findGroup(id);
  auto m = a.graph.members(id);
  BoxRows rows = rowsOf(a, g);
  Box b(a, dl, origin, boxRect(a, g));
  ImGui::PushID(id);
  b.back(ui::groupTint(g.tint), allSelected(a, m), true);
  ImGui::PushFont(nullptr, std::max(4.f, ui::kFontSize * a.graphZoom));
  ImGui::SetCursorScreenPos(iv(b.p));
  ImGui::SetNextItemAllowOverlap();
  ImGui::InvisibleButton("group", {b.w, b.h});
  selectAndMove(a, m);
  const bool onTitle = ImGui::IsItemHovered() && ImGui::GetIO().MousePos.y < b.p.y + kTitle * b.u;
  if (onTitle) ui::tooltip("Double-click to open this group");
  if (onTitle && ImGui::IsMouseDoubleClicked(0)) g.open = true, a.touch();
  if (groupMenu(a, id)) {
    b.title(g.name.c_str(), true);
    float y = b.p.y + (kTitle + 3) * b.u;
    for (auto [n, i] : rows.out) {
      Node& k = *a.graph.find(n);
      const Pin& q = k.def->out[i];
      ImGui::PushID(n);
      const Node* from = &k;  // name a picture after the object it starts with, not after its last effect
      for (int hop = 0; q.type == Type::Shape && hop < 64 && from->def->category != "Objects"; hop++) {
        const Link* l = from->in.empty() || from->pin(0).type != Type::Shape ? nullptr : a.graph.linkInto(from->id, 0);
        if (!l) break;
        from = a.graph.find(l->from);
      }
      b.output(k, i, y, q.type == Type::Shape ? from->title() : k.title() + " " + q.name);
      ImGui::PopID();
      y += kRow * b.u;
    }
    b.pushFields();
    for (auto [n, i] : rows.in) {
      Node& k = *a.graph.find(n);
      std::string name = inputName(k, i);
      ImGui::PushID(n);
      b.input(k, i, y, k.pin(i).type == Type::Shape ? k.title() + " " + name : name);
      ImGui::PopID();
      y += kRow * b.u;
    }
    b.popFields();
  }
  ImGui::PopFont();
  ImGui::PopID();
}

static void drawNode(App& a, Node& n, ImDrawList* dl, Vec2 origin) {
  auto& io = ImGui::GetIO();
  Box b(a, dl, origin, rectOf(a, n));
  const float u = b.u;
  if (!b.onScreen && !ImGui::IsAnyMouseDown() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {  // only its wires can show
    float y = b.p.y + (kTitle + 3.f + kRow / 2) * u;
    for (int i = 0; i < (int)n.out.size(); i++, y += kRow * u) st.pins[{n.id, i, true}] = {b.p.x + b.w, y};
    for (int i = 0; i < (int)n.in.size(); i++)
      if (inputShown(a, n, i)) st.pins[{n.id, i, false}] = {b.p.x, y}, y += kRow * u;
    return;
  }
  ImGui::PushID(n.id);
  b.back(categoryColor(n.def->category), a.selection.count(n.id), false);
  ImGui::PushFont(nullptr, std::max(4.f, ui::kFontSize * a.graphZoom));

  ImGui::SetCursorScreenPos(iv(b.p));
  ImGui::SetNextItemAllowOverlap();
  ImGui::InvisibleButton("body", {b.w, b.h});
  const bool onTitle = ImGui::IsItemHovered() && io.MousePos.y < b.p.y + kTitle * u;
  selectAndMove(a, {n.id});
  if (onTitle && ImGui::IsMouseDoubleClicked(0)) n.collapsed = !n.collapsed, a.touch();
  if (onTitle) ui::tooltip(n.def->help.c_str());
  if (ImGui::BeginPopupContextItem("nodemenu")) {
    if (!a.selection.count(n.id)) a.select(n.id);
    ImGui::PushFont(nullptr, ui::kFontSize);
    if (ImGui::MenuItem(n.collapsed ? "Show all settings" : "Collapse")) n.collapsed = !n.collapsed, a.touch();
    a.graphFocused = true;
    const bool cut = ImGui::MenuItem("Cut", "Ctrl+X");
    if (ImGui::MenuItem("Copy", "Ctrl+C")) a.copySelection();
    if (ImGui::MenuItem("Duplicate", "Ctrl+D")) a.duplicateSelection();
    if (n.def->type == "boolean" && ImGui::MenuItem("Swap A and B")) swapInputs(a.graph, n.id), a.touch();
    if (ImGui::BeginMenu("Combine shapes", a.selection.size() > 1 && !combinable(a.graph, a.selection).empty())) combineMenu(a), ImGui::EndMenu();
    const int id = n.id;
    if (n.def->type == "import" && ImGui::MenuItem("Choose file...")) a.chooseArt({id, {}, {}});
    if (n.def->type == "import" && n.art && !n.art->parts.empty() && ImGui::MenuItem("Split into parts")) a.splitImport();
    else if (n.def->category == "Objects" && n.def->type != "path" && ImGui::MenuItem(n.def->type == "import" ? "Convert to paths" : "Convert to path", "Ctrl+Shift+C")) a.convertToPath();
    if (!a.graph.find(id)) {  // replaced by others
      ImGui::PopFont(), ImGui::EndPopup(), ImGui::PopFont(), ImGui::PopID();
      return;
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Group", "Ctrl+G")) a.groupSelection();
    if (ImGui::BeginMenu("Move to group", !a.graph.groups.empty())) {
      int to = -1;
      for (auto& g : a.graph.groups)
        if (ImGui::MenuItem((g.name + "##" + std::to_string(g.id)).c_str(), nullptr, n.group == g.id)) to = g.id;
      ImGui::Separator();
      if (ImGui::MenuItem("None", nullptr, !n.group)) to = 0;
      if (to >= 0) a.graph.moveToGroup(a.selection, to), a.touch();
      ImGui::EndMenu();
    }
    ImGui::Separator();
    bool gone = ImGui::MenuItem("Delete", "Del") || cut;
    ImGui::PopFont();
    ImGui::EndPopup();
    if (gone) {
      cut ? a.cutSelection() : a.deleteSelection();  // `n` no longer exists
      ImGui::PopFont();
      ImGui::PopID();
      return;
    }
  }
  b.title(n.title().c_str(), n.collapsed);

  float y = b.p.y + (kTitle + 3) * u;
  for (int i = 0; i < (int)n.out.size(); i++, y += kRow * u) b.output(n, i, y, n.def->out[i].name);
  b.pushFields();
  for (int i = 0; i < (int)n.in.size(); i++) {
    if (!inputShown(a, n, i)) continue;
    b.input(n, i, y, inputName(n, i));
    y += kRow * u;
  }
  b.popFields();
  ImGui::PopFont();
  ImGui::PopID();
}

void drawGraph(App& a) {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::Begin("Nodes", nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar();
  auto& io = ImGui::GetIO();
  Vec2 size = vv(ImGui::GetContentRegionAvail()), origin = vv(ImGui::GetCursorScreenPos());
  size = {std::max(16.f, size.x), std::max(16.f, size.y)};
  if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows)) a.graphFocused = true;  // menus and other panels leave it as it was
  auto* dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(iv(origin), iv(origin + size), true);
  dl->AddRectFilled(iv(origin), iv(origin + size), IM_COL32(23, 23, 24, 255));

  if (Node* n = a.graph.find(std::exchange(a.reveal, 0))) {
    Rect at = rectOf(a, *n);
    Vec2 p = a.graphPan + at.min * px(a.graphZoom), q = a.graphPan + at.max * px(a.graphZoom);
    if (p.x < 0 || p.y < 0 || q.x > size.x || q.y > size.y) a.fitGraph = true;
  }
  // Until the view is moved by hand, keep every node in sight when the panel changes size.
  static Vec2 lastSize, fittedPan;
  static float fittedZoom = 0;
  if (length(size - lastSize) > 0 && a.graphZoom == fittedZoom && length(a.graphPan - fittedPan) == 0) a.fitGraph = true;
  lastSize = size;
  if (a.fitGraph && !a.graph.nodes.empty()) {
    Rect r;
    for (auto& n : a.graph.nodes) {
      Rect q = rectOf(a, *n);
      r.add(q.min), r.add(q.max);
    }
    for (auto& g : a.graph.groups)
      if (g.open && visibleGroup(a, g)) {
        Rect q = frameRect(a, g);
        r.add(q.min), r.add(q.max);
      }
    float m = px(16);
    a.graphZoom = std::clamp(std::min((size.x - 2 * m) / px(r.size().x), (size.y - 2 * m) / px(r.size().y)), 0.2f, 1.f);
    a.graphPan = (size - r.size() * px(a.graphZoom)) * 0.5f - r.min * px(a.graphZoom);
    a.fitGraph = false;
    fittedPan = a.graphPan, fittedZoom = a.graphZoom;
  }
  float u = px(a.graphZoom), step = 32 * u;
  while (step < px(14)) step *= 2;
  for (float x = std::fmod(a.graphPan.x, step); x < size.x; x += step)
    for (float y = std::fmod(a.graphPan.y, step); y < size.y; y += step)
      dl->AddRectFilled({origin.x + x, origin.y + y}, {origin.x + x + 1, origin.y + y + 1}, IM_COL32(255, 255, 255, 26));

  ImGui::SetNextItemAllowOverlap();
  ImGui::InvisibleButton("background", iv(size), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
  bool bgHovered = ImGui::IsItemHovered(), bgActive = ImGui::IsItemActive();
  bool inside = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem | ImGuiHoveredFlags_ChildWindows);
  Vec2 mouse = vv(io.MousePos), graphMouse = (mouse - origin - a.graphPan) * (1 / u);

  // Open groups are frames behind everything, outer ones first.
  std::vector<std::pair<int, int>> frames;
  std::vector<int> closed;
  for (auto& g : a.graph.groups) {
    if (!visibleGroup(a, g)) continue;
    int depth = 0;
    for (Group* p = a.graph.findGroup(g.parent); p; p = a.graph.findGroup(p->parent)) depth++;
    g.open ? frames.push_back({depth, g.id}) : closed.push_back(g.id);
  }
  std::sort(frames.begin(), frames.end());
  for (auto& [depth, id] : frames)
    if (a.graph.findGroup(id)) drawFrame(a, id, dl, origin);

  // Wires sit under the nodes; positions come from the previous frame's pins.
  for (auto& l : a.graph.links) {
    auto f = st.pins.find({l.from, l.fromPin, true}), t = st.pins.find({l.to, l.toPin, false});
    Node* src = a.graph.find(l.from);
    if (f == st.pins.end() || t == st.pins.end() || !src) continue;
    const Value& v = src->out[l.fromPin];
    // Number wires brighten with their signal, so you can watch the music move.
    float live = v.type == Type::Number ? 0.45f + 0.55f * clamp01(std::fabs(v.n)) : 0.85f;
    bezier(dl, f->second, t->second, ui::typeColor(src->def->out[l.fromPin].type, live), (v.type == Type::Shape ? 2.6f : 1.6f + 1.4f * (live - 0.45f)) * u, a.graphZoom);
  }
  st.pins.clear(), st.rows.clear();
  std::vector<int> ids;  // nodes can be deleted from inside drawNode
  for (auto& n : a.graph.nodes) ids.push_back(n->id);
  for (int id : ids)
    if (Node* n = a.graph.find(id); n && !closedOver(a, *n)) drawNode(a, *n, dl, origin);
  for (int id : closed)
    if (Group* g = a.graph.findGroup(id); g && visibleGroup(a, *g) && !g->open) drawClosed(a, id, dl, origin);

  // --- dragging a wire ---
  if (st.wire.node) {
    Node* n = a.graph.find(st.wire.node);
    auto at = st.pins.find(st.wire);
    PinRef over;
    float best = px(16);
    for (auto& [ref, p] : st.pins)
      if (ref.out != st.wire.out && length(p - mouse) < best) {
        bool ok = st.wire.out ? a.graph.canConnect(st.wire.node, st.wire.pin, ref.node, ref.pin) : a.graph.canConnect(ref.node, ref.pin, st.wire.node, st.wire.pin);
        if (ok) best = length(p - mouse), over = ref;
      }
    auto takes = [&](const PinRef& ref) {
      return ref.out != st.wire.out && (st.wire.out ? a.graph.canConnect(st.wire.node, st.wire.pin, ref.node, ref.pin) : a.graph.canConnect(ref.node, ref.pin, st.wire.node, st.wire.pin));
    };
    if (!over.node)  // anywhere along the line of a pin
      for (auto& [ref, r] : st.rows)
        if (r.Contains(io.MousePos) && takes(ref)) over = ref;
    if (!over.node && st.wire.out) {  // or on an existing wire, to take its place
      float near = px(9);
      for (auto& l : a.graph.links) {
        auto f = st.pins.find({l.from, l.fromPin, true}), t = st.pins.find({l.to, l.toPin, false});
        if (f == st.pins.end() || t == st.pins.end() || !takes(t->first)) continue;
        Vec2 p0 = f->second, p3 = t->second;
        float k = bend(p0, p3, a.graphZoom);
        ImVec2 c = ImBezierCubicClosestPointCasteljau(iv(p0), iv(p0 + Vec2{k, 0}), iv(p3 - Vec2{k, 0}), iv(p3), io.MousePos, 1.25f);
        if (float d = length(vv(c) - mouse); d < near) near = d, over = t->first;
      }
    }
    if (n && at != st.pins.end()) {
      Type t = st.wire.out ? n->def->out[st.wire.pin].type : n->pin(st.wire.pin).type;
      Vec2 end = over.node ? st.pins[over] : mouse;
      st.wire.out ? bezier(dl, at->second, end, ui::typeColor(t), 2.4f * u, a.graphZoom) : bezier(dl, end, at->second, ui::typeColor(t), 2.4f * u, a.graphZoom);
      if (over.node) dl->AddCircle(iv(end), px(9), ui::kGoldBright, 0, px(1.6f));
      PinRef into = st.wire.out ? over : st.wire;
      if (const Link* old = over.node ? a.graph.linkInto(into.node, into.pin) : nullptr) {  // show which wire will go
        auto f = st.pins.find({old->from, old->fromPin, true}), t = st.pins.find(into);
        if (f != st.pins.end() && t != st.pins.end()) bezier(dl, f->second, t->second, ui::kLearn, 2.4f * u, a.graphZoom);
        ImGui::SetTooltip("Replaces the wire that is here");
      }
    }
    if (!ImGui::IsMouseDown(0)) {
      if (over.node) {
        if (st.wire.out) a.graph.connect(st.wire.node, st.wire.pin, over.node, over.pin);
        else a.graph.connect(over.node, over.pin, st.wire.node, st.wire.pin);
        a.touch();
      } else if (bgHovered || inside) {
        st.addFrom = st.wire, st.addAt = graphMouse, st.openAdd = true;
      }
      st.wire = {};
    }
  }

  // --- background: marquee, pan, add ---
  if (bgHovered && ImGui::IsMouseClicked(0)) {
    if (!io.KeyShift) a.selection.clear();
    st.marquee = true, st.marqueeStart = graphMouse;
  }
  if (st.marquee) {
    Vec2 s = st.marqueeStart, lo{std::min(s.x, graphMouse.x), std::min(s.y, graphMouse.y)}, hi{std::max(s.x, graphMouse.x), std::max(s.y, graphMouse.y)};
    if (length(hi - lo) * u > 4) {
      ImVec2 p0 = iv(origin + a.graphPan + lo * u), p1 = iv(origin + a.graphPan + hi * u);
      dl->AddRectFilled(p0, p1, ui::gold(28)), dl->AddRect(p0, p1, ui::kAccent);
      if (!ImGui::IsMouseDown(0))
        for (auto& n : a.graph.nodes)
          if (Rect q = rectOf(a, *n); q.min.x < hi.x && q.max.x > lo.x && q.min.y < hi.y && q.max.y > lo.y) a.selection.insert(n->id);
    }
    if (!ImGui::IsMouseDown(0)) st.marquee = false;
  }
  static float dragged = 0;
  if (inside && (ImGui::IsMouseClicked(2) || (bgHovered && ImGui::IsMouseClicked(1)))) st.panning = true, dragged = 0;
  if (st.panning) {
    a.graphPan = a.graphPan + vv(io.MouseDelta), dragged += length(vv(io.MouseDelta));
    if (!ImGui::IsMouseDown(1) && !ImGui::IsMouseDown(2)) {
      st.panning = false;
      if (dragged < px(4) && ImGui::IsMouseReleased(1)) st.addFrom = {}, st.addAt = graphMouse, st.openAdd = true;
    }
  }
  if (inside && io.MouseWheel != 0 && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
    float z = std::clamp(a.graphZoom * std::pow(1.12f, io.MouseWheel), 0.2f, 2.5f);
    a.graphPan = mouse - origin - graphMouse * px(z);
    a.graphZoom = z;
  }
  if ((bgHovered && ImGui::IsMouseDoubleClicked(0)) || (inside && !io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Tab, false)))
    st.addFrom = {}, st.addAt = graphMouse, st.openAdd = true, st.marquee = false;
  (void)bgActive;
  if (st.openAdd) ImGui::OpenPopup("addnode"), st.openAdd = false;
  if (const NodeDef* d = addMenu(a)) {
    Node* n = a.graph.add(d->type, st.addAt);
    if (Node* other = a.graph.find(st.addFrom.node)) n->group = other->group;  // continue where the wire came from
    else  // or inside the frame under the mouse
      for (auto& g : a.graph.groups)
        if (Rect q = frameRect(a, g); g.open && visibleGroup(a, g) && st.addAt.x > q.min.x && st.addAt.x < q.max.x && st.addAt.y > q.min.y && st.addAt.y < q.max.y && (!n->group || a.graph.isInside(g.id, n->group))) n->group = g.id;
    if (Node* other = a.graph.find(st.addFrom.node)) {
      if (!st.addFrom.out) n->pos = n->pos - Vec2{kWidth, 0};
      auto& pins = st.addFrom.out ? d->in : d->out;
      Type want = st.addFrom.out ? other->def->out[st.addFrom.pin].type : other->pin(st.addFrom.pin).type;
      int pick = -1;  // prefer the same type, then anything that converts
      for (int pass = 0; pass < 2 && pick < 0; pass++)
        for (int i = 0; i < (int)pins.size() && pick < 0; i++)
          if (pins[i].type == want || (pass && !wireOnly(pins[i].type) && !wireOnly(want))) pick = i;
      if (pick >= 0) st.addFrom.out ? a.graph.connect(other->id, st.addFrom.pin, n->id, pick) : a.graph.connect(n->id, pick, other->id, st.addFrom.pin);
    }
    a.select(n->id);
    a.touch();
    if (d->type == "import") a.chooseArt({n->id, {}, {}});
  }
  if (!a.dropped.empty() && ImRect(iv(origin), iv(origin + size)).Contains(iv(a.droppedAt))) {
    App::Place to;
    to.graph = (a.droppedAt - origin - a.graphPan) * (1 / u);
    for (auto& n : a.graph.nodes)
      if (Rect r = rectOf(a, *n); n->def->type == "import" && !closedOver(a, *n) && to.graph->x > r.min.x && to.graph->x < r.max.x && to.graph->y > r.min.y && to.graph->y < r.max.y) to.node = n->id;
    a.importArt(a.dropped[0], to);
    a.dropped.clear();
  }

  ImGui::SetCursorScreenPos({origin.x + px(10), origin.y + size.y - px(36)});
  if (ui::smallButton("Add node", "Or press Tab, right-click, or drop a wire on empty space")) st.addFrom = {}, st.addAt = (size * 0.5f - a.graphPan) * (1 / u), ImGui::OpenPopup("addnode");
  ImGui::SameLine();
  if (ui::smallButton("Show all", "Zoom to see every node")) a.fitGraph = true;
  ImGui::SameLine();
  if (ui::smallButton("Select all", "Every node (Ctrl+A)")) a.graphFocused = true, a.selectAll();
  ImGui::SameLine();
  ImGui::BeginDisabled(a.selection.empty());
  if (ui::smallButton("Deselect", "Ctrl+Shift+A, or Esc")) a.deselectAll();
  ImGui::EndDisabled();
  dl->PopClipRect();
  ImGui::End();
}
}  // namespace pp
