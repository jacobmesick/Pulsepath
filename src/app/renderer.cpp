#include "renderer.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <unordered_map>

#define GLAD_GL_IMPLEMENTATION
#include "glad/gl.h"
#include "core/skia_path.h"
#include "include/core/SkBlurTypes.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkMaskFilter.h"
#include "include/core/SkImage.h"
#include "include/core/SkPaint.h"
#include "include/core/SkSurface.h"
#include "include/effects/SkGradient.h"
#include "include/effects/SkImageFilters.h"
#include "include/gpu/ganesh/GrBackendSurface.h"
#include "include/gpu/ganesh/GrContextOptions.h"
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"
#include "include/gpu/ganesh/gl/GrGLAssembleInterface.h"
#include "include/gpu/ganesh/gl/GrGLBackendSurface.h"
#include "include/gpu/ganesh/gl/GrGLDirectContext.h"
#include "include/gpu/ganesh/gl/GrGLInterface.h"

namespace pp {
static SkColor4f toSkia(Color c, float opacity = 1) { return {clamp01(c.r), clamp01(c.g), clamp01(c.b), clamp01(c.a * opacity)}; }
static SkBlendMode toSkia(Blend b) {
  static const SkBlendMode m[] = {SkBlendMode::kSrcOver, SkBlendMode::kPlus, SkBlendMode::kScreen, SkBlendMode::kMultiply, SkBlendMode::kOverlay,
                                  SkBlendMode::kDifference, SkBlendMode::kExclusion, SkBlendMode::kColorDodge};
  return m[std::clamp((int)b, 0, 7)];
}

struct Renderer::Impl {
  sk_sp<GrDirectContext> ctx;
  struct Slot {
    int w = 0, h = 0;
    GLuint tex = 0;
    sk_sp<SkSurface> surface;
  } slots[3];

  static void setPaint(SkPaint& sp, const Paint& p, const Rect& r, float opacity) {
    if (p.kind == Paint::Solid) return sp.setColor4f(toSkia(p.a, opacity), nullptr);
    GradientLine l = gradientLine(p, r);
    if (p.stops) {
      std::vector<SkColor4f> c;
      std::vector<float> at;
      for (auto& s : p.stops->list) c.push_back(toSkia(s.color, opacity)), at.push_back(clamp01(s.at));
      SkGradient g({c, at, SkTileMode::kClamp}, {});
      const SkPoint pts[2] = {{l.from.x, l.from.y}, {l.to.x, l.to.y}};
      const SkMatrix m = SkMatrix::MakeAll(p.place.a, p.place.c, p.place.e, p.place.b, p.place.d, p.place.f, 0, 0, 1);
      auto shader = p.kind == Paint::Linear ? SkShaders::LinearGradient(pts, g) : SkShaders::RadialGradient({0, 0}, 1, g, &m);
      if (!shader) return sp.setColor4f(c.back(), nullptr);  // squashed flat
      return sp.setShader(shader);
    }
    SkColor4f c[2] = {toSkia(p.a, opacity), toSkia(p.b, opacity)};
    SkGradient g({c, SkTileMode::kClamp}, {});
    SkPoint pts[2] = {{l.from.x, l.from.y}, {l.to.x, l.to.y}};
    sp.setShader(p.kind == Paint::Linear ? SkShaders::LinearGradient(pts, g) : SkShaders::RadialGradient(pts[0], std::max(0.01f, length(l.to - l.from)), g));
  }
  // More samples let the graphics card draw the outlines itself, many at a time. With one
  // sample the processor has to work out every edge, which is far slower.
  int samplesFor(int w, int h) const {
    int n = ctx->maxSurfaceSampleCountForColorType(kRGBA_8888_SkColorType);
    while (n > 8 || (n > 1 && (int64_t)w * h * n > 8ll * 4096 * 2304)) n /= 2;  // 8 up to 4K, fewer on giant canvases to save memory
    return std::max(1, n);
  }

  struct Ready {  // an item on its way to the screen
    SkPath path;
    bool fill = false, stroke = false;
    bool visible() const { return fill || stroke; }
  };
  // Outlines already turned into Skia's form, for the next view of the same frame and for
  // whatever stays still. Holding on to the original makes sure its address isn't reused.
  struct Known {
    std::shared_ptr<const Path> from;
    SkPath path;
    unsigned used = 0;
  };
  std::unordered_map<const Path*, Known> known;
  unsigned round = 0;
  const SkPath& skiaPath(const Item& it) {
    auto from = it.path.shared();
    Known& k = known[from.get()];
    if (!k.from) k.path = pp::toSkia(*from), k.from = std::move(from);
    k.used = round;
    return k.path;
  }
  void forgetOld() {
    round++;
    std::erase_if(known, [&](auto& k) { return round - k.second.used > 2; });
  }

