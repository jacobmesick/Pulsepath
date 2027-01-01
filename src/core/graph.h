#pragma once
#include <array>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "artwork.h"
#include "audio_analysis.h"
#include "geometry.h"
#include "palette.h"

namespace pp {

enum class Type { Number, Color, Shape, Point };
inline bool wireOnly(Type t) { return t == Type::Shape || t == Type::Point; }  // nothing to type in by hand
// What a Point node does to the points of a path.
struct PointMove {
  std::vector<int> points;  // their Anchor::id
  Vec2 add, in, out;        // in and out: to the handles
  float turn = 0, scale = 1;
  bool smooth = false;
};
bool movePoints(Path& path, const PointMove& m);  // false when it has none of them

struct Value {
  Type type = Type::Number;
  float n = 0;
  Color c;
  ShapePtr s;
  std::shared_ptr<const PointMove> m;
  Value() = default;
  Value(float v) : n(v) {}
  Value(Color v) : type(Type::Color), c(v) {}
  Value(ShapePtr v) : type(Type::Shape), s(std::move(v)) {}
  Value(std::shared_ptr<const PointMove> v) : type(Type::Point), m(std::move(v)) {}
  Value as(Type t) const;
};

// Every setting of every node is an input pin: that is what lets anything be
// wired, put on the Properties panel, or learned by a MIDI knob.
struct Pin {
  std::string name;
  Type type = Type::Number;
  float def = 0, min = 0, max = 1;
  Color color;
  enum Kind { Slider, Int, Toggle, Choice, Button } kind = Slider;
  std::vector<std::string> options;  // for Choice
  const char* unit = "";
  bool drawn = false;    // starts where the drawing has it, so it has no default of its own
  bool repeats = false;  // last input of a node that keeps growing (Layers)
};

// How many decimals to show for a value, so that what was typed is what you see.
// `fine` shows enough to drag small values precisely.
int shownDecimals(float v, float range, bool fine = false);

struct MidiState {
  std::array<std::array<float, 128>, 16> cc{};
  std::array<std::array<float, 128>, 16> note{};  // velocity while held
};

struct FrameContext {
  double time = 0;
  float dt = 1 / 60.f;
  double beats = 0;  // musical position
  float bpm = 120;
  AudioFrame audio;
  MidiState midi;
  float width = 1920, height = 1080;
};

struct Node;
struct Eval {
  Node& node;
  const FrameContext& f;
  const Palette& palette;
  float num(int i) const;
  int integer(int i) const;
  bool on(int i) const;
  Color col(int i) const;
  const Shape& shape(int i) const;
  ShapePtr shapePtr(int i) const;
  float& state(int i) const;  // persists between frames, starts at 0
  void out(int i, Value v) const;
};

struct NodeDef {
  std::string type, label, category, help;
  std::vector<Pin> in, out;
  std::function<void(const Eval&)> eval;
};
const std::vector<NodeDef>& nodeLibrary();
const NodeDef* findNodeDef(const std::string& type);

struct Node {
  int id = 0;
  const NodeDef* def = nullptr;
  Vec2 pos;                 // in the node graph
  std::string name;         // optional user label
  std::vector<Value> in;    // values typed in by hand
  std::vector<Value> live;  // what each input is right now (wire or hand)
  std::vector<Value> out;
  std::vector<float> state;
  bool collapsed = false;   // show only what is wired
  Path path;                // drawn anchors, for the Pen Path node
  std::vector<int> points;       // the Anchor::id of each point a Point node stands for
  std::array<float, 6> seen{};  // where that point was when it and the node last agreed
  Path moved;               // the path with its Point nodes applied, while there are any
  ArtPtr art;               // the drawing an Import node holds
  ShapePtr artShape;        // that drawing in place, kept while nothing about it changes
  std::array<float, 9> artKey{};
  const Artwork* artFrom = nullptr;
  int group = 0;            // the Group it sits in, or 0
  const Pin& pin(int i) const { return def->in[std::min<size_t>(i, def->in.size() - 1)]; }
  int inputIndex(const std::string& pinName) const;
  std::string title() const { return name.empty() ? def->label : name; }
};

// A named box around nodes. Groups only change how the graph looks: wires, MIDI and
// animation reach straight through them, so grouping can never change the picture.
struct Group {
  int id = 0, parent = 0;
  std::string name = "Group";
  bool open = false;  // open: a frame around its nodes; closed: one box with the wires that cross its edge
  int tint = 0;
  std::vector<std::pair<int, int>> shown;  // settings (node, pin) offered on the closed box
};

struct Link {
  int from = 0, fromPin = 0, to = 0, toPin = 0;
};

// A node setting placed on the Properties panel.
struct Control {
  int node = 0, pin = 0;
  std::string label;
  float min = 0, max = 1;
  int midiChannel = -1, midiNumber = -1;  // -1: no MIDI assigned
  bool midiNote = false;
  float glide = 0.05f;  // seconds; hides the 128 steps of a MIDI knob
  // runtime
  bool gliding = false;
  float target = 0;
};

class Graph {
 public:
  std::vector<std::unique_ptr<Node>> nodes;
  std::vector<Link> links;
  std::vector<Control> controls;
  std::vector<Group> groups;
  float width = 1920, height = 1080;
  float bpm = 120;
  Palette palette = readyPalettes()[0].colors;  // the swatches, which Palette nodes read live

