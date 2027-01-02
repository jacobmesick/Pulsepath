#pragma once
// Brings drawings from other programs in. These files can come from anyone, so every reader has to
// survive broken and hostile ones: all sizes, depths and repeats have a limit.
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/artwork.h"

namespace pp {
struct ImportLimits {
  static constexpr size_t kBytes = 50 << 20;
  static constexpr int kItems = 4000, kPoints = 600000;
};
struct ImportResult {
  Artwork art;
  std::string error;  // empty when it worked
  Mat toPage;         // from the drawing as it is kept to where it was in the file
};
ImportResult importFile(const std::string& fileName, const std::string& bytes);  // picks the reader by what is inside
ImportResult importSvg(const std::string& bytes);
ImportResult importPdf(const std::string& bytes);  // and .ai, which holds one
ImportResult importPs(const std::string& bytes);   // .eps, and .ai from before version 9
ImportResult importCdr(const std::string& bytes);  // CorelDRAW
extern const char* const kImportExtensions[];  // ends with null

// Collects what a reader finds, applies clipping and dashes, and says what was left out.
class ArtBuilder {
 public:
  struct Draw {
    Path path;
    Mat place;  // from the path's own units to the page
    Paint fill, stroke;  // gradients already placed on the page
    bool evenOdd = false, bare = false;
    float width = 1, miter = 4, dashOffset = 0, opacity = 1;
    int cap = 0, join = 0;
    std::vector<float> dash;
    Blend blend = Blend::Normal;
    std::shared_ptr<const Path> clip;  // on the page
  };
  void add(const Draw& d);
  void knockOut(size_t first);  // everything from this piece on is a knockout group
  void part(const std::string& name);  // what follows belongs to this one
  void leave(const std::string& what, const std::string& many = "");  // counted
  void note(const std::string& sentence);
  bool full() const { return full_; }
  const std::vector<Artwork::Piece>& pieces() const { return art_.items; }
  ImportResult finish(const std::string& emptyMessage);
  std::shared_ptr<const Path> intersect(const std::shared_ptr<const Path>& a, Path b);
  // The exact shape maths, except for tangles that would take minutes: those keep the first shape.
  Path combine(const Path& a, const Path& b, BoolOp op);
  Path evenOdd(const Path& p);

 private:
  bool affordable(const Path& a, const Path& b);
  void put(Item it, bool bare);
  Artwork art_;
  std::vector<std::pair<std::string, std::pair<std::string, int>>> left_;
  std::vector<std::string> notes_;
  int points_ = 0, work_ = 600000;
  bool full_ = false;
};
}  // namespace pp
