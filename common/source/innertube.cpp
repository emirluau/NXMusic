#include "ytm/innertube.hpp"
#include "ytm/http.hpp"
#include "ytm/config.hpp"
#include "json.hpp"
#include <mbedtls/sha1.h>
#include <cstring>
#include <ctime>
#include <set>

using nlohmann::json;

namespace ytm {

static constexpr const char *kOrigin = "https://music.youtube.com";
static constexpr const char *kClientVersion = "1.20250310.01.00";

const char *InnerTube::kFilterSongs     = "EgWKAQIIAWoMEA4QChADEAQQCRAF";
const char *InnerTube::kFilterVideos    = "EgWKAQIQAWoMEA4QChADEAQQCRAF";
const char *InnerTube::kFilterAlbums    = "EgWKAQIYAWoMEA4QChADEAQQCRAF";
const char *InnerTube::kFilterArtists   = "EgWKAQIgAWoMEA4QChADEAQQCRAF";
const char *InnerTube::kFilterPlaylists = "EgeKAQQoAEABagwQDhAKEAMQBBAJEAU%3D";
const char *InnerTube::kFilterPodcasts  = "EgWKAQJQAWoOEBEQAxAJEBUQEBAKEAQ%3D";
const char *InnerTube::kFilterEpisodes  = "EgWKAQJIAWoOEBEQAxAJEBUQEBAKEAQ%3D";

// ------------------------------------------------------------------ helpers

uint32_t parseDuration(const std::string &s) {
    uint32_t total = 0, cur = 0;
    bool any = false;
    for (char c : s) {
        if (c >= '0' && c <= '9') { cur = cur * 10 + (c - '0'); any = true; }
        else if (c == ':') { total = (total + cur) * 60; cur = 0; }
        else if (c != ' ') return 0;
    }
    return any ? (total + cur) * 1000 : 0;
}

std::string formatDuration(uint32_t ms) {
    uint32_t s = ms / 1000;
    char buf[32];
    if (s >= 3600) snprintf(buf, sizeof(buf), "%u:%02u:%02u", s / 3600, (s / 60) % 60, s % 60);
    else snprintf(buf, sizeof(buf), "%u:%02u", s / 60, s % 60);
    return buf;
}

static void copyStr(char *dst, size_t cap, const std::string &s) {
    strncpy(dst, s.c_str(), cap - 1);
    dst[cap - 1] = 0;
}

YtmTrack Item::toTrack() const {
    YtmTrack t{};
    copyStr(t.id, sizeof(t.id), videoId);
    copyStr(t.title, sizeof(t.title), title);
    copyStr(t.artist, sizeof(t.artist), artist.empty() ? subtitle : artist);
    copyStr(t.album, sizeof(t.album), album);
    copyStr(t.thumb, sizeof(t.thumb), thumb);
    t.duration_ms = durationMs;
    t.source = YtmSource_Stream;
    if (videoId.empty() && localPath.empty() && !spotifyId.empty())
        copyStr(t.path, sizeof(t.path), "spotify:" + spotifyId);   // matched by the service when played
    if (!localPath.empty()) {
        copyStr(t.path, sizeof(t.path), localPath);
        t.source = videoId.empty() ? YtmSource_Local : YtmSource_Stream;  // downloads keep their id
        if (videoId.empty()) t.id[0] = 0;
    }
    return t;
}

size_t Page::trackCount() const {
    size_t n = 0;
    for (auto &s : shelves) for (auto &i : s.items) if (i.playable()) n++;
    return n;
}

namespace {

const json kNull;

const json &at(const json &j, std::initializer_list<const char *> path) {
    const json *cur = &j;
    for (const char *k : path) {
        if (!cur->is_object()) return kNull;
        auto it = cur->find(k);
        if (it == cur->end()) return kNull;
        cur = &*it;
    }
    return *cur;
}

std::string text(const json &j) {
    if (j.is_string()) return j.get<std::string>();
    if (!j.is_object()) return "";
    if (j.contains("simpleText")) return j["simpleText"].get<std::string>();
    std::string out;
    const json &runs = at(j, {"runs"});
    if (runs.is_array())
        for (const json &r : runs) out += r.value("text", "");
    return out;
}

// Depth-first search for the first value under `key`.
const json *findKey(const json &j, const char *key, int depth = 0) {
    if (depth > 40) return nullptr;
    if (j.is_object()) {
        auto it = j.find(key);
        if (it != j.end()) return &*it;
        for (auto &kv : j.items()) if (auto *r = findKey(kv.value(), key, depth + 1)) return r;
    } else if (j.is_array()) {
        for (const json &v : j) if (auto *r = findKey(v, key, depth + 1)) return r;
    }
    return nullptr;
}

std::string resizeThumb(std::string url, int size) {
    // googleusercontent URLs carry the size as "=w120-h120-..." suffix.
    auto p = url.rfind("=w");
    if (p != std::string::npos && url.find("googleusercontent") != std::string::npos) {
        url = url.substr(0, p) + "=w" + std::to_string(size) + "-h" + std::to_string(size) + "-l90-rj";
    }
    return url;
}

std::string thumb(const json &j, int size = 226) {
    const json *t = findKey(j, "thumbnails");
    if (!t || !t->is_array() || t->empty()) return "";
    const json *pick = &t->back();
    for (const json &x : *t) if (x.value("width", 0) >= size) { pick = &x; break; }
    std::string url = pick->value("url", "");
    if (url.rfind("//", 0) == 0) url = "https:" + url;
    return resizeThumb(url, size);
}

ItemType pageType(const json &browseEndpoint) {
    std::string pt = text(at(browseEndpoint, {"browseEndpointContextSupportedConfigs", "browseEndpointContextMusicConfig", "pageType"}));
    if (pt == "MUSIC_PAGE_TYPE_ALBUM" || pt == "MUSIC_PAGE_TYPE_AUDIOBOOK") return ItemType::Album;
    if (pt == "MUSIC_PAGE_TYPE_PLAYLIST") return ItemType::Playlist;
    if (pt == "MUSIC_PAGE_TYPE_ARTIST" || pt == "MUSIC_PAGE_TYPE_USER_CHANNEL" || pt == "MUSIC_PAGE_TYPE_LIBRARY_ARTIST") return ItemType::Artist;
    if (pt == "MUSIC_PAGE_TYPE_PODCAST_SHOW_DETAIL_PAGE") return ItemType::Podcast;
    if (pt == "MUSIC_PAGE_TYPE_NON_MUSIC_AUDIO_TRACK_PAGE") return ItemType::Episode;
    std::string id = browseEndpoint.value("browseId", "");
    if (id.rfind("MPRE", 0) == 0) return ItemType::Album;
    if (id.rfind("VL", 0) == 0) return ItemType::Playlist;
    if (id.rfind("UC", 0) == 0) return ItemType::Artist;
    return ItemType::Unknown;
}

void applyEndpoint(Item &it, const json &nav) {
    if (!nav.is_object()) return;
    if (const json &w = at(nav, {"watchEndpoint"}); w.is_object()) {
        it.videoId = w.value("videoId", "");
        it.playlistId = w.value("playlistId", "");
        it.params = w.value("params", "");
        std::string mvt = text(at(w, {"watchEndpointMusicSupportedConfigs", "watchEndpointMusicConfig", "musicVideoType"}));
        if (it.videoId.empty() && !it.playlistId.empty()) it.type = ItemType::Radio;
        else it.type = (mvt == "MUSIC_VIDEO_TYPE_OMV" || mvt == "MUSIC_VIDEO_TYPE_UGC") ? ItemType::Video
                     : mvt == "MUSIC_VIDEO_TYPE_PODCAST_EPISODE" ? ItemType::Episode : ItemType::Song;
    } else if (const json &wp = at(nav, {"watchPlaylistEndpoint"}); wp.is_object()) {
        it.playlistId = wp.value("playlistId", "");
        it.params = wp.value("params", "");
        it.type = ItemType::Radio;
    } else if (const json &b = at(nav, {"browseEndpoint"}); b.is_object()) {
        it.browseId = b.value("browseId", "");
        it.params = b.value("params", "");
        it.type = pageType(b);
    }
}

// True when one of the renderer's badge lists carries the explicit-content badge.
bool hasExplicitBadge(const json &j) {
    for (const char *k : {"badges", "subtitleBadges"}) {
        auto b = j.find(k);
        if (b == j.end() || !b->is_array()) continue;
        for (auto &x : *b) {
            std::string s = x.dump();
            if (s.find("MUSIC_EXPLICIT_BADGE") != std::string::npos || s.find("\"Explicit\"") != std::string::npos) return true;
        }
    }
    return false;
}

Item parseTwoRow(const json &j) {
    Item it;
    it.explicit_ = hasExplicitBadge(j);
    it.title = text(at(j, {"title"}));
    it.subtitle = text(at(j, {"subtitle"}));
    it.thumb = thumb(at(j, {"thumbnailRenderer"}));
    applyEndpoint(it, at(j, {"navigationEndpoint"}));
    if (it.type == ItemType::Song || it.type == ItemType::Video) it.artist = it.subtitle;
    // Cards for albums/playlists sometimes also carry a play button with a playlist.
    if (it.playlistId.empty()) {
        if (const json *pe = findKey(at(j, {"thumbnailOverlay"}), "watchPlaylistEndpoint"))
            it.playlistId = pe->value("playlistId", "");
        else if (const json *we = findKey(at(j, {"thumbnailOverlay"}), "watchEndpoint"))
            it.playlistId = we->value("playlistId", "");
    }
    return it;
}

// "1 hr 13 min", "45 min", "58 sec" (podcast episode lengths).
uint32_t parseHumanDuration(const std::string &s) {
    uint32_t total = 0, cur = 0;
    bool num = false;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (c >= '0' && c <= '9') { cur = cur * 10 + (c - '0'); num = true; continue; }
        if (!num || c == ' ') continue;
        if (c == 'h') total += cur * 3600;
        else if (c == 'm') total += cur * 60;
        else if (c == 's') total += cur;
        cur = 0; num = false;
    }
    return total * 1000;
}

// Podcast episodes on a show page.
Item parseMultiRow(const json &j) {
    Item it;
    it.explicit_ = hasExplicitBadge(j);
    it.title = text(at(j, {"title"}));
    it.thumb = thumb(at(j, {"thumbnail"}));
    const json &tap = at(j, {"onTap", "watchEndpoint"});
    if (tap.is_object()) it.videoId = tap.value("videoId", "");
    it.type = ItemType::Episode;
    std::string dur = text(at(j, {"playbackProgress", "musicPlaybackProgressRenderer", "durationText"}));
    it.durationMs = parseHumanDuration(dur);
    std::string sub = text(at(j, {"subtitle"}));
    while (!sub.empty() && (sub.back() == ' ' || (unsigned char)sub.back() == 0xA2 || (unsigned char)sub.back() == 0x80 || (unsigned char)sub.back() == 0xE2))
        sub.pop_back();
    it.subtitle = sub;
    return it;
}

Item parseResponsive(const json &j) {
    Item it;
    it.explicit_ = hasExplicitBadge(j);
    const json &cols = at(j, {"flexColumns"});
    std::vector<std::string> parts;
    if (cols.is_array()) {
        for (size_t c = 0; c < cols.size(); c++) {
            const json &t = at(cols[c], {"musicResponsiveListItemFlexColumnRenderer", "text"});
            if (c == 0) {
                it.title = text(t);
                if (const json &runs = at(t, {"runs"}); runs.is_array() && !runs.empty())
                    applyEndpoint(it, at(runs[0], {"navigationEndpoint"}));
                continue;
            }
            const json &runs = at(t, {"runs"});
            if (!runs.is_array()) continue;
            std::string colText;
            for (const json &r : runs) {
                std::string s = r.value("text", "");
                colText += s;
                const json &be = at(r, {"navigationEndpoint", "browseEndpoint"});
                if (be.is_object()) {
                    ItemType pt = pageType(be);
                    if (pt == ItemType::Artist) it.artist += (it.artist.empty() ? "" : ", ") + s;
                    else if (pt == ItemType::Album) it.album = s;
                } else if (uint32_t d = parseDuration(s); d > 0 && s.find(':') != std::string::npos) {
                    it.durationMs = d;
                }
            }
            if (!colText.empty()) parts.push_back(colText);
        }
    }
    for (size_t i = 0; i < parts.size(); i++) it.subtitle += (i ? " \xE2\x80\xA2 " : "") + parts[i];

    if (const json &fc = at(j, {"fixedColumns"}); fc.is_array() && !fc.empty()) {
        std::string d = text(at(fc[0], {"musicResponsiveListItemFixedColumnRenderer", "text"}));
        if (uint32_t ms = parseDuration(d)) it.durationMs = ms;
    }
    if (it.videoId.empty()) {
        std::string vid = text(at(j, {"playlistItemData", "videoId"}));
        if (!vid.empty()) { it.videoId = vid; if (it.type == ItemType::Unknown) it.type = ItemType::Song; }
    }
    if (it.videoId.empty()) {
        if (const json *we = findKey(at(j, {"overlay"}), "watchEndpoint")) {
            it.videoId = we->value("videoId", "");
            if (!it.videoId.empty() && it.type == ItemType::Unknown) it.type = ItemType::Song;
        }
    }
    if (it.type == ItemType::Unknown || it.browseId.empty()) {
        Item nav;
        applyEndpoint(nav, at(j, {"navigationEndpoint"}));
        if (!nav.browseId.empty() && it.videoId.empty()) {
            it.browseId = nav.browseId; it.params = nav.params; it.type = nav.type;
        }
    }
    it.thumb = thumb(at(j, {"thumbnail"}), 120);
    // Fallbacks for search results where the artist is plain text.
    if (it.artist.empty() && it.playable() && parts.size() >= 1) {
        std::string first = parts[0];
        auto bullet = first.find(" \xE2\x80\xA2 ");
        if (bullet != std::string::npos) {
            std::string a = first.substr(0, bullet);
            // "Song • Artist • Album • 3:21" in mixed search results
            if (a == "Song" || a == "Video" || a == "Episode") {
                std::string rest = first.substr(bullet + 5);
                auto b2 = rest.find(" \xE2\x80\xA2 ");
                a = rest.substr(0, b2);
            }
            // Newer mixed results only carry "Song • 3:21 • 1M plays": no artist.
            if (parseDuration(a) == 0 && a.find("plays") == std::string::npos && a.find("views") == std::string::npos)
                it.artist = a;
        } else if (parseDuration(first) == 0) {
            it.artist = first;
        }
    }
    return it;
}

Item parsePanelVideo(const json &j) {
    Item it;
    it.explicit_ = hasExplicitBadge(j);
    it.type = ItemType::Song;
    it.videoId = j.value("videoId", "");
    it.title = text(at(j, {"title"}));
    it.thumb = thumb(at(j, {"thumbnail"}), 120);
    it.durationMs = parseDuration(text(at(j, {"lengthText"})));
    const json &runs = at(j, {"longBylineText", "runs"});
    if (runs.is_array()) {
        for (const json &r : runs) {
            const json &be = at(r, {"navigationEndpoint", "browseEndpoint"});
            std::string s = r.value("text", "");
            if (!be.is_object()) continue;
            ItemType pt = pageType(be);
            if (pt == ItemType::Artist) it.artist += (it.artist.empty() ? "" : ", ") + s;
            else if (pt == ItemType::Album) it.album = s;
        }
    }
    it.subtitle = text(at(j, {"shortBylineText"}));
    if (it.artist.empty()) it.artist = it.subtitle;
    return it;
}

std::string continuationToken(const json &j) {
    if (const json *c = findKey(j, "continuationCommand")) return c->value("token", "");
    if (const json *c = findKey(j, "nextContinuationData")) return c->value("continuation", "");
    return "";
}

struct Walker {
    Page &page;
    Shelf loose;

