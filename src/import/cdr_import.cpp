// Reads CorelDRAW files. Finding the objects in the file is done by a part of libcdr (third_party/libcdr),
// and this turns them into PulsePath's shapes. `Drawing` follows libcdr's CDRContentCollector:
// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
// was not distributed with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
#include <librevenge-stream/librevenge-stream.h>
#include <librevenge/librevenge.h>

#include <chrono>
#include <cstring>
#include <map>
#include <set>

#include "CDRInternalStream.h"
#include "CDRParser.h"
#include "CDRStylesCollector.h"
#include "libcdr_utils.h"
#include "print_colors.h"

namespace pp {
namespace {
using std::string;
using namespace libcdr;

constexpr double kInch = 72;  // the file counts in inches

// The first pass only needs to know what the pictures look like from afar.
class Styles : public CDRStylesCollector {
 public:
  explicit Styles(CDRParserState& s) : CDRStylesCollector(s), s_(s) {}
  void collectBmp(unsigned id, unsigned model, unsigned w, unsigned h, unsigned bpp, const std::vector<unsigned>& palette, const std::vector<unsigned char>& data) override {
    if (!w || !h || data.size() < h) return;
    const size_t line = data.size() / h, step = bpp == 24 ? 3 : bpp == 32 ? 4 : 1;
    double r = 0, g = 0, b = 0, n = 0;
    for (size_t y = 0; y < h; y += h / 40 + 1)
      for (size_t x = 0; x + step <= line && x / step < w; x += step * (w / 40 + 1)) {
        unsigned v = 0;
        for (size_t i = 0; i < step; i++) v |= (unsigned)data[y * line + x + i] << 8 * i;
        unsigned c;
        if (model == 6) c = v & 0x80 ? 0xffffff : 0;
        else if (model == 5) c = s_.getBMPColor(CDRColor((unsigned short)model, v));
        else if (!palette.empty()) c = s_.getBMPColor(CDRColor((unsigned short)model, palette[std::min((size_t)v, palette.size() - 1)]));
        else if (step > 1) c = s_.getBMPColor(CDRColor((unsigned short)model, v));
        else return;
        r += c >> 16 & 255, g += c >> 8 & 255, b += c & 255, n++;
      }
    if (n) average[id] = {float(r / n / 255), float(g / n / 255), float(b / n / 255), 1};
  }
  void collectBmp(unsigned, const std::vector<unsigned char>&) override {}
  std::map<unsigned, Color> average;

 private:
  CDRParserState& s_;
};

class Drawing : public CDRCollector {
 public:
  Drawing(CDRParserState& s, const std::map<unsigned, Color>& average) : s_(s), average_(average), page_(s.m_pages.at(0)), first_(page_) {}
  ImportResult finish() {
    endPage();
    if (allowance.spent) b_.note("It took too long, so only the first part was read.");
    // What lies beside the page doesn't print, so it only counts when there is nothing else.
    draws_.insert(draws_.end(), std::make_move_iterator(master_.begin()), std::make_move_iterator(master_.end()));
    std::reverse(draws_.begin(), draws_.end());  // the file starts with what is in front
    size_t on = 0;
    for (auto& d : draws_) on += onPage(d.box);
    for (auto& d : draws_)
      if (!on || onPage(d.box)) draw(d, origin(first_), {}, 0);
    for (size_t i = on; on && i < draws_.size(); i++) b_.leave("a shape beside the page", "shapes beside the page");
    for (auto& l : lost_)
      if (!on || onPage(l.second.box)) b_.leave(l.first, l.second.many);
    for (auto& l : lostInside_) b_.leave(l.first, l.second.many);
    if (used_ > 1) b_.note("Only the first of " + std::to_string(used_) + " pages is used.");
    return b_.finish("There are no shapes in this CorelDRAW file.");
  }

  void damaged() {
    if (!allowance.spent) b_.note("The file is damaged, so some of it may be missing.");
  }

