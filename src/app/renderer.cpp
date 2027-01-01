#include "renderer.h"

#include <chrono>

#include "rive/math/raw_path.hpp"
#include "rive/renderer/gl/render_context_gl_impl.hpp"
#include "rive/renderer/gl/render_target_gl.hpp"
#include "rive/renderer/rive_renderer.hpp"

namespace pp {
using namespace rive;
using namespace rive::gpu;

static ColorInt toRive(Color c, float opacity = 1) {
  auto q = [](float v) { return (unsigned)std::lround(clamp01(v) * 255); };
  return q(c.a * opacity) << 24 | q(c.r) << 16 | q(c.g) << 8 | q(c.b);
}
static rcp<RenderPath> toRive(Factory* f, const Path& p, FillRule rule = FillRule::nonZero) {
  RawPath raw;
  for (auto& c : p) {
    if (c.pts.size() < 2) continue;
    raw.moveTo(c.pts[0].p.x, c.pts[0].p.y);
    for (int i = 0; i < c.segments(); i++) {
      Vec2 q[4];
      segment(c, i, q);
      if (length(q[1] - q[0]) < 1e-4f && length(q[2] - q[3]) < 1e-4f) raw.lineTo(q[3].x, q[3].y);
      else raw.cubicTo(q[1].x, q[1].y, q[2].x, q[2].y, q[3].x, q[3].y);
    }
    if (c.closed) raw.close();
  }
  return f->makeRenderPath(raw, rule);
}
static BlendMode toRive(Blend b) {
  static const BlendMode m[] = {BlendMode::srcOver, BlendMode::additive, BlendMode::screen, BlendMode::multiply, BlendMode::overlay,
                                BlendMode::difference, BlendMode::exclusion, BlendMode::colorDodge};
  return m[std::clamp((int)b, 0, 7)];
}

struct Renderer::Impl {
  std::unique_ptr<RenderContext> ctx;
  struct Slot {
    int w = 0, h = 0;
    GLuint tex = 0;
    rcp<TextureRenderTargetGL> target;
  } slots[3];
  RenderContextGLImpl* gl() { return ctx->static_impl_cast<RenderContextGLImpl>(); }

