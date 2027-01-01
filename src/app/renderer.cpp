#include "renderer.h"

#include <chrono>
#include <cstring>

#define GLAD_GL_IMPLEMENTATION
#include "glad/gl.h"
#include "core/skia_path.h"
#include "include/core/SkBlurTypes.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkMaskFilter.h"
#include "include/core/SkPaint.h"
#include "include/core/SkSurface.h"
#include "include/effects/SkGradient.h"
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
    SkColor4f c[2] = {toSkia(p.a, opacity), toSkia(p.b, opacity)};
    SkGradient g({c, SkTileMode::kClamp}, {});
    SkPoint pts[2] = {{l.from.x, l.from.y}, {l.to.x, l.to.y}};
    sp.setShader(p.kind == Paint::Linear ? SkShaders::LinearGradient(pts, g) : SkShaders::RadialGradient(pts[0], std::max(0.01f, length(l.to - l.from)), g));
  }
  static void drawItem(SkCanvas& canvas, const Item& it) {
    if (it.opacity <= 0.001f || it.path.empty()) return;
    bool fill = it.fill.kind != Paint::None, stroke = it.stroke.kind != Paint::None && it.strokeWidth > 0;
    if (!fill && !stroke) return;
    SkPath path = pp::toSkia(it.path);
    if (!path.isFinite()) return;
    Rect b = bounds(it.path);
    auto pass = [&](bool isStroke, float blur, float opacity) {
      SkPaint p;
      p.setAntiAlias(true);
      if (isStroke) {
        p.setStyle(SkPaint::kStroke_Style);
        p.setStrokeWidth(it.strokeWidth);
        p.setStrokeCap(it.cap == 0 ? SkPaint::kButt_Cap : it.cap == 1 ? SkPaint::kRound_Cap : SkPaint::kSquare_Cap);
        p.setStrokeJoin(it.join == 0 ? SkPaint::kMiter_Join : it.join == 1 ? SkPaint::kRound_Join : SkPaint::kBevel_Join);
      }
      setPaint(p, isStroke ? it.stroke : it.fill, b, opacity);
      p.setBlendMode(toSkia(it.blend));
      if (blur > 0) p.setMaskFilter(SkMaskFilter::MakeBlur(kNormal_SkBlurStyle, blur / 2));
      canvas.drawPath(path, p);
    };
    if (it.glow > 0.5f && it.glowStrength > 0) {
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
    s.surface = SkSurfaces::WrapBackendTexture(d->ctx.get(), GrBackendTextures::MakeGL(w, h, skgpu::Mipmapped::kNo, info), kBottomLeft_GrSurfaceOrigin, 1,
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
    c.concat(SkMatrix::MakeAll(m.a, m.c, m.e, m.b, m.d, m.f, 0, 0, 1));
    box(0, 0, size.x, size.y, bg);
    for (auto& it : shape.items) Impl::drawItem(c, it);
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
