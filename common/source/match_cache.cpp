#include "ytm/match_cache.hpp"
#include "json.hpp"
#include <cstdio>
#include <mutex>

using json = nlohmann::json;

namespace ytm {
namespace {
std::mutex g_mtx;

std::string readAll(const char *p) {
    std::string s;
    FILE *f = fopen(p, "rb");
    if (!f) return s;
    char b[8192]; size_t n;
    while ((n = fread(b, 1, sizeof(b), f)) > 0) s.append(b, n);
    fclose(f);
    return s;
}

void readLocked(std::map<std::string, std::string> &out) {
    json j = json::parse(readAll(kMatchCacheFile), nullptr, false);
    if (!j.is_object()) return;
    for (auto &[k, v] : j.items()) if (v.is_string()) out.emplace(k, v.get<std::string>());
}
}

void readMatchCache(std::map<std::string, std::string> &out) {
    std::lock_guard<std::mutex> lk(g_mtx);
    readLocked(out);
}

bool writeMatchCache(const std::map<std::string, std::string> &entries) {
    std::lock_guard<std::mutex> lk(g_mtx);
    std::map<std::string, std::string> all = entries;
    readLocked(all);   // emplace keeps `entries` values, adds the rest
    json j = json::object();
    for (auto &[k, v] : all) j[k] = v;
    std::string s = j.dump(), tmp = std::string(kMatchCacheFile) + ".tmp";
    FILE *f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(s.data(), 1, s.size(), f) == s.size();
    fclose(f);
    if (!ok) { remove(tmp.c_str()); return false; }
    remove(kMatchCacheFile);
    return rename(tmp.c_str(), kMatchCacheFile) == 0;
}

bool lookupMatch(const std::string &spotifyId, std::string &videoId) {
    std::map<std::string, std::string> m;
    readMatchCache(m);
    auto it = m.find(spotifyId);
    if (it == m.end()) return false;
    videoId = it->second;
    return true;
}

void storeMatch(const std::string &spotifyId, const std::string &videoId) {
    writeMatchCache({{spotifyId, videoId}});
}

} // namespace ytm
