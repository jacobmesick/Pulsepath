#include "spout_output.h"

#ifdef _WIN32
#include "SpoutSender.h"

namespace pp {
struct SpoutOutput::Impl {
  SpoutSender sender;
};
bool SpoutOutput::supported() { return true; }

bool SpoutOutput::send(const std::string& name, unsigned texture, int width, int height, double now) {
  if (!d) {
    d.reset(new Impl);
    d->sender.SetSenderName(name.c_str());
  }
  // OpenGL pictures start at the bottom and Spout's start at the top, so flip.
  if (!d->sender.SendTexture(texture, GL_TEXTURE_2D, (unsigned)width, (unsigned)height, true)) {
    stop();
    error_ = "Spout could not share the picture from this graphics card. Trying again.";
    retryAt_ = now + 3;
    return false;
  }
  sending_ = true;
  w_ = width, h_ = height;
  error_.clear();
  return true;
}
void SpoutOutput::stop() {
  if (d) d->sender.ReleaseSender();
  d.reset();
  sending_ = false;
}
std::string SpoutOutput::name() const { return d ? d->sender.GetName() : ""; }
#else
namespace pp {
struct SpoutOutput::Impl {};
bool SpoutOutput::supported() { return false; }
bool SpoutOutput::send(const std::string&, unsigned, int, int, double) { return false; }
void SpoutOutput::stop() {}
std::string SpoutOutput::name() const { return ""; }
#endif

SpoutOutput::SpoutOutput() = default;
SpoutOutput::~SpoutOutput() { stop(); }
}  // namespace pp
