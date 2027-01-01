#include "frame_grabber.h"

#include <cstdio>
#include <cstring>

#include "glad/gl.h"

namespace pp {

static const char* kVertex = R"(#version 420 core
void main() { gl_Position = vec4(gl_VertexID == 1 ? 3 : -1, gl_VertexID == 2 ? 3 : -1, 0, 1); })";
// One grey picture, half as tall again: brightness on top, then blue and red in turns at half size.
static const char* kFragment = R"(#version 420 core
layout(binding = 0) uniform sampler2D picture;
uniform vec4 background;
uniform ivec2 size;
out vec4 result;
vec3 at(vec2 p) {  // p in video pixels from the top left; the texture starts at the bottom
  vec4 c = texture(picture, vec2(p.x / size.x, 1 - p.y / size.y));
  return c.rgb + background.rgb * (1 - c.a);
}
void main() {  // BT.709, the usual range for HD video
  ivec2 p = ivec2(gl_FragCoord.xy);
  float v;
  if (p.y < size.y) v = (16 + 219 * dot(at(p + 0.5), vec3(0.2126, 0.7152, 0.0722))) / 255;
  else {
    vec3 c = at(vec2(p.x / 2 * 2 + 1, (p.y - size.y) * 2 + 1));
    vec3 k = p.x % 2 == 0 ? vec3(-0.114572, -0.385428, 0.5) : vec3(0.5, -0.454153, -0.045847);
    v = (128 + 224 * dot(c, k)) / 255;
  }
  result = vec4(v, 0, 0, 1);
})";

static unsigned build() {
  unsigned p = glCreateProgram();
  for (auto [type, text] : {std::pair{GL_VERTEX_SHADER, kVertex}, {GL_FRAGMENT_SHADER, kFragment}}) {
    unsigned s = glCreateShader(type);
    glShaderSource(s, 1, &text, nullptr);
    glCompileShader(s);
    glAttachShader(p, s);
    glDeleteShader(s);
  }
  glLinkProgram(p);
  int ok = 0;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[512];
    glGetProgramInfoLog(p, sizeof log, nullptr, log);
    fprintf(stderr, "frame grabber: %s\n", log);
    glDeleteProgram(p);
    return 0;
  }
  return p;
}

bool FrameGrabber::start(unsigned texture, Color bg, int w, int h, int64_t frame) {
  if (w != w_ || h != h_) release();
  if (!program_) {
    if (!(program_ = build())) return false;
    w_ = w, h_ = h;
    glGenVertexArrays(1, &vao_);
    glGenTextures(1, &target_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, target_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, w, h * 3 / 2, 0, GL_RED, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &fbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target_, 0);
    for (auto& s : slots_) {
      glGenBuffers(1, &s.buffer);
      glBindBuffer(GL_PIXEL_PACK_BUFFER, s.buffer);
      glBufferData(GL_PIXEL_PACK_BUFFER, (GLsizeiptr)w * h * 3 / 2, nullptr, GL_STREAM_READ);
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  }
  if (count_ == kSlots) return false;
  Slot& s = slots_[(head_ + count_) % kSlots];
  for (GLenum off : {GL_BLEND, GL_SCISSOR_TEST, GL_DEPTH_TEST, GL_STENCIL_TEST, GL_CULL_FACE, GL_FRAMEBUFFER_SRGB, GL_DITHER}) glDisable(off);
  glColorMask(1, 1, 1, 1);
  glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
  glViewport(0, 0, w, h * 3 / 2);
  glUseProgram(program_);
  glUniform4f(glGetUniformLocation(program_, "background"), bg.r, bg.g, bg.b, 1);
  glUniform2i(glGetUniformLocation(program_, "size"), w, h);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture);
  glBindSampler(0, 0);
  glBindVertexArray(vao_);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glPixelStorei(GL_PACK_ROW_LENGTH, 0);
  glPixelStorei(GL_PACK_SKIP_ROWS, 0);
  glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, s.buffer);
  glReadPixels(0, 0, w, h * 3 / 2, GL_RED, GL_UNSIGNED_BYTE, nullptr);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  s.fence = (void*)glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
  s.frame = frame;
  count_++;
  glFlush();
  glBindTexture(GL_TEXTURE_2D, 0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glUseProgram(0);
  glBindVertexArray(0);
  return true;
}

bool FrameGrabber::fetch(std::vector<uint8_t>& out, int64_t& frame) {
  if (!count_) return false;
  Slot& s = slots_[head_];
  GLenum r = glClientWaitSync((GLsync)s.fence, 0, 0);
  if (r == GL_TIMEOUT_EXPIRED) return false;
  const size_t bytes = (size_t)w_ * h_ * 3 / 2;
  glBindBuffer(GL_PIXEL_PACK_BUFFER, s.buffer);
  const void* p = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, (GLsizeiptr)bytes, GL_MAP_READ_BIT);
  if (p) {
    out.resize(bytes);
    memcpy(out.data(), p, bytes);
    glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
  }
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  glDeleteSync((GLsync)s.fence);
  s.fence = nullptr;
  frame = s.frame;
  head_ = (head_ + 1) % kSlots, count_--;
  return p != nullptr;
}

void FrameGrabber::release() {
  if (!program_) return;
  for (auto& s : slots_) {
    if (s.fence) glDeleteSync((GLsync)s.fence);
    glDeleteBuffers(1, &s.buffer);
    s = {};
  }
  glDeleteProgram(program_), glDeleteVertexArrays(1, &vao_), glDeleteFramebuffers(1, &fbo_), glDeleteTextures(1, &target_);
  program_ = vao_ = fbo_ = target_ = 0;
  head_ = count_ = w_ = h_ = 0;
}
}  // namespace pp
