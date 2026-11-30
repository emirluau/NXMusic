#include "ytm/match_cache.hpp"
#include "spotify.hpp"
#include "ytm/http.hpp"
#include "ytm/config.hpp"
#include "json.hpp"
#include <mbedtls/sha256.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <sstream>
#include <set>
#ifdef __SWITCH__
#include <switch.h>
#else
#include <random>
#endif

using nlohmann::json;

namespace {
// Null-safe field read: Spotify sends null for many optional fields
// (image width/height, owner name, next, ...); json::value() throws on those.
template <typename T> T jv(const json &j, const char *key, T def) {
    if (!j.is_object()) return def;
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return def;
    try { return it->get<T>(); } catch (...) { return def; }
}
inline std::string jv(const json &j, const char *key, const char *def) { return jv<std::string>(j, key, std::string(def)); }
} // namespace

namespace spotify {

namespace {

void randomBytes(uint8_t *out, size_t n) {
#ifdef __SWITCH__
    randomGet(out, n);
#else
    std::random_device rd;
    for (size_t i = 0; i < n; i++) out[i] = (uint8_t)rd();
#endif
}

std::string base64url(const uint8_t *d, size_t n) {
    static const char *tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = d[i] << 16 | (i + 1 < n ? d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
        out += tbl[v >> 18 & 63];
        out += tbl[v >> 12 & 63];
        if (i + 1 < n) out += tbl[v >> 6 & 63];
        if (i + 2 < n) out += tbl[v & 63];
    }
    return out;
}

std::string pctDecode(const std::string &s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size() && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) {
            o += (char)std::stoi(s.substr(i + 1, 2), nullptr, 16);
            i += 2;
        } else o += s[i] == '+' ? ' ' : s[i];
    }
    return o;
}

std::string readFile(const char *path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return "";
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

bool writeFile(const char *path, const std::string &data) {
    std::string tmp = std::string(path) + ".tmp";
    FILE *f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
    fclose(f);
    if (!ok) { remove(tmp.c_str()); return false; }
    remove(path);
    return rename(tmp.c_str(), path) == 0;
}

std::string pickImage(const json &images, int want) {
    if (!images.is_array() || images.empty()) return "";
    // Spotify lists the largest first; pick the smallest that is >= want.
    std::string best = jv(images[0], "url", "");
    for (auto &im : images) {
        int w = jv(im, "width", 0);
        if (w == 0 || w >= want) best = jv(im, "url", best);
    }
    return best;
}

ytm::Item trackItem(const json &t) {
    ytm::Item it;
    it.type = ytm::ItemType::Song;
    it.spotifyId = jv(t, "id", "");
    it.explicit_ = jv(t, "explicit", false);
    it.title = jv(t, "name", "");
    std::string artists;
    if (t.contains("artists") && t["artists"].is_array())
        for (auto &a : t["artists"]) {
            if (!artists.empty()) artists += ", ";
            artists += jv(a, "name", "");
        }
    it.artist = artists;
    if (t.contains("album") && t["album"].is_object()) {
        it.album = jv(t["album"], "name", "");
        it.thumb = pickImage(t["album"]["images"], 200);
    }
    it.durationMs = jv(t, "duration_ms", 0u);
    it.subtitle = it.album.empty() ? it.artist : it.artist + " \xE2\x80\xA2 " + it.album;
    return it;
}

// Lowercase, drop bracketed parts, "feat." tails and " - Remastered"-style
// suffixes, keep letters/digits (UTF-8 bytes are kept as-is).
std::string core(const std::string &in, bool cutDash) {
    std::string s;
    int depth = 0;
    for (char ch : in) {
        if (ch == '(' || ch == '[') { depth++; continue; }
        if (ch == ')' || ch == ']') { if (depth) depth--; continue; }
        if (!depth) s += ch;
    }
    if (cutDash) {
        size_t d = s.find(" - ");
        if (d != std::string::npos) s.resize(d);
    }
    std::string low;
    for (char ch : s) low += (char)std::tolower((unsigned char)ch);
    for (const char *cut : {" feat.", " feat ", " ft.", " featuring "}) {
        size_t p = low.find(cut);
        if (p != std::string::npos) low.resize(p);
    }
    std::string out;
    bool space = false;
    for (unsigned char ch : low) {
        if (std::isalnum(ch) || ch >= 0x80) {
            if (space && !out.empty()) out += ' ';
            out += (char)ch;
            space = false;
        } else space = true;
    }
    return out;
}

std::set<std::string> words(const std::string &s) {
    std::set<std::string> w;
    std::stringstream ss(s);
    std::string x;
    while (ss >> x) w.insert(x);
    return w;
}

bool contains(const std::string &hay, const std::string &needle) {
    return !needle.empty() && hay.find(needle) != std::string::npos;
}

} // namespace