  void collectPage(unsigned level) override {
    properties_ = true, ignore_ = false, pageLevel_ = level;
    if (at_ < s_.m_pages.size()) page_ = s_.m_pages[at_];
    at_++;
  }
  void collectObject(unsigned level) override {
    start();
    object_ = level;
    fill_ = {}, line_ = {}, style_ = 0, box_ = CDRBox();
  }
  void collectGroup(unsigned level) override {
    start();
    groups_.push_back({level, {}});
  }
  void collectVect(unsigned level) override { vect_ = level; }
  void collectFlags(unsigned flags, bool consider) override {
    if (properties_ && !(flags & 0x00ff0000)) start();
    else if (properties_ && consider) ignore_ = true;
    properties_ = false;
  }
  void collectOtherList() override {}
  void collectPath(const CDRPath& p) override { path_.appendPath(p); }
  void collectLevel(unsigned level) override {
    if (level <= object_) flush(), object_ = 0;
    while (!groups_.empty() && level <= groups_.back().first) groups_.pop_back();
    if (groups_.empty() && !object_) inside_ = 0;
    if (vect_ && level <= vect_) vect_ = 0;
    if (level <= pageLevel_) endPage(), pageLevel_ = 0;
  }
  void collectTransform(const CDRTransforms& t, bool forGroup) override {
    if (object_) place_ = t;
    else if (!groups_.empty() && forGroup) groups_.back().second = t;
  }
  void collectFillTransform(const CDRTransforms&) override {}
  void collectFillStyle(unsigned, const CDRFillStyle&) override {}
  void collectLineStyle(unsigned, const CDRLineStyle&) override {}
  void collectFillStyleId(unsigned id) override {
    if (auto it = s_.m_fillStyles.find(id); it != s_.m_fillStyles.end()) fill_ = it->second;
  }
  void collectLineStyleId(unsigned id) override {
    if (auto it = s_.m_lineStyles.find(id); it != s_.m_lineStyles.end()) line_ = it->second;
  }
  void collectStyleId(unsigned id) override { style_ = id; }
  void collectRotate(double angle, double cx, double cy) override {
    path_.transform(CDRTransform(1, 0, -cx, 0, 1, -cy));
    path_.transform(CDRTransform(cos(angle), -sin(angle), 0, sin(angle), cos(angle), 0));
    path_.transform(CDRTransform(1, 0, cx, 0, 1, cy));
  }
  void collectPageSize(double, double, double, double) override {}
  void collectPolygon() override { inPolygon_ = true; }
  void collectSpline() override { inSpline_ = true; }
  void collectPolygonTransform(unsigned n, unsigned next, double rx, double ry, double cx, double cy) override { polygon_ = std::make_unique<CDRPolygon>(std::min(n, 20000u), next, rx, ry, cx, cy); }
  void collectPpdt(const std::vector<std::pair<double, double>>& points, const std::vector<unsigned>& knots) override { spline_ = CDRSplineData(points, knots); }
  void collectFillOpacity(double v) override { opacity_ = std::clamp(v, 0.0, 1.0); }
  void collectBBox(double x0, double y0, double x1, double y1) override { box_ = CDRBox(x0, y0, x1, y1); }
  void collectBitmap(unsigned, double x1, double x2, double y1, double y2) override {
    if (!vect_ || inside_) lose("a picture", "pictures", {float((x1 + x2) / 2), float((y1 + y2) / 2)});
  }
  void collectArtisticText(double x, double y) override { text(x, y); }
  void collectParagraphText(double, double, double, double) override { text(box_.getMinX(), box_.getMinY()); }
  void collectBmp(unsigned, unsigned, unsigned, unsigned, unsigned, const std::vector<unsigned>&, const std::vector<unsigned char>&) override {}
  void collectBmp(unsigned, const std::vector<unsigned char>&) override {}
  void collectBmpf(unsigned, unsigned, unsigned, const std::vector<unsigned char>&) override {}
  void collectColorProfile(const std::vector<unsigned char>&) override {}
  void collectSpnd(unsigned id) override {
    if (vect_ && !inside_) inside_ = id;
  }
  void collectMesh() override {
    if (!vect_ || inside_) lose("a mesh gradient", "mesh gradients", {(float)box_.getMinX(), (float)box_.getMinY()});
  }
  void collectPowerClip(unsigned id) override { holds_ = id; }
  void collectVectorPattern(unsigned, const librevenge::RVNGBinaryData&) override {}
  void collectPaletteEntry(unsigned, unsigned, const CDRColor&) override {}
  void collectText(unsigned, unsigned, const std::vector<unsigned char>&, const std::vector<unsigned char>&, const std::map<unsigned, CDRStyle>&) override {}
  void collectStld(unsigned, const CDRStyle&) override {}

