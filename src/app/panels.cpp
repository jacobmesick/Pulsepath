// Properties panel, menu bar and keyboard shortcuts.
#include <cstring>

#include "app.h"
#include "imgui_internal.h"

namespace pp {
using ui::px;

static void controlRow(App& a, int i) {
  Graph& g = a.graph;
  Control& c = g.controls[i];
  Node* n = g.find(c.node);
  if (!n) return;
  const Pin& p = n->pin(c.pin);
  const bool learning = g.learning == i, wired = g.linkInto(c.node, c.pin);
  ImGui::PushID(c.node * 1000 + c.pin);
  ImGui::BeginGroup();
  float full = ImGui::GetContentRegionAvail().x;
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(c.label.c_str());
  if (ImGui::IsItemClicked()) a.select(c.node);
  ui::tooltip("Click to find its node");

  // MIDI button
  char midi[32];
  if (learning) snprintf(midi, sizeof midi, "Move a knob");
  else if (c.midiNumber >= 0) snprintf(midi, sizeof midi, "%s %d", c.midiNote ? "Note" : "CC", c.midiNumber);
  else snprintf(midi, sizeof midi, "Learn MIDI");
  float more = ImGui::GetFrameHeight(), mw = px(92);
  ImGui::SameLine(full - mw - more - px(4));
  int pushed = 0;
  if (learning) {
    float pulse = 0.55f + 0.45f * std::sin((float)ImGui::GetTime() * 7);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.894f, 0.36f, 0.25f, 0.35f + 0.5f * pulse));
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32_WHITE), pushed = 2;
  } else if (c.midiNumber >= 0) ImGui::PushStyleColor(ImGuiCol_Text, ui::kLearn), pushed = 1;
  if (ImGui::Button(midi, {mw, 0})) g.learning = learning ? -1 : i;
  ImGui::PopStyleColor(pushed);
  if (c.midiNumber >= 0 && !learning) {
    char tip[80];
    snprintf(tip, sizeof tip, "Channel %d. Click to learn a different control.", c.midiChannel + 1);
    ui::tooltip(tip);
  } else ui::tooltip(learning ? "Waiting for a knob, fader or pad. Click to cancel." : "Click, then move a knob, fader or pad");
  ImGui::SameLine(0, px(4));
  ImVec2 at = ImGui::GetCursorScreenPos();
  if (ImGui::Button("##more", {more, 0})) ImGui::OpenPopup("more");
  for (int k = -1; k <= 1; k++) ImGui::GetWindowDrawList()->AddCircleFilled({at.x + more / 2 + k * px(4.5f), at.y + more / 2}, px(1.4f), ui::kText);

  ImGui::BeginDisabled(wired);
  if (ui::valueWidget("v", p, wired ? n->live[c.pin] : n->in[c.pin], full, c.min, c.max, true)) c.gliding = false, a.touch();
  ImGui::EndDisabled();
  if (wired) ui::tooltip("A wire drives this setting right now");

  bool removed = false;
  int swap = -1;
  if (ImGui::BeginPopup("more")) {
    char name[64];
    snprintf(name, sizeof name, "%s", c.label.c_str());
    ImGui::SetNextItemWidth(px(190));
    if (ImGui::InputText("Name", name, sizeof name)) c.label = name, a.touch();
    if (p.type == Type::Number && p.kind != Pin::Toggle && p.kind != Pin::Button) {
      float speed = std::max(0.001f, std::fabs(p.max - p.min) / 400);
      ImGui::SetNextItemWidth(px(190));
      if (ImGui::DragFloat("Lowest", &c.min, speed, 0, 0, "%.6g")) a.touch();
      ImGui::SetNextItemWidth(px(190));
      if (ImGui::DragFloat("Highest", &c.max, speed, 0, 0, "%.6g")) a.touch();
      if (p.kind == Pin::Slider) {
        ImGui::SetNextItemWidth(px(190));
        if (ImGui::SliderFloat("MIDI glide", &c.glide, 0, 1, "%.2f s")) a.touch();
        ui::tooltip("Smooths the steps of a MIDI knob");
      }
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Move up", nullptr, false, i > 0)) swap = i - 1;
    if (ImGui::MenuItem("Move down", nullptr, false, i + 1 < (int)g.controls.size())) swap = i + 1;
    if (c.midiNumber >= 0 && ImGui::MenuItem("Forget MIDI control")) c.midiNumber = c.midiChannel = -1, a.touch();
    if (ImGui::MenuItem("Remove from panel")) removed = true;
    ImGui::EndPopup();
  }
  ImGui::EndGroup();
  ImGui::Dummy({0, px(3)});
  ImGui::PopID();
  if (swap >= 0) std::swap(g.controls[i], g.controls[swap]), g.learning = -1, a.touch();
  if (removed) g.unexpose(c.node, c.pin), a.touch();
}