// ------------------------------------------------------------------ PKCE

Pkce makePkce() {
    Pkce p;
    uint8_t buf[48];
    randomBytes(buf, sizeof(buf));
    p.verifier = base64url(buf, sizeof(buf));          // 64 chars
    uint8_t hash[32];
    mbedtls_sha256_ret((const unsigned char *)p.verifier.data(), p.verifier.size(), hash, 0);
    p.challenge = base64url(hash, sizeof(hash));
    randomBytes(buf, 18);
    p.state = base64url(buf, 18);
    return p;
}

std::string authorizeUrl(const std::string &clientId, const std::string &redirect, const Pkce &p) {
    using ytm::http::urlEncode;
    return "https://accounts.spotify.com/authorize?client_id=" + urlEncode(clientId) +
           "&response_type=code&redirect_uri=" + urlEncode(redirect) +
           "&code_challenge_method=S256&code_challenge=" + p.challenge +
           "&state=" + urlEncode(p.state) + "&scope=" + urlEncode(kScopes) + "&show_dialog=false";
}

std::string queryParam(const std::string &url, const std::string &name) {
    size_t q = url.find('?');
    if (q == std::string::npos) return "";
    std::string qs = url.substr(q + 1);
    size_t hash = qs.find('#');
    if (hash != std::string::npos) qs.resize(hash);
    std::stringstream ss(qs);
    std::string kv;
    while (std::getline(ss, kv, '&')) {
        size_t eq = kv.find('=');
        if (eq != std::string::npos && kv.compare(0, eq, name) == 0) return pctDecode(kv.substr(eq + 1));
    }
    return "";
}

// ------------------------------------------------------------------ Client

bool Client::load() {
    json j = json::parse(readFile(kTokenFile), nullptr, false);
    m_access.clear(); m_refresh.clear(); m_user.clear(); m_expires = 0;
    if (!j.is_object()) return false;
    if (m_clientId.empty()) m_clientId = jv(j, "client_id", "");
    // Tokens belong to the client id that issued them.
    if (jv(j, "client_id", "") != m_clientId) return false;
    m_refresh = jv(j, "refresh_token", "");
    m_access = jv(j, "access_token", "");
    m_expires = jv(j, "expires_at", (int64_t)0);
    m_user = jv(j, "user", "");
    return loggedIn();
}

bool Client::save() const {
    json j = {{"client_id", m_clientId}, {"refresh_token", m_refresh}, {"access_token", m_access},
              {"expires_at", m_expires}, {"user", m_user}};
    return writeFile(kTokenFile, j.dump(1));
}

void Client::logout() {
    m_access.clear();
    m_refresh.clear();
    m_user.clear();
    m_expires = 0;
    remove(kTokenFile);
}

bool Client::tokenRequest(const std::string &form, std::string &err) {
    ytm::http::Request req;
    req.method = "POST";
    req.url = "https://accounts.spotify.com/api/token";
    req.body = form + "&client_id=" + ytm::http::urlEncode(m_clientId);
    req.headers = {"Content-Type: application/x-www-form-urlencoded"};
    ytm::http::Response r = ytm::http::perform(req);
    json j = json::parse(r.body, nullptr, false);
    if (!r.ok() || !j.is_object() || !j.contains("access_token")) {
        err = "Spotify token: HTTP " + std::to_string(r.status);
        if (j.is_object()) err += " " + jv(j, "error_description", jv(j, "error", std::string()));
        else if (!r.error.empty()) err += " " + r.error;
        ytm::logf("%s", err.c_str());
        return false;
    }
    m_access = j["access_token"].get<std::string>();
    if (j.contains("refresh_token")) m_refresh = j["refresh_token"].get<std::string>();   // PKCE rotates it
    m_expires = (int64_t)time(nullptr) + jv(j, "expires_in", 3600) - 60;
    save();
    return true;
}

bool Client::exchangeCode(const std::string &code, const std::string &verifier, const std::string &redirect, std::string &err) {
    using ytm::http::urlEncode;
    if (m_clientId.empty()) { err = "Spotify client ID not set"; return false; }
    if (!tokenRequest("grant_type=authorization_code&code=" + urlEncode(code) + "&redirect_uri=" + urlEncode(redirect) +
                          "&code_verifier=" + urlEncode(verifier), err))
        return false;
    fetchUser();
    save();
    return true;
}

