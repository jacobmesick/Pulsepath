// The Palette strip: swatches that color what is selected, and the palettes saved on this computer.
#include <algorithm>
#include <cstring>
#include <filesystem>

#include "app.h"
#include "imgui_internal.h"

namespace pp {
using ui::px;
namespace fs = std::filesystem;
static std::string utf8(const fs::path& p) {
  auto u = p.u8string();
  return {u.begin(), u.end()};
}
static fs::path pathOf(const std::string& s) { return fs::path((const char8_t*)s.c_str()); }

// --- coloring ------------------------------------------------------------------
static void applyColor(App& a, Color c, bool outline) {
  if (a.selection.empty()) {
    (outline ? a.stroke : a.fill) = c;
    return a.say(outline ? "Outline color for the next shape" : "Fill color for the next shape");
  }
  std::string problem;
  std::set<std::pair<int, int>> done;
  for (int id : a.selection) {
    ColorTarget t = colorTarget(a.graph, id);
    Node* n = a.graph.find(t.node);
    int pin = outline ? t.outline : t.fill;
    if (!n || pin < 0) {
      problem = n ? n->title() + " has no second color" : "Nothing to color here. Wire the shape through a Style node first.";
      continue;
    }
    if (a.graph.linkInto(n->id, pin)) {
      problem = n->title() + " " + n->pin(pin).name + " is driven by a wire. Disconnect it to color it here.";
      continue;
    }
    if (!done.insert({n->id, pin}).second) continue;
    n->in[pin].c = c;
    if (outline && n->def->type == "style" && c.a > 0)  // an outline of no width would seem broken
      if (int w = n->inputIndex("Width"); n->in[w].n <= 0 && !a.graph.linkInto(n->id, w)) n->in[w].n = n->pin(w).def;
    a.touch();
  }
  if (!problem.empty() && done.empty()) a.say(problem);
}
static Color currentColor(const App& a) {
  ColorTarget t = colorTarget(a.graph, a.primary());
  Node* n = a.graph.find(t.node);
  return n && t.fill >= 0 ? n->live[t.fill].c : a.fill;
}

// --- palettes saved on this computer ---------------------------------------------
static fs::path folder() {
  std::string base = dataFolder();
  if (base.empty()) return {};
  fs::path p = pathOf(base) / "palettes";
  std::error_code e;
  fs::create_directories(p, e);
  return e ? fs::path{} : p;
}
static std::vector<NamedPalette> savedPalettes() {
  std::vector<NamedPalette> all;
  std::error_code e;
  fs::path dir = folder();
  if (dir.empty()) return all;
  for (fs::directory_iterator it(dir, e), end; !e && it != end; it.increment(e)) {
    NamedPalette p;
    if (it->path().extension() != ".gpl" || !readGpl(readFile(utf8(it->path())), p)) continue;
    p.name = utf8(it->path().stem());  // the file is what gets replaced and removed
    all.push_back(std::move(p));
  }
  std::sort(all.begin(), all.end(), [](auto& x, auto& y) { return x.name < y.name; });
  return all;
}
static std::string fileName(std::string s) {  // what Windows accepts as a file name
  for (char& c : s)
    if ((unsigned char)c < 32 || strchr("<>:\"/\\|?*", c)) c = '-';
  while (!s.empty() && (s.back() == ' ' || s.back() == '.')) s.pop_back();
  size_t b = s.find_first_not_of(' ');
  return b == s.npos ? "" : s.substr(b);
}

static void swatchBackground(ImDrawList* dl, ImVec2 p, ImVec2 q, Color c) {
  if (c.a < 1) ImGui::RenderColorRectWithAlphaCheckerboard(dl, p, q, ui::color(c), c.a, px(4), {0, 0}, px(2));
  else dl->AddRectFilled(p, q, ui::color(c), px(2));
}
static bool paletteRow(const NamedPalette& p) {
  ImVec2 at = ImGui::GetCursorScreenPos();
  float h = ImGui::GetTextLineHeight(), strip = px(120), name = px(110);
  bool picked = ImGui::MenuItem(("##" + p.name).c_str(), nullptr, false, true);
  ImGui::SameLine(0, 0);
  auto* dl = ImGui::GetWindowDrawList();
  float w = strip / std::max<size_t>(1, p.colors.size());
  for (size_t i = 0; i < p.colors.size(); i++) dl->AddRectFilled({at.x + i * w, at.y}, {at.x + (i + 1) * w, at.y + h}, ui::color(p.colors[i]));
  ImGui::SetCursorScreenPos({at.x + strip + px(8), at.y});
  ImGui::TextUnformatted(p.name.c_str());
  ImGui::SameLine(0, 0);
  ImGui::SetCursorScreenPos({at.x + strip + px(8) + name, at.y});
  ImGui::Dummy({1, h});
  return picked;
}
static void paletteMenu(App& a) {
  static std::vector<NamedPalette> saved;
  static char name[64] = "";
  if (ImGui::IsWindowAppearing()) saved = savedPalettes(), name[0] = 0;
  auto use = [&](const NamedPalette& p) { a.graph.palette = p.colors, a.touch(), a.say("Palette: " + p.name); };
  ImGui::TextDisabled("Ready-made");
  for (auto& p : readyPalettes())
    if (paletteRow(p)) use(p);
  if (!saved.empty()) {
    ImGui::Separator();
    ImGui::TextDisabled("Yours");
    ImGui::PushID("saved");
    for (auto& p : saved) {
      if (paletteRow(p)) use(p);
      if (ImGui::BeginPopupContextItem(p.name.c_str())) {
        std::error_code e;
        if (ImGui::MenuItem("Delete this saved palette")) fs::remove(folder() / pathOf(p.name + ".gpl"), e), saved = savedPalettes();
        ImGui::EndPopup();
        if (saved.empty()) break;
      }
    }
    ImGui::PopID();
  }
  ImGui::Separator();
  ImGui::SetNextItemWidth(px(160));
  bool enter = ImGui::InputTextWithHint("##name", "Name", name, sizeof name, ImGuiInputTextFlags_EnterReturnsTrue);
  ImGui::SameLine();
  std::string stem = fileName(name);
  bool exists = std::any_of(saved.begin(), saved.end(), [&](auto& p) { return p.name == stem; });
  ImGui::BeginDisabled(stem.empty() || a.graph.palette.empty());
  if ((ImGui::Button(exists ? "Replace" : "Save palette") || enter) && !stem.empty() && !a.graph.palette.empty()) {
    fs::path dir = folder();
    bool ok = !dir.empty() && writeFile(utf8(dir / pathOf(stem + ".gpl")), writeGpl({stem, a.graph.palette}));
    a.say(ok ? "Saved the palette \"" + stem + "\"" : "Could not save the palette");
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndDisabled();
  ImGui::Separator();
  if (ImGui::MenuItem("Import a .gpl palette..."))
    if (auto f = askOpenFile("Palette", "gpl"); !f.empty()) {
      NamedPalette p;
      if (readGpl(readFile(f), p)) use({p.name.empty() ? utf8(pathOf(f).stem()) : p.name, p.colors});
      else a.say("That file is not a .gpl palette");
    }
  ui::tooltip("The palette format of Inkscape, GIMP and Krita");
  if (ImGui::MenuItem("Export as .gpl...", nullptr, false, !a.graph.palette.empty()))
    if (auto f = askSaveFile("Palette", "gpl"); !f.empty()) a.say(writeFile(f, writeGpl({utf8(pathOf(f).stem()), a.graph.palette})) ? "Exported the palette" : "Could not write the palette there");
}

// --- the strip -------------------------------------------------------------------
void drawPalette(App& a) {
  static int editing = -1, dragging = -1;
  Palette& pal = a.graph.palette;
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(8), px(6)));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(3), px(3)));
  ImGui::Begin("Palette");
  auto* dl = ImGui::GetWindowDrawList();
  const float s = px(24);
  const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
  auto wrap = [&](float w) {
    ImGui::SameLine();
    if (ImGui::GetCursorScreenPos().x + w > right) ImGui::NewLine();
  };
  auto swatch = [&](const char* id, Color c, const char* tip) {
    ImVec2 p = ImGui::GetCursorScreenPos(), q{p.x + s, p.y + s};
    if (ImGui::InvisibleButton(id, {s, s})) applyColor(a, c, false);
    if (ImGui::IsItemClicked(1)) applyColor(a, c, true);
    if (c.a > 0) swatchBackground(dl, p, q, c);
    else dl->AddRectFilled(p, q, IM_COL32(236, 237, 240, 255), px(2)), dl->AddLine({p.x + px(3), q.y - px(3)}, {q.x - px(3), p.y + px(3)}, IM_COL32(214, 51, 68, 255), px(2));
    dl->AddRect(p, q, ImGui::IsItemHovered() ? ui::kGoldBright : IM_COL32(0, 0, 0, 90), px(2), 0, ImGui::IsItemHovered() ? px(2) : 1);
    if (dragging < 0) ui::tooltip(tip);
  };

  if (ImGui::Button("Palettes", {0, s})) ImGui::OpenPopup("palettes");
  ui::tooltip("Ready-made palettes, and your own");
  wrap(s);
  swatch("none", {0, 0, 0, 0}, "No color\nClick: no fill. Right-click: no outline.");
  wrap(s);
  swatch("black", {0, 0, 0, 1}, "Black\nClick for fill, right-click for outline");
  wrap(s);
  swatch("white", {1, 1, 1, 1}, "White\nClick for fill, right-click for outline");
  ImGui::SameLine(0, px(12));

  bool openEditor = false;
  int from = -1, to = -1;
  for (int i = 0; i < (int)pal.size(); i++) {
    if (ImGui::GetCursorScreenPos().x + s > right) ImGui::NewLine();
    ImGui::PushID(i);
    char tip[160];
    auto b = [](float v) { return (int)std::lround(clamp01(v) * 255); };
    snprintf(tip, sizeof tip, "#%02X%02X%02X\nClick for fill, right-click for outline.\nDouble-click to change it. Drag it onto any color setting.", b(pal[i].r), b(pal[i].g), b(pal[i].b));
    swatch("s", pal[i], tip);
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) editing = i, openEditor = true;
    if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
      dragging = i;
      ImGui::SetDragDropPayload(IMGUI_PAYLOAD_TYPE_COLOR_4F, &pal[i], sizeof(float) * 4, ImGuiCond_Once);
      ImGui::EndDragDropSource();
    }
    if (ImGui::BeginDragDropTarget()) {
      if (auto* p = ImGui::AcceptDragDropPayload(IMGUI_PAYLOAD_TYPE_COLOR_4F)) {
        if (dragging >= 0) from = dragging, to = i;  // a swatch changes places
        else memcpy(&pal[i], p->Data, sizeof(float) * 4), a.touch();
      }
      ImGui::EndDragDropTarget();
    }
    ImGui::PopID();
    ImGui::SameLine();
  }
  if (from >= 0 && from != to) {
    Color c = pal[from];
    pal.erase(pal.begin() + from), pal.insert(pal.begin() + to, c);
    a.touch();
  }
  if (!ImGui::GetDragDropPayload()) dragging = -1;
  if (ImGui::GetCursorScreenPos().x + s > right) ImGui::NewLine();
  ImGui::BeginDisabled(pal.size() >= kMaxPalette);
  if (ImGui::Button("+", {s, s})) {
    Color c = currentColor(a);
    if (c.a <= 0) c = {1, 1, 1, 1};
    pal.push_back(c), a.touch();
    editing = (int)pal.size() - 1, openEditor = true;
  }
  ImGui::EndDisabled();
  ui::tooltip("Add the current fill color, then change it");

  if (openEditor) ImGui::OpenPopup("edit");
  ImGui::PopStyleVar(2);
  if (ImGui::BeginPopup("edit")) {
    if (editing < 0 || editing >= (int)pal.size()) ImGui::CloseCurrentPopup();
    else {
      float* c = &pal[editing].r;
      ImGui::SetNextItemWidth(px(210));
      if (ImGui::ColorPicker4("##p", c, ImGuiColorEditFlags_AlphaPreviewHalf | ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_NoSidePreview |
                                            ImGuiColorEditFlags_DisplayRGB | ImGuiColorEditFlags_DisplayHex))
        a.touch();
      if (ImGui::Button("Remove from palette", {px(210), 0})) pal.erase(pal.begin() + editing), a.touch(), ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
  if (ImGui::BeginPopup("palettes")) paletteMenu(a), ImGui::EndPopup();
  ImGui::End();
}
}  // namespace pp