    void addItem(Shelf &s, const json &key, const json &val) {
        (void)key;
        if (val.contains("musicResponsiveListItemRenderer")) s.items.push_back(parseResponsive(val["musicResponsiveListItemRenderer"]));
        else if (val.contains("musicTwoRowItemRenderer")) s.items.push_back(parseTwoRow(val["musicTwoRowItemRenderer"]));
        else if (val.contains("musicMultiRowListItemRenderer")) s.items.push_back(parseMultiRow(val["musicMultiRowListItemRenderer"]));
        else if (val.contains("playlistPanelVideoRenderer")) s.items.push_back(parsePanelVideo(val["playlistPanelVideoRenderer"]));
        else if (val.contains("continuationItemRenderer") && page.continuation.empty())
            page.continuation = continuationToken(val);
    }

    void walk(const json &j, int depth = 0) {
        if (depth > 40) return;
        if (j.is_array()) { for (const json &v : j) walk(v, depth + 1); return; }
        if (!j.is_object()) return;
        for (auto &kv : j.items()) {
            const std::string &k = kv.key();
            const json &v = kv.value();
            if (k == "musicCarouselShelfRenderer") {
                Shelf s; s.layout = ShelfLayout::Carousel;
                s.title = text(at(v, {"header", "musicCarouselShelfBasicHeaderRenderer", "title"}));
                const json &more = at(v, {"header", "musicCarouselShelfBasicHeaderRenderer", "moreContentButton", "buttonRenderer", "navigationEndpoint", "browseEndpoint"});
                if (more.is_object()) { s.moreBrowseId = more.value("browseId", ""); s.moreParams = more.value("params", ""); }
                for (const json &c : at(v, {"contents"})) addItem(s, k, c);
                if (!s.items.empty()) page.shelves.push_back(std::move(s));
            } else if (k == "musicShelfRenderer" || k == "musicPlaylistShelfRenderer") {
                Shelf s; s.layout = ShelfLayout::List;
                s.title = text(at(v, {"title"}));
                const json &more = at(v, {"bottomEndpoint", "browseEndpoint"});
                if (more.is_object()) { s.moreBrowseId = more.value("browseId", ""); s.moreParams = more.value("params", ""); }
                for (const json &c : at(v, {"contents"})) addItem(s, k, c);
                if (page.continuation.empty()) page.continuation = continuationToken(at(v, {"continuations"}));
                if (!s.items.empty()) page.shelves.push_back(std::move(s));
            } else if (k == "gridRenderer") {
                Shelf s; s.layout = ShelfLayout::Grid;
                s.title = text(at(v, {"header", "gridHeaderRenderer", "title"}));
                for (const json &c : at(v, {"items"})) addItem(s, k, c);
                if (!s.items.empty()) page.shelves.push_back(std::move(s));
            } else if (k == "musicCardShelfRenderer") {
                Shelf s; s.layout = ShelfLayout::List;
                s.title = text(at(v, {"header", "musicCardShelfHeaderBasicRenderer", "title"}));
                Item it;
                it.title = text(at(v, {"title"}));
                it.subtitle = text(at(v, {"subtitle"}));
                it.thumb = thumb(at(v, {"thumbnail"}), 120);
                const json &runs = at(v, {"title", "runs"});
                if (runs.is_array() && !runs.empty()) applyEndpoint(it, at(runs[0], {"navigationEndpoint"}));
                if (it.playable()) {
                    const json &sr = at(v, {"subtitle", "runs"});
                    if (sr.is_array())
                        for (const json &r : sr)
                            if (pageType(at(r, {"navigationEndpoint", "browseEndpoint"})) == ItemType::Artist) { it.artist = r.value("text", ""); break; }
                }
                s.items.push_back(it);
                for (const json &c : at(v, {"contents"})) addItem(s, k, c);
                page.shelves.push_back(std::move(s));
            } else if (k == "playlistPanelRenderer") {
                Shelf s; s.layout = ShelfLayout::List;
                s.title = text(at(v, {"title"}));
                for (const json &c : at(v, {"contents"})) addItem(s, k, c);
                if (page.continuation.empty()) page.continuation = continuationToken(at(v, {"continuations"}));
                if (!s.items.empty()) page.shelves.push_back(std::move(s));
            } else if (k == "chipCloudRenderer") {
                for (const json &c : at(v, {"chips"})) {
                    const json &cr = at(c, {"chipCloudChipRenderer"});
                    Chip chip;
                    chip.title = text(at(cr, {"text"}));
                    chip.selected = cr.value("isSelected", false);
                    if (const json *p = findKey(at(cr, {"navigationEndpoint"}), "params")) chip.params = p->get<std::string>();
                    if (!chip.title.empty()) page.chips.push_back(chip);
                }
            } else if (k == "musicResponsiveListItemRenderer") {
                loose.items.push_back(parseResponsive(v));
            } else if (k == "musicTwoRowItemRenderer") {
                loose.items.push_back(parseTwoRow(v));
            } else if (k == "musicMultiRowListItemRenderer") {
                loose.items.push_back(parseMultiRow(v));
            } else if (k == "playlistPanelVideoRenderer") {
                loose.items.push_back(parsePanelVideo(v));
            } else if (k == "continuationItemRenderer") {
                if (page.continuation.empty()) page.continuation = continuationToken(v);
            } else if (k == "musicResponsiveHeaderRenderer" || k == "musicDetailHeaderRenderer" ||
                       k == "musicImmersiveHeaderRenderer" || k == "musicVisualHeaderRenderer" ||
                       k == "frameworkUpdates" || k == "responseContext" || (k == "header" && depth == 0)) {
                continue;   // handled separately / irrelevant
            } else {
                walk(v, depth + 1);
            }
        }
    }
};

void parseHeader(const json &root, Page &page) {
    static const char *keys[] = {"musicResponsiveHeaderRenderer", "musicDetailHeaderRenderer",
                                 "musicImmersiveHeaderRenderer", "musicVisualHeaderRenderer"};
    for (const char *k : keys) {
        const json *h = findKey(root, k);
        if (!h) continue;
        page.title = text(at(*h, {"title"}));
        std::string sub = text(at(*h, {"straplineTextOne"}));
        std::string s1 = text(at(*h, {"subtitle"}));
        std::string s2 = text(at(*h, {"secondSubtitle"}));
        for (const std::string &s : {s1, s2}) if (!s.empty()) sub += (sub.empty() ? "" : " \xE2\x80\xA2 ") + s;
        page.subtitle = sub;
        page.thumb = thumb(*h, 544);
        if (const json *pe = findKey(*h, "watchPlaylistEndpoint")) page.playlistId = pe->value("playlistId", "");
        else if (const json *we = findKey(at(*h, {"buttons"}), "watchEndpoint")) page.playlistId = we->value("playlistId", "");
        break;
    }
}

// Discard bulky keys we never read; keeps parse memory down (matters in the sysmodule).
json parseLean(const std::string &body) {
    static const std::set<std::string> drop = {
        "trackingParams", "clickTrackingParams", "menu", "frameworkUpdates", "responseContext",
        "loggingContext", "accessibilityData", "accessibility", "thumbnailOverlays",
        "serviceEndpoint", "musicItemRendererDisplayPolicy", "loggingDirectives"};
    return json::parse(body,
        [](int, json::parse_event_t ev, json &parsed) {
            if (ev == json::parse_event_t::key && parsed.is_string())
                return drop.count(parsed.get_ref<const std::string &>()) == 0;
            return true;
        }, false);
}

Page parsePage(const std::string &body) {
    Page page;
    json root = parseLean(body);
    if (root.is_discarded()) { page.error = "invalid JSON"; return page; }
    if (const json &err = at(root, {"error"}); err.is_object()) {
        page.error = err.value("message", "API error");
        return page;
    }
    parseHeader(root, page);
    Walker w{page, {}};
    w.walk(root);
    if (!w.loose.items.empty()) page.shelves.push_back(std::move(w.loose));

    // Album tracks lack per-row artwork/artist: inherit from the header.
    for (auto &s : page.shelves)
        for (auto &it : s.items) {
            if (it.thumb.empty()) it.thumb = page.thumb.empty() ? "" : resizeThumb(page.thumb, 120);
            if (it.album.empty() && it.playable() && !page.title.empty() && !page.playlistId.empty() &&
                page.playlistId.rfind("OLAK", 0) == 0) it.album = page.title;
            // Episodes on a podcast page: the show is the "artist".
            if (it.type == ItemType::Episode && it.artist.empty() && !page.title.empty()) it.artist = page.title;
        }
    return page;
}

std::string jsonStr(const std::string &s) { return json(s).dump(); }

} // namespace