 private:
  struct Shown {
    ArtBuilder::Draw draw;
    Rect box;
    unsigned holds = 0;  // a PowerClip: what is inside it goes between its fill and its outline
  };
  struct Lost {
    string many;
    Rect box;
  };

  void start() {
    if (!started_ && !vect_ && !ignore_) started_ = true, pagesDrawn_ = objects_;
  }
  void endPage() {
    if (!started_) return;
    started_ = false;
    if (objects_ == pagesDrawn_) return;  // nothing on it
    if (++used_ > 1) return;
    first_ = page_;
  }
  bool take() {  // whether what comes now is wanted
    if (vect_) return inside_ != 0;
    if (!started_) return ignore_;  // the master page, which shows on every page
    objects_++;
    return used_ == 0;
  }
  // What is in a PowerClip or on the master page comes before the page, so places are relative until they are drawn.
  static Vec2 origin(const CDRPage& p) { return {float(-p.offsetX * kInch), float((p.height + p.offsetY) * kInch)}; }
  void draw(const Shown& s, Vec2 by, const std::shared_ptr<const Path>& clip, int depth) {
    if (b_.full()) return;
    ArtBuilder::Draw d = s.draw;
    const Mat m = Mat::translate(by.x, by.y);
    if (by.x || by.y) {
      transform(d.path, m);
      for (Paint* p : {&d.fill, &d.stroke})
        if (p->stops) p->place = m * p->place;
    }
    d.clip = clip;
    auto in = clips_.find(s.holds);
    if (!s.holds || in == clips_.end()) return b_.add(d);
    ArtBuilder::Draw part = d;
    part.stroke = {};
    if (part.fill.kind) b_.add(part);
    if (depth < 8) {
      Path edge = d.path;
      for (auto& c : edge) c.closed = true;
      const auto cut = b_.intersect(clip, b_.evenOdd(edge));
      for (size_t i = in->second.size(); i-- && !cut->empty();) draw(in->second[i], by, cut, depth + 1);
    }
    part = std::move(d);
    part.fill = {};
    if (part.stroke.kind) b_.add(part);
  }
  Mat toPage() {
    Mat m = after(place_);
    if (!groups_.empty()) m = after(groups_.back().second) * m;
    return Mat{kInch, 0, 0, -kInch, 0, 0} * m;
  }
  template <class T>
  static Mat after(const T& t) {
    double x0 = 0, y0 = 0, x1 = 1, y1 = 0, x2 = 0, y2 = 1;
    t.applyToPoint(x0, y0), t.applyToPoint(x1, y1), t.applyToPoint(x2, y2);
    return {float(x1 - x0), float(y1 - y0), float(x2 - x0), float(y2 - y0), float(x0), float(y0)};
  }
  bool onPage(const Rect& r) const {
    const Vec2 o = origin(first_);
    return first_.width <= 0 || first_.height <= 0 || (r.max.x + o.x > 0 && r.max.y + o.y > 0 && r.min.x + o.x < first_.width * kInch && r.min.y + o.y < first_.height * kInch);
  }
  void lose(const string& one, const string& many, Vec2 at) { waiting_.push_back({one, many, at}); }  // its place comes later
  void text(double x, double y) {
    if (!vect_ || inside_) lose("text (turn it into curves first)", "", {(float)x, (float)y});
  }

