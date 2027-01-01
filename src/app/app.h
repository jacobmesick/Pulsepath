#pragma once
#include <chrono>
#include <deque>
#include <memory>
#include <optional>
#include <set>
#include <string>

#include "core/arrange.h"
#include "core/edit.h"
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

struct ArtPlace {
  int node = 0;  // an Import node to give the drawing to, or 0 for a new one
  std::optional<Vec2> canvas, graph;  // where a new one goes
};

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
  int insideGroup = 0;  // a closed group acts as one shape on the canvas; double-clicking sets this to reach in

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
  bool graphFocused = false;  // the nodes were used last, not the canvas
  ArrangeOptions arrangeBy;
  Arrange lastSpacing = Arrange::SpaceAcross;

  // document
  std::string file;
  std::string status;
  std::chrono::steady_clock::time_point statusUntil{};
  void say(const std::string& s) { status = s, statusUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(4000 + 40 * std::max(0, (int)s.size() - 50)); }  // ImGui's clock stands still while a file dialog is open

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
  // The clipboard holds text, so copying works between scenes and between two open PulsePaths.
  enum class PasteAs { Beside, InPlace, At };
  std::string sceneId = newSceneId();
  static std::string newSceneId();
  std::string lastCopy;  // to put each further paste a bit further along
  int pastes = 0;
  bool copySelection();
  void cutSelection();
  void paste(PasteAs how = PasteAs::Beside, std::optional<Vec2> canvas = {}, std::optional<Vec2> nodes = {});
  void combineSelection(Combine how);
  void groupSelection();
  void selectAll();  // in the canvas or the nodes, whichever was used last
  void deselectAll();
  void arrangeSelection(Arrange how);
  void ungroupSelection();
  void convertToPath();
  void pointsToNodes(bool together);  // the selected points of the path being edited
  void deletePoints();
  void smoothPoints(bool smooth);
  Node* editedPath() const;  // the path whose points the Edit points tool shows
  void finishPen(bool closed);

  // Drawings from files. They are read in the background; the newest request wins.
  using Place = ArtPlace;
  void importArt(const std::string& path, Place where = {});
  void importText(const std::string& name, const std::string& data, Place where = {});
  void chooseArt(Place where = {});  // asks for the file first
  void finishImport();               // called every frame
  bool importToPaths(int node);      // false if it isn't one
  void splitImport();                // one Import node for each part
  struct Reading;
  std::shared_ptr<Reading> reading;
  std::vector<std::string> dropped;  // files let go over the window, until a panel takes them
  Vec2 droppedAt;
  void cancelPen() { pen = {}; }
  void setTool(Tool t);
  void newScene(bool starter);
  bool open(const std::string& path);
  bool save(const std::string& path);
  bool exportSvgFile(const std::string& path);
  bool exportPng(const std::string& path);
  // Writes a live wallpaper to `folder`, or straight into Wallpaper Engine's own list when empty.
  bool exportWallpaper(std::string folder = "");
};

void saveWindowPng(const char* path, int w, int h);  // for automated screenshots

// theme
namespace ui {
constexpr float kFontSize = 15;  // FontSizeBase follows PushFont, so menus and tips inside zoomed nodes ask for this
extern ImFont* font;
void applyTheme(float scale);
float px(float v);  // size in points -> pixels on this display
ImU32 typeColor(Type t, float alpha = 1);
// Kintsugi: dark grey pottery, mended with gold. Gold is for what is selected, live or being
// used. Red lacquer, the other half of the craft, marks MIDI, so the two are never confused.
constexpr ImU32 kGold = IM_COL32(219, 174, 86, 255), kAccent = kGold;
constexpr ImU32 kGoldBright = IM_COL32(247, 214, 138, 255), kGoldDim = IM_COL32(122, 98, 52, 255);
constexpr ImU32 kLearn = IM_COL32(228, 92, 64, 255);
constexpr ImU32 gold(int alpha) { return (kGold & ~IM_COL32_A_MASK) | ((ImU32)alpha << IM_COL32_A_SHIFT); }
constexpr ImU32 kText = IM_COL32(226, 225, 222, 255), kDim = IM_COL32(146, 145, 142, 255);
ImU32 color(Color c);
// Draws the right editor for a setting. Returns true when it changed.
bool valueWidget(const char* id, const Pin& p, Value& v, float width, float lo, float hi, bool slider);
void tooltip(const char* text);
bool smallButton(const char* label, const char* tip, bool on = false);
constexpr int kTints = 7;
ImU32 groupTint(int i);
// Swatches to pick a group's color from. Returns true when it changed.
bool tintPicker(int& tint);
}  // namespace ui

void drawToolbar(App& a);
void drawCanvas(App& a);
void arrangeMenu(App& a);
void combineMenu(App& a);  // the lines for combining the selection, inside an open menu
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
std::string askOpenFile(const char* filterName, const char* extension);  // several extensions: "svg;ai"
std::string askSaveFile(const char* filterName, const char* extension);
std::string askFolder(const char* title);
std::string wallpaperProjects();  // where Wallpaper Engine keeps a person's own wallpapers, or empty if it isn't installed

}  // namespace pp