static bool groupInspector(App& a) {
  Graph& g = a.graph;
  Group* k = g.findGroup(g.groupOf(a.selection));
  if (!k || (a.selection.size() == 1 && k->open)) return false;  // one node in an open frame: show the node
  char name[64];
  snprintf(name, sizeof name, "%s", k->name.c_str());
  ImGui::SetNextItemWidth(-1);
  if (ImGui::InputTextWithHint("##group", "Group name", name, sizeof name)) k->name = name, a.touch();
  ImGui::TextDisabled("Group of %d node%s", (int)a.selection.size(), a.selection.size() == 1 ? "" : "s");
  if (ui::tintPicker(k->tint)) a.touch();
  ImGui::Dummy({0, px(2)});
  if (ImGui::Button(k->open ? "Close" : "Open")) k->open = !k->open, a.touch();
  ui::tooltip(k->open ? "Show it as one box" : "Show the nodes inside, in a frame");
  ImGui::SameLine();
  if (ImGui::Button("Ungroup")) return a.ungroupSelection(), true;
  if (!k->open) {
    ImGui::PushStyleColor(ImGuiCol_Text, ui::kDim);
    ImGui::TextWrapped("To put a setting on the closed box, open the group, right-click the setting and choose Show on group.");
    ImGui::PopStyleColor();
  }
  return true;
}