  Ready ready(const Item& it) {
    Ready r;
    if (it.opacity <= 0.001f || it.path.empty()) return r;
    bool fill = it.fill.kind != Paint::None, stroke = it.stroke.kind != Paint::None && it.strokeWidth > 0;
    if (!fill && !stroke) return r;
    r.path = skiaPath(it);
    if (r.path.isFinite()) r.fill = fill, r.stroke = stroke;
    return r;
  }
  static SkPaint pen(const Item& it, bool isStroke, float scale = 1) {
    SkPaint p;
    p.setAntiAlias(true);
    if (isStroke) {
      p.setStyle(SkPaint::kStroke_Style);
      p.setStrokeWidth(it.strokeWidth * scale);
      p.setStrokeCap(it.cap == 0 ? SkPaint::kButt_Cap : it.cap == 1 ? SkPaint::kRound_Cap : SkPaint::kSquare_Cap);
      p.setStrokeJoin(it.join == 0 ? SkPaint::kMiter_Join : it.join == 1 ? SkPaint::kRound_Join : SkPaint::kBevel_Join);
    }
    return p;
  }
  static bool glows(const Item& it) { return it.glow > 0.5f && it.glowStrength > 0; }

  // Blurring every glow by itself keeps the graphics card waiting. So all outlines that glow
  // are drawn small onto shared sheets, each sheet is blurred once, and each glow is then a
  // cut-out from its sheet, drawn in the same order as before.
  struct Glow {
    sk_sp<SkImage> sheet;  // none: too small or too big for a sheet, blur it directly
    bool hidden = false;   // nothing of it reaches the picture
    SkRect from, to;
  };
  using Glows = std::vector<std::array<Glow, 2>>;  // for each item its fill and its outline
  Glows makeGlows(const Shape& shape, const std::vector<Ready>& items, const SkMatrix& toPixels, int w, int h) {
    constexpr float kSigma = 3, kPad = 10;  // the blur on the sheet, and the room it needs around each outline
    constexpr int kSheet = 4096;
    Glows out(items.size());
    struct Tile {
      size_t item;
      bool stroke, cut;
      SkRect area;  // in picture pixels
      float k;
      int w, h, x = 0, y = 0, sheet = 0;
    };
    std::vector<Tile> tiles;
    const float zoom = toPixels.getScaleX();
    for (size_t i = 0; i < items.size(); i++) {
      const Item& it = shape.items[i];
      if (!items[i].visible() || !glows(it)) continue;
      const float sigma = it.glow / 2 * zoom, k = kSigma / sigma;
      if (k > 2) continue;
      for (bool stroke : {false, true}) {
        if (!(stroke ? items[i].stroke : items[i].fill)) continue;
        SkRect area = items[i].path.getBounds();  // around the handles too, so never too small
        if (stroke) {
          float r = it.strokeWidth / 2 * (it.join == 0 ? 4 : 1.5f);
          area.outset(r, r);
        }
        area = toPixels.mapRect(area);
        area.outset(1, 1);
        SkRect seen = SkRect::MakeWH((float)w, (float)h);
        seen.outset(sigma * 3, sigma * 3);
        const bool cut = !seen.contains(area);
        if (!area.intersect(seen)) {
          out[i][stroke].hidden = true;
          continue;
        }
        Tile t{i, stroke, cut, area, k, (int)std::ceil(area.width() * k + kPad * 2), (int)std::ceil(area.height() * k + kPad * 2)};
        if (t.w <= kSheet && t.h <= kSheet) tiles.push_back(t);
      }
    }
    if (tiles.empty()) return out;
    // Fill the sheets row by row, tall ones first.
    std::stable_sort(tiles.begin(), tiles.end(), [](const Tile& a, const Tile& b) { return a.h > b.h; });
    std::vector<int> heights{0};
    int x = 0, y = 0, row = 0;
    for (Tile& t : tiles) {
      if (x + t.w > kSheet) x = 0, y += row, row = 0;
      if (y + t.h > kSheet) heights.push_back(0), x = y = row = 0;
      t.x = x, t.y = y, t.sheet = (int)heights.size() - 1;
      x += t.w, row = std::max(row, t.h);
      heights.back() = std::max(heights.back(), y + row);
    }
    size_t next = 0;
    for (int s = 0; s < (int)heights.size(); s++) {
      const SkImageInfo info = SkImageInfo::MakeA8(kSheet, (heights[s] + 255) / 256 * 256);  // few sizes, so the textures get reused
      auto sharp = SkSurfaces::RenderTarget(ctx.get(), skgpu::Budgeted::kYes, info, samplesFor(info.width(), info.height()), nullptr);
      auto soft = SkSurfaces::RenderTarget(ctx.get(), skgpu::Budgeted::kYes, info);
      const size_t first = next;
      while (next < tiles.size() && tiles[next].sheet == s) next++;
      if (!sharp || !soft) continue;  // out of memory: blur these directly
      SkCanvas& c = *sharp->getCanvas();
      c.clear(SK_ColorTRANSPARENT);
      for (size_t i = first; i < next; i++) {
        const Tile& t = tiles[i];
        SkMatrix m = toPixels;
        m.postTranslate(-t.area.left(), -t.area.top()).postScale(t.k, t.k).postTranslate(t.x + kPad, t.y + kPad);
        if (t.cut) c.save(), c.clipRect(SkRect::MakeXYWH(t.x + kPad, t.y + kPad, t.area.width() * t.k, t.area.height() * t.k));
        c.drawPath(items[t.item].path.makeTransform(m), pen(shape.items[t.item], t.stroke, m.getScaleX()));
        if (t.cut) c.restore();
      }
      SkPaint blur;
      blur.setImageFilter(SkImageFilters::Blur(kSigma, kSigma, nullptr));
      soft->getCanvas()->clear(SK_ColorTRANSPARENT);
      soft->getCanvas()->drawImage(sharp->makeImageSnapshot(), 0, 0, SkSamplingOptions(), &blur);
      auto sheet = soft->makeImageSnapshot();
      SkMatrix back;
      if (!toPixels.invert(&back)) continue;
      for (size_t i = first; i < next; i++) {
        const Tile& t = tiles[i];
        SkRect from = SkRect::MakeXYWH(t.x + 1.f, t.y + 1.f, t.area.width() * t.k + 2 * kPad - 2, t.area.height() * t.k + 2 * kPad - 2), to = t.area;
        to.outset((kPad - 1) / t.k, (kPad - 1) / t.k);
        out[t.item][t.stroke] = {sheet, false, from, back.mapRect(to)};
      }
    }
    return out;
  }

