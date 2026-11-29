#include "i18n.hpp"
#include <switch.h>
#include <cstdio>
#include <unordered_map>
#include "json.hpp"

namespace i18n {

namespace {
std::unordered_map<std::string, std::string> g_strings, g_fallback;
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
    readJson("en", g_fallback);
    std::string c = code == "auto" ? systemLanguage() : code;
    if (!readJson(c, g_strings)) { c = "en"; g_strings = g_fallback; }
    g_code = c;
}

std::string current() { return g_code; }

const std::string &tr(const std::string &key) {
    auto it = g_strings.find(key);
    if (it != g_strings.end()) return it->second;
    it = g_fallback.find(key);
    if (it != g_fallback.end()) return it->second;
    return key;
}

std::string trf(const std::string &key, const std::string &arg) {
    std::string s = tr(key);
    auto p = s.find("{}");
    if (p != std::string::npos) s.replace(p, 2, arg);
    return s;
}

} // namespace i18n
