#pragma once
// A drawing brought in from a file, in the form that is kept inside a scene.
#include <memory>
#include <string>
#include <vector>

#include "geometry.h"

namespace pp {
constexpr float kArtSize = 1000;  // the longer side of every imported drawing, which is centered on 0,0

struct Artwork {
  struct Piece {
    Item item;
    bool bare = false;  // the file gives it no color
  };
  struct Part {  // what was one object or layer in the file
    std::string name;
    int first = 0, count = 0;
    Rect box;  // filled in by keepArtwork
  };
  std::string id;    // made from its contents
  std::string name;  // of the file
  std::string left;  // what could not be brought in, ready to read
  std::vector<Piece> items;
  std::vector<Part> parts;
  Part whole;
  const Part& part(int i) const { return i > 0 && i <= (int)parts.size() ? parts[i - 1] : whole; }  // 0 is all of it
  bool hasBare() const;
};
using ArtPtr = std::shared_ptr<const Artwork>;

std::string writeArtwork(const Artwork& a);
Artwork readArtwork(const std::string& json);  // throws when it is damaged
// Names a drawing and keeps it for as long as the program runs, so that undo can bring it back.
ArtPtr keepArtwork(Artwork a);
ArtPtr findArtwork(const std::string& id);

// Reads the d="" of an SVG path. Stops at the first mistake and keeps what came before, as browsers do.
Path parsePathData(const std::string& d, size_t maxPoints = 1000000);
}  // namespace pp
