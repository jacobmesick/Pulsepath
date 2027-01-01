// Going between our paths and Skia's, and the shape maths Skia does for us.
#include "skia_path.h"

#include <algorithm>

#include "include/core/SkPaint.h"
#include "include/core/SkPathBuilder.h"
#include "include/core/SkPathIter.h"
#include "include/core/SkPathUtils.h"
#include "include/core/SkStrokeRec.h"
#include "include/pathops/SkPathOps.h"

namespace pp {
SkPath toSkia(const Path& p) {
  SkPathBuilder b;
  for (auto& c : p) {
    if (c.pts.size() < 2) continue;
    b.moveTo(c.pts[0].p.x, c.pts[0].p.y);
    for (int i = 0; i < c.segments(); i++) {
      Vec2 q[4];
      segment(c, i, q);
      if (length(q[1] - q[0]) < 1e-4f && length(q[2] - q[3]) < 1e-4f) b.lineTo(q[3].x, q[3].y);
      else b.cubicTo(q[1].x, q[1].y, q[2].x, q[2].y, q[3].x, q[3].y);
    }
    if (c.closed) b.close();
  }
  return b.detach();
}

Path fromSkia(const SkPath& p) {
  Path out;
  auto v = [](SkPoint q) { return Vec2{q.x(), q.y()}; };
  auto curve = [&](Vec2 a, Vec2 b, Vec2 end) {
    auto& pts = out.back().pts;
    pts.back().out = a - pts.back().p;
    pts.push_back({end, b - end, {}});
  };
  auto quad = [&](Vec2 m, Vec2 end) {  // the same curve written with two handles
    Vec2 from = out.back().pts.back().p;
    curve(lerp(from, m, 2 / 3.f), lerp(end, m, 2 / 3.f), end);
  };
  SkPathIter it = p.iter();
  while (auto r = it.next()) {
    auto q = r->fPoints;
    switch (r->fVerb) {
      case SkPathVerb::kMove: out.push_back({{{v(q[0]), {}, {}}}, false}); break;
      case SkPathVerb::kLine: out.back().pts.push_back({v(q[1]), {}, {}}); break;
      case SkPathVerb::kQuad: quad(v(q[1]), v(q[2])); break;
      case SkPathVerb::kConic: {
        SkPoint pts[1 + 2 * 4];
        int n = SkPath::ConvertConicToQuads(q[0], q[1], q[2], r->conicWeight(), pts, 2);
        for (int i = 0; i < n; i++) quad(v(pts[i * 2 + 1]), v(pts[i * 2 + 2]));
        break;
      }
      case SkPathVerb::kCubic: curve(v(q[1]), v(q[2]), v(q[3])); break;
      case SkPathVerb::kClose: {
        auto& c = out.back();
        c.closed = true;
        // Skia ends a closed shape on its first point; ours shares that point.
        if (c.pts.size() > 1 && length(c.pts.back().p - c.pts[0].p) < 1e-3f) c.pts[0].in = c.pts.back().in, c.pts.pop_back();
        break;
      }
    }
  }
  std::erase_if(out, [](const Contour& c) { return c.pts.size() < 2; });
  return out;
}

// Skia answers with outlines meant for the even-odd rule, while the rest of the program (and
// SVG) fills by direction. So turn every outline the right way: clockwise for solid parts,
// the other way for holes. Skia's own AsWinding gets this wrong where outlines touch.
static Path orient(Path p) {
  std::vector<Path> one;
  std::vector<Rect> box;
  for (auto& c : p) one.push_back({c}), box.push_back(bounds(one.back()));
  for (size_t i = 0; i < p.size(); i++) {
    int depth = 0, n = p[i].segments(), step = std::max(1, n / 7);
    for (size_t k = 0; k < p.size(); k++) {
      if (k == i || box[k].min.x > box[i].max.x || box[k].max.x < box[i].min.x || box[k].min.y > box[i].max.y || box[k].max.y < box[i].min.y) continue;
      int in = 0, all = 0;  // a majority, because single points can sit exactly on a shared edge
      for (int s = 0; s < n; s += step, all++) {
        Vec2 q[4];
        segment(p[i], s, q);
        in += pointInside(one[k], evalCubic(q[0], q[1], q[2], q[3], 0.43f));
      }
      depth += in * 2 > all;
    }
    if ((signedArea(one[i]) > 0) != (depth % 2 == 0)) reverse(one[i]);
  }
  Path out;
  for (auto& o : one) out.push_back(std::move(o[0]));
  return out;
}
static std::optional<Path> winding(const std::optional<SkPath>& p) {
  if (!p || !p->isFinite()) return {};
  return orient(fromSkia(*p));
}
static SkPath solid(const Path& p) {  // open paths count as closed, as they do when filled
  Path c = p;
  for (auto& k : c) k.closed = true;
  return toSkia(c);
}
int crossings(const Path& a, const Path& b, int limit) {
  struct Edge {
    Rect r;
    bool second;
  };
  std::vector<Edge> e;
  for (const Path* p : {&a, &b}) {
    for (auto& c : *p)
      for (int i = 0; i < std::max(c.segments(), 0); i++) {
        Vec2 q[4];
        segment(c, i, q);
        Rect r;
        for (auto& v : q) r.add(v);
        e.push_back({r, p == &b});
      }
    if (&a == &b) break;
  }
  std::sort(e.begin(), e.end(), [](const Edge& x, const Edge& y) { return x.r.min.x < y.r.min.x; });
  int64_t looked = 0;
  int n = 0;
  for (size_t i = 0; i < e.size(); i++)
    for (size_t k = i + 1; k < e.size() && e[k].r.min.x < e[i].r.max.x; k++) {
      if (e[k].r.min.y < e[i].r.max.y && e[k].r.max.y > e[i].r.min.y) n++;
      if (n >= limit || ++looked > 50000000) return limit;
    }
  return n;
}
std::optional<Path> evenOddToWinding(const Path& p) {
  if (p.size() > 1500) return {};  // sorting out what is inside what would take minutes
  SkPath s = solid(p);
  s.setFillType(SkPathFillType::kEvenOdd);
  return winding(Simplify(s));
}
std::optional<Path> skiaBoolean(const Path& a, const Path& b, BoolOp op) {
  static const SkPathOp ops[] = {kUnion_SkPathOp, kDifference_SkPathOp, kIntersect_SkPathOp, kXOR_SkPathOp};
  return winding(Op(solid(a), solid(b), ops[(int)op]));
}
}  // namespace pp