  Color color(const CDRColor& c) const {
    const unsigned v = s_._getRGBColor(c);
    return {(v >> 16 & 255) / 255.f, (v >> 8 & 255) / 255.f, (v & 255) / 255.f, 1};
  }
  static Paint solid(Color c, double alpha) {
    c.a = (float)alpha;
    return {Paint::Solid, c, {}};
  }
  Paint paint(const Rect& r) {
    if (fill_.fillType == (unsigned short)-1 && style_) {
      CDRStyle s;
      s_.getRecursedStyle(s, style_);
      fill_ = s.m_fillStyle;
    }
    switch (fill_.fillType) {
      case 1: return solid(color(fill_.color1), opacity_);
      case 2: return gradient(fill_.gradient, r);
      case 7: case 8: {  // two colors in a pattern
        auto it = s_.m_patterns.find(fill_.imageFill.id);
        float part = 0;
        if (it != s_.m_patterns.end() && !it->second.pattern.empty()) {
          for (unsigned char c : it->second.pattern)
            while (c) part += c & 1, c >>= 1;
          part = clamp01(part / (8.f * it->second.pattern.size()));
        } else part = 1;
        b_.note("Patterns show as one color.");
        return solid(lerp(color(fill_.color1), color(fill_.color2), part), opacity_);
      }
      case 9: case 10: case 11: {
        auto it = average_.find(fill_.imageFill.id);
        b_.note("Patterns show as one color.");
        return solid(it != average_.end() ? it->second : Color{0.5f, 0.5f, 0.5f, 1}, opacity_);
      }
    }
    return {};
  }
  Paint gradient(const CDRGradient& g, const Rect& r) {
    if (g.m_stops.empty()) return {};
    if (g.m_stops.size() == 1) return solid(color(g.m_stops[0].m_color), opacity_);
    std::vector<std::pair<float, Color>> list;
    for (auto& s : g.m_stops) list.push_back({clamp01((float)s.m_offset), color(s.m_color)}), list.back().second.a = (float)opacity_;
    std::stable_sort(list.begin(), list.end(), [](auto& a, auto& b) { return a.first < b.first; });
    if (list.size() == 2 && g.m_midPoint > 0.005 && g.m_midPoint < 0.995 && std::fabs(g.m_midPoint - 0.5) > 0.005)
      list.insert(list.begin() + 1, {lerp(list[0].first, list[1].first, (float)g.m_midPoint), lerp(list[0].second, list[1].second, 0.5f)});
    std::vector<float> edges;
    for (auto& l : list) edges.push_back(l.first);
    auto at = [list](float t) {
      if (t <= list[0].first) return list[0].second;
      for (size_t i = 1; i < list.size(); i++)
        if (t <= list[i].first) {
          const float span = list[i].first - list[i - 1].first;
          return span > 1e-6f ? lerp(list[i - 1].second, list[i].second, (t - list[i - 1].first) / span) : list[i].second;
        }
      return list.back().second;
    };
    const float pad = std::clamp(g.m_edgeOffset / 100.f, 0.f, 0.49f);
    const Vec2 size = r.size();
    if (g.m_type == 2 || g.m_type == 4) {  // from the rim to the middle
      if (g.m_type == 4) b_.note("Square gradients show as round.");
      const Vec2 c = r.center() + Vec2{size.x * std::clamp(g.m_centerXOffset, -100, 100) / 200.f, -size.y * std::clamp(g.m_centerYOffset, -100, 100) / 200.f};
      const float radius = std::max(length(size) / 2 * (1 - 2 * pad), 1e-3f);
      std::vector<float> back;
      for (float e : edges) back.push_back(1 - e);
      std::reverse(back.begin(), back.end());
      return roundGradient({}, c, 0, c, radius, [at](float t) { return at(1 - t); }, back, true, true, b_);
    }
    if (g.m_type == 3) b_.note("Cone gradients show as straight.");
    const Vec2 way{(float)std::cos(g.m_angle), -(float)std::sin(g.m_angle)};
    const float half = (std::fabs(way.x) * size.x + std::fabs(way.y) * size.y) / 2 * (1 - 2 * pad);
    return straightGradient({}, r.center() - way * half, r.center() + way * half, at, edges, true, true);
  }
  void stroke(ArtBuilder::Draw& d) {
    if (line_.lineType == (unsigned short)-1 && style_) {
      CDRStyle s;
      s_.getRecursedStyle(s, style_);
      line_ = s.m_lineStyle;
    }
    if (line_.lineType == (unsigned short)-1 || line_.lineType & 1) return;
    d.width = 0.2f;  // a hairline
    d.stroke = solid({0, 0, 0, 1}, 1);
    if (line_.lineType & 6) {
      double k = line_.stretch;
      if (line_.lineType & 0x20) k *= std::max(place_.getScaleX(), place_.getScaleY());
      d.stroke = solid(color(line_.color), 1);
      d.width = std::clamp((float)std::fabs(line_.lineWidth * k * kInch), 0.2f, 1e5f);
      d.cap = line_.capsType <= 2 ? line_.capsType : 0;
      d.join = line_.joinType <= 2 ? line_.joinType : 0;
      d.miter = 10;
      if (line_.lineType & 4)
        for (unsigned n : line_.dashArray) d.dash.push_back(std::min(n, 10000u) * d.width);
    }
    if (!line_.startMarker.empty()) b_.leave("an arrowhead", "arrowheads");
    if (!line_.endMarker.empty()) b_.leave("an arrowhead", "arrowheads");
  }