  Node* add(const std::string& type, Vec2 pos = {});
  void remove(int id);
  Node* find(int id) const;
  Node* output() const;  // the Canvas Output node, if there is one
  // Replaces any wire already in `toPin`. Refuses loops and mismatched types.
  bool connect(int from, int fromPin, int to, int toPin);
  void disconnect(int to, int toPin);
  const Link* linkInto(int to, int toPin) const;
  bool wired(int from, int fromPin) const;  // whether any wire leaves this output
  bool canConnect(int from, int fromPin, int to, int toPin) const;

  // --- groups ---
  Group* findGroup(int id);
  const Group* findGroup(int id) const { return const_cast<Graph*>(this)->findGroup(id); }
  std::vector<int> members(int group) const;  // nodes, including those in groups inside it
  bool isInside(int group, int ancestor) const;  // or the same
  Group* groupNodes(const std::set<int>& nodes);  // null when there is nothing to group
  void ungroup(int group);
  void moveToGroup(const std::set<int>& nodes, int group);  // 0 takes them out
  int groupOf(const std::set<int>& nodes) const;  // the group with exactly these nodes, or 0
  // Copies groups whose nodes were all copied. `copies` maps old node to new.
  void copyGroups(const std::map<int, int>& copies);

  // Brings in the nodes of another graph, with their wires and groups but without controls. Those already in
  // `ids` (old to new) are wired to instead; the new ones are added to it.
  void absorb(const Graph& from, std::map<int, int>& ids, Vec2 shift);

  // --- points of a path as nodes ---
  // One node for each point that has none yet, or one that moves them together. Returns the new nodes.
  std::vector<int> addPointNodes(int path, const std::set<std::pair<int, int>>& anchors, bool together);
  std::vector<Node*> pointNodes(int path, int anchorId = 0) const;  // all of them, or those of one point
  Node* pathOf(const Node& point) const;
  // After points were deleted: removes their nodes, with every wire and control on them. Returns how many.
  int forgetLostPoints();

  void evaluate(const FrameContext& f);
  ShapePtr result() const;
  Color background() const;
  double evalMs = 0;

  // --- properties panel + MIDI ---
  Control* expose(int node, int pin);
  void unexpose(int node, int pin);
  Control* controlFor(int node, int pin);
  int learning = -1;  // index into controls waiting for a knob, or -1
  void midiMessage(int channel, int number, float value01, bool isNote);

  // Imported drawings can be large, so they are only written `withArt` for a file that leaves this
  // program. Otherwise they are named, and fromJson finds them again by that name.
  std::string toJson(bool withArt = false) const;
  bool fromJson(const std::string& text, std::string* error = nullptr);

 private:
  int nextId_ = 1;
  void normalizeRepeats(Node& n);
  void stepControls(float dt);
  void pruneGroups();
  void syncPoints();
  void meetPoint(Node& n);
  std::vector<Node*> order() const;

  // Where everything is, so that big scenes don't search the lists for every pin of every
  // frame. Holds positions, not pointers, so a copied or moved graph can keep it.
  struct Index {
    bool nodesOk = false, linksOk = false;
    std::unordered_map<int, int> node;            // id -> position in nodes
    std::vector<int> into;                        // positions in links, sorted by where they end
    std::vector<std::pair<int, int>> out;         // (from, fromPin) of every link, sorted
    struct Source { int node, pin, to; };
    struct Step { int node, first, last; };       // what to evaluate, and its range in sources
    std::vector<Step> steps;                      // in groups that don't depend on each other
    std::vector<int> groups;                      // where each group of steps ends
    std::vector<Source> sources;
  };
  mutable Index index_;
  const Index& nodeIndex() const;
  const Index& linkIndex() const;
};

Graph starterScene();
// The Layers node that makes the picture, created together with the output if there is none.
int pictureLayers(Graph& g);
// Adds a shape node to the picture: wires it through a Style node into Layers
// and the output, creating those if needed. Returns the shape node.
Node* placeObject(Graph& g, const std::string& type, Color fill, Color stroke, float strokeWidth);
// The same without a Style, for what brings its own colors.
Node* placeObject(Graph& g, const std::string& type);

// Which settings a palette click changes for a selected node: its own colors, or those of
// the nearest Style or Gradient on its wires. Pins are -1 where there is nothing to set.
struct ColorTarget {
  int node = 0, fill = -1, outline = -1;
};
ColorTarget colorTarget(const Graph& g, int node);

std::string exportSvg(const Graph& g);

}  // namespace pp
