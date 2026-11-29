#include "i18n.hpp"
#include <switch.h>
#include <cstdio>
#include <unordered_map>
#include <atomic>
#include <memory>
#include <mutex>
#include "json.hpp"

namespace i18n {

namespace {
// Background loaders call T() while the user changes the language, and T()
// returns references. So a loaded table is never changed or freed: load()
// builds new ones and swaps the pointers (a few KB per switch).
using Table = std::unordered_map<std::string, std::string>;
std::mutex g_loadMtx;
std::vector<std::unique_ptr<Table>> g_tables;     // keeps every table alive
std::atomic<const Table *> g_strings{nullptr}, g_fallback{nullptr};
std::string g_code = "en";

bool readJson(const std::string &code, std::unordered_map<std::string, std::string> &out) {
    std::string path = "romfs:/lang/" + code + ".json";
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return false;
    std::string data;
    char buf[4096]; size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) data.append(buf, n);
    fclose(f);
    auto j = nlohmann::json::parse(data, nullptr, false);
    if (!j.is_object()) return false;
    out.clear();
    for (auto &kv : j.items()) if (kv.value().is_string()) out[kv.key()] = kv.value().get<std::string>();
    return true;
}

std::string systemLanguage() {
    u64 code = 0;
    SetLanguage lang = SetLanguage_ENUS;
    if (R_SUCCEEDED(setInitialize())) {
        if (R_SUCCEEDED(setGetSystemLanguage(&code))) setMakeLanguage(code, &lang);
        setExit();
    }
    switch (lang) {
    case SetLanguage_DE: return "de";
    case SetLanguage_FR: case SetLanguage_FRCA: return "fr";
    case SetLanguage_ES: case SetLanguage_ES419: return "es";
    case SetLanguage_IT: return "it";
    case SetLanguage_PT: case SetLanguage_PTBR: return "pt";
    case SetLanguage_JA: return "ja";
    default: return "en";
    }
}
} // namespace

const std::vector<Lang> &available() {
    static const std::vector<Lang> langs = {
        {"auto", "Auto"}, {"en", "English"}, {"tr", "T\xC3\xBCrk\xC3\xA7" "e"},
        {"de", "Deutsch"}, {"es", "Espa\xC3\xB1ol"},
    };
    return langs;
}

void load(const std::string &code) {
    std::lock_guard<std::mutex> lk(g_loadMtx);
    if (!g_fallback.load()) {
        auto fb = std::make_unique<Table>();
        readJson("en", *fb);
        g_fallback = fb.get();
        g_tables.push_back(std::move(fb));
    }
    std::string c = code == "auto" ? systemLanguage() : code;
    auto t = std::make_unique<Table>();
    if (!readJson(c, *t)) { c = "en"; *t = *g_fallback.load(); }
    g_strings = t.get();
    g_tables.push_back(std::move(t));
    g_code = c;
}

std::string current() { std::lock_guard<std::mutex> lk(g_loadMtx); return g_code; }

const std::string &tr(const std::string &key) {
    if (const Table *t = g_strings.load()) {
        auto it = t->find(key);
        if (it != t->end()) return it->second;
    }
    if (const Table *f = g_fallback.load()) {
        auto it = f->find(key);
        if (it != f->end()) return it->second;
    }
    return key;
}

std::string trf(const std::string &key, const std::string &arg) {
    std::string s = tr(key);
    auto p = s.find("{}");
    if (p != std::string::npos) s.replace(p, 2, arg);
    return s;
}

} // namespace i18n