static void inspector(App& a) {
  Graph& g = a.graph;
  if (groupInspector(a)) return;
  Node* n = g.find(a.primary());
  if (!n) {
    if (a.selection.empty()) ImGui::TextDisabled("Select an object or node to see its settings.");
    else {
      ImGui::TextDisabled("%d nodes are selected.", (int)a.selection.size());
      if (ui::smallButton("Group them", "Ctrl+G")) a.groupSelection();
    }
    if (a.selection.empty()) {
      ImGui::Dummy({0, px(4)});
      float s[2] = {g.width, g.height};
      ImGui::SetNextItemWidth(px(150));
      if (ImGui::InputFloat2("Canvas size", s, "%.0f")) g.width = std::clamp(s[0], 16.f, 8192.f), g.height = std::clamp(s[1], 16.f, 8192.f), a.touch();
    }
    return;
  }
  char name[64];
  snprintf(name, sizeof name, "%s", n->name.c_str());
  ImGui::SetNextItemWidth(-1);
  if (ImGui::InputTextWithHint("##name", n->def->label.c_str(), name, sizeof name)) n->name = name, a.touch();
  if (!n->def->help.empty()) {
    ImGui::PushStyleColor(ImGuiCol_Text, ui::kDim);
    ImGui::TextWrapped("%s", n->def->help.c_str());
    ImGui::PopStyleColor();
  }
  ImGui::Dummy({0, px(2)});
  float full = ImGui::GetContentRegionAvail().x, h = ImGui::GetFrameHeight(), labelW = std::min(px(110), full * 0.38f);
  for (int i = 0; i < (int)n->in.size(); i++) {
    const Pin& p = n->pin(i);
    if (wireOnly(p.type)) continue;
    ImGui::PushID(i);
    bool wired = g.linkInto(n->id, i), on = g.controlFor(n->id, i);
    ImVec2 at = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("pin", {h, h})) on ? g.unexpose(n->id, i) : (void)g.expose(n->id, i), a.touch();
    bool hot = ImGui::IsItemHovered();
    auto* dl = ImGui::GetWindowDrawList();
    ImVec2 c{at.x + h / 2, at.y + h / 2};
    if (on) dl->AddCircleFilled(c, px(4.5f), ui::kLearn);
    else dl->AddCircle(c, px(4.5f), hot ? ui::kLearn : ui::kDim, 0, px(1.3f));
    ui::tooltip(on ? "On the Properties panel. Click to remove." : "Put on the Properties panel");
    ImGui::SameLine(0, px(2));
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(p.name.c_str());
    ImGui::SameLine(labelW + h);
    ImGui::BeginDisabled(wired);
    if (ui::valueWidget("v", p, wired ? n->live[i] : n->in[i], full - labelW - h, p.min, p.max, false)) a.touch();
    ImGui::EndDisabled();
    if (wired) ui::tooltip("Driven by a wire");
    ImGui::PopID();
  }
  if (n->def->type == "import") {
    ImGui::Dummy({0, px(4)});
    if (ImGui::Button(a.reading ? "Reading..." : n->art ? "Choose another file..." : "Choose file...", {-1, 0}) && !a.reading) a.chooseArt({n->id, {}, {}});
    ui::tooltip("Or drag a file onto the node");
    if (n->art) {
      if (!n->art->parts.empty()) {
        if (ImGui::Button("Split into parts", {-1, 0})) return a.splitImport();
        ui::tooltip("One node for each part, so that each can move by itself");
      }
      if (ImGui::Button("Convert to paths", {-1, 0})) return a.convertToPath();
      ui::tooltip("Turns the shapes into points you can edit, with colors you can wire");
      ImGui::PushStyleColor(ImGuiCol_Text, ui::kDim);
      const int part = (int)std::lround(n->live[4].n), parts = (int)n->art->parts.size();
      ImGui::TextWrapped("%s: %d shape%s%s", n->art->name.c_str(), (int)n->art->items.size(), n->art->items.size() == 1 ? "" : "s", parts ? (", " + std::to_string(parts) + " parts").c_str() : "");
      if (part > 0 && parts) ImGui::TextWrapped("Showing part %d: %s", std::min(part, parts), n->art->part(std::min(part, parts)).name.c_str());
      if (!n->art->left.empty()) ImGui::TextWrapped("%s", n->art->left.c_str());
      ImGui::PopStyleColor();
    }
  } else if (n->def->category == "Objects" && n->def->type != "path") {
    ImGui::Dummy({0, px(4)});
    if (ImGui::Button("Convert to path", {-1, 0})) a.convertToPath();
    ui::tooltip("Turns this live shape into points you can edit");
  }
}

void drawProperties(App& a) {
  ImGui::Begin("Properties");
  if (a.graph.controls.empty()) {
    ImGui::PushStyleColor(ImGuiCol_Text, ui::kDim);
    ImGui::TextWrapped("Nothing here yet. Select a node and click the circle beside any setting to put it on this panel.");
    ImGui::PopStyleColor();
  }
  for (int i = 0; i < (int)a.graph.controls.size(); i++) controlRow(a, i);
  ImGui::End();
  ImGui::Begin("Selected node");
  inspector(a);
  ImGui::End();
}

static bool confirmDiscard(App& a) {  // one undo-free action: offer to save first
  return !a.unsaved;
}
static std::string pendingOpen;
enum class Pending { None, New, Example, Open } static pending = Pending::None;
static void request(App& a, Pending p);
static void perform(App& a, Pending p) {
  if (p == Pending::New) a.newScene(false);
  if (p == Pending::Example) a.newScene(true);
  if (p == Pending::Open)
    if (auto f = askOpenFile("PulsePath scene", kSceneExtension); !f.empty()) a.open(f);
}
static void request(App& a, Pending p) {
  if (confirmDiscard(a)) perform(a, p);
  else pending = p;
}
static void saveAs(App& a) {
  if (auto f = askSaveFile("PulsePath scene", kSceneExtension); !f.empty()) a.save(f);
}
static void saveNow(App& a) { a.file.empty() ? saveAs(a) : (void)a.save(a.file); }

