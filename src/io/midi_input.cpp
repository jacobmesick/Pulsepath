#include "midi_input.h"

#include <mutex>
#include <utility>

#include "RtMidi.h"

namespace pp {
bool parseMidi(const unsigned char* b, size_t n, MidiEvent& e) {
  if (n < 3) return false;
  int kind = b[0] & 0xf0;
  e = {b[0] & 0x0f, b[1] & 0x7f, (b[2] & 0x7f) / 127.f, kind != 0xb0};
  if (kind == 0x80) e.value = 0;
  return kind == 0xb0 || kind == 0x90 || kind == 0x80;
}

struct MidiInput::Impl {
  std::mutex lock;
  std::vector<MidiEvent> queue;
  std::vector<std::unique_ptr<RtMidiIn>> ports;
  std::vector<std::string> names, seen;
  std::unique_ptr<RtMidiIn> probe;
  double nextScan = 0;
  static void onMessage(double, std::vector<unsigned char>* m, void* self) {
    MidiEvent e;
    if (!parseMidi(m->data(), m->size(), e)) return;
    std::lock_guard g(((Impl*)self)->lock);
    ((Impl*)self)->queue.push_back(e);
  }
  void scan() {
    std::vector<std::string> now;
    for (unsigned i = 0; i < probe->getPortCount(); i++) now.push_back(probe->getPortName(i));
    if (now == seen) return;
    ports.clear();
    names = now;
    for (unsigned i = 0; i < now.size(); i++) try {
        auto p = std::make_unique<RtMidiIn>();
        p->setCallback(onMessage, this);
        p->openPort(i);
        ports.push_back(std::move(p));
      } catch (RtMidiError&) {
        names[i] += " (in use by another program)";  // Windows allows one owner per port
      }
    seen = now;
  }
};
static void quiet(RtMidiError::Type, const std::string&, void*) {}

MidiInput::MidiInput() : d(new Impl) {
  try {
    d->probe = std::make_unique<RtMidiIn>();
    d->probe->setErrorCallback(quiet);
  } catch (RtMidiError&) {
    d->probe.reset();
  }
}
MidiInput::~MidiInput() = default;
const std::vector<std::string>& MidiInput::devices() const { return d->names; }
std::vector<MidiEvent> MidiInput::poll(double now) {
  if (d->probe && now >= d->nextScan) {
    d->nextScan = now + 2;
    try {
      d->scan();
    } catch (RtMidiError&) {
    }
  }
  std::lock_guard g(d->lock);
  return std::exchange(d->queue, {});
}
}  // namespace pp
