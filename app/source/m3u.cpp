#include "m3u.hpp"
#include "local_tags.hpp"
#include "ytm/config.hpp"
#include <dirent.h>
#include <sys/stat.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>

namespace m3u {
namespace {

std::string safeName(const std::string &s) {
    std::string o;
    for (char c : s) o += (strchr("/\\:*?\"<>|", c) || (unsigned char)c < 32) ? '_' : c;
    while (!o.empty() && (o.back() == ' ' || o.back() == '.')) o.pop_back();
    return o.empty() ? std::string("playlist") : o;
}

std::string lowerExt(const std::string &p) {
    size_t d = p.rfind('.');
    std::string e = d == std::string::npos ? "" : p.substr(d + 1);
    for (auto &c : e) c = (char)tolower((unsigned char)c);
    return e;
}

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t')) a++;
    if (s.compare(a, 3, "\xEF\xBB\xBF") == 0) a += 3;   // UTF-8 BOM
    return s.substr(a);
}

// videoId from music.youtube.com / youtube.com watch links and youtu.be links.
std::string youtubeId(const std::string &u) {
    size_t p = u.find("v=");
    if (p != std::string::npos && u.find("youtube.com") != std::string::npos) return u.substr(p + 2, 11);
    p = u.find("youtu.be/");
    if (p != std::string::npos) return u.substr(p + 9, 11);
    return "";
}

std::string spotifyId(const std::string &u) {
    size_t p = u.find("open.spotify.com/track/");
    if (p != std::string::npos) { std::string id = u.substr(p + 23); return id.substr(0, id.find('?')); }
    if (u.rfind("spotify:track:", 0) == 0) return u.substr(14);
    return "";
}

} // namespace

std::string exportPlaylist(const ytm::LocalPlaylist &pl) {
    mkdir(ytm::kMusicDir, 0777);
    mkdir(kDir, 0777);
    std::string path = std::string(kDir) + "/" + safeName(pl.name) + ".m3u8";
    FILE *f = fopen(path.c_str(), "wb");
    if (!f) return "";
    fprintf(f, "#EXTM3U\n#PLAYLIST:%s\n", pl.name.c_str());
    for (auto &it : pl.items) {
        // YouTube link first: downloaded songs are files named by their videoId
        // without tags, so a path would lose the title and cover.
        std::string where;
        if (!it.videoId.empty()) where = "https://music.youtube.com/watch?v=" + it.videoId;
        else if (!it.localPath.empty()) where = it.localPath;
        else if (!it.spotifyId.empty()) where = "https://open.spotify.com/track/" + it.spotifyId;
        else continue;
        std::string artist = it.artist.empty() ? it.subtitle : it.artist;
        if (!it.thumb.empty() && it.thumb.rfind("http", 0) == 0) fprintf(f, "#EXTIMG:%s\n", it.thumb.c_str());
        fprintf(f, "#EXTINF:%d,%s%s%s\n%s\n", it.durationMs ? (int)(it.durationMs / 1000) : -1, artist.c_str(),
                artist.empty() ? "" : " - ", it.title.c_str(), where.c_str());
    }
    fclose(f);
    return path;
}

std::vector<std::string> findFiles() {
    std::vector<std::string> out;
    std::function<void(const std::string &, int)> scan = [&](const std::string &dir, int depth) {
        if (depth > 4 || out.size() > 200) return;
        DIR *d = opendir(dir.c_str());
        if (!d) return;
        std::vector<std::string> subs;
        while (struct dirent *e = readdir(d)) {
            std::string n = e->d_name;
            if (n == "." || n == "..") continue;
            if (e->d_type == DT_DIR) subs.push_back(dir + "/" + n);
            else if (lowerExt(n) == "m3u" || lowerExt(n) == "m3u8") out.push_back(dir + "/" + n);
        }
        closedir(d);
        for (auto &s : subs) scan(s, depth + 1);
    };
    scan(ytm::kMusicDir, 0);
    std::sort(out.begin(), out.end());
    return out;
}

bool importFile(const std::string &path, std::string &name, std::vector<ytm::Item> &items) {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return false;
    std::string dir = path.substr(0, path.rfind('/'));
    name = path.substr(path.rfind('/') + 1);
    name = name.substr(0, name.rfind('.'));
    char buf[2048];
    std::string infTitle, infArtist, infImg;
    uint32_t infMs = 0;
    while (fgets(buf, sizeof(buf), f)) {
        std::string l = trim(buf);
        if (l.empty()) continue;
        if (l.rfind("#PLAYLIST:", 0) == 0) { name = trim(l.substr(10)); continue; }
        if (l.rfind("#EXTIMG:", 0) == 0) { infImg = trim(l.substr(8)); continue; }
        if (l.rfind("#EXTINF:", 0) == 0) {
            int sec = atoi(l.c_str() + 8);
            infMs = sec > 0 ? (uint32_t)sec * 1000 : 0;
            size_t c = l.find(',');
            std::string t = c == std::string::npos ? "" : trim(l.substr(c + 1));
            size_t dash = t.find(" - ");
            if (dash != std::string::npos) { infArtist = t.substr(0, dash); infTitle = t.substr(dash + 3); }
            else { infArtist.clear(); infTitle = t; }
            continue;
        }
        if (l[0] == '#') continue;
        ytm::Item it;
        it.type = ytm::ItemType::Song;
        it.durationMs = infMs;
        std::string yt = youtubeId(l), sp = spotifyId(l);
        if (!yt.empty()) it.videoId = yt;
        else if (!sp.empty()) it.spotifyId = sp;
        else {
            std::string p = l;
            for (auto &c : p) if (c == '\\') c = '/';
            if (p.rfind("sdmc:", 0) == 0) {}
            else if (p[0] == '/') p = "sdmc:" + p;
            else if (p.size() > 2 && p[1] == ':') p = "sdmc:" + p.substr(2);   // "E:/music/..." from a PC
            else p = dir + "/" + p;
            it.localPath = p;
            it.thumb = p;   // embedded picture
            LocalTags tags;
            bool tagged = readLocalTags(p, tags) && !tags.title.empty();
            if (tagged) { it.title = tags.title; it.artist = tags.artist; it.album = tags.album; }
            // No tags: the #EXTINF title beats the file name (older exports of
            // downloads used "<videoId>.webm" paths).
            std::string fn = p.substr(p.rfind('/') + 1);
            std::string stem = fn.substr(0, fn.rfind('.'));
            if (it.title.empty() && !infTitle.empty()) it.title = infTitle;
            if (it.title.empty()) it.title = stem;
            // A download named by its videoId: play and show it as that YouTube song.
            if (!tagged && stem.size() == 11 && stem.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_") == std::string::npos) {
                it.videoId = stem;
                it.thumb = "https://i.ytimg.com/vi/" + stem + "/hqdefault.jpg";
            }
        }
        if (it.title.empty()) it.title = infTitle.empty() ? l : infTitle;
        if (!infImg.empty() && (it.thumb.empty() || it.thumb == it.localPath)) it.thumb = infImg;
        if (it.thumb.empty() && !it.videoId.empty()) it.thumb = "https://i.ytimg.com/vi/" + it.videoId + "/hqdefault.jpg";
        if (it.artist.empty()) it.artist = infArtist;
        it.subtitle = it.artist;
        items.push_back(it);
        infTitle.clear(); infArtist.clear(); infImg.clear(); infMs = 0;
    }
    fclose(f);
    return !items.empty();
}

} // namespace m3u