// ------------------------------------------------------------------ cookies

bool Cookies::load(const char *path) {
    m_values.clear();
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    char line[8192];
    while (fgets(line, sizeof(line), f)) {
        std::string l(line);
        while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
        if (l.rfind("#HttpOnly_", 0) == 0) l = l.substr(10);
        else if (l.empty() || l[0] == '#') continue;
        std::vector<std::string> f7;
        size_t start = 0;
        for (int i = 0; i < 6; i++) {
            size_t tab = l.find('\t', start);
            if (tab == std::string::npos) break;
            f7.push_back(l.substr(start, tab - start));
            start = tab + 1;
        }
        if (f7.size() != 6) continue;
        f7.push_back(l.substr(start));
        const std::string &domain = f7[0];
        if (domain.find("youtube.com") == std::string::npos && domain.find("google.com") == std::string::npos) continue;
        if (domain.find("youtube.com") == std::string::npos && m_values.count(f7[5])) continue;
        // youtube.com cookies win over google.com ones of the same name.
        if (domain.find("youtube.com") != std::string::npos || !m_values.count(f7[5]))
            m_values[f7[5]] = f7[6];
    }
    fclose(f);
    return !m_values.empty();
}

std::string Cookies::header() const {
    std::string out;
    for (auto &kv : m_values) {
        if (!out.empty()) out += "; ";
        out += kv.first + "=" + kv.second;
    }
    return out;
}

