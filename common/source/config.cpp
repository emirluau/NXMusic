#include <algorithm>
#include "ytm/config.hpp"
#include <cstdio>
#include <cstdarg>
#include <ctime>
#include <sys/stat.h>
#include <mutex>
#include "json.hpp"

using nlohmann::json;

namespace ytm {

void ensureDirs() {
    mkdir("sdmc:/config", 0777);
    mkdir(kConfigDir, 0777);
    mkdir("sdmc:/switch", 0777);
    mkdir("sdmc:/switch/nxmusic", 0777);
    mkdir(kDownloadDir, 0777);
    mkdir(kBackgroundDir, 0777);
}

static std::mutex g_logMutex;

void logf(const char *fmt, ...) {
    std::lock_guard<std::mutex> lk(g_logMutex);
    FILE *f = fopen(kLogFile, "a");
    if (!f) return;
    time_t t = time(nullptr);
    struct tm tmv;
    localtime_r(&t, &tmv);
    fprintf(f, "[%02d:%02d:%02d] ", tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

bool Config::load(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    std::string data;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) data.append(buf, n);
    fclose(f);

    json j = json::parse(data, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return false;

    language    = j.value("language", language);
    theme       = j.value("theme", theme);
    accent      = j.value("accent", accent);
    background  = j.value("background", background);
    backgroundDim = std::clamp(j.value("background_dim", backgroundDim), 0, 90);
    backgroundBlur = std::clamp(j.value("background_blur", backgroundBlur), 0, 5);
    homeSource = j.value("home_source", homeSource);
    notifyTrack = j.value("notify_track", notifyTrack);
    headphonePause = j.value("headphone_pause", headphonePause);
    lyricOffsetMs = j.value("lyric_offset_ms", lyricOffsetMs);
    vizMode = j.value("visualizer_mode", vizMode);
    if (j.contains("visualizer") && j["visualizer"].is_object())
        for (auto it = j["visualizer"].begin(); it != j["visualizer"].end(); ++it)
            if (it.value().is_number_integer()) viz[it.key()] = it.value().get<int>();
    uiScale     = std::clamp(j.value("ui_scale", uiScale), 80, 130);
    hl          = j.value("hl", hl);
    gl          = j.value("gl", gl);
    volume      = j.value("volume", volume);
    speed       = j.value("speed", speed);
    crossfadeSec = j.value("crossfade_s", crossfadeSec);
    normalize   = j.value("normalize", normalize);
    effect      = j.value("effect", effect);
    effectAmount = j.value("effect_amount", effectAmount);
    pitchSemitones = j.value("pitch_semitones", pitchSemitones);
    smartShuffle = j.value("smart_shuffle", smartShuffle);
    themePreset = j.value("theme_preset", themePreset);
    hideExplicit = j.value("hide_explicit", hideExplicit);
    parentPin = j.value("parent_pin", parentPin);
    updateRepo  = j.value("update_repo", updateRepo);
    updateChannel = j.value("update_channel", updateChannel);
    autoUpdateCheck = j.value("auto_update_check", autoUpdateCheck);
    if (updateRepo.empty()) updateRepo = Config().updateRepo;
    highQuality = j.value("high_quality", highQuality);
    animations  = j.value("animations", animations);
    downloadHighQuality = j.value("download_high_quality", downloadHighQuality);
    downloadCoverSize = j.value("download_cover_size", downloadCoverSize);
    eqPreset    = j.value("eq_preset", eqPreset);
    spotifyClientId = j.value("spotify_client_id", spotifyClientId);
    autoRadio   = j.value("auto_radio", autoRadio);
    setupDone   = j.value("setup_done", setupDone);

    if (j.contains("eq") && j["eq"].is_object()) {
        const json &e = j["eq"];
        eq.enabled   = e.value("enabled", false) ? 1 : 0;
        eq.preamp_db = e.value("preamp", 0.0f);
        if (e.contains("gains") && e["gains"].is_array()) {
            for (int i = 0; i < YTM_EQ_BANDS && i < (int)e["gains"].size(); i++)
                eq.gains_db[i] = e["gains"][i].get<float>();
        }
    }
    if (volume < 0.f) volume = 0.f;
    if (volume > 1.f) volume = 1.f;
    if (!(speed >= 0.5f)) speed = 0.5f;
    if (speed > 2.f) speed = 2.f;
    if (crossfadeSec < 0) crossfadeSec = 0;
    if (crossfadeSec > 12) crossfadeSec = 12;   // 100% = unity gain (old configs went to 2.0)
    return true;
}

bool Config::save(const char *path) const {
    json j;
    j["language"] = language;
    j["theme"] = theme;
    j["accent"] = accent;
    j["background"] = background;
    j["background_dim"] = backgroundDim;
    j["background_blur"] = backgroundBlur;
    j["home_source"] = homeSource;
    j["notify_track"] = notifyTrack;
    j["headphone_pause"] = headphonePause;
    j["lyric_offset_ms"] = lyricOffsetMs;
    j["visualizer_mode"] = vizMode;
    j["visualizer"] = json::object();
    for (auto &kv : viz) j["visualizer"][kv.first] = kv.second;
    j["ui_scale"] = uiScale;
    j["hl"] = hl;
    j["gl"] = gl;
    j["volume"] = volume;
    j["speed"] = speed;
    j["crossfade_s"] = crossfadeSec;
    j["normalize"] = normalize;
    j["effect"] = effect;
    j["effect_amount"] = effectAmount;
    j["pitch_semitones"] = pitchSemitones;
    j["smart_shuffle"] = smartShuffle;
    j["theme_preset"] = themePreset;
    j["hide_explicit"] = hideExplicit;
    j["parent_pin"] = parentPin;
    j["update_repo"] = updateRepo;
    j["update_channel"] = updateChannel;
    j["auto_update_check"] = autoUpdateCheck;
    j["high_quality"] = highQuality;
    j["animations"] = animations;
    j["download_high_quality"] = downloadHighQuality;
    j["download_cover_size"] = downloadCoverSize;
    j["eq_preset"] = eqPreset;
    j["spotify_client_id"] = spotifyClientId;
    j["auto_radio"] = autoRadio;
    j["setup_done"] = setupDone;
    json gains = json::array();
    for (int i = 0; i < YTM_EQ_BANDS; i++) gains.push_back(eq.gains_db[i]);
    j["eq"] = { {"enabled", eq.enabled != 0}, {"preamp", eq.preamp_db}, {"gains", gains} };

    ensureDirs();
    std::string s = j.dump(2);
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    fwrite(s.data(), 1, s.size(), f);
    fclose(f);
    return true;
}

} // namespace ytm