bool Client::ensureToken(std::string &err) {
    if (!loggedIn()) { err = "not signed in to Spotify"; return false; }
    if (!m_access.empty() && time(nullptr) < m_expires) return true;
    return tokenRequest("grant_type=refresh_token&refresh_token=" + ytm::http::urlEncode(m_refresh), err);
}

bool Client::api(const std::string &pathOrUrl, std::string &body, std::string &err) {
    if (time(nullptr) < m_cooldown) { err = "Spotify: HTTP 429 Too many requests, try again in a minute"; return false; }
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!ensureToken(err)) return false;
        ytm::http::Request req;
        req.url = pathOrUrl.rfind("https://", 0) == 0 ? pathOrUrl : "https://api.spotify.com/v1" + pathOrUrl;
        req.headers = {"Authorization: Bearer " + m_access, "Accept: application/json"};
        ytm::http::Response r = ytm::http::perform(req);
        if (r.status == 401 && attempt == 0) { m_expires = 0; continue; }   // token revoked/expired early
        if (!r.ok()) {
            err = "Spotify: HTTP " + std::to_string(r.status);
            json j = json::parse(r.body, nullptr, false);
            if (j.is_object() && j.contains("error") && j["error"].is_object())
                err += " " + jv(j["error"], "message", std::string());
            else if (!r.error.empty()) err += " " + r.error;
            if (r.status == 429) { m_cooldown = time(nullptr) + 60; err += ", try again in a minute"; }
            if (r.status == 403) err += " (is your account added under User Management in the Spotify dashboard?)";
            body = r.body;
            ytm::logf("%s", err.c_str());
            return false;
        }
        body = std::move(r.body);
        return true;
    }
    return false;
}

void Client::fetchUser() {
    std::string body, err;
    if (!api("/me", body, err)) return;
    json j = json::parse(body, nullptr, false);
    if (j.is_object()) m_user = jv(j, "display_name", jv(j, "id", std::string()));
}

ytm::Page Client::library() {
    ytm::Page page;
    std::string err, body;
    if (m_user.empty()) { fetchUser(); save(); }

    ytm::Shelf shelf;
    shelf.layout = ytm::ShelfLayout::Grid;
    ytm::Item liked;
    liked.type = ytm::ItemType::Playlist;
    liked.title = "Liked Songs";
    liked.subtitle = "Spotify";
    liked.browseId = std::string(kBrowsePrefix) + kLikedId;
    shelf.items.push_back(liked);

    std::string next = "/me/playlists?limit=50";
    for (int pages = 0; !next.empty() && pages < 6; pages++) {
        if (!api(next, body, err)) { page.error = err; break; }
        json j = json::parse(body, nullptr, false);
        if (!j.is_object()) { page.error = "Spotify: invalid JSON"; break; }
        if (!j["items"].is_array()) { page.error = "Spotify: no playlists in response"; ytm::logf("Spotify playlists: %.300s", body.c_str()); break; }
        for (auto &p : j["items"]) {
            if (!p.is_object() || jv(p, "id", std::string()).empty()) continue;
            ytm::Item it;
            it.type = ytm::ItemType::Playlist;
            it.title = jv(p, "name", "");
            it.browseId = std::string(kBrowsePrefix) + jv(p, "id", "");
            it.thumb = pickImage(p["images"], 200);
            std::string owner = p.contains("owner") && p["owner"].is_object() ? jv(p["owner"], "display_name", "") : "";
            int total = 0;
            for (const char *k : {"items", "tracks"})
                if (p.contains(k) && p[k].is_object()) total = jv(p[k], "total", total);
            it.subtitle = owner.empty() ? std::to_string(total) : owner + " \xE2\x80\xA2 " + std::to_string(total);
            shelf.items.push_back(it);
        }
        next = jv(j, "next", std::string());
        if (j["next"].is_null()) next.clear();
    }
    page.title = m_user;
    page.shelves.push_back(std::move(shelf));
    if (page.shelves[0].items.size() > 1) page.error.clear();   // partial results are fine
    return page;
}

