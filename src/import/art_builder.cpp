#include <algorithm>
#include <utility>
#include <set>
#include <array>

#include "core/skia_path.h"
#include "import.h"
#include "include/core/SkContourMeasure.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPathBuilder.h"
#include "include/core/SkPathUtils.h"

namespace pp {
static Rect outlineBox(const Path& p) {  // around the handles too: never too small
  Rect r;
  for (auto& c : p)
    for (auto& a : c.pts) r.add(a.p), r.add(a.p + a.in), r.add(a.p + a.out);
  return r;
}
static bool finite(const Path& p) {
  for (auto& c : p)
    for (auto& a : c.pts)
      for (float v : {a.p.x, a.p.y, a.in.x, a.in.y, a.out.x, a.out.y})
        if (!std::isfinite(v) || std::fabs(v) > 1e7f) return false;
  return true;
}
static int countPoints(const Path& p) {
  int n = 0;
  for (auto& c : p) n += (int)c.pts.size();
  return n;
}
static bool isBox(const Path& p, Rect& r) {
  if (p.size() != 1 || p[0].pts.size() != 4) return false;
  r = outlineBox(p);
  const float e = 1e-3f * (1 + length(r.size()));
  for (auto& a : p[0].pts)
    if (length(a.in) > e || length(a.out) > e || (std::fabs(a.p.x - r.min.x) > e && std::fabs(a.p.x - r.max.x) > e) || (std::fabs(a.p.y - r.min.y) > e && std::fabs(a.p.y - r.max.y) > e)) return false;
  auto& q = p[0].pts;
  return std::fabs(signedArea(p)) > 0.99f * r.size().x * r.size().y && (std::fabs(q[0].p.x - q[1].p.x) < e || std::fabs(q[0].p.y - q[1].p.y) < e);
}
bool ArtBuilder::affordable(const Path& a, const Path& b) {
  const int most = std::min(60000, work_), n = most > 0 ? crossings(a, b, most) : 0;
  if (most <= 0 || n >= most) return note("Some very tangled overlaps are simplified."), false;
  work_ -= n + 20;
  return true;
}
// The curved maths compares every point with every other, and gets lost where many lines are on top of each
// other. Curves as short lines do fine there.
static bool stacked(const Path& a, const Path& b = {}) {
  int again = 0;
  std::set<std::array<float, 4>> seen;
  for (auto* p : {&a, &b})
    for (auto& c : *p)
      for (size_t i = 0; i < c.pts.size(); i++) {
        const Anchor &k = c.pts[i], &n = c.pts[(i + 1) % c.pts.size()];
        std::array<float, 4> e{k.p.x, k.p.y, n.p.x, n.p.y};
        if (std::pair(e[0], e[1]) > std::pair(e[2], e[3])) std::swap(e[0], e[2]), std::swap(e[1], e[3]);
        again += !seen.insert(e).second;
      }
  return again > 12;
}
// The quick maths works to a thousandth and up to a million, so drawings are resized for it.
static Path straight(const Path& a, const Path& b, BoolOp op, bool evenOdd = false) {
  Rect r = outlineBox(a);
  for (Vec2 v : {outlineBox(b).min, outlineBox(b).max})
    if (!b.empty()) r.add(v);
  const float size = std::max({r.size().x, r.size().y, 1e-6f}), s = size < 2000 || size > 1e5f ? 2000 / size : 1;
  const Mat to = Mat::scaling(s, s) * Mat::translate(-r.center().x, -r.center().y);
  Path x = a, y = b;
  transform(x, to), transform(y, to);
  x = straightBoolean(x, y, op, evenOdd);
  transform(x, to.inverse());
  return x;
}
Path ArtBuilder::combine(const Path& a, const Path& b, BoolOp op) {
  if (!affordable(a, b)) return a;
  const float n = (float)(countPoints(a) + countPoints(b));
  return n < 6000 && !stacked(a, b) ? booleanOp(a, b, op) : straight(a, b, op);
}
Path ArtBuilder::evenOdd(const Path& p) {
  if (p.size() == 1 && p[0].pts.size() < 4) return p;
  if (!affordable(p, p)) return p;
  if (stacked(p)) return straight(p, {}, BoolOp::Union, true);
  if (countPoints(p) < 12000)
    if (auto w = evenOddToWinding(p)) return *w;
  return p;
}
std::shared_ptr<const Path> ArtBuilder::intersect(const std::shared_ptr<const Path>& a, Path b) {
  if (!a) return std::make_shared<const Path>(std::move(b));
  Rect ra, rb;
  if (isBox(*a, ra) && isBox(b, rb)) {
    const Vec2 lo{std::max(ra.min.x, rb.min.x), std::max(ra.min.y, rb.min.y)}, hi{std::min(ra.max.x, rb.max.x), std::min(ra.max.y, rb.max.y)};
    if (lo.x >= hi.x || lo.y >= hi.y) return std::make_shared<const Path>();
    return std::make_shared<const Path>(makeRect((lo + hi) * 0.5f, hi.x - lo.x, hi.y - lo.y, 0));
  }
  return std::make_shared<const Path>(combine(*a, b, BoolOp::Intersect));
}

// Cuts a line into its dashes. Nothing when there would be too many.
static bool cutDashes(Path& p, std::vector<float> dash, float offset) {
  if (dash.size() % 2) dash.insert(dash.end(), dash.begin(), dash.end());
  float total = 0;
  for (float& d : dash) total += d = std::max(0.f, d);
  if (!(total > 1e-4f)) return true;
  SkPathBuilder out;
  int made = 0;
  SkContourMeasureIter it(toSkia(p), false);
  while (auto c = it.next()) {
    const float len = c->length();
    if (len / total * dash.size() > 20000) return false;
    float at = -std::fmod(offset, total);
    if (at > 0) at -= total;
    for (size_t i = 0; at < len; i = (i + 1) % dash.size()) {
      if (i % 2 == 0 && at + dash[i] > 0) {
        if (++made > 5000) return false;
        // A dash of no length still shows with round ends, so give it a trace of one.
        (void)c->getSegment(std::max(0.f, at), std::min(len, std::max(at + dash[i], at + 1e-3f)), &out, true);
      }
      at += dash[i];
    }
  }
  p = fromSkia(out.detach());
  return true;
}
static Path strokeOutline(const Path& p, float width, int cap, int join, float miter) {
  SkPaint k;
  k.setStyle(SkPaint::kStroke_Style);
  k.setStrokeWidth(width), k.setStrokeMiter(miter);
  k.setStrokeCap(cap == 0 ? SkPaint::kButt_Cap : cap == 1 ? SkPaint::kRound_Cap : SkPaint::kSquare_Cap);
  k.setStrokeJoin(join == 0 ? SkPaint::kMiter_Join : join == 1 ? SkPaint::kRound_Join : SkPaint::kBevel_Join);
  // Skia measures how fine to be in the path's own units, so give it large ones.
  const Rect r = outlineBox(p);
  const float size = std::max({r.size().x, r.size().y, width, 1e-6f}), s = size < 2000 ? 2000 / size : 1;
  Path big = p;
  transform(big, Mat::scaling(s, s));
  k.setStrokeWidth(width * s);
  Path out = fromSkia(skpathutils::FillPathWithPaint(toSkia(big), k));
  transform(out, Mat::scaling(1 / s, 1 / s));
  return out;
}

void ArtBuilder::put(Item it, bool bare) {
  if (full_ || it.path.empty() || !finite(it.path)) return;
  const int n = countPoints(it.path);
  if ((int)art_.items.size() >= ImportLimits::kItems || points_ + n > ImportLimits::kPoints) return void(full_ = true);
  points_ += n;
  art_.items.push_back({std::move(it), bare});
}

void ArtBuilder::add(const Draw& d) {
  if (full_ || d.path.empty() || !finite(d.path) || d.opacity <= 0.001f) return;
  // Less than one step of a screen's 256 shows as nothing.
  auto see = [&](const Paint& p) { return p.kind != Paint::None && (p.stops || p.a.a * d.opacity > 0.0025f); };
  const bool fill = see(d.fill), stroke = see(d.stroke) && d.width > 0;
  if (!fill && !stroke) return;
  if (d.clip && d.clip->empty()) return;

  Item it;
  it.opacity = clamp01(d.opacity), it.blend = d.blend;
  it.cap = d.cap, it.join = d.join;
  Path page = d.path;
  transform(page, d.place);
  if (!finite(page)) return;

  Path line = d.path;
  if (stroke && !d.dash.empty() && !cutDashes(line, d.dash, d.dashOffset)) leave("very fine dashes");
  const bool dashed = stroke && !d.dash.empty();
  // A line that gets squeezed is thicker one way than the other, which only an outline can show.
  const Vec2 u{d.place.a, d.place.b}, v{d.place.c, d.place.d};
  const float big = std::max(dot(u, u), dot(v, v));
  const bool squeezed = std::fabs(dot(u, v)) > 0.02f * big || std::fabs(dot(u, u) - dot(v, v)) > 0.04f * big;

  bool clipFill = false, clipStroke = false;
  if (d.clip) {
    Rect in = outlineBox(page), box;
    clipFill = clipStroke = true;
    if (isBox(*d.clip, box)) {
      const float e = 1e-3f * (1 + length(box.size())), w = stroke ? d.width / 2 * std::sqrt(big) * (d.join == 0 ? std::min(d.miter, 4.f) : 1.5f) : 0;
      auto inside = [&](float w) { return in.min.x - w >= box.min.x - e && in.min.y - w >= box.min.y - e && in.max.x + w <= box.max.x + e && in.max.y + w <= box.max.y + e; };
      clipFill = !inside(0), clipStroke = !inside(w);
      if (in.min.x - w > box.max.x || in.max.x + w < box.min.x || in.min.y - w > box.max.y || in.max.y + w < box.min.y) return;
    }
  }
  Path solid = page;
  if (fill && d.evenOdd) solid = evenOdd(page);
  const bool outline = stroke && (squeezed || clipStroke);
  // Kept together where possible, so a shape stays one object.
  if (!clipFill && !outline && !dashed && (!d.evenOdd || !stroke || d.path.size() > 1)) {
    it.path = fill ? solid : page;
    if (fill) it.fill = d.fill;
    if (stroke) it.stroke = d.stroke, it.strokeWidth = d.width * d.place.scale();
    return put(std::move(it), d.bare && fill);
  }
  if (fill) {
    Item f = it;
    f.path = clipFill ? combine(solid, *d.clip, BoolOp::Intersect) : solid;
    f.fill = d.fill;
    put(std::move(f), d.bare);
  }
  if (!stroke) return;
  if (outline) {
    Path o = strokeOutline(line, d.width, d.cap, d.join, d.miter);
    transform(o, d.place);
    it.path = clipStroke ? combine(o, *d.clip, BoolOp::Intersect) : o;
    it.fill = d.stroke;
  } else {
    transform(line, d.place);
    it.path = line, it.stroke = d.stroke, it.strokeWidth = d.width * d.place.scale();
  }
  put(std::move(it), false);
}

// Drops the points of a straight-edged shape that hardly bend it, and slivers.
static void thin(Path& p, float e) {
  for (auto& c : p) {
    std::vector<Anchor> keep;
    for (size_t i = 0; i < c.pts.size(); i++) {
      const Vec2 at = c.pts[i].p;
      if (!keep.empty() && length(at - keep.back().p) < e) continue;
      if (!keep.empty() && i + 1 < c.pts.size()) {
        const Vec2 d = c.pts[i + 1].p - keep.back().p, q = at - keep.back().p;
        const float l = length(d);
        if (l > e && std::fabs(d.x * q.y - d.y * q.x) / l < e / 2 && dot(q, d) > 0 && dot(q, d) < l * l) continue;
      }
      keep.push_back(c.pts[i]);
    }
    c.pts = std::move(keep);
  }
  std::erase_if(p, [&](auto& c) { return c.pts.size() < 3 || std::fabs(signedArea(Path{c})) < e * e; });
}

// In a group whose shapes knock each other out, only the topmost shape shows at any place. Blends from
// see-through to dark are made of hundreds of these, so steps that look alike become one shape.
void ArtBuilder::knockOut(size_t first) {
  auto& all = art_.items;
  if (full_ || first + 1 >= all.size() || (!art_.parts.empty() && art_.parts.back().first > (int)first)) return;
  auto seen = [](const Item& it) { Color c = it.fill.a; c.a *= it.opacity; return c; };
  bool through = false;
  for (size_t i = first; i < all.size(); i++) {
    const Item& it = all[i].item;
    if (it.fill.kind != Paint::Solid || it.stroke.kind != Paint::None || it.blend != Blend::Normal) return;
    through |= seen(it).a < 0.999f;
  }
  if (!through) return;
  std::vector<Artwork::Piece> out;
  Path cover;
  for (size_t end = all.size(); end > first;) {
    const Color c = seen(all[end - 1].item);
    Artwork::Piece top = all[end - 1];
    Path run;
    size_t from = end;
    while (from > first) {
      const Color k = seen(all[from - 1].item);
      if (std::max({std::fabs(k.r - c.r), std::fabs(k.g - c.g), std::fabs(k.b - c.b), std::fabs(k.a - c.a)}) > 0.004f) break;
      from--;
    }
    const size_t step = std::max<size_t>(1, (end - from) / 8);  // neighbors hardly differ, so some are enough
    for (size_t i = from; i < end; i = i + step < end || i + 1 == end ? i + step : end - 1) {
      Path p = all[i].item.path;
      if (signedArea(p) < 0)
        for (auto& q : p) {
          std::reverse(q.pts.begin(), q.pts.end());
          for (auto& a : q.pts) std::swap(a.in, a.out);
        }
      run.insert(run.end(), p.begin(), p.end());
    }
    end = from;
    if (!affordable(run, cover)) return;
    const float e = length(outlineBox(run).size()) / 4000;
    Path left = straight(run, cover, BoolOp::Subtract);
    thin(left, e), top.item.path = left;
    cover = straight(cover, run, BoolOp::Union), thin(cover, e);
    if (!top.item.path.empty()) out.push_back(std::move(top));
  }
  all.resize(first);
  all.insert(all.end(), std::make_move_iterator(out.rbegin()), std::make_move_iterator(out.rend()));
}

void ArtBuilder::part(const std::string& name) { art_.parts.push_back({name.substr(0, 80), (int)art_.items.size(), 0, {}}); }
void ArtBuilder::leave(const std::string& what, const std::string& many) {
  for (auto& l : left_)
    if (l.first == what) return void(l.second.second++);
  left_.push_back({what, {many, 1}});
}
void ArtBuilder::note(const std::string& s) {
  if (std::find(notes_.begin(), notes_.end(), s) == notes_.end()) notes_.push_back(s);
}

ImportResult ArtBuilder::finish(const std::string& emptyMessage) {
  ImportResult r;
  std::string left;
  for (size_t i = 0; i < left_.size(); i++) {
    auto& [one, rest] = left_[i];
    if (i) left += i + 1 == left_.size() ? " and " : ", ";
    left += rest.second > 1 && !rest.first.empty() ? std::to_string(rest.second) + " " + rest.first : one;
  }
  if (!left.empty()) left = "Left out: " + left + ".";
  for (auto& n : notes_) left += (left.empty() ? "" : " ") + n;
  if (full_) {
    r.error = "This drawing is too detailed: more than " + std::to_string(ImportLimits::kItems) + " shapes or " + std::to_string(ImportLimits::kPoints) + " points. Simplify it first.";
    return r;
  }
  Rect all;
  for (auto& p : art_.items) {
    Rect b = bounds(p.item.path);
    if (b.valid()) all.add(b.min), all.add(b.max);
  }
  const float longer = all.valid() ? std::max(all.size().x, all.size().y) : 0;
  if (!(longer > 1e-6f)) {
    r.error = emptyMessage + (left.empty() ? "" : " " + left);
    return r;
  }
  const float k = kArtSize / longer;
  const Vec2 c = all.center();
  r.toPage = Mat::translate(c.x, c.y) * Mat::scaling(1 / k, 1 / k);
  for (auto& p : art_.items) transform(p.item, Mat::scaling(k, k) * Mat::translate(-c.x, -c.y)), p.item.toCanvas = {};
  for (size_t i = 0; i < art_.parts.size(); i++) art_.parts[i].count = (i + 1 < art_.parts.size() ? art_.parts[i + 1].first : (int)art_.items.size()) - art_.parts[i].first;
  std::erase_if(art_.parts, [](auto& p) { return !p.count; });
  if (art_.parts.size() < 2 && art_.parts.size() && art_.parts[0].count == (int)art_.items.size()) art_.parts.clear();
  art_.left = left;
  r.art = std::move(art_);
  return r;
}
}  // namespace pp
