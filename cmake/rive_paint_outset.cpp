// The one function the Rive Renderer needs from src/shapes/paint/paint_outset.cpp.
// The rest of that file pulls in Rive's whole scene runtime, which we don't build.
// Copied from rive-runtime (MIT, Copyright Rive); re-check when updating Rive.
#include <optional>

#include "rive/math/math_types.hpp"
#include "rive/renderer.hpp"
#include "rive/shapes/paint/feather.hpp"
#include "rive/shapes/paint/paint_outset.hpp"

namespace rive {
float paintBoundsOutset(const std::optional<StrokeParams>& stroke, float feather) {
  float outset = 0.0f;
  if (stroke.has_value()) {
    outset = stroke->thickness * (stroke->position == StrokePosition::outside ? 1.0f : .5f);
    if (stroke->join == StrokeJoin::miter) outset *= kMiterLimit;
    else if (stroke->cap == StrokeCap::square) outset *= math::SQRT2;
  }
  if (feather != 0.0f) outset += featherRadiusFromFeather(feather);
  return outset;
}
}  // namespace rive
