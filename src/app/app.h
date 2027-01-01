#pragma once
#include <deque>
#include <set>
#include <string>

#include "core/graph.h"
#include "imgui.h"
#include "io/audio_capture.h"
#include "io/midi_input.h"
#include "io/replay.h"
#include "io/spout_output.h"
#include "renderer.h"

namespace pp {

inline constexpr const char* kAppName = "PulsePath";  // the only place the display name lives
inline constexpr const char* kSceneExtension = "pulse";

enum class Tool { Select, Node, Pen, Rect, Ellipse, Polygon, Star, Hand };

enum class Layout { Beside, Below, Stacked, Count };  // where the nodes go; Count means "leave it"

struct App {
  Replay replay;  // first, because the sound card's thread writes to it until capture has stopped
  Graph graph;
  FrameContext frame;
  AudioAnalyzer analyzer;
  AudioCapture capture;
  std::vector<AudioCapture::Source> sources;
  MidiInput midi;
  Renderer renderer;

  // selection, shared by the canvas, the graph and the inspector
  std::set<int> selection;
  int primary() const { return selection.size() == 1 ? *selection.begin() : 0; }
  void select(int id) { selection.clear(); if (id) selection.insert(id); }

  // canvas
  Tool tool = Tool::Select;
  float zoom = 1;
  Vec2 pan;
  bool fitCanvas = true;
  Color fill{0.96f, 0.62f, 0.18f, 1}, stroke{1, 1, 1, 1};
  float strokeWidth = 4;
  Contour pen;  // the path being drawn
  std::set<std::pair<int, int>> anchors;  // selected (contour, anchor)
  bool outputOnly = false;

  Layout wantLayout = Layout::Count;  // set to rearrange the panels on the next frame

  // live output to other programs
  SpoutOutput spout;
  bool spoutOn = true;
  bool spoutTransparent = false;  // leave the background out, so the picture can sit over other video
  void sendPicture();  // to Spout and the replay buffer

  // graph view
  Vec2 graphPan{30, 30};
  float graphZoom = 0.8f;
  bool fitGraph = true;
  int reveal = 0;  // a node made from the canvas that should be brought into view
  bool graphFocused = false;

  // document
  std::string file;
  std::string status;
  double statusUntil = 0;
  void say(const std::string& s) { status = s, statusUntil = ImGui::GetTime() + 4; }

  // undo: whole-scene snapshots, taken once an edit has settled
  std::deque<std::string> undo, redo;
  std::string snapshot;
  bool edited = false;  // set by anything the user changes by hand
  bool unsaved = false;
  void touch() { edited = true; }
  void settleUndo(bool busy);
  void doUndo();
  void doRedo();
  void resetHistory();

  void saveReplay(double seconds);
  void addReplayButton();  // a Save Replay node, on the Properties panel and waiting for a MIDI pad
  void openClips();        // shows the folder in Explorer

  void deleteSelection();
  void duplicateSelection();
  void convertToPath();
  void finishPen(bool closed);
  void cancelPen() { pen = {}; }
  void setTool(Tool t);
  void newScene(bool starter);
  bool open(const std::string& path);
  bool save(const std::string& path);
  bool exportSvgFile(const std::string& path);
  bool exportPng(const std::string& path);
};

void saveWindowPng(const char* path, int w, int h);  // for automated screenshots

// theme
namespace ui {
extern ImFont* font;
void applyTheme(float scale);
float px(float v);  // size in points -> pixels on this display
ImU32 typeColor(Type t, float alpha = 1);
constexpr ImU32 kAccent = IM_COL32(77, 163, 255, 255);   // selection
constexpr ImU32 kLearn = IM_COL32(244, 158, 46, 255);    // MIDI and panel marks
constexpr ImU32 kText = IM_COL32(226, 228, 232, 255), kDim = IM_COL32(150, 154, 163, 255);
ImU32 color(Color c);
// Draws the right editor for a setting. Returns true when it changed.
bool valueWidget(const char* id, const Pin& p, Value& v, float width, float lo, float hi, bool slider);
void tooltip(const char* text);
bool smallButton(const char* label, const char* tip, bool on = false);
}  // namespace ui

void drawToolbar(App& a);
void drawCanvas(App& a);
void drawOutputOnly(App& a);
void drawGraph(App& a);
void drawProperties(App& a);
void drawPalette(App& a);
void drawMenuBar(App& a);
void handleShortcuts(App& a);
void arrangePanels(App& a);
std::string dataFolder();  // where PulsePath keeps its own files on this computer, or empty
std::string layoutPath();  // where the panel layout is remembered, or empty
bool writeFile(const std::string& path, const std::string& data);
std::string readFile(const std::string& path);  // empty when it cannot be read

// file dialogs: native on Windows
std::string askOpenFile(const char* filterName, const char* extension);
std::string askSaveFile(const char* filterName, const char* extension);

}  // namespace pp