  void setPaint(RenderPaint* rp, const Paint& p, const Rect& r, float opacity) {
    if (p.kind == Paint::Solid) return rp->color(toRive(p.a, opacity));
    GradientLine l = gradientLine(p, r);
    ColorInt c[2] = {toRive(p.a, opacity), toRive(p.b, opacity)};
    float s[2] = {0, 1};
    rp->shader(p.kind == Paint::Linear ? ctx->makeLinearGradient(l.from.x, l.from.y, l.to.x, l.to.y, c, s, 2)
                                       : ctx->makeRadialGradient(l.from.x, l.from.y, length(l.to - l.from), c, s, 2));
  }
  void drawItem(RiveRenderer& r, const Item& it) {
    if (it.opacity <= 0.001f || it.path.empty()) return;
    bool fill = it.fill.kind != Paint::None, stroke = it.stroke.kind != Paint::None && it.strokeWidth > 0;
    if (!fill && !stroke) return;
    auto path = toRive(ctx.get(), it.path);
    Rect b = bounds(it.path);
    auto pass = [&](RenderPath* path, bool isStroke, float blur, float opacity) {
      auto p = ctx->makeRenderPaint();
      p->style(isStroke ? RenderPaintStyle::stroke : RenderPaintStyle::fill);
      if (isStroke) {
        p->thickness(it.strokeWidth);
        p->cap(it.cap == 0 ? StrokeCap::butt : it.cap == 1 ? StrokeCap::round : StrokeCap::square);
        p->join(it.join == 0 ? StrokeJoin::miter : it.join == 1 ? StrokeJoin::round : StrokeJoin::bevel);
      }
      setPaint(p.get(), isStroke ? it.stroke : it.fill, b, opacity);
      p->blendMode(toRive(it.blend));
      if (it.blend == Blend::Add) p->additiveness(1);
      if (blur > 0) p->feather(blur);
      r.drawPath(path, p.get());
    };
    if (it.glow > 0.5f && it.glowStrength > 0) {
      float a = it.opacity * it.glowStrength;
      if (fill) {  // Rive only blurs fills that run clockwise
        Path cw = it.path;
        if (signedArea(cw) < 0) reverse(cw);
        pass(toRive(ctx.get(), cw, FillRule::clockwise).get(), false, it.glow, a);
      }
      if (stroke) pass(path.get(), true, it.glow, a);
    }
    if (fill) pass(path.get(), false, 0, it.opacity);
    if (stroke) pass(path.get(), true, 0, it.opacity);
  }
  void drawRect(RiveRenderer& r, float x0, float y0, float x1, float y1, Color c) {
    if (x1 <= x0 || y1 <= y0) return;
    auto p = ctx->makeRenderPaint();
    p->color(toRive(c));
    r.drawPath(toRive(ctx.get(), makeRect({(x0 + x1) / 2, (y0 + y1) / 2}, x1 - x0, y1 - y0, 0)).get(), p.get());
  }
};

Renderer::Renderer() : d(new Impl) {}
Renderer::~Renderer() {
  for (auto& s : d->slots)
    if (s.tex) glDeleteTextures(1, &s.tex);
}
bool Renderer::init(void* (*getProc)(const char*)) {
  if (!gladLoadCustomLoader((GLADloadfunc)getProc)) {
    error_ = "OpenGL could not be loaded.";
    return false;
  }
  d->ctx = RenderContextGLImpl::MakeContext({});
  if (!d->ctx) {
    error_ = "This graphics driver is too old. Pulsepath needs OpenGL 4.2 or newer.";
    return false;
  }
  return true;
}

unsigned Renderer::render(int slot, const Shape& shape, Color bg, Vec2 size, const View& v) {
  auto t0 = std::chrono::steady_clock::now();
  auto& s = d->slots[slot];
  int w = std::clamp(v.width, 1, 8192), h = std::clamp(v.height, 1, 8192);
  if (s.w != w || s.h != h) {
    if (s.tex) glDeleteTextures(1, &s.tex);
    glGenTextures(1, &s.tex);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s.tex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glBindTexture(GL_TEXTURE_2D, 0);
    s.target = make_rcp<TextureRenderTargetGL>((uint32_t)w, (uint32_t)h);
    s.target->setTargetTexture(s.tex);
    s.w = w, s.h = h;
  }
  d->gl()->invalidateGLState();
  RenderContext::FrameDescriptor fd;
  fd.renderTargetWidth = w, fd.renderTargetHeight = h;
  fd.clearColor = toRive(v.surround);
  d->ctx->beginFrame(fd);
  {
    RiveRenderer r(d->ctx.get());
    const Mat& m = v.canvasToPixels;
    r.save();
    r.transform(Mat2D(m.a, m.b, m.c, m.d, m.e, m.f));
    d->drawRect(r, 0, 0, size.x, size.y, bg);
    for (auto& it : shape.items) d->drawItem(r, it);
    r.restore();
    Vec2 a = m.apply({0, 0}), b = m.apply(size);
    Color cover = v.surround;
    if (v.dimOutside) cover.a = 0.72f;
    d->drawRect(r, 0, 0, (float)w, a.y, cover);
    d->drawRect(r, 0, b.y, (float)w, (float)h, cover);
    d->drawRect(r, 0, std::max(0.f, a.y), a.x, std::min((float)h, b.y), cover);
    d->drawRect(r, b.x, std::max(0.f, a.y), (float)w, std::min((float)h, b.y), cover);
  }
  d->ctx->flush({.renderTarget = s.target.get()});
  d->gl()->unbindGLInternalResources();
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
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