  static void drawItem(SkCanvas& canvas, const Item& it, const Ready& r, const std::array<Glow, 2>& glow) {
    if (!r.visible()) return;
    const bool fill = r.fill, stroke = r.stroke;
    const SkPath& path = r.path;
    auto gradient = [](const Paint& p) { return p.kind == Paint::Linear || p.kind == Paint::Radial; };
    Rect b;
    if ((fill && gradient(it.fill)) || (stroke && gradient(it.stroke))) b = bounds(it.path);
    auto pass = [&](bool isStroke, float blur, float opacity) {
      SkPaint p = pen(it, isStroke);
      setPaint(p, isStroke ? it.stroke : it.fill, b, opacity);
      p.setBlendMode(toSkia(it.blend));
      if (const Glow& g = glow[isStroke]; blur > 0 && g.hidden) return;
      else if (blur > 0 && g.sheet) {
        p.setStyle(SkPaint::kFill_Style);
        return canvas.drawImageRect(g.sheet, g.from, g.to, SkSamplingOptions(SkFilterMode::kLinear), &p, SkCanvas::kFast_SrcRectConstraint);
      }
      if (blur > 0) p.setMaskFilter(SkMaskFilter::MakeBlur(kNormal_SkBlurStyle, blur / 2));
      canvas.drawPath(path, p);
    };
    if (glows(it)) {
      float a = it.opacity * it.glowStrength;
      if (fill) pass(false, it.glow, a);
      if (stroke) pass(true, it.glow, a);
    }
    if (fill) pass(false, 0, it.opacity);
    if (stroke) pass(true, 0, it.opacity);
  }
};

Renderer::Renderer() : d(new Impl) {}
Renderer::~Renderer() {
  for (auto& s : d->slots) {
    s.surface.reset();
    if (s.tex) glDeleteTextures(1, &s.tex);
  }
}
bool Renderer::init(void* (*getProc)(const char*)) {
  if (!gladLoadGL((GLADloadfunc)getProc)) {
    error_ = "OpenGL could not be loaded.";
    return false;
  }
  auto gl = GrGLMakeAssembledInterface((void*)getProc, [](void* get, const char* name) {
    if (!strncmp(name, "egl", 3)) return (GrGLFuncPtr) nullptr;  // not used here, yet some drivers hand out a dud
    return (GrGLFuncPtr)((void* (*)(const char*))get)(name);
  });
  GrContextOptions options;
  options.fInternalMultisampleCount = 8;  // smoother edges on complex shapes; uses fewer where the card has no 8
  if (gl) d->ctx = GrDirectContexts::MakeGL(gl, options);
  if (!d->ctx) {
    error_ = "The drawing engine could not start on this graphics driver. Updating the driver may help.";
    return false;
  }
  return true;
}

unsigned Renderer::render(int slot, const Shape& shape, Color bg, Vec2 size, const View& v) {
  auto t0 = std::chrono::steady_clock::now();
  auto& s = d->slots[slot];
  int w = std::clamp(v.width, 1, 8192), h = std::clamp(v.height, 1, 8192);
  d->ctx->resetContext();  // the interface and Spout used OpenGL since the last picture
  if (s.w != w || s.h != h || !s.surface) {
    s.surface.reset();
    if (s.tex) glDeleteTextures(1, &s.tex);
    glGenTextures(1, &s.tex);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s.tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glBindTexture(GL_TEXTURE_2D, 0);
    GrGLTextureInfo info;
    info.fTarget = GL_TEXTURE_2D, info.fID = s.tex, info.fFormat = GL_RGBA8;
    for (int n = d->samplesFor(w, h); n >= 1 && !s.surface; n /= 2)
      s.surface = SkSurfaces::WrapBackendTexture(d->ctx.get(), GrBackendTextures::MakeGL(w, h, skgpu::Mipmapped::kNo, info), kBottomLeft_GrSurfaceOrigin, n,
                                                 kRGBA_8888_SkColorType, nullptr, nullptr);
    s.w = w, s.h = h;
  }
  if (s.surface) {
    SkCanvas& c = *s.surface->getCanvas();
    const Mat& m = v.canvasToPixels;
    auto box = [&](float x0, float y0, float x1, float y1, Color color) {
      if (x1 <= x0 || y1 <= y0) return;
      SkPaint p;
      p.setAntiAlias(true);
      p.setColor4f(toSkia(color), nullptr);
      c.drawRect(SkRect::MakeLTRB(x0, y0, x1, y1), p);
    };
    c.clear(toSkia(v.surround));
    c.save();
    d->forgetOld();
    const SkMatrix toPixels = SkMatrix::MakeAll(m.a, m.c, m.e, m.b, m.d, m.f, 0, 0, 1);
    std::vector<Impl::Ready> items;
    items.reserve(shape.items.size());
    for (auto& it : shape.items) items.push_back(d->ready(it));
    auto glows = d->makeGlows(shape, items, toPixels, w, h);
    c.concat(toPixels);
    box(0, 0, size.x, size.y, bg);
    for (size_t i = 0; i < items.size(); i++) Impl::drawItem(c, shape.items[i], items[i], glows[i]);
    c.restore();
    Vec2 a = m.apply({0, 0}), b = m.apply(size);
    Color cover = v.surround;
    if (v.dimOutside) cover.a = 0.72f;
    box(0, 0, (float)w, a.y, cover);
    box(0, b.y, (float)w, (float)h, cover);
    box(0, std::max(0.f, a.y), a.x, std::min((float)h, b.y), cover);
    box(b.x, std::max(0.f, a.y), (float)w, std::min((float)h, b.y), cover);
    d->ctx->flushAndSubmit(s.surface.get());
  }
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glUseProgram(0);
  glBindVertexArray(0);
  glBindSampler(0, 0);
  lastMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  return s.tex;
}

std::vector<unsigned char> Renderer::read(int slot) {
  auto& s = d->slots[slot];
  std::vector<unsigned char> px((size_t)s.w * s.h * 4), out(px.size());
  GLuint fb;
  glGenFramebuffers(1, &fb);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, fb);
  glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s.tex, 0);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, s.w, s.h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
  glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &fb);
  for (int y = 0; y < s.h; y++) std::copy_n(&px[(size_t)(s.h - 1 - y) * s.w * 4], s.w * 4, &out[(size_t)y * s.w * 4]);
  for (size_t i = 0; i < out.size(); i += 4)  // the GPU works premultiplied; PNG is not
    if (int a = out[i + 3]; a && a < 255)
      for (int k = 0; k < 3; k++) out[i + k] = (unsigned char)std::min(255, out[i + k] * 255 / a);
  return out;
}
}  // namespace pp