  Path outline() {
    librevenge::RVNGPropertyListVector v;
    path_.writeOut(v);
    Path out;
    Vec2 now, first;
    auto end = [&](bool close) {
      if (out.empty()) return;
      auto& c = out.back();
      if (c.pts.size() < 2) return out.pop_back();
      if (c.closed) return;
      const bool met = length(c.pts.front().p - c.pts.back().p) < 1e-4f && c.pts.size() > 2;
      c.closed = close || met;
      if (met) c.pts.front().in = c.pts.back().in, c.pts.pop_back();
    };
    auto curve = [&](Vec2 a, Vec2 b, Vec2 p) {
      if (out.empty()) return;
      if (out.back().closed) out.push_back({{{first, {}, {}}}, false}), now = first;
      out.back().pts.back().out = a - now;
      out.back().pts.push_back({p, b - p, {}});
      now = p;
    };
    for (auto& n : v.list) {
      const char k = n["librevenge:path-action"] ? n["librevenge:path-action"]->getStr().cstr()[0] : 0;
      auto get = [&](const char* x) { return n[x] ? n[x]->getDouble() : 0.0; };
      auto point = [&](const char* x, const char* y) { return Vec2{(float)get(x), (float)get(y)}; };
      const Vec2 p = point("svg:x", "svg:y");
      if (!std::isfinite(p.x) || !std::isfinite(p.y)) return {};
      if (k == 'M') {
        if (!out.empty() && !out.back().closed && length(p - now) < 1e-3f) continue;
        end(false);
        out.push_back({{{p, {}, {}}}, false});
        now = first = p;
      } else if (k == 'L') curve(now, p, p);
      else if (k == 'C') curve(point("svg:x1", "svg:y1"), point("svg:x2", "svg:y2"), p);
      else if (k == 'Q') {
        const Vec2 q = point("svg:x1", "svg:y1");
        curve(now + (q - now) * (2 / 3.f), p + (q - p) * (2 / 3.f), p);
      } else if (k == 'A') {
        char s[200];
        snprintf(s, sizeof s, "M0 0A%g %g %g %d %d %g %g", get("svg:rx"), get("svg:ry"), get("librevenge:rotate"), get("librevenge:large-arc") != 0, get("librevenge:sweep") != 0, double(p.x - now.x), double(p.y - now.y));
        const Vec2 from = now;
        const Path arc = parsePathData(s);
        if (!arc.empty())
          for (size_t i = 1; i < arc[0].pts.size(); i++) {
            auto &a = arc[0].pts[i - 1], &b = arc[0].pts[i];
            curve(from + a.p + a.out, from + b.p + b.in, from + b.p);
          }
        now = p;
      } else if (k == 'Z') end(true);
    }
    end(false);
    return out;
  }
  void flush() {
    const bool any = !path_.empty() || (!spline_.empty() && inSpline_);
    if ((any || !waiting_.empty()) && take()) {
      const Mat m = toPage();
      for (auto& w : waiting_) {
        const Vec2 p = m.apply(w.at);
        Rect r;
        r.add(p);
        (vect_ ? lostInside_ : lost_).push_back({w.one, {w.many, r}});
      }
      auto& list = vect_ ? clips_[inside_] : started_ ? draws_ : master_;
      if (any && list.size() <= (size_t)ImportLimits::kItems) {
        if (polygon_ && inPolygon_) polygon_->create(path_);
        if (!spline_.empty() && inSpline_) spline_.create(path_);
        ArtBuilder::Draw d;
        path_.transform(place_);
        if (!groups_.empty()) path_.transform(groups_.back().second);
        path_.transform(CDRTransform(kInch, 0, 0, 0, -kInch, 0));
        d.path = outline();
        const Rect r = bounds(d.path);
        if (r.valid() && std::isfinite(r.size().x + r.size().y)) {
          d.fill = paint(r);
          d.evenOdd = true;
          stroke(d);
          // CorelDRAW only fills outlines that are closed, whatever color they have.
          const auto open = std::count_if(d.path.begin(), d.path.end(), [](auto& c) { return !c.closed; });
          if (d.fill.kind && open) {
            if (open < (long)d.path.size()) {
              ArtBuilder::Draw closed = d;
              closed.stroke = {};
              std::erase_if(closed.path, [](auto& c) { return !c.closed; });
              if (d.stroke.kind) list.push_back({std::exchange(d, std::move(closed)), r}), list.back().draw.fill = {};
              else d = std::move(closed);
            } else d.fill = {};
          }
          if (d.fill.kind || d.stroke.kind || holds_) list.push_back({std::move(d), r, holds_}), holds_ = 0;
        }
      }
    }
    if (holds_ && !vect_ && started_) b_.leave("what is inside a PowerClip", "PowerClips");
    holds_ = 0;
    waiting_.clear();
    path_.clear();
    polygon_.reset(), spline_.clear();
    inPolygon_ = inSpline_ = false;
    place_.clear();
    opacity_ = 1;
  }

