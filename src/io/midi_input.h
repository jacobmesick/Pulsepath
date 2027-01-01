#pragma once
#include <memory>
#include <string>
#include <vector>

namespace pp {
struct MidiEvent {
  int channel, number;
  float value;
  bool note;
};
// Listens to every connected MIDI controller, including ones plugged in later.
class MidiInput {
 public:
  MidiInput();
  ~MidiInput();
  std::vector<MidiEvent> poll(double now);
  const std::vector<std::string>& devices() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> d;
};
// Turns raw MIDI bytes into an event. Returns false for messages we do not use.
bool parseMidi(const unsigned char* bytes, size_t size, MidiEvent& out);
}  // namespace pp