ytm::Page Client::home(const std::string &recentTitle, const std::string &topTitle, const std::string &playlistsTitle) {
    ytm::Page page;
    std::string body, err;
    auto trackShelf = [&](const std::string &path, const std::string &title, bool wrapped) {
        if (!api(path, body, err)) return;
        json j = json::parse(body, nullptr, false);
        if (!j.is_object() || !j["items"].is_array()) return;
        ytm::Shelf sh;
        sh.title = title;
        sh.layout = ytm::ShelfLayout::Carousel;
        std::set<std::string> seen;
        for (auto &e : j["items"]) {
            const json *t = &e;
            if (wrapped) { if (!e.is_object() || !e.contains("track") || !e["track"].is_object()) continue; t = &e["track"]; }
            if (!t->is_object() || jv(*t, "id", "").empty() || jv(*t, "is_local", false)) continue;
            if (!seen.insert(jv(*t, "id", "")).second) continue;
            sh.items.push_back(trackItem(*t));
        }
        if (!sh.items.empty()) page.shelves.push_back(std::move(sh));
    };
    trackShelf("/me/player/recently-played?limit=40", recentTitle, true);
    trackShelf("/me/top/tracks?limit=30&time_range=short_term", topTitle, false);
    ytm::Page lib = library();
    if (!lib.shelves.empty() && !lib.shelves[0].items.empty()) {
        ytm::Shelf sh = lib.shelves[0];
        sh.title = playlistsTitle;
        sh.layout = ytm::ShelfLayout::Carousel;
        page.shelves.push_back(std::move(sh));
    }
    if (page.shelves.empty()) page.error = lib.error.empty() ? err : lib.error;
    return page;
}

ytm::Shelf Client::searchTracks(const std::string &query, const std::string &title) {
    ytm::Shelf sh;
    sh.title = title;
    sh.layout = ytm::ShelfLayout::Carousel;
    std::string body, err;
    if (!api("/search?type=track&limit=10&q=" + ytm::http::urlEncode(query), body, err)) return sh;
    json j = json::parse(body, nullptr, false);
    if (!j.is_object() || !j.contains("tracks") || !j["tracks"].is_object() || !j["tracks"]["items"].is_array()) return sh;
    for (auto &t : j["tracks"]["items"])
        if (t.is_object() && !jv(t, "id", "").empty()) sh.items.push_back(trackItem(t));
    return sh;
}

ytm::Page Client::tracks(const std::string &id, const std::string &title) {
    ytm::Page page;
    page.title = title;
    page.subtitle = "Spotify";
    ytm::Shelf shelf;
    std::string body, err;

    std::vector<std::string> firsts;
    if (id == kLikedId) firsts = {"/me/tracks?limit=50"};
    else {
        std::string eid = ytm::http::urlEncode(id);
        // Spotify renamed /tracks to /items in 2025; keep the old one as a fallback.
        firsts = {"/playlists/" + eid + "/items?limit=50", "/playlists/" + eid + "/tracks?limit=100"};
        if (title.empty()) {
            if (api("/playlists/" + eid + "?fields=name,images,owner(display_name)", body, err)) {
                json j = json::parse(body, nullptr, false);
                if (j.is_object()) {
                    page.title = jv(j, "name", "");
                    page.thumb = pickImage(j["images"], 300);
                    if (j.contains("owner")) page.subtitle = jv(j["owner"], "display_name", page.subtitle);
                }
            }
        }
    }

    for (size_t f = 0; f < firsts.size(); f++) {
        std::string next = firsts[f];
        bool okAny = false;
        for (int pages = 0; !next.empty() && pages < 20 && shelf.items.size() < 1000; pages++) {
            if (!api(next, body, err)) break;
            okAny = true;
            json j = json::parse(body, nullptr, false);
            if (!j.is_object()) break;
            for (auto &e : j["items"]) {
                if (!e.is_object()) continue;
                const json *t = nullptr;
                for (const char *k : {"item", "track"})
                    if (e.contains(k) && e[k].is_object()) { t = &e[k]; break; }
                if (!t || jv(*t, "is_local", false) || jv(*t, "type", "track") != "track" || jv(*t, "id", "").empty()) continue;
                shelf.items.push_back(trackItem(*t));
            }
            next = j["next"].is_string() ? j["next"].get<std::string>() : "";
        }
        if (okAny) break;
    }
    if (shelf.items.empty() && !err.empty()) page.error = err;
    if (page.thumb.empty() && !shelf.items.empty()) page.thumb = shelf.items[0].thumb;
    page.shelves.push_back(std::move(shelf));
    return page;
}

// ------------------------------------------------------------------ matching

