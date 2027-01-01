// The node graph, drawn beside the canvas.
#include <cmath>
#include <cstring>
#include <map>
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
  bool operator<(const PinRef& o) const { return std::tie(node, pin, out) < std::tie(o.node, o.pin, o.out); }
};
struct State {
  std::map<PinRef, Vec2> pins;  // screen positions this frame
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
ImU32 categoryColor(const std::string& c) {
  if (c == "Audio" || c == "MIDI") return IM_COL32(122, 84, 34, 255);
  if (c == "Animation") return IM_COL32(58, 88, 122, 255);
  if (c == "Math" || c == "Logic") return IM_COL32(74, 77, 86, 255);
  if (c == "Style") return IM_COL32(112, 62, 82, 255);
  if (c == "Output") return IM_COL32(104, 108, 118, 255);
  return IM_COL32(36, 98, 94, 255);  // things that carry shapes
}
void bezier(ImDrawList* dl, Vec2 a, Vec2 b, ImU32 col, float w, float zoom) {
  float k = std::clamp(std::fabs(b.x - a.x) * 0.5f, px(25) * zoom, px(140) * zoom);
  dl->AddBezierCubic(iv(a), iv(a + Vec2{k, 0}), iv(b - Vec2{k, 0}), iv(b), col, w);
}
void pinMenu(App& a, Node& n, int i) {
  const Pin& p = n.pin(i);
  if (p.type == Type::Shape) return;
  if (!ImGui::BeginPopupContextItem("pinmenu")) return;
  ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase);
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
  if (ImGui::MenuItem("Reset to default")) n.in[i] = p.type == Type::Color ? Value(p.color) : Value(p.def), a.touch();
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
    Node* n = a.graph.find(st.addFrom.node);
    if (!n) return true;
    Type t = st.addFrom.out ? n->def->out[st.addFrom.pin].type : n->pin(st.addFrom.pin).type;
    for (auto& p : st.addFrom.out ? d.in : d.out)
      if ((p.type == Type::Shape) == (t == Type::Shape)) return true;
    return false;
  };
  auto item = [&](const NodeDef& d) {
    if (ImGui::MenuItem(d.label.c_str())) chosen = &d;
    ui::tooltip(d.help.c_str());
  };
  if (st.search[0]) {
    bool first = true;
    for (auto& d : nodeLibrary()) {
      if (!fits(d) || (!ImStristr(d.label.c_str(), nullptr, st.search, nullptr) && !ImStristr(d.category.c_str(), nullptr, st.search, nullptr))) continue;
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

static void drawNode(App& a, Node& n, ImDrawList* dl, Vec2 origin) {
  const float z = a.graphZoom, u = px(z);
  auto& io = ImGui::GetIO();
  Vec2 p = origin + a.graphPan + n.pos * u;
  float w = kWidth * u, h = heightOf(a, n) * u;
  ImGui::PushID(n.id);
  bool selected = a.selection.count(n.id);
  ImRect visible(dl->GetClipRectMin(), dl->GetClipRectMax());
  bool onScreen = visible.Overlaps({iv(p), {p.x + w, p.y + h}});
  bool detail = z > 0.42f && onScreen;
  const float r = 5 * u;
  if (onScreen) {
    dl->AddRectFilled({p.x + 2 * u, p.y + 4 * u}, {p.x + w + 2 * u, p.y + h + 4 * u}, IM_COL32(0, 0, 0, 70), r);
    dl->AddRectFilled(iv(p), {p.x + w, p.y + h}, IM_COL32(48, 50, 56, 255), r);
    dl->AddRectFilled(iv(p), {p.x + w, p.y + kTitle * u}, categoryColor(n.def->category), r, ImDrawFlags_RoundCornersTop);
    dl->AddRect(iv(p), {p.x + w, p.y + h}, selected ? ui::kAccent : IM_COL32(20, 20, 22, 255), r, 0, selected ? 2.f : 1.f);
  }
  float fs = ImGui::GetStyle().FontSizeBase * z;
  ImGui::PushFont(nullptr, std::max(4.f, fs));

  // Body: select and drag.
  ImGui::SetCursorScreenPos(iv(p));
  ImGui::SetNextItemAllowOverlap();
  ImGui::InvisibleButton("body", {w, h});
  bool bodyHovered = ImGui::IsItemHovered();
  if (ImGui::IsItemActivated()) {
    if (io.KeyShift || io.KeyCtrl) {
      if (!a.selection.erase(n.id)) a.selection.insert(n.id);
    } else if (!selected) a.select(n.id);
    a.anchors.clear();
  }
  if (ImGui::IsItemActive() && ImGui::IsMouseDragging(0, 2)) {
    Vec2 d = vv(io.MouseDelta) * (1 / u);
    for (int id : a.selection)
      if (Node* k = a.graph.find(id)) k->pos = k->pos + d;
    if (length(d) > 0) a.touch();
  }
  if (bodyHovered && ImGui::IsMouseDoubleClicked(0) && io.MousePos.y < p.y + kTitle * u) n.collapsed = !n.collapsed, a.touch();
  if (bodyHovered && io.MousePos.y < p.y + kTitle * u) ui::tooltip(n.def->help.c_str());
  if (ImGui::BeginPopupContextItem("nodemenu")) {
    if (!a.selection.count(n.id)) a.select(n.id);
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase);
    if (ImGui::MenuItem(n.collapsed ? "Show all settings" : "Collapse")) n.collapsed = !n.collapsed, a.touch();
    if (ImGui::MenuItem("Duplicate", "Ctrl+D")) a.duplicateSelection();
    if (n.def->category == "Objects" && n.def->type != "path" && ImGui::MenuItem("Convert to path", "Ctrl+Shift+C")) a.convertToPath();
    bool gone = ImGui::MenuItem("Delete", "Del");
    ImGui::PopFont();
    ImGui::EndPopup();
    if (gone) {
      a.deleteSelection();  // `n` no longer exists
      ImGui::PopFont();
      ImGui::PopID();
      return;
    }
  }
  float textY = (kTitle * u - ImGui::GetFontSize()) / 2;
  if (onScreen) {
    // Chevron: closed or open.
    Vec2 c = p + Vec2{13 * u, kTitle * u / 2};
    float q = 3.6f * u;
    if (n.collapsed) dl->AddTriangleFilled({c.x - q * .6f, c.y - q}, {c.x + q, c.y}, {c.x - q * .6f, c.y + q}, IM_COL32(255, 255, 255, 170));
    else dl->AddTriangleFilled({c.x - q, c.y - q * .6f}, {c.x + q, c.y - q * .6f}, {c.x, c.y + q}, IM_COL32(255, 255, 255, 170));
    dl->PushClipRect(iv(p), {p.x + w - 4 * u, p.y + h}, true);
    if (detail) dl->AddText({p.x + 24 * u, p.y + textY}, IM_COL32(244, 245, 247, 255), n.title().c_str());
    else dl->AddText(nullptr, px(12), {p.x + 7 * u, p.y + kTitle * u + 2}, IM_COL32(232, 234, 238, 255), n.title().c_str());  // far out: names only
    dl->PopClipRect();
  }

  auto pin = [&](Vec2 at, PinRef ref, Type t, bool wired) {
    st.pins[ref] = at;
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
    else dl->AddCircleFilled(iv(at), d, IM_COL32(36, 37, 41, 255));
    dl->AddCircle(iv(at), d, ui::typeColor(t), 0, 1.5f * u);
  };
  auto meter = [&](const Value& v, const Pin& q, float x, float y, float mw) {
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
    (void)q;
  };

  float y = p.y + kTitle * u + 3 * u;
  for (int i = 0; i < (int)n.out.size(); i++, y += kRow * u) {
    const Pin& q = n.def->out[i];
    bool wired = false;
    for (auto& l : a.graph.links) wired |= l.from == n.id && l.fromPin == i;
    if (detail) {
      float tw = ImGui::CalcTextSize(q.name.c_str()).x;
      dl->AddText({p.x + w - 13 * u - tw, y + (kRow * u - ImGui::GetFontSize()) / 2}, ui::kText, q.name.c_str());
      if (q.type != Type::Shape) meter(n.out[i], q, p.x + 12 * u, y, 56 * u);
    }
    pin({p.x + w, y + kRow * u / 2}, {n.id, i, true}, q.type, wired);
  }
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(5 * u, 1.5f * u));
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 3 * u);
  ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(38, 39, 44, 255));
  ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(66, 69, 77, 255));
  for (int i = 0; i < (int)n.in.size(); i++) {
    if (!inputShown(a, n, i)) continue;
    const Pin& q = n.pin(i);
    const Link* l = a.graph.linkInto(n.id, i);
    if (detail) {
      ImGui::PushID(i);
      float fieldW = 92 * u, fx = p.x + w - fieldW - 10 * u;
      ImGui::SetCursorScreenPos({p.x + 10 * u, y});
      ImGui::SetNextItemAllowOverlap();
      ImGui::InvisibleButton("row", {fx - p.x - 12 * u, kRow * u}, ImGuiButtonFlags_MouseButtonRight);
      pinMenu(a, n, i);
      if (a.graph.controlFor(n.id, i)) dl->AddCircleFilled({p.x + w - 4.5f * u, y + kRow * u / 2}, 2.2f * u, ui::kLearn);
      std::string label = q.name;
      if (q.repeats) label += " " + std::to_string(i - (int)n.def->in.size() + 2);
      dl->PushClipRect(iv(p), {q.type == Type::Shape ? p.x + w : fx - 3 * u, p.y + h}, true);
      dl->AddText({p.x + 13 * u, y + (kRow * u - ImGui::GetFontSize()) / 2}, l || q.type != Type::Shape ? ui::kText : ui::kDim, label.c_str());
      dl->PopClipRect();
      if (q.type != Type::Shape) {
        if (l) meter(n.live[i], q, fx, y, fieldW - 2 * u);
        else {
          ImGui::SetCursorScreenPos({fx, y + (kRow * u - ImGui::GetFrameHeight()) / 2});
          if (ui::valueWidget("v", q, n.in[i], fieldW, q.min, q.max, false)) a.touch();
          pinMenu(a, n, i);
        }
      }
      ImGui::PopID();
    }
    pin({p.x, y + kRow * u / 2}, {n.id, i, false}, q.type, l);
    y += kRow * u;
  }
  ImGui::PopStyleColor(2);
  ImGui::PopStyleVar(2);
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
  a.graphFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
  auto* dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(iv(origin), iv(origin + size), true);
  dl->AddRectFilled(iv(origin), iv(origin + size), IM_COL32(31, 32, 36, 255));

  if (Node* n = a.graph.find(std::exchange(a.reveal, 0))) {
    Vec2 p = a.graphPan + n->pos * px(a.graphZoom), q = p + Vec2{kWidth, heightOf(a, *n)} * px(a.graphZoom);
    if (p.x < 0 || p.y < 0 || q.x > size.x || q.y > size.y) a.fitGraph = true;
  }
  // Until the view is moved by hand, keep every node in sight when the panel changes size.
  static Vec2 lastSize, fittedPan;
  static float fittedZoom = 0;
  if (length(size - lastSize) > 0 && a.graphZoom == fittedZoom && length(a.graphPan - fittedPan) == 0) a.fitGraph = true;
  lastSize = size;
  if (a.fitGraph && !a.graph.nodes.empty()) {
    Rect r;
    for (auto& n : a.graph.nodes) r.add(n->pos), r.add(n->pos + Vec2{kWidth, heightOf(a, *n)});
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
  st.pins.clear();
  std::vector<int> ids;  // nodes can be deleted from inside drawNode
  for (auto& n : a.graph.nodes) ids.push_back(n->id);
  for (int id : ids)
    if (Node* n = a.graph.find(id)) drawNode(a, *n, dl, origin);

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
    if (n && at != st.pins.end()) {
      Type t = st.wire.out ? n->def->out[st.wire.pin].type : n->pin(st.wire.pin).type;
      Vec2 end = over.node ? st.pins[over] : mouse;
      st.wire.out ? bezier(dl, at->second, end, ui::typeColor(t), 2.4f * u, a.graphZoom) : bezier(dl, end, at->second, ui::typeColor(t), 2.4f * u, a.graphZoom);
      if (over.node) dl->AddCircle(iv(end), px(9), IM_COL32_WHITE, 0, 1.5f);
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
      dl->AddRectFilled(p0, p1, IM_COL32(77, 163, 255, 28)), dl->AddRect(p0, p1, ui::kAccent);
      if (!ImGui::IsMouseDown(0))
        for (auto& n : a.graph.nodes)
          if (n->pos.x < hi.x && n->pos.x + kWidth > lo.x && n->pos.y < hi.y && n->pos.y + heightOf(a, *n) > lo.y) a.selection.insert(n->id);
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
    if (Node* other = a.graph.find(st.addFrom.node)) {
      if (!st.addFrom.out) n->pos = n->pos - Vec2{kWidth, 0};
      auto& pins = st.addFrom.out ? d->in : d->out;
      Type want = st.addFrom.out ? other->def->out[st.addFrom.pin].type : other->pin(st.addFrom.pin).type;
      int pick = -1;  // prefer the same type, then anything that converts
      for (int pass = 0; pass < 2 && pick < 0; pass++)
        for (int i = 0; i < (int)pins.size() && pick < 0; i++)
          if (pins[i].type == want || (pass && pins[i].type != Type::Shape && want != Type::Shape)) pick = i;
      if (pick >= 0) st.addFrom.out ? a.graph.connect(other->id, st.addFrom.pin, n->id, pick) : a.graph.connect(n->id, pick, other->id, st.addFrom.pin);
    }
    a.select(n->id);
    a.touch();
  }

  ImGui::SetCursorScreenPos({origin.x + px(10), origin.y + size.y - px(36)});
  if (ui::smallButton("Add node", "Or press Tab, right-click, or drop a wire on empty space")) st.addFrom = {}, st.addAt = (size * 0.5f - a.graphPan) * (1 / u), ImGui::OpenPopup("addnode");
  ImGui::SameLine();
  if (ui::smallButton("Show all", "Zoom to see every node")) a.fitGraph = true;
  dl->PopClipRect();
  ImGui::End();
}
}  // namespace pp