  struct Waiting {
    string one, many;
    Vec2 at;
  };
  CDRParserState& s_;
  const std::map<unsigned, Color>& average_;
  ArtBuilder b_;
  CDRPage page_, first_;
  size_t at_ = 0, objects_ = 0, pagesDrawn_ = 0;
  bool properties_ = false, started_ = false, ignore_ = false, inPolygon_ = false, inSpline_ = false;
  unsigned object_ = 0, vect_ = 0, pageLevel_ = 0, style_ = 0, inside_ = 0, holds_ = 0;
  std::map<unsigned, std::vector<Shown>> clips_;
  int used_ = 0;
  std::vector<std::pair<unsigned, CDRTransforms>> groups_;
  CDRFillStyle fill_;
  CDRLineStyle line_;
  CDRBox box_;
  CDRPath path_;
  CDRTransforms place_;
  std::unique_ptr<CDRPolygon> polygon_;
  CDRSplineData spline_;
  double opacity_ = 1;
  std::vector<Waiting> waiting_;
  std::vector<Shown> draws_, master_;
  std::vector<std::pair<string, Lost>> lost_, lostInside_;
};

// The files inside a .zip
class Zip {
 public:
  explicit Zip(const string& b) : b_(b) {
    size_t end = b.rfind("PK\5\6");
    if (end == string::npos || end + 22 > b.size()) return;
    size_t at = num(end + 16, 4);
    for (size_t n = num(end + 10, 2); n-- && at + 46 <= b.size() && b.compare(at, 4, "PK\1\2") == 0;) {
      const size_t name = num(at + 28, 2), rest = num(at + 30, 2) + num(at + 32, 2);
      if (at + 46 + name > b.size()) return;
      files_[b.substr(at + 46, name)] = {num(at + 42, 4), num(at + 20, 4), num(at + 10, 2)};
      at += 46 + name + rest;
    }
  }
  bool has(const string& name) const { return files_.count(name) != 0; }
  string read(const string& name) const {
    auto it = files_.find(name);
    if (it == files_.end()) return "";
    const auto [at, size, how] = it->second;
    if (at + 30 > b_.size()) return "";
    const size_t from = at + 30 + num(at + 26, 2) + num(at + 28, 2);
    if (from >= b_.size()) return "";
    const string in = b_.substr(from, size);
    if (how == 0) return in;
    if (how != 8) return "";
    string out = inflate(in, std::min(allowance.bytes, (size_t)256 << 20), false);
    allowance.bytes -= std::min(allowance.bytes, out.size());
    return out;
  }

