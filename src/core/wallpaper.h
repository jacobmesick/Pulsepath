// Writes a scene as a live, music-reactive Wallpaper Engine wallpaper.
#pragma once
#include <map>
#include "graph.h"

namespace pp {
// The name Wallpaper Engine knows a control by. It must stay the same between exports, because
// people's own settings for the wallpaper are kept under it.
std::string wallpaperKey(const Control& c);

// Every file but the preview picture, by name. `engine` is assets/wallpaper/engine.js, `reaction` is the Gain from the Audio menu.
std::map<std::string, std::string> wallpaperFiles(const Graph& g, const std::string& title, const std::string& engine, const MidiState& midi = {}, float reaction = 1);
}  // namespace pp