std::string Cookies::get(const std::string &name) const {
    auto it = m_values.find(name);
    return it == m_values.end() ? "" : it->second;
}

// ------------------------------------------------------------------ client

bool InnerTube::loadCookies(const char *path) {
    m_cookies = Cookies{};
    bool ok = m_cookies.load(path);
    return ok;   // YouTube sign-in is cookie-only
}

bool InnerTube::loggedIn() const {
    return !m_cookies.get("SAPISID").empty() || !m_cookies.get("__Secure-3PAPISID").empty();
}

static std::string sapisidHash(const std::string &sid, long ts) {
    std::string in = std::to_string(ts) + " " + sid + " " + kOrigin;
    unsigned char out[20];
    mbedtls_sha1_ret((const unsigned char *)in.data(), in.size(), out);
    char hex[41];
    for (int i = 0; i < 20; i++) snprintf(hex + i * 2, 3, "%02x", out[i]);
    return std::to_string(ts) + "_" + std::string(hex, 40);
}

std::string InnerTube::authHeader() const {
    std::string sid = m_cookies.get("SAPISID");
    if (sid.empty()) sid = m_cookies.get("__Secure-3PAPISID");
    if (sid.empty()) return "";
    long ts = (long)time(nullptr);
    std::string h = "Authorization: SAPISIDHASH " + sapisidHash(sid, ts);
    std::string s1 = m_cookies.get("__Secure-1PAPISID");
    std::string s3 = m_cookies.get("__Secure-3PAPISID");
    if (!s1.empty()) h += " SAPISID1PHASH " + sapisidHash(s1, ts);
    if (!s3.empty()) h += " SAPISID3PHASH " + sapisidHash(s3, ts);
    return h;
}