 private:
  struct File {
    size_t at, size, how;
  };
  size_t num(size_t at, int n) const {
    size_t v = 0;
    for (int i = 0; i < n && at + i < b_.size(); i++) v |= (size_t)(unsigned char)b_[at + i] << 8 * i;
    return v;
  }
  const string& b_;
  std::map<string, File> files_;
};

std::unique_ptr<CDRInternalStream> stream(const string& s) {
  return std::make_unique<CDRInternalStream>(std::vector<unsigned char>(s.begin(), s.end()));
}
}  // namespace

ImportResult importCdr(const string& bytes) {
  ImportResult r;
  allowance = {};
  allowance.bytes = (size_t)1 << 30;
  allowance.until = std::chrono::steady_clock::now() + std::chrono::seconds(8);
  const string notCorel = "This is not a CorelDRAW drawing.", broken = "This CorelDRAW file is damaged, or from a version PulsePath can't read. Try exporting it as SVG.";
  string main = bytes;
  std::vector<std::unique_ptr<librevenge::RVNGInputStream>> data;
  if (bytes.compare(0, 2, "PK") == 0) {
    Zip zip(bytes);
    if (main = zip.read("content/riffData.cdr"); main.empty()) main = zip.read("content/root.dat");
    if (main.empty()) return r.error = zip.has("content/riffData.cdr") || zip.has("content/root.dat") ? broken : notCorel, r;
    string name;
    for (char c : zip.read("content/dataFileList.dat") + "\n")
      if (c != '\n') name += c;
      else if (!name.empty()) data.push_back(stream(zip.read("content/data/" + std::exchange(name, "")))) ;
  }
  const bool old = main.compare(0, 2, "WL") == 0;
  if (!old && (main.compare(0, 4, "RIFF") != 0 || main.size() < 12 || (main.compare(8, 3, "CDR") != 0 && main.compare(8, 3, "cdr") != 0))) return r.error = notCorel, r;
  try {
    auto in = stream(main);
    CDRParserState state;
    Styles styles(state);
    auto run = [&](CDRCollector& c) {
      in->seek(0, librevenge::RVNG_SEEK_SET);
      CDRParser p(data, &c);
      return old ? p.parseWaldo(in.get()) : p.parseRecords(in.get());
    };
    const bool whole = run(styles);
    if (state.m_pages.empty()) return r.error = broken, r;
    Drawing drawing(state, styles.average);
    if (!(run(drawing) && whole)) drawing.damaged();
    return drawing.finish();
  } catch (const std::bad_alloc&) {
    r.error = "That file is too large to import.";
  } catch (...) {
    r.error = broken;
  }
  return r;
}
}  // namespace pp
