// YouTube Music InnerTube (WEB_REMIX) client.
// Authentication: browser cookies (Netscape cookies.txt) + SAPISIDHASH, or a
// (YouTube sign-in uses browser cookies only.)
#pragma once
#include <string>
#include <vector>
#include <map>
#include <cstdint>
#include "ipc.h"

namespace ytm {

enum class ItemType { Song, Video, Album, Playlist, Artist, Radio, Podcast, Episode, Unknown };

struct Item {
    ItemType    type = ItemType::Unknown;
    std::string title;
    std::string subtitle;
    std::string artist;
    std::string album;
    std::string thumb;
    std::string videoId;
    std::string playlistId;
    std::string browseId;
    std::string params;
    std::string localPath;      // set for downloaded / SD card files
    std::string spotifyId;      // Spotify track: needs matching to a videoId before playback
    uint32_t    durationMs = 0;
    bool        explicit_ = false;   // "E" badge (parental mode hides these)

    bool playable() const { return !videoId.empty() || !localPath.empty() || !spotifyId.empty(); }
    bool needsMatch() const { return videoId.empty() && localPath.empty() && !spotifyId.empty(); }
    YtmTrack toTrack() const;
};

enum class ShelfLayout { Carousel, List, Grid };

struct Shelf {
    std::string title;
    ShelfLayout layout = ShelfLayout::List;
    std::vector<Item> items;
    std::string moreBrowseId, moreParams;
};

struct Chip { std::string title, params; bool selected = false; };

struct Page {
    std::string title, subtitle, thumb;
    std::string playlistId;       // for "play all" / shuffle
    std::vector<Shelf> shelves;
    std::vector<Chip>  chips;
    std::string continuation;
    std::string error;
    bool ok() const { return error.empty(); }
    size_t trackCount() const;
};

class Cookies {
public:
    bool load(const char *path);
    bool empty() const { return m_values.empty(); }
    std::string header() const;
    std::string get(const std::string &name) const;
private:
    std::map<std::string, std::string> m_values;
};

class InnerTube {
public:
    void setLocale(const std::string &hl, const std::string &gl) { m_hl = hl; m_gl = gl; }
    bool loadCookies(const char *path);
    bool loggedIn() const;

    std::string accountName(std::string *photoUrl = nullptr);

    Page home(const std::string &chipParams = "");
    Page browse(const std::string &browseId, const std::string &params = "");
    Page continuation(const std::string &token);
    Page search(const std::string &query, const std::string &filterParams = "");

    // Radio / watch queue ("Up next"). Pass videoId for a song radio, or a
    // playlistId (RDCLAK..., RDAMPL..., OLAK..., PL...) to play a playlist.
    std::vector<Item> watchPlaylist(const std::string &videoId, const std::string &playlistId,
                                    const std::string &params = "", std::string *err = nullptr);

    bool rate(const std::string &videoId, bool like);

    // Plain (unsynced) lyrics shown in YouTube Music, or "" if none.
    std::string lyrics(const std::string &videoId, std::string *source = nullptr);

    // Search filter params (YouTube Music "chips").
    static const char *kFilterSongs, *kFilterVideos, *kFilterAlbums, *kFilterArtists, *kFilterPlaylists,
                      *kFilterPodcasts, *kFilterEpisodes;

private:
    bool post(const std::string &endpoint, const std::string &body, std::string &out, std::string &err);
    std::string contextJson() const;
    std::string authHeader() const;

    Cookies     m_cookies;
    std::string m_hl = "en", m_gl = "US";
};

uint32_t parseDuration(const std::string &s);
std::string formatDuration(uint32_t ms);

} // namespace ytm
