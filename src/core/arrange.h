// Lining objects up and spacing them out.
#pragma once
#include <optional>
#include <set>
#include <vector>
#include "graph.h"

namespace pp {
enum class Arrange { Left, Center, Right, Top, Middle, Bottom, SpaceAcross, SpaceDown };

struct ArrangeOptions {
  bool toCanvas = false;  // otherwise to each other
  bool exact = false;     // use `gap` instead of sharing the room evenly
  float gap = 20;
};
struct ArrangeResult {
  int placed = 0;
  int held = 0;  // stayed, because a wire drives the position or nothing of it is drawn
};

// How far each box has to move. `key` stays where it is, so the others line up with it.
std::vector<Vec2> arrangeMoves(const std::vector<Rect>& boxes, Rect canvas, Arrange how, const ArrangeOptions& o, const Rect* key = nullptr);

// Places units (one object, or all of a group) by changing their X and Y. Positions are taken at rest: in silence
// and at time zero. A shape that is jumping to the beat therefore lines up the same way every time.
// An object whose own X or Y is wired can't be moved, so the others line up with it instead.
ArrangeResult arrange(Graph& g, const std::vector<std::set<int>>& units, Arrange how, const ArrangeOptions& o);

// Moves shapes on the canvas by changing their X and Y: by a distance, or until their middle is at `to`.
// Returns how far they went.
Vec2 moveShapes(Graph& g, const std::set<int>& ids, std::optional<Vec2> to, Vec2 by = {});
}  // namespace pp