std::string InnerTube::contextJson() const {
    json ctx = {
        {"client", {
            {"clientName", "WEB_REMIX"},
            {"clientVersion", kClientVersion},
            {"hl", m_hl},
            {"gl", m_gl},
            {"platform", "DESKTOP"},
            {"userAgent", http::kDesktopUA},
        }},
        {"user", json::object()},
    };
    return ctx.dump();
}

bool InnerTube::post(const std::string &endpoint, const std::string &body, std::string &out, std::string &err) {
    http::Request req;
    req.method = "POST";
    req.url = std::string(kOrigin) + "/youtubei/v1/" + endpoint + (endpoint.find('?') == std::string::npos ? "?" : "&") + "prettyPrint=false";
    req.body = body;
    req.timeoutSec = 30;
    req.headers = {
        "Content-Type: application/json",
        "Accept: */*",
        std::string("Origin: ") + kOrigin,
        std::string("X-Origin: ") + kOrigin,
        std::string("Referer: ") + kOrigin + "/",
        "X-Goog-AuthUser: 0",
        "X-YouTube-Client-Name: 67",
        std::string("X-YouTube-Client-Version: ") + kClientVersion,
    };
    if (!m_cookies.empty()) {
        req.headers.push_back("Cookie: " + m_cookies.header());
        std::string auth = authHeader();
        if (!auth.empty()) req.headers.push_back(auth);
    }
    http::Response r = http::perform(req);
    if (!r.error.empty()) { err = r.error; return false; }
    if (r.status != 200) {
        err = "HTTP " + std::to_string(r.status);
        logf("innertube %s -> %ld: %.300s", endpoint.c_str(), r.status, r.body.c_str());
        return false;
    }
    out = std::move(r.body);
    return true;
}

