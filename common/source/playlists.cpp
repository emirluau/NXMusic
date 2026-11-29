#include "ytm/playlists.hpp"
#include "json.hpp"
#include <cstdio>
#include <ctime>
#include <dirent.h>
#include <sys/stat.h>
#include <algorithm>

using json = nlohmann::json;

namespace ytm {
namespace {

std::string pathFor(const std::string &id) { return std::string(kPlaylistDir) + "/" + id + ".json"; }

bool readAll(const std::string &p, std::string &out) {
    FILE *f = fopen(p.c_str(), "rb");
    if (!f) return false;
    char b[8192]; size_t n;
    out.clear();
    while ((n = fread(b, 1, sizeof(b), f)) > 0) out.append(b, n);
    fclose(f);
    return true;
}

json itemToJson(const Item &i) {
    json j;
    j["title"] = i.title;
    if (!i.artist.empty()) j["artist"] = i.artist;
    else if (!i.subtitle.empty()) j["artist"] = i.subtitle;
    if (!i.album.empty()) j["album"] = i.album;
    if (!i.thumb.empty()) j["thumb"] = i.thumb;
    if (i.explicit_) j["explicit"] = true;
    if (!i.videoId.empty()) j["videoId"] = i.videoId;
    if (!i.localPath.empty()) j["path"] = i.localPath;
    if (!i.spotifyId.empty()) j["spotifyId"] = i.spotifyId;
    if (i.durationMs) j["duration"] = i.durationMs;
    return j;
}

Item itemFromJson(const json &j) {
    Item i;
    i.type = ItemType::Song;
    i.title = j.value("title", "");
    i.artist = j.value("artist", "");
    i.subtitle = i.artist;
    i.album = j.value("album", "");
    i.thumb = j.value("thumb", "");
    i.explicit_ = j.value("explicit", false);
    i.videoId = j.value("videoId", "");
    i.localPath = j.value("path", "");
    i.spotifyId = j.value("spotifyId", "");
    i.durationMs = j.value("duration", 0u);
    return i;
}

} // namespace

std::vector<LocalPlaylist> listLocalPlaylists(bool includeSpotify) {
    std::vector<LocalPlaylist> out;
    DIR *d = opendir(kPlaylistDir);
    if (!d) return out;
    while (struct dirent *e = readdir(d)) {
        std::string n = e->d_name;
        if (n.size() < 6 || n.substr(n.size() - 5) != ".json") continue;
        std::string id = n.substr(0, n.size() - 5);
        if (!includeSpotify && id.rfind("sp_", 0) == 0) continue;
        std::string body;
        if (!readAll(pathFor(id), body)) continue;
        json j = json::parse(body, nullptr, false);
        if (!j.is_object()) continue;
        LocalPlaylist pl;
        pl.id = id;
        pl.name = j.value("name", id);
        out.push_back(std::move(pl));
    }
    closedir(d);
    std::sort(out.begin(), out.end(), [](const LocalPlaylist &a, const LocalPlaylist &b) { return a.name < b.name; });
    return out;
}

bool loadLocalPlaylist(const std::string &id, LocalPlaylist &out) {
    std::string body;
    if (!readAll(pathFor(id), body)) return false;
    json j = json::parse(body, nullptr, false);
    if (!j.is_object()) return false;
    out.id = id;
    out.name = j.value("name", id);
    out.description = j.value("description", "");
    out.cover = j.value("cover", "");
    out.items.clear();
    if (j.contains("tracks") && j["tracks"].is_array())
        for (auto &t : j["tracks"]) if (t.is_object()) out.items.push_back(itemFromJson(t));
    return true;
}

bool saveLocalPlaylist(const LocalPlaylist &pl) {
    mkdir("sdmc:/config", 0777);
    mkdir("sdmc:/config/nxmusic", 0777);
    mkdir(kPlaylistDir, 0777);
    json j;
    j["name"] = pl.name;
    if (!pl.description.empty()) j["description"] = pl.description;
    if (!pl.cover.empty()) j["cover"] = pl.cover;
    j["tracks"] = json::array();
    for (auto &i : pl.items) j["tracks"].push_back(itemToJson(i));
    std::string body = j.dump();
    std::string tmp = pathFor(pl.id) + ".tmp";
    FILE *f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(body.data(), 1, body.size(), f) == body.size();
    fclose(f);
    if (!ok) { remove(tmp.c_str()); return false; }
    remove(pathFor(pl.id).c_str());
    return rename(tmp.c_str(), pathFor(pl.id).c_str()) == 0;
}

bool deleteLocalPlaylist(const std::string &id) { return remove(pathFor(id).c_str()) == 0; }

std::string createLocalPlaylist(const std::string &name) {
    LocalPlaylist pl;
    char b[32];
    snprintf(b, sizeof(b), "pl%lx", (unsigned long)time(nullptr));
    pl.id = b;
    struct stat st;
    for (int k = 2; stat(pathFor(pl.id).c_str(), &st) == 0; k++) pl.id = std::string(b) + "_" + std::to_string(k);
    pl.name = name;
    return saveLocalPlaylist(pl) ? pl.id : "";
}

bool addToLocalPlaylist(const std::string &id, const Item &item) {
    LocalPlaylist pl;
    if (!loadLocalPlaylist(id, pl)) return false;
    pl.items.push_back(item);
    return saveLocalPlaylist(pl);
}

bool removeFromLocalPlaylist(const std::string &id, int index) {
    LocalPlaylist pl;
    if (!loadLocalPlaylist(id, pl) || index < 0 || index >= (int)pl.items.size()) return false;
    pl.items.erase(pl.items.begin() + index);
    return saveLocalPlaylist(pl);
}

} // namespace ytm
