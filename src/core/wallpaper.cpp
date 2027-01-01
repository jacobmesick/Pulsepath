#include "wallpaper.h"

#include <cmath>

#include "nlohmann/json.hpp"

namespace pp {
using json = nlohmann::ordered_json;

std::string wallpaperKey(const Control& c) { return "n" + std::to_string(c.node) + "_" + std::to_string(c.pin); }

static std::string colorText(Color c) {
  char b[64];
  snprintf(b, sizeof b, "%.4f %.4f %.4f", clamp01(c.r), clamp01(c.g), clamp01(c.b));
  return b;
}
static std::string htmlText(const std::string& s) {
  std::string o;
  for (char c : s) c == '<' ? o += "&lt;" : c == '&' ? o += "&amp;" : o += c;
  return o;
}

std::map<std::string, std::string> wallpaperFiles(const Graph& g, const std::string& title, const std::string& engine) {
  // Everything on the Properties panel becomes a setting of the wallpaper.
  json props, controls = json::array();
  int order = 0;
  props["schemecolor"] = {{"order", order++}, {"text", "ui_browse_properties_scheme_color"}, {"type", "color"}, {"value", colorText(g.background())}};
  props["pp_fit"] = {{"order", order++}, {"text", "Size"}, {"type", "combo"}, {"value", "fill"},
                     {"options", json::array({{{"label", "Fill the screen"}, {"value", "fill"}}, {{"label", "Show all of it"}, {"value", "fit"}}})}};
  props["pp_reaction"] = {{"order", order++}, {"text", "Reaction to music (%)"}, {"type", "slider"}, {"min", 0}, {"max", 200}, {"fraction", false}, {"value", 100}};
  for (auto& c : g.controls) {
    Node* n = g.find(c.node);
    if (!n || c.pin >= (int)n->in.size() || g.linkInto(c.node, c.pin)) continue;
    const Pin& p = n->pin(c.pin);
    const Value& v = n->in[c.pin];
    if (p.type == Type::Shape || p.kind == Pin::Button) continue;
    json q{{"order", order++}, {"text", c.label.empty() ? n->title() + " " + p.name : c.label}};
    if (p.type == Type::Color) {
      q["type"] = "color", q["value"] = colorText(v.c);
    } else if (p.kind == Pin::Toggle) {
      q["type"] = "bool", q["value"] = v.n >= 0.5f;
    } else if (p.kind == Pin::Choice) {
      q["type"] = "combo", q["value"] = std::to_string((int)std::lround(v.n)), q["options"] = json::array();
      for (size_t i = 0; i < p.options.size(); i++) q["options"].push_back({{"label", p.options[i]}, {"value", std::to_string(i)}});
    } else {
      const float lo = std::min({c.min, c.max, v.n}), hi = std::max({c.min, c.max, v.n});
      const int decimals = p.kind == Pin::Int ? 0 : std::min(3, std::max(shownDecimals(v.n, hi - lo), hi - lo > 100 ? 0 : hi - lo > 10 ? 1 : 2));
      auto exact = [&](float x) { return std::round((double)x * 1000) / 1000; };
      q["type"] = "slider", q["min"] = exact(lo), q["max"] = exact(hi), q["value"] = exact(v.n), q["fraction"] = decimals > 0;
      if (decimals) q["precision"] = decimals + 1, q["step"] = std::pow(10.0, -decimals);
    }
    const std::string key = wallpaperKey(c);
    props[key] = q;
    controls.push_back({{"key", key}, {"node", c.node}, {"pin", c.pin}});
  }
  json project{{"contentrating", "Everyone"}, {"description", "Made with PulsePath"}, {"file", "index.html"},
               {"general", {{"properties", props}, {"supportsaudioprocessing", true}}},
               {"preview", "preview.jpg"}, {"tags", json::array({"Abstract"})}, {"title", title}, {"type", "web"}, {"version", 0}};
  json scene{{"graph", g.toJson()}, {"controls", controls}};
  auto text = [](const json& j, int indent) { return j.dump(indent, ' ', false, json::error_handler_t::replace); };
  std::map<std::string, std::string> f;
  f["project.json"] = text(project, 2) + "\n";
  f["scene.js"] = "window.PULSEPATH_SCENE = " + text(scene, -1) + ";\n";
  f["engine.js"] = engine;
  // Scripts sit at the end of the body because Wallpaper Engine looks for its listeners right after that.
  f["index.html"] = "<!DOCTYPE html>\n<html>\n<head>\n<meta charset=\"utf-8\">\n<title>" + htmlText(title) +
                    "</title>\n<style>html,body{margin:0;height:100%;overflow:hidden;background:#000}canvas{display:block;width:100vw;height:100vh}</style>\n"
                    "</head>\n<body>\n<canvas id=\"picture\"></canvas>\n<script src=\"scene.js\"></script>\n<script src=\"engine.js\"></script>\n</body>\n</html>\n";
  return f;
}
}  // namespace pp