std::string InnerTube::accountName(std::string *photoUrl) {
    std::string body = "{\"context\":" + contextJson() + "}";
    std::string out, err;
    if (!post("account/account_menu", body, out, err)) return "";
    json j = parseLean(out);
    if (j.is_discarded()) return "";
    const json *h = findKey(j, "activeAccountHeaderRenderer");
    if (!h) return "";
    if (photoUrl) *photoUrl = thumb(at(*h, {"accountPhoto"}), 88);
    return text(at(*h, {"accountName"}));
}

Page InnerTube::browse(const std::string &browseId, const std::string &params) {
    std::string body = "{\"context\":" + contextJson() + ",\"browseId\":" + jsonStr(browseId);
    if (!params.empty()) body += ",\"params\":" + jsonStr(params);
    body += "}";
    std::string out, err;
    if (!post("browse", body, out, err)) { Page p; p.error = err; return p; }
    Page p = parsePage(out);
    if (p.playlistId.empty() && browseId.rfind("VL", 0) == 0) p.playlistId = browseId.substr(2);
    return p;
}

Page InnerTube::home(const std::string &chipParams) { return browse("FEmusic_home", chipParams); }

Page InnerTube::continuation(const std::string &token) {
    std::string body = "{\"context\":" + contextJson() + ",\"continuation\":" + jsonStr(token) + "}";
    std::string out, err;
    if (!post("browse", body, out, err)) { Page p; p.error = err; return p; }
    return parsePage(out);
}

