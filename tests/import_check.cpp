// import_check OUT_FOLDER FILES...  For each drawing: FILE.out.svg in the file's own coordinates, and a line
// with its name, shapes, points, time in ms and what was left out.
#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>

#include "core/graph.h"
#include "import/import.h"

using namespace pp;
int main(int argc, char** argv) {
  int bad = 0;
  for (int i = 2; i < argc; i++) {
    std::ifstream in(argv[i], std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string path = argv[i], name = path.substr(path.find_last_of('/') + 1);
    auto t = std::chrono::steady_clock::now();
    ImportResult r = importFile(name, ss.str());
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
    if (!r.error.empty()) {
      printf("%s\tERROR\t0\t%.1f\t%s\n", name.c_str(), ms, r.error.c_str());
      bad++;
      continue;
    }
    size_t points = 0;
    for (auto& p : r.art.items)
      for (auto& c : p.item.path) points += c.pts.size();
    // Through the scene file and back, the way a person would get it.
    Graph g;
    Node* out = g.add("output");
    out->in[1].c.a = 0;
    Node* n = placeObject(g, "import");
    n->art = keepArtwork(std::move(r.art));
    n->in[0].n = n->in[1].n = 0, n->in[3].n = kArtSize, n->in[5].c = {0, 0, 0, 1};
    Graph h;
    std::string why;
    if (!h.fromJson(g.toJson(true), &why)) return printf("%s\tSCENE\t%s\n", name.c_str(), why.c_str()), 1;
    h.evaluate({});
    std::string svg = exportSvg(h);
    const Mat& m = r.toPage;
    char place[200];
    snprintf(place, sizeof place, "<g transform=\"matrix(%.9g 0 0 %.9g %.9g %.9g)\">", m.a, m.d, m.e, m.f);
    svg = svg.substr(svg.find('\n', svg.find("<svg")) + 1);
    svg = svg.substr(0, svg.rfind("</svg>"));
    std::ofstream(std::string(argv[1]) + "/" + name + ".out.svg", std::ios::binary) << place << svg << "</g>";
    printf("%s\t%zu\t%zu\t%.1f\t%s\n", name.c_str(), h.find(n->id)->art->items.size(), points, ms, h.find(n->id)->art->left.c_str());
  }
  return bad > 0;
}