static void audioMeter(App& a) {
  auto& f = a.analyzer.frame();
  ImVec2 p = ImGui::GetCursorScreenPos();
  float w = px(96), h = ImGui::GetFrameHeight(), y1 = p.y + h - px(5), top = p.y + px(5);
  auto* dl = ImGui::GetWindowDrawList();
  for (int i = 0; i < 32; i++) {
    float v = std::max(f.spectrum[i * 2], f.spectrum[i * 2 + 1]), x = p.x + w * i / 32;
    dl->AddRectFilled({x, y1 - std::max(px(1), (y1 - top) * v)}, {x + w / 32 - 1, y1}, ui::gold(230));
  }
  float r = px(3.5f);
  dl->AddCircleFilled({p.x + w + px(10), p.y + h / 2}, r, ImGui::GetColorU32(ImVec4(0.97f, 0.84f, 0.54f, 0.15f + 0.85f * f.beatPulse)));
  ImGui::Dummy({w + px(18), h});
  ui::tooltip(a.capture.error().empty() ? a.capture.current().name.c_str() : a.capture.error().c_str());
}
static void tapTempo(App& a) {
  static double last = 0, sum = 0;
  static int n = 0;
  double t = ImGui::GetTime(), d = t - last;
  last = t;
  a.frame.beats = std::round(a.frame.beats);  // the tap is the downbeat
  if (d > 2) return void(sum = n = 0);
  sum += d, n++;
  if (n >= 2) a.graph.bpm = std::clamp((float)(60 * n / sum), 40.f, 240.f), a.touch();
}