Page InnerTube::search(const std::string &query, const std::string &filterParams) {
    std::string body = "{\"context\":" + contextJson() + ",\"query\":" + jsonStr(query);
    if (!filterParams.empty()) body += ",\"params\":" + jsonStr(filterParams);
    body += "}";
    std::string out, err;
    if (!post("search", body, out, err)) { Page p; p.error = err; return p; }
    return parsePage(out);
}

std::vector<Item> InnerTube::watchPlaylist(const std::string &videoId, const std::string &playlistId,
                                           const std::string &params, std::string *errOut) {
    json b;
    b["enablePersistentPlaylistPanel"] = true;
    b["isAudioOnly"] = true;
    b["tunerSettingValue"] = "AUTOMIX_SETTING_NORMAL";
    if (!videoId.empty()) b["videoId"] = videoId;
    std::string pl = playlistId;
    if (pl.empty() && !videoId.empty()) { pl = "RDAMVM" + videoId; if (params.empty()) b["params"] = "wAEB"; }
    if (pl.rfind("VL", 0) == 0) pl = pl.substr(2);
    if (!pl.empty()) b["playlistId"] = pl;
    if (!params.empty()) b["params"] = params;
    std::string body = b.dump();
    body.insert(1, "\"context\":" + contextJson() + ",");

    std::string out, err;
    std::vector<Item> items;
    if (!post("next", body, out, err)) { if (errOut) *errOut = err; return items; }
    Page p = parsePage(out);
    out.clear();
    std::set<std::string> seen;
    for (auto &s : p.shelves)
        for (auto &it : s.items)
            if (it.playable() && seen.insert(it.videoId).second) items.push_back(std::move(it));
    if (items.empty() && errOut) *errOut = p.error.empty() ? "empty queue" : p.error;
    return items;
}

