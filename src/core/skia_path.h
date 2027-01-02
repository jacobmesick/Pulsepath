#pragma once
#include <optional>

#include "geometry.h"
#include "include/core/SkPath.h"

namespace pp {
SkPath toSkia(const Path& p);
Path fromSkia(const SkPath& p);
// The same area for a shape whose holes are made by the even-odd rule. Nothing if Skia gives up.
std::optional<Path> evenOddToWinding(const Path& p);
// Roughly how many edges cross, which is what makes combining slow. Stops counting at the limit.
int crossings(const Path& a, const Path& b, int limit);
}  // namespace pp