void drawMenuBar(App& a) {
  if (pending != Pending::None) ImGui::OpenPopup("Save changes?");
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, {0.5f, 0.5f});
  if (ImGui::BeginPopupModal("Save changes?", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)) {
    ImGui::TextUnformatted("This scene has changes that are not saved.");
    ImGui::Dummy({0, px(6)});
    Pending p = pending;
    bool go = false;
    if (ImGui::Button("Save first")) saveNow(a), go = !a.unsaved;
    ImGui::SameLine();
    if (ImGui::Button("Discard changes")) go = true;
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) pending = Pending::None, ImGui::CloseCurrentPopup();
    if (go) pending = Pending::None, ImGui::CloseCurrentPopup(), perform(a, p);
    ImGui::EndPopup();
  }

  if (!ImGui::BeginMainMenuBar()) return;
  if (ImGui::BeginMenu("File")) {
    if (ImGui::MenuItem("New", "Ctrl+N")) request(a, Pending::New);
    if (ImGui::MenuItem("Open...", "Ctrl+O")) request(a, Pending::Open);
    if (ImGui::MenuItem("Open example scene")) request(a, Pending::Example);
    ImGui::Separator();
    if (ImGui::MenuItem("Save", "Ctrl+S")) saveNow(a);
    if (ImGui::MenuItem("Save as...", "Ctrl+Shift+S")) saveAs(a);
    ImGui::Separator();
    if (ImGui::MenuItem("Import drawing...", "Ctrl+I")) a.chooseArt();
    ui::tooltip("Or drag the file onto the canvas or the nodes");
    ImGui::Separator();
    if (ImGui::MenuItem("Export SVG...", "Ctrl+E"))
      if (auto f = askSaveFile("SVG drawing", "svg"); !f.empty()) a.exportSvgFile(f);
    if (ImGui::MenuItem("Export PNG..."))
      if (auto f = askSaveFile("PNG image", "png"); !f.empty()) a.exportPng(f);
    static std::string projects;
    if (ImGui::IsWindowAppearing()) projects = wallpaperProjects();
    if (!projects.empty()) {
      if (ImGui::MenuItem("Add to Wallpaper Engine")) a.exportWallpaper();
      ui::tooltip("A live wallpaper that moves to your music. What is on the Properties panel becomes its settings.");
    }
    if (ImGui::MenuItem("Export wallpaper folder..."))
      if (auto f = askFolder("Where to put the wallpaper"); !f.empty()) a.exportWallpaper(f);
    ImGui::EndMenu();
  }
  if (ImGui::BeginMenu("Edit")) {
    if (ImGui::MenuItem("Undo", "Ctrl+Z", false, !a.undo.empty())) a.doUndo();
    if (ImGui::MenuItem("Redo", "Ctrl+Y", false, !a.redo.empty())) a.doRedo();
    ImGui::Separator();
    if (ImGui::MenuItem("Cut", "Ctrl+X", false, !a.selection.empty())) a.cutSelection();
    if (ImGui::MenuItem("Copy", "Ctrl+C", false, !a.selection.empty())) a.copySelection();
    if (ImGui::MenuItem("Paste", "Ctrl+V")) a.paste();
    if (ImGui::MenuItem("Paste in place", "Ctrl+Shift+V")) a.paste(App::PasteAs::InPlace);
    if (ImGui::MenuItem("Duplicate", "Ctrl+D", false, !a.selection.empty())) a.duplicateSelection();
    if (ImGui::MenuItem("Delete", "Del", false, !a.selection.empty())) a.deleteSelection();
    ImGui::Separator();
    if (ImGui::MenuItem("Select all", "Ctrl+A")) a.selectAll();
    if (ImGui::MenuItem("Deselect all", "Ctrl+Shift+A", false, !a.selection.empty())) a.deselectAll();
    ImGui::Separator();
    if (ImGui::BeginMenu("Combine shapes", !combinable(a.graph, a.selection).empty())) combineMenu(a), ImGui::EndMenu();
    arrangeMenu(a);
    if (ImGui::MenuItem("Group", "Ctrl+G", false, !a.selection.empty())) a.groupSelection();
    if (ImGui::MenuItem("Ungroup", "Ctrl+Shift+G", false, a.graph.groupOf(a.selection) != 0)) a.ungroupSelection();
    ImGui::Separator();
    if (ImGui::MenuItem("Convert to path", "Ctrl+Shift+C", false, a.primary())) a.convertToPath();
    ImGui::EndMenu();
  }
  if (ImGui::BeginMenu("View")) {
    if (ImGui::BeginMenu("Layout")) {
      if (ImGui::MenuItem("Nodes beside the canvas", "Ctrl+1")) a.wantLayout = Layout::Beside;
      if (ImGui::MenuItem("Nodes below the canvas", "Ctrl+2")) a.wantLayout = Layout::Below;
      if (ImGui::MenuItem("Large canvas, the rest at the side", "Ctrl+3")) a.wantLayout = Layout::Stacked;
      ImGui::Separator();
      ImGui::TextDisabled("Or drag a panel by its name to put it anywhere.");
      ImGui::EndMenu();
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Fit canvas", "Ctrl+0")) a.fitCanvas = true;
    if (ImGui::MenuItem("Show all nodes")) a.fitGraph = true;
    if (ImGui::MenuItem("Output only", "F11")) a.outputOnly = true;
    ui::tooltip("Just the picture, full screen. OBS can capture this window.");
    ImGui::EndMenu();
  }
  if (ImGui::BeginMenu("Output")) {
    ImGui::MenuItem("Send to Spout", nullptr, &a.spoutOn, SpoutOutput::supported());
    ui::tooltip("Live picture for Resolume, OBS, HeavyM and other programs that receive Spout");
    ImGui::MenuItem("Transparent background", nullptr, &a.spoutTransparent, a.spoutOn);
    ui::tooltip("Sends the shapes without the background, to lay them over other video");
    ImGui::Separator();
    if (a.spout.sending()) ImGui::TextDisabled("Sending as \"%s\", %d x %d", a.spout.name().c_str(), a.spout.width(), a.spout.height());
    else if (a.spoutOn && !a.spout.error().empty()) ImGui::TextColored({0.95f, 0.5f, 0.4f, 1}, "%s", a.spout.error().c_str());
    else ImGui::TextDisabled("Not sending");
    ImGui::EndMenu();
  }
  if (ImGui::BeginMenu("Replay")) {
    Replay& r = a.replay;
    const bool can = Replay::supported() && r.on && r.error().empty();
    for (int i = 1; i <= 4; i++) {
      char label[40], key[8];
      snprintf(label, sizeof label, "Save the last %d seconds", i * 15), snprintf(key, sizeof key, "F%d", i + 4);
      if (ImGui::MenuItem(label, key, false, can && !r.saving())) a.saveReplay(i * 15);
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Save with a MIDI button...", nullptr, false, can)) a.addReplayButton();
    ui::tooltip("Adds a Save Replay node, which waits for a pad or button");
    if (ImGui::MenuItem("Show my clips", nullptr, false, Replay::supported())) a.openClips();
    ImGui::Separator();
    ImGui::MenuItem("Keep the last minute ready", nullptr, &r.on, Replay::supported());
    ui::tooltip("Records the canvas and the sound to memory all the time. Nothing goes to disk until you save.");
    if (!Replay::supported()) ImGui::TextDisabled("Needs Windows");
    else if (!r.error().empty()) ImGui::TextColored({0.95f, 0.5f, 0.4f, 1}, "%s", r.error().c_str());
    else if (r.on && !r.encoder().empty()) ImGui::TextDisabled("%.0f s ready, %.0f MB, %s", r.seconds(), r.megabytes(), r.encoder().c_str());
    ImGui::EndMenu();
  }
  if (ImGui::BeginMenu("Audio")) {
    if (ImGui::IsWindowAppearing()) a.sources = a.capture.sources();
    for (auto& s : a.sources)
      if (ImGui::MenuItem(s.name.c_str(), nullptr, s.name == a.capture.current().name)) a.capture.start(s);
    ImGui::Separator();
    ImGui::MenuItem("Auto level", nullptr, &a.analyzer.autoLevel);
    ui::tooltip("Keeps movement strong whatever the volume of the stream");
    ImGui::SetNextItemWidth(px(140));
    ImGui::SliderFloat("Gain", &a.analyzer.gain, 0, 4, "%.2f");
    if (!a.capture.error().empty()) ImGui::TextColored({0.95f, 0.5f, 0.4f, 1}, "%s", a.capture.error().c_str());
    ImGui::EndMenu();
  }
  if (ImGui::BeginMenu("MIDI")) {
    if (a.midi.devices().empty()) ImGui::TextDisabled("No controller found. Plug one in and it appears here.");
    for (auto& d : a.midi.devices()) ImGui::TextUnformatted(d.c_str());
    ImGui::EndMenu();
  }

  std::string title = a.file.empty() ? "Untitled" : a.file.substr(a.file.find_last_of("/\\") + 1);
  if (a.unsaved) title += " (edited)";
  ImGui::SameLine(0, px(24));
  ImGui::TextDisabled("%s", std::chrono::steady_clock::now() < a.statusUntil ? a.status.c_str() : title.c_str());

  bool test = a.capture.current().kind == AudioCapture::TestBeat;
  float right = px(96 + 18 + 74 + 44 + 62 + 40 + (test ? 74 : 0));
  ImGui::SameLine(ImGui::GetWindowWidth() - right);
  if (test) {  // never let the built-in beat pass for real music
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui::kLearn), "Test beat");
    ui::tooltip("Moving to a built-in beat, not to your music. Choose a source in the Audio menu.");
  }
  audioMeter(a);
  ImGui::SetNextItemWidth(px(74));
  if (ImGui::DragFloat("##bpm", &a.graph.bpm, 0.25f, 40, 240, "%.1f BPM", ImGuiSliderFlags_AlwaysClamp)) a.touch();
  if (ui::smallButton("Tap", "Tap in time with the music to set the tempo")) tapTempo(a);
  ImGui::TextDisabled("%.0f fps", ImGui::GetIO().Framerate);
  ImGui::EndMainMenuBar();
}

