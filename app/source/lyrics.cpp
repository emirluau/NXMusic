#include "lyrics.hpp"
#include "ytm/http.hpp"
#include "ytm/config.hpp"
#include "json.hpp"
#include <sstream>
#include <algorithm>
#include <cstdio>
#include <cmath>

using nlohmann::json;

namespace {

std::vector<LyricLine> parseLrc(const std::string &lrc) {
    std::vector<LyricLine> out;
    std::stringstream ss(lrc);
    std::string line;
    while (std::getline(ss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::vector<uint32_t> stamps;
        size_t p = 0;
        while (p < line.size() && line[p] == '[') {
            size_t e = line.find(']', p);
            if (e == std::string::npos) break;
            unsigned m = 0;
            float sec = 0;
            if (sscanf(line.c_str() + p + 1, "%u:%f", &m, &sec) == 2) stamps.push_back(m * 60000 + (uint32_t)std::lround(sec * 1000));
            p = e + 1;
        }
        std::string text = line.substr(p);
        while (!text.empty() && text[0] == ' ') text.erase(0, 1);
        for (uint32_t t : stamps) out.push_back({t, text});
    }
    std::stable_sort(out.begin(), out.end(), [](const LyricLine &a, const LyricLine &b) { return a.ms < b.ms; });
    return out;
}

std::vector<LyricLine> plainLines(const std::string &text) {
    std::vector<LyricLine> out;
    std::stringstream ss(text);
    std::string line;
    while (std::getline(ss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        out.push_back({0, line});
    }
    while (!out.empty() && out.back().text.empty()) out.pop_back();
    return out;
}

bool fromLrclib(const json &j, Lyrics &l) {
    if (!j.is_object()) return false;
    if (j.value("instrumental", false)) { l.instrumental = true; l.source = "LRCLIB"; return true; }
    if (j.contains("syncedLyrics") && j["syncedLyrics"].is_string()) {
        l.lines = parseLrc(j["syncedLyrics"].get<std::string>());
        if (!l.lines.empty()) { l.synced = true; l.source = "LRCLIB"; return true; }
    }
    if (j.contains("plainLyrics") && j["plainLyrics"].is_string()) {
        l.lines = plainLines(j["plainLyrics"].get<std::string>());
        if (!l.lines.empty()) { l.source = "LRCLIB"; return true; }
    }
    return false;
}

json lrclib(const std::string &path) {
    ytm::http::Request req;
    req.url = "https://lrclib.net/api/" + path;
    req.userAgent = "NXMusic/1.0 (Nintendo Switch homebrew)";
    req.timeoutSec = 12;
    ytm::http::Response r = ytm::http::perform(req);
    if (!r.ok()) return json();
    return json::parse(r.body, nullptr, false);
}

std::string firstArtist(const std::string &a) {
    size_t p = a.find(", ");
    size_t q = a.find(" & ");
    return a.substr(0, std::min(p, q));
}

} // namespace

Lyrics fetchLyrics(ytm::InnerTube &yt, const YtmTrack &t) {
    using ytm::http::urlEncode;
    Lyrics l;
    l.key = std::string(t.id) + "|" + t.title;
    std::string title = t.title, artist = firstArtist(t.artist);
    if (!title.empty() && !artist.empty()) {
        std::string q = "track_name=" + urlEncode(title) + "&artist_name=" + urlEncode(artist);
        if (t.duration_ms) q += "&duration=" + std::to_string((t.duration_ms + 500) / 1000);
        if (t.album[0]) q += "&album_name=" + urlEncode(t.album);
        if (fromLrclib(lrclib("get?" + q), l)) return l;
        json res = lrclib("search?track_name=" + urlEncode(title) + "&artist_name=" + urlEncode(artist));
        if (res.is_array()) {
            for (const json &r : res) {
                double d = r.value("duration", 0.0);
                if (t.duration_ms && d > 0 && std::fabs(d * 1000 - t.duration_ms) > 4000) continue;
                Lyrics c = l;
                if (fromLrclib(r, c) && (c.synced || res.size() == 1)) return c;
            }
            for (const json &r : res) {
                double d = r.value("duration", 0.0);
                if (t.duration_ms && d > 0 && std::fabs(d * 1000 - t.duration_ms) > 4000) continue;
                if (fromLrclib(r, l)) return l;
            }
        }
    }
    if (t.id[0]) {
        std::string src;
        std::string text = yt.lyrics(t.id, &src);
        if (!text.empty()) { l.lines = plainLines(text); l.source = src.empty() ? "YouTube Music" : src; }
    }
    return l;
}

int lyricLineAt(const Lyrics &l, uint32_t pos) {
    if (!l.synced) return -1;
    int idx = -1;
    for (int i = 0; i < (int)l.lines.size(); i++) {
        if (l.lines[i].ms <= pos + 250) idx = i;   // small lead so the line lights up on the beat
        else break;
    }
    return idx;
}
