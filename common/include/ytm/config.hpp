// Shared configuration (read by the app and by the sysmodule).
#pragma once
#include <map>
#include <string>
#include "ipc.h"

namespace ytm {

constexpr const char *kConfigDir   = "sdmc:/config/nxmusic";
constexpr const char *kConfigFile  = "sdmc:/config/nxmusic/config.json";
constexpr const char *kCookieFile  = "sdmc:/config/nxmusic/cookies.txt";
constexpr const char *kCaBundle    = "sdmc:/config/nxmusic/cacert.pem";
constexpr const char *kLogFile     = "sdmc:/config/nxmusic/log.txt";
constexpr const char *kDownloadDir = "sdmc:/switch/nxmusic/downloads";
constexpr const char *kMusicDir    = "sdmc:/music";
constexpr const char *kOverlayLibFile = "sdmc:/config/nxmusic/overlay_playlists.txt";
constexpr const char *kBackgroundDir = "sdmc:/config/nxmusic/backgrounds";

struct Config {
    // UI
    std::string language = "en";       // en (default), tr, de, es, or "auto" = console language
    std::string theme    = "dark";     // dark, light, oled
    std::string accent   = "red";      // red (default), green, blue, purple, orange, pink, cyan
    std::string themePreset;           // name of the last applied theme preset
    std::string background;            // file name in kBackgroundDir, empty = none
    int         backgroundDim = 50;    // 0..90 %, darkening over the background
    int         backgroundBlur = 0;    // 0 (off) .. 5
    // Full-screen player visualizer: mode id and per-mode settings ("mode.key" -> value).
    bool        notifyTrack = true;     // Ultrahand "Now Playing" toast
    bool        headphonePause = true;  // pause when headphones are unplugged
    int         lyricOffsetMs = 0;      // shift synced lyrics (+ = later)
    std::string homeSource = "youtube";   // home feed: youtube | spotify
    std::string vizMode = "color";
    std::map<std::string, int> viz;
    int         uiScale = 100;
    bool        animations = true;     // page transition animations         // 80..130 %
    // Content
    std::string hl = "en";
    std::string gl = "US";
    // Playback
    float       volume   = 1.0f;
    float       speed    = 1.0f;       // playback speed 0.5..2.0 (pitch kept)
    int         crossfadeSec = 0;
    std::string effect = "off";       // sound effect id (ytm/effects.hpp)
    int         effectAmount = 100;    // 0..100 % wet
    int         pitchSemitones = 3;    // "pitch" effect: -12..+12
    bool        normalize = true;      // even out loudness between songs (YouTube loudness data)
    bool        hideExplicit = false;  // parental mode: hide songs marked explicit
    std::string parentPin;             // optional 4-digit PIN needed to turn parental mode off
    bool        smartShuffle = true;   // shuffle without the same artist twice in a row      // 0 = off, 1..12 s overlap between songs
    bool        highQuality = true;    // opus ~160k vs ~64k
    bool        downloadHighQuality = true;   // quality of offline downloads
    int         downloadCoverSize = 544;      // cover art size saved with downloads (px)
    YtmEqConfig eq{};
    std::string eqPreset = "flat";
    // Spotify (playlists only; songs are played from YouTube Music)
    std::string spotifyClientId;       // from developer.spotify.com/dashboard
    // Misc
    bool        autoRadio = true;      // continue with radio when queue ends
    bool        setupDone = false;     // first-run wizard finished
    bool        autoUpdateCheck = true;   // look for a new release when the app starts
    std::string updateChannel = "stable";   // "stable" or "nightly" (pre-releases too)
    std::string updateRepo = "emirluau/NXMusic";   // GitHub "owner/repo" checked for updates

    bool load(const char *path = kConfigFile);
    bool save(const char *path = kConfigFile) const;
};

void ensureDirs();
void logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

} // namespace ytm