void handleShortcuts(App& a) {
  auto& io = ImGui::GetIO();
  // A macro pad can press a key and let go of Ctrl within one picture, so Ctrl also counts if it was held one picture ago.
  static bool ctrlBefore = false, shiftBefore = false;
  const bool ctrl = io.KeyCtrl || ctrlBefore, shift = io.KeyShift || shiftBefore;
  ctrlBefore = io.KeyCtrl, shiftBefore = io.KeyShift;
  if (ImGui::IsKeyPressed(ImGuiKey_F11, false)) a.outputOnly = !a.outputOnly;
  const bool wasOutputOnly = a.outputOnly, closedPopup = ImGui::GetCurrentContext()->OpenPopupStack.Size > 0;
  if (a.outputOnly && ImGui::IsKeyPressed(ImGuiKey_Escape)) a.outputOnly = false;
  for (int i = 0; i < 4; i++)  // works while typing and in Output only, because the moment passes
    if (ImGui::IsKeyPressed((ImGuiKey)(ImGuiKey_F5 + i), false)) a.saveReplay(15 * (i + 1));
  if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && ImGui::GetCurrentContext()->OpenPopupStack.Size > 0 && pending == Pending::None)
    ImGui::ClosePopupToLevel(0, true);
  if (io.WantTextInput || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) return;
  auto key = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, false); };
  if (ctrl) {
    if (ImGui::IsKeyPressed(ImGuiKey_Z)) shift ? a.doRedo() : a.doUndo();
    if (ImGui::IsKeyPressed(ImGuiKey_Y)) a.doRedo();
    if (key(ImGuiKey_D)) a.duplicateSelection();
    if (key(ImGuiKey_G)) shift ? a.ungroupSelection() : a.groupSelection();
    if (key(ImGuiKey_A)) shift ? a.deselectAll() : a.selectAll();
    if (key(ImGuiKey_N)) request(a, Pending::New);
    if (key(ImGuiKey_O)) request(a, Pending::Open);
    if (key(ImGuiKey_S)) shift ? saveAs(a) : saveNow(a);
    if (key(ImGuiKey_C)) shift ? a.convertToPath() : (void)a.copySelection();
    if (key(ImGuiKey_X)) a.cutSelection();
    if (key(ImGuiKey_V)) a.paste(shift ? App::PasteAs::InPlace : App::PasteAs::Beside);
    if (key(ImGuiKey_0)) a.fitCanvas = true;
    for (int i = 0; i < (int)Layout::Count; i++)
      if (key((ImGuiKey)(ImGuiKey_1 + i))) a.wantLayout = (Layout)i;
    if (key(ImGuiKey_I)) a.chooseArt();
    if (key(ImGuiKey_E))
      if (auto f = askSaveFile("SVG drawing", "svg"); !f.empty()) a.exportSvgFile(f);
    return;
  }
  static const std::pair<ImGuiKey, Tool> tools[] = {{ImGuiKey_V, Tool::Select}, {ImGuiKey_A, Tool::Node}, {ImGuiKey_P, Tool::Pen}, {ImGuiKey_R, Tool::Rect},
                                                     {ImGuiKey_E, Tool::Ellipse}, {ImGuiKey_G, Tool::Polygon}, {ImGuiKey_S, Tool::Star}, {ImGuiKey_H, Tool::Hand}};
  for (auto [k, t] : tools)
    if (key(k)) a.setTool(t);
  if (key(ImGuiKey_Escape) && a.pen.pts.empty() && a.tool != Tool::Pen && !wasOutputOnly && !closedPopup) a.deselectAll();
  bool del = key(ImGuiKey_Delete) || key(ImGuiKey_Backspace);
  if (del && !a.selection.empty() && (a.graphFocused || (a.anchors.empty() && a.pen.pts.empty()))) a.deleteSelection();
}
}  // namespace pp
