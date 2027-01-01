// Copying, pasting and combining shapes, as changes to the graph.
#pragma once
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "graph.h"

namespace pp {
// Adds the nodes that serve only these: what feeds them, and the effects on their way to the picture.
std::set<int> withHelpers(const Graph& g, std::set<int> ids);

// What was copied, as text for the clipboard. It is a small scene, so it also works between two PulsePaths.
// `whole`: shapes picked on the canvas, which bring along everything that drives them. Otherwise just these nodes.
// Controls and MIDI stay with the originals. Empty when there is nothing to copy.
std::string copyNodes(const Graph& g, const std::set<int>& ids, bool whole, const std::string& scene);
bool isCopy(const std::string& text);
struct Pasted {
  std::set<int> nodes;   // everything that was added
  std::set<int> picked;  // what was picked when it was copied
  bool whole = false;
};
// In the scene it was copied from, shared nodes such as an Audio node are wired up again instead of copied.
// `at`: where the top left corner goes among the nodes. Otherwise nodes go `beside` where they were, and shapes
// below everything else.
Pasted pasteNodes(Graph& g, const std::string& text, const std::string& scene, std::optional<Vec2> at = {}, float beside = 40);

// A shape that goes into a Combine Shapes node, placed where it takes part. Most don't show by themselves.
struct Ingredient {
  Item item;
  int set = 0;  // the same for all shapes that are combined with each other
};
std::vector<Ingredient> ingredients(const Graph& g);  // after evaluate()

enum class Combine { Union, FrontCuts, BackCuts, Intersect, Exclude };
// What would be combined: one node per shape, from back to front. A single one is a combination that can change its mode.
std::vector<int> combinable(const Graph& g, const std::set<int>& ids);
// Wires them through Combine Shapes nodes and puts the result where the one that keeps its colors was. Returns the
// last of those nodes, or 0.
int combineShapes(Graph& g, const std::set<int>& ids, Combine how);
void swapInputs(Graph& g, int combineNode);
}  // namespace pp
