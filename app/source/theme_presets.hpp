// Saved looks ("theme presets"): theme, accent, background and its dim /
// blur, and the full-screen visualizer. Stored in
// sdmc:/config/nxmusic/themes.json.
#pragma once
#include "ytm/config.hpp"
#include <string>
#include <vector>

namespace presets {

struct Preset {
    std::string name, theme, accent, background, vizMode;
    int dim = 50, blur = 0;
};

std::vector<Preset> load();
bool save(const std::vector<Preset> &list);
Preset fromConfig(const std::string &name, const ytm::Config &cfg);
// Empty when the preset can be used; otherwise why not (e.g. missing background).
std::string problem(const Preset &p);
void apply(const Preset &p, ytm::Config &cfg);

} // namespace presets