bool InnerTube::rate(const std::string &videoId, bool like) {
    std::string body = "{\"context\":" + contextJson() + ",\"target\":{\"videoId\":" + jsonStr(videoId) + "}}";
    std::string out, err;
    return post(like ? "like/like" : "like/removelike", body, out, err);
}

std::string InnerTube::lyrics(const std::string &videoId, std::string *source) {
    std::string out, err;
    std::string body = "{\"context\":" + contextJson() + ",\"videoId\":" + jsonStr(videoId) + ",\"isAudioOnly\":true}";
    if (!post("next", body, out, err)) return "";
    json j = parseLean(out);
    out.clear();
    const json *tabs = findKey(j, "tabs");
    std::string browseId;
    if (tabs && tabs->is_array())
        for (const json &t : *tabs) {
            std::string id = at(t, {"tabRenderer", "endpoint", "browseEndpoint", "browseId"}).is_string()
                                 ? at(t, {"tabRenderer", "endpoint", "browseEndpoint", "browseId"}).get<std::string>() : "";
            if (id.rfind("MPLYt", 0) == 0) { browseId = id; break; }
        }
    if (browseId.empty()) return "";
    body = "{\"context\":" + contextJson() + ",\"browseId\":" + jsonStr(browseId) + "}";
    if (!post("browse", body, out, err)) return "";
    j = parseLean(out);
    const json *shelf = findKey(j, "musicDescriptionShelfRenderer");
    if (!shelf) return "";
    if (source) *source = text(at(*shelf, {"footer"}));
    return text(at(*shelf, {"description"}));
}

} // namespace ytm
