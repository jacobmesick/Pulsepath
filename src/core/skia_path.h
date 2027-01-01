#pragma once
#include <optional>

#include "geometry.h"
#include "include/core/SkPath.h"

namespace pp {
SkPath toSkia(const Path& p);
Path fromSkia(const SkPath& p);
}  // namespace pp
