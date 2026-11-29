#include "theme_presets.hpp"
#include "theme.hpp"
#include "i18n.hpp"
#include "json.hpp"
#include <algorithm>
#include <cstdio>
#include <sys/stat.h>

using json = nlohmann::json;

namespace presets {

static const char *kFile = "sdmc:/config/nxmusic/themes.json";

static std::vector<Preset> g_cache;
static bool g_cached = false;

static std::vector<Preset> readFile();

// Cached: the settings row reads this every frame.
std::vector<Preset> load() {
    if (!g_cached) { g_cache = readFile(); g_cached = true; }
    return g_cache;
}

static std::vector<Preset> readFile() {
    std::vector<Preset> out;
    FILE *f = fopen(kFile, "rb");
    if (!f) return out;
    std::string body;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) body.append(buf, n);
    fclose(f);
    json j = json::parse(body, nullptr, false);
    if (!j.is_array()) return out;
    for (auto &x : j) {
        if (!x.is_object()) continue;
        Preset p;
        p.name = x.value("name", "");
        p.theme = x.value("theme", "dark");
        p.accent = x.value("accent", "red");
        p.background = x.value("background", "");
        p.vizMode = x.value("viz", "");
        p.dim = x.value("dim", 50);
        p.blur = x.value("blur", 0);
        if (!p.name.empty()) out.push_back(p);
    }
    return out;
}

bool save(const std::vector<Preset> &list) {
    g_cache = list;
    g_cached = true;
    json j = json::array();
    for (auto &p : list)
        j.push_back({{"name", p.name}, {"theme", p.theme}, {"accent", p.accent}, {"background", p.background},
                     {"viz", p.vizMode}, {"dim", p.dim}, {"blur", p.blur}});
    mkdir("sdmc:/config", 0777);
    mkdir("sdmc:/config/nxmusic", 0777);
    FILE *f = fopen(kFile, "wb");
    if (!f) return false;
    std::string body = j.dump(2);
    bool ok = fwrite(body.data(), 1, body.size(), f) == body.size();
    fclose(f);
    return ok;
}

Preset fromConfig(const std::string &name, const ytm::Config &cfg) {
    Preset p;
    p.name = name;
    p.theme = cfg.theme;
    p.accent = cfg.accent;
    p.background = cfg.background;
    p.vizMode = cfg.vizMode;
    p.dim = cfg.backgroundDim;
    p.blur = cfg.backgroundBlur;
    return p;
}

std::string problem(const Preset &p) {
    auto &t = themeIds();
    if (std::find(t.begin(), t.end(), p.theme) == t.end()) return T("preset.bad_theme");
    auto &a = accentIds();
    if (std::find(a.begin(), a.end(), p.accent) == a.end()) return T("preset.bad_accent");
    if (!p.background.empty()) {
        struct stat st;
        std::string path = std::string(ytm::kBackgroundDir) + "/" + p.background;
        if (stat(path.c_str(), &st) != 0) return i18n::trf("preset.missing_bg", p.background);
    }
    return "";
}

void apply(const Preset &p, ytm::Config &cfg) {
    cfg.theme = p.theme;
    cfg.accent = p.accent;
    cfg.background = p.background;
    cfg.backgroundDim = std::clamp(p.dim, 0, 90);
    cfg.backgroundBlur = std::clamp(p.blur, 0, 5);
    if (!p.vizMode.empty()) cfg.vizMode = p.vizMode;
    cfg.themePreset = p.name;
}

} // namespace presets