int matchScore(const ytm::Item &t, const ytm::Item &c) {
    int score = 0;
    std::string ta = core(t.title, true), ca = core(c.title, false);
    if (ta == ca || ta == core(c.title, true)) score += 5;
    else if (contains(ca, ta) || contains(ta, ca)) score += 3;
    else {
        auto tw = words(ta), cw = words(ca);
        int common = 0;
        for (auto &w : tw) common += cw.count(w);
        if (!tw.empty()) score += 3 * common / (int)tw.size();
    }

    std::string cArtist = core(c.artist.empty() ? c.subtitle : c.artist + " " + c.subtitle, false);
    std::string first = t.artist.substr(0, t.artist.find(", "));
    if (contains(cArtist, core(first, false))) score += 4;
    else {
        std::stringstream ss(t.artist);
        std::string a;
        while (std::getline(ss, a, ',')) if (contains(cArtist, core(a, false))) { score += 2; break; }
    }

    if (t.durationMs && c.durationMs) {
        uint32_t d = t.durationMs > c.durationMs ? t.durationMs - c.durationMs : c.durationMs - t.durationMs;
        score += d <= 2000 ? 3 : d <= 5000 ? 2 : d <= 10000 ? 1 : d > 30000 ? -4 : 0;
    }

    std::string tl = core(t.title, false);
    for (const char *bad : {"live", "cover", "karaoke", "instrumental", "remix", "sped up", "slowed", "nightcore", "8d", "reverb"}) {
        if (contains(" " + ca + " ", std::string(" ") + bad + " ") && !contains(" " + tl + " ", std::string(" ") + bad + " ")) {
            score -= 3;
            break;
        }
    }
    return score;
}

void Matcher::loadCache() {
    if (m_loaded) return;
    m_loaded = true;
    ytm::readMatchCache(m_cache);   // shared with the service
}

bool Matcher::cached(ytm::Item &item) {
    if (!item.videoId.empty()) return true;
    if (item.spotifyId.empty()) return false;
    std::lock_guard<std::mutex> lk(m_mtx);
    loadCache();
    auto it = m_cache.find(item.spotifyId);
    if (it == m_cache.end() || it->second.empty()) return false;
    item.videoId = it->second;
    return true;
}

void Matcher::flush() {
    std::lock_guard<std::mutex> lk(m_mtx);
    if (!m_dirty) return;
    // Merge with the file: the service adds matches for songs it played.
    if (ytm::writeMatchCache(m_cache)) m_dirty = false;
    ytm::readMatchCache(m_cache);
}

bool Matcher::match(ytm::InnerTube &yt, ytm::Item &item) {
    if (!item.videoId.empty()) return true;
    if (item.spotifyId.empty()) return false;
    {
        std::lock_guard<std::mutex> lk(m_mtx);
        loadCache();
        auto it = m_cache.find(item.spotifyId);
        if (it != m_cache.end()) {
            item.videoId = it->second;
            return !item.videoId.empty();
        }
    }

    std::string first = item.artist.substr(0, item.artist.find(", "));
    std::string query = item.title + " " + first;
    const ytm::Item *best = nullptr;
    int bestScore = -100;
    ytm::Page pages[2];
    const char *filters[2] = {ytm::InnerTube::kFilterSongs, ytm::InnerTube::kFilterVideos};
    bool networkOk = false;
    for (int f = 0; f < 2 && bestScore < 7; f++) {
        pages[f] = yt.search(query, filters[f]);
        if (!pages[f].ok()) continue;
        networkOk = true;
        int n = 0;
        for (auto &s : pages[f].shelves)
            for (auto &c : s.items) {
                if (c.videoId.empty() || n++ >= 8) continue;
                // Video results are a fallback: require a clearly better hit.
                int sc = matchScore(item, c) - (f == 1 ? 1 : 0);
                if (sc > bestScore) { bestScore = sc; best = &c; }
            }
    }
    std::string vid = best && bestScore >= 5 ? best->videoId : "";
    ytm::logf("spotify match '%s' / '%s' -> %s (score %d)", item.title.c_str(), first.c_str(),
              vid.empty() ? "none" : vid.c_str(), bestScore);
    if (!networkOk) return false;    // don't cache failures caused by the network
    {
        std::lock_guard<std::mutex> lk(m_mtx);
        m_cache[item.spotifyId] = vid;
        m_dirty = true;
    }
    item.videoId = vid;
    return !vid.empty();
}

} // namespace spotify
