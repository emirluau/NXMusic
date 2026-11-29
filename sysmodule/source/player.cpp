#include "ytm/playlists.hpp"
#include "ytm/match_cache.hpp"
#include "player.hpp"
#include "spectrum.hpp"
#include "fx.hpp"
#include "ytm/effects.hpp"
#include "ytm/resolver.hpp"
#include "ytm/innertube.hpp"
#include <sys/stat.h>
#include <algorithm>
#include <cstring>
#include <cstdlib>
#include <set>
#include <cmath>

namespace {
constexpr int    kNumBuffers   = 4;
constexpr size_t kBufferBytes  = 0x3000;                 // 3072 stereo s16 frames (64 ms)
constexpr int    kBufferFrames = kBufferBytes / 4;

bool fileExists(const std::string &p) { struct stat st; return stat(p.c_str(), &st) == 0; }

// Only turn loud songs down (as YouTube does): no boost, so nothing clips.
float loudnessGain(float db) { return db > 0 ? std::pow(10.0f, -std::min(db, 20.0f) / 20.0f) : 1.0f; }

// loudness_db saved in a download's sidecar JSON, if any.
bool sidecarLoudness(const std::string &id, float &db) {
    FILE *f = fopen((std::string(ytm::kDownloadDir) + "/" + id + ".json").c_str(), "rb");
    if (!f) return false;
    char buf[2048];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    const char *k = strstr(buf, "\"loudness_db\"");
    if (!k) return false;
    k = strchr(k, ':');
    if (!k) return false;
    db = strtof(k + 1, nullptr);
    return true;
}
}

bool Player::start() {
    m_cfg.load();
    m_volume = m_cfg.volume;
    m_eqCfg = m_cfg.eq;
    m_speed = m_cfg.speed;
    loadFavorites();
    loadSavedQueue();
    m_running = true;
    if (R_FAILED(threadCreate(&m_thread, threadEntry, this, nullptr, 0x10000, 0x2B, -2))) return false;
    if (!R_SUCCEEDED(threadStart(&m_thread))) return false;
    m_preThreadOk = R_SUCCEEDED(threadCreate(&m_preThread, preloadEntry, this, nullptr, 0x10000, 0x2C, -2)) &&
                    R_SUCCEEDED(threadStart(&m_preThread));
    return true;
}

void Player::shutdown() {
    {
        std::lock_guard<std::mutex> lk(m_mtx);
        if (m_activeSrc) m_activeSrc->abort();
        cancelPreload();
    }
    m_running = false;
    threadWaitForExit(&m_thread);
    threadClose(&m_thread);
    if (m_preThreadOk) { threadWaitForExit(&m_preThread); threadClose(&m_preThread); }
    m_preDec.reset();
}

void Player::threadEntry(void *arg) { ((Player *)arg)->run(); }
void Player::preloadEntry(void *arg) { ((Player *)arg)->preloadLoop(); }

// ------------------------------------------------------------- commands

void Player::rebuildOrder(bool keepCurrent) {
    int cur = (m_orderPos >= 0 && m_orderPos < (int)m_order.size()) ? m_order[m_orderPos] : -1;
    m_order.resize(m_queue.size());
    for (size_t i = 0; i < m_order.size(); i++) m_order[i] = (int)i;
    if (m_shuffle && m_order.size() > 1) {
        for (size_t i = m_order.size() - 1; i > 0; i--) std::swap(m_order[i], m_order[rand() % (i + 1)]);
        if (keepCurrent && cur >= 0) {
            auto it = std::find(m_order.begin(), m_order.end(), cur);
            std::iter_swap(m_order.begin(), it);
        }
        if (m_cfg.smartShuffle) spreadArtists();
    }
    if (keepCurrent && cur >= 0) {
        m_orderPos = (int)(std::find(m_order.begin(), m_order.end(), cur) - m_order.begin());
    }
}

// Smart shuffle: no two songs by the same (first) artist in a row, where possible.
void Player::spreadArtists() {
    auto key = [this](int qi) {
        std::string a = m_queue[qi].artist;
        a = a.substr(0, a.find(", "));
        a = a.substr(0, a.find(" & "));
        for (auto &c : a) c = (char)tolower((unsigned char)c);
        return a;
    };
    int n = (int)m_order.size();
    std::vector<std::string> k(n);
    for (int i = 0; i < n; i++) k[i] = key(m_order[i]);
    for (int i = 1; i < n; i++) {
        if (k[i].empty() || k[i] != k[i - 1]) continue;
        for (int j = i + 1; j < n; j++) {
            if (k[j] == k[i - 1]) continue;
            if (i + 1 < n && j != i + 1 && k[j] == k[i + 1]) continue;
            std::swap(m_order[i], m_order[j]);
            std::swap(k[i], k[j]);
            break;
        }
    }
}

void Player::requestLoad(int orderPos) {
    m_reqLoad = orderPos;
    m_reqSeek = false;
    m_wantPlay = true;
    if (m_activeSrc) m_activeSrc->abort();
    cancelPreload();
}

void Player::setQueue(const YtmTrack *tracks, u32 count, u32 startIndex) {
    std::lock_guard<std::mutex> lk(m_mtx);
    count = std::min<u32>(count, YTM_QUEUE_MAX);
    m_queue.assign(tracks, tracks + count);
    m_queueRev++;
    m_resumeIdx = -1;
    m_orderPos = -1;
    m_consecutiveErrors = 0;
    if (count == 0) { m_order.clear(); m_reqLoad = -1; m_state = YtmState_Stopped; return; }
    if (startIndex >= count) startIndex = 0;
    m_order.clear();
    m_orderPos = -1;
    rebuildOrder(false);
    if (m_shuffle) {
        auto it = std::find(m_order.begin(), m_order.end(), (int)startIndex);
        std::iter_swap(m_order.begin(), it);
        requestLoad(0);
    } else {
        requestLoad((int)startIndex);
    }
}

void Player::appendQueue(const YtmTrack *tracks, u32 count) {
    std::lock_guard<std::mutex> lk(m_mtx);
    size_t room = YTM_QUEUE_MAX - std::min<size_t>(YTM_QUEUE_MAX, m_queue.size());
    count = (u32)std::min<size_t>(count, room);
    bool wasEmpty = m_queue.empty();
    for (u32 i = 0; i < count; i++) {
        m_queue.push_back(tracks[i]);
        m_order.push_back((int)m_queue.size() - 1);
    }
    m_queueRev++;
    if (wasEmpty && count > 0) requestLoad(0);
}

void Player::clearQueue() {
    std::lock_guard<std::mutex> lk(m_mtx);
    m_queue.clear();
    m_order.clear();
    m_orderPos = -1;
    m_reqLoad = -2;           // unload
    m_queueRev++;
    m_resumeIdx = -1;
    cancelPreload();
    if (m_activeSrc) m_activeSrc->abort();
}

u32 Player::getQueue(u32 offset, YtmTrack *out, u32 max) {
    std::lock_guard<std::mutex> lk(m_mtx);
    u32 n = 0;
    for (u32 i = offset; i < m_queue.size() && n < max; i++) out[n++] = m_queue[i];
    return n;
}

void Player::play() {
    std::lock_guard<std::mutex> lk(m_mtx);
    m_wantPlay = true;
    if (m_state == YtmState_Paused) m_state = YtmState_Playing;
    else if ((m_state == YtmState_Stopped || m_state == YtmState_Error) && !m_queue.empty())
        requestLoad(m_orderPos >= 0 ? m_orderPos : 0);
}

void Player::pause() {
    std::lock_guard<std::mutex> lk(m_mtx);
    m_wantPlay = false;
    if (m_state == YtmState_Playing) m_state = YtmState_Paused;
}

void Player::togglePause() {
    u32 s = m_state;
    if (s == YtmState_Playing || (s == YtmState_Loading && m_wantPlay)) pause();
    else play();
}

void Player::stop() {
    std::lock_guard<std::mutex> lk(m_mtx);
    m_reqLoad = -2;
    if (m_activeSrc) m_activeSrc->abort();
    cancelPreload();
}

void Player::next() {
    std::lock_guard<std::mutex> lk(m_mtx);
    if (m_order.empty()) return;
    int pos = m_orderPos + 1;
    if (pos >= (int)m_order.size()) {
        if (m_repeat == YtmRepeat_All) pos = 0;
        else if (m_cfg.autoRadio && m_orderPos >= 0 && m_queue[m_order[m_orderPos]].source == YtmSource_Stream) {
            m_needRadio = true;   // audio thread fetches and continues
            return;
        } else return;
    }
    requestLoad(pos);
}

void Player::prev() {
    std::lock_guard<std::mutex> lk(m_mtx);
    if (m_order.empty()) return;
    u64 posMs = m_baseMs + m_playedFrames / 48;
    if (posMs > 3000 || m_orderPos <= 0) {
        m_reqSeek = true; m_seekMs = 0;
        if (m_orderPos < 0) requestLoad(0);
        return;
    }
    requestLoad(m_orderPos - 1);
}

void Player::seek(u32 ms) {
    std::lock_guard<std::mutex> lk(m_mtx);
    m_reqSeek = true;
    m_seekMs = ms;
}

void Player::jumpTo(u32 index) {
    std::lock_guard<std::mutex> lk(m_mtx);
    if (index >= m_queue.size()) return;
    auto it = std::find(m_order.begin(), m_order.end(), (int)index);
    if (it != m_order.end()) requestLoad((int)(it - m_order.begin()));
}

bool Player::editQueue(u32 op, u32 from, u32 to) {
    std::lock_guard<std::mutex> lk(m_mtx);
    int n = (int)m_queue.size();
    if ((int)from >= n || (op == 1 && (int)to >= n) || op > 1) return false;
    int cur = (m_orderPos >= 0 && m_orderPos < (int)m_order.size()) ? m_order[m_orderPos] : -1;
    if (op == 0 && (int)from == cur) return false;     // skip instead of removing the song that plays
    if (op == 1 && from == to) return true;
    // map[old queue index] = new index (-1 = removed)
    std::vector<int> map(n);
    std::vector<YtmTrack> q;
    if (op == 0) {
        for (int i = 0; i < n; i++) map[i] = i == (int)from ? -1 : (i < (int)from ? i : i - 1);
        q = m_queue; q.erase(q.begin() + from);
    } else {
        std::vector<int> idx(n);
        for (int i = 0; i < n; i++) idx[i] = i;
        int v = idx[from]; idx.erase(idx.begin() + from); idx.insert(idx.begin() + to, v);
        q.resize(n);
        for (int i = 0; i < n; i++) { map[idx[i]] = i; q[i] = m_queue[idx[i]]; }
    }
    int reqIdx = (m_reqLoad >= 0 && m_reqLoad < (int)m_order.size()) ? m_order[m_reqLoad] : -1;
    m_queue.swap(q);
    std::vector<int> ord;
    if (m_shuffle) { for (int o : m_order) if (map[o] >= 0) ord.push_back(map[o]); }
    else for (int i = 0; i < (int)m_queue.size(); i++) ord.push_back(i);
    m_order.swap(ord);
    auto posOf = [&](int qi) { auto it = std::find(m_order.begin(), m_order.end(), qi); return it == m_order.end() ? -1 : (int)(it - m_order.begin()); };
    if (cur >= 0) m_orderPos = posOf(map[cur]);
    if (reqIdx >= 0) m_reqLoad = map[reqIdx] >= 0 ? posOf(map[reqIdx]) : m_orderPos;
    if (m_resumeIdx >= 0) m_resumeIdx = map[m_resumeIdx];
    m_queueRev++;
    cancelPreload();
    return true;
}

void Player::persistAudioSettings() {
    ytm::Config c;
    c.load();
    c.volume = m_volume;
    c.eq = m_eqCfg;
    c.speed = m_speed;
    c.save();
}

void Player::setVolume(float v) {
    {
        std::lock_guard<std::mutex> lk(m_mtx);
        m_volume = std::clamp(v, 0.0f, 1.0f);
    }
    persistAudioSettings();
}

void Player::setEq(const YtmEqConfig &eq) {
    {
        std::lock_guard<std::mutex> lk(m_mtx);
        m_eqCfg = eq;
        m_eqDirty = true;
    }
    persistAudioSettings();
}

YtmSpectrum Player::getSpectrum() {
    YtmSpectrum s;
    { std::lock_guard<std::mutex> lk(m_specMtx); s = m_spectrum; }
    if (m_state != YtmState_Playing) { memset(s.bands, 0, sizeof(s.bands)); s.level = 0; }
    return s;
}

YtmEqConfig Player::getEq() {
    std::lock_guard<std::mutex> lk(m_mtx);
    return m_eqCfg;
}

void Player::setShuffle(bool on) {
    std::lock_guard<std::mutex> lk(m_mtx);
    if (m_shuffle == on) return;
    m_shuffle = on;
    rebuildOrder(true);
    cancelPreload();
    m_queueRev++;
}

void Player::setRepeat(u32 mode) {
    std::lock_guard<std::mutex> lk(m_mtx);
    m_repeat = std::min<u32>(mode, YtmRepeat_One);
    cancelPreload();
}

void Player::reloadConfig() {
    std::lock_guard<std::mutex> lk(m_mtx);
    m_cfg.load();
    m_volume = m_cfg.volume;
    m_eqCfg = m_cfg.eq;
    m_speed = m_cfg.speed;
    m_eqDirty = true;
    loadFavorites();   // the app may have edited the Favorites playlist
    if (!m_cfg.crossfadeSec) cancelPreload();
}

void Player::getStatus(YtmStatus &s) {
    std::lock_guard<std::mutex> lk(m_mtx);
    memset(&s, 0, sizeof(s));
    s.ipc_version = YTM_IPC_VERSION;
    s.state = m_state;
    s.duration_ms = m_durationMs;
    u64 pos = m_baseMs + m_playedFrames / 48;
    s.position_ms = (u32)(m_durationMs ? std::min<u64>(pos, m_durationMs) : pos);
    s.volume = m_volume;
    s.shuffle = m_shuffle;
    s.repeat = m_repeat;
    s.queue_length = (u32)m_queue.size();
    s.queue_revision = m_queueRev;
    s.queue_index = (m_orderPos >= 0 && m_orderPos < (int)m_order.size()) ? m_order[m_orderPos] : -1;
    if (s.queue_index >= 0) s.track = m_queue[s.queue_index];
    s.speed = m_speed;
    s.effect = (u32)ytm::effectIndex(m_cfg.effect);
    s.liked = s.queue_index >= 0 && m_liked.count(likeKey(s.track)) ? 1 : 0;
    s.buffered_pct = m_activeSrc ? (u32)m_activeSrc->bufferedPct() : 100;
    strncpy(s.error, m_error.c_str(), sizeof(s.error) - 1);
    if (m_sleepAt) {
        u64 now = armTicksToNs(armGetSystemTick()) / 1'000'000'000ULL;
        s.sleep_left_s = m_sleepAt > now ? (u32)(m_sleepAt - now) : 0;
    }
}

void Player::setSpeed(float v) {
    {
        std::lock_guard<std::mutex> lk(m_mtx);
        m_speed = std::clamp(v, 0.5f, 2.0f);
    }
    persistAudioSettings();
}

void Player::setEffect(u32 index) {
    std::string id = ytm::kEffects[index < (u32)ytm::kEffectCount ? index : 0];
    {
        std::lock_guard<std::mutex> lk(m_mtx);
        m_cfg.effect = id;
    }
    ytm::Config c;
    c.load();
    c.effect = id;
    c.save();
}

// ------------------------------------------------------------- crossfade

int Player::nextOrderPos() {
    if (m_repeat == YtmRepeat_One || m_orderPos < 0) return -1;
    int pos = m_orderPos + 1;
    if (pos < (int)m_order.size()) return pos;
    return m_repeat == YtmRepeat_All && !m_order.empty() ? 0 : -1;
}

void Player::cancelPreload() {
    m_preWantPos = m_preWantIdx = -1;
    m_preTriedPos = m_preTriedIdx = -1;
    m_preReadyPos = m_preReadyIdx = -1;
    if (m_preSrc) m_preSrc->abort();
    if (m_preDec) { m_preSrc = nullptr; m_preDec.reset(); }
}

void Player::preloadLoop() {
    while (m_running) {
        int pos = -1, idx = -1;
        YtmTrack t{};
        {
            std::lock_guard<std::mutex> lk(m_mtx);
            if (m_preWantPos >= 0 && !(m_preTriedPos == m_preWantPos && m_preTriedIdx == m_preWantIdx) &&
                m_preWantIdx >= 0 && m_preWantIdx < (int)m_queue.size()) {
                pos = m_preTriedPos = m_preWantPos;
                idx = m_preTriedIdx = m_preWantIdx;
                t = m_queue[idx];
                if (m_preDec) { m_preSrc = nullptr; m_preDec.reset(); }
                m_preReadyPos = m_preReadyIdx = -1;
            }
        }
        if (pos < 0) {
            // Idle: send queued YouTube Music likes (network, off the audio thread).
            std::pair<std::string, bool> r;
            bool have = false;
            {
                std::lock_guard<std::mutex> lk(m_mtx);
                if (!m_rateQueue.empty()) { r = m_rateQueue.front(); m_rateQueue.erase(m_rateQueue.begin()); have = true; }
            }
            saveStateIfNeeded();
            if (have) {
                ytm::InnerTube yt;
                if (yt.loadCookies(ytm::kCookieFile) && yt.loggedIn())
                    ytm::logf("youtube %s %s: %s", r.second ? "like" : "unlike", r.first.c_str(), yt.rate(r.first, r.second) ? "ok" : "failed");
                continue;
            }
            svcSleepThread(100'000'000ULL);
            continue;
        }
        std::unique_ptr<Decoder> d;
        std::string err;
        bool ok = openTrack(t, d, err, true);
        std::unique_ptr<Decoder> drop;
        {
            std::lock_guard<std::mutex> lk(m_mtx);
            if (ok && m_preWantPos == pos && m_preWantIdx == idx) {
                m_preDec = std::move(d);
                m_preReadyPos = pos;
                m_preReadyIdx = idx;
                ytm::logf("crossfade: next song ready");
            } else {
                m_preSrc = nullptr;
                drop = std::move(d);
                if (!ok) ytm::logf("crossfade: preload failed: %s", err.c_str());
            }
        }
    }
}

// ------------------------------------------------------------- saved state

namespace {
constexpr const char *kQueueFile = "sdmc:/config/nxmusic/queue.bin";
constexpr const char *kLongPosFile = "sdmc:/config/nxmusic/positions.txt";
constexpr u32 kQueueMagic = 0x3151584E;   // "NXQ1"
constexpr u32 kLongTrackMs = 20 * 60 * 1000;   // remember where you were in tracks this long
struct QueueHeader { u32 magic, count; s32 orderPos; u32 posMs, shuffle, repeat; };
}

void Player::loadSavedQueue() {
    if (FILE *f = fopen(kLongPosFile, "rb")) {
        char line[96];
        while (fgets(line, sizeof(line), f)) {
            char id[32]; unsigned ms;
            if (sscanf(line, "%31s %u", id, &ms) == 2) m_longPos[id] = ms;
        }
        fclose(f);
    }
    FILE *f = fopen(kQueueFile, "rb");
    if (!f) return;
    QueueHeader h{};
    bool ok = fread(&h, sizeof(h), 1, f) == 1 && h.magic == kQueueMagic && h.count > 0 && h.count <= YTM_QUEUE_MAX;
    std::vector<YtmTrack> q;
    std::vector<int> order;
    if (ok) {
        q.resize(h.count);
        order.resize(h.count);
        ok = fread(q.data(), sizeof(YtmTrack), h.count, f) == h.count && fread(order.data(), sizeof(int), h.count, f) == h.count;
    }
    fclose(f);
    if (!ok) return;
    for (int o : order) if (o < 0 || o >= (int)h.count) return;
    std::lock_guard<std::mutex> lk(m_mtx);
    m_queue = std::move(q);
    m_order = std::move(order);
    m_orderPos = (h.orderPos >= 0 && h.orderPos < (int)h.count) ? h.orderPos : 0;
    m_shuffle = h.shuffle != 0;
    m_repeat = std::min<u32>(h.repeat, YtmRepeat_One);
    m_queueRev++;
    m_state = YtmState_Stopped;           // shown as paused; Play continues from here
    m_resumeIdx = m_order[m_orderPos];
    m_resumeMs = h.posMs;
    m_baseMs = h.posMs;
    m_durationMs = m_queue[m_resumeIdx].duration_ms;
    ytm::logf("restored queue: %u songs, at %u:%02u", h.count, h.posMs / 60000, h.posMs / 1000 % 60);
}

void Player::saveStateIfNeeded() {
    std::vector<YtmTrack> q;
    std::vector<int> order;
    QueueHeader h{kQueueMagic, 0, -1, 0, 0, 0};
    std::string longOut;
    bool saveQueue = false, saveLong = false;
    {
        std::lock_guard<std::mutex> lk(m_mtx);
        u64 now = armTicksToNs(armGetSystemTick()) / 1'000'000ULL;
        u32 st = m_state;
        bool playing = st == YtmState_Playing;
        u32 pos = (u32)(m_baseMs + m_playedFrames / 48);
        if (m_resumeIdx >= 0) pos = m_resumeMs;   // not loaded yet: keep the restored position
        // Long tracks (podcast episodes): remember the position per video.
        int qi = (m_orderPos >= 0 && m_orderPos < (int)m_order.size()) ? m_order[m_orderPos] : -1;
        if (qi >= 0 && m_queue[qi].id[0] && m_durationMs >= kLongTrackMs && m_resumeIdx < 0 && (playing || st == YtmState_Paused)) {
            std::string id = m_queue[qi].id;
            if (pos + 30000 >= m_durationMs) { if (m_longPos.erase(id)) m_longPosDirty = true; }   // finished
            else if (pos > 5000) {
                u32 &slot = m_longPos[id];
                if (slot / 5000 != pos / 5000) { slot = pos; m_longPosDirty = true; }
            }
        }
        bool changed = m_queueRev != m_savedRev || m_orderPos != m_savedPos || st != m_savedState;
        if (changed || (playing && now - m_savedAt > 15000)) {
            m_savedRev = m_queueRev; m_savedPos = m_orderPos; m_savedState = st; m_savedAt = now;
            saveQueue = true;
            q = m_queue;
            order = m_order;
            h.count = (u32)q.size();
            h.orderPos = m_orderPos;
            h.posMs = pos;
            h.shuffle = m_shuffle;
            h.repeat = m_repeat;
        }
        if (m_longPosDirty && (saveQueue || !playing)) {
            m_longPosDirty = false;
            saveLong = true;
            while (m_longPos.size() > 200) m_longPos.erase(m_longPos.begin());
            for (auto &[id, ms] : m_longPos) longOut += id + " " + std::to_string(ms) + "\n";
        }
    }
    if (saveQueue) {
        if (q.empty()) remove(kQueueFile);
        else {
            std::string tmp = std::string(kQueueFile) + ".tmp";
            if (FILE *f = fopen(tmp.c_str(), "wb")) {
                bool ok = fwrite(&h, sizeof(h), 1, f) == 1 && fwrite(q.data(), sizeof(YtmTrack), q.size(), f) == q.size() &&
                          fwrite(order.data(), sizeof(int), order.size(), f) == order.size();
                fclose(f);
                if (ok) { remove(kQueueFile); rename(tmp.c_str(), kQueueFile); }
                else remove(tmp.c_str());
            }
        }
    }
    if (saveLong) {
        if (FILE *f = fopen(kLongPosFile, "wb")) { fwrite(longOut.data(), 1, longOut.size(), f); fclose(f); }
    }
}

// ------------------------------------------------------------- favorites

std::string Player::likeKey(const YtmTrack &t) {
    if (t.id[0]) return t.id;
    if (t.source == YtmSource_Local && t.path[0]) return t.path;
    std::string k = std::string(t.title) + "|" + t.artist;
    for (auto &c : k) c = (char)tolower((unsigned char)c);
    return k;
}

static std::string itemKey(const ytm::Item &i) {
    YtmTrack t = i.toTrack();
    if (!i.videoId.empty()) return i.videoId;
    if (!i.localPath.empty()) return i.localPath;
    std::string k = i.title + "|" + std::string(t.artist);
    for (auto &c : k) c = (char)tolower((unsigned char)c);
    return k;
}

void Player::loadFavorites() {
    m_liked.clear();
    ytm::LocalPlaylist pl;
    if (ytm::loadLocalPlaylist(ytm::kFavoritesId, pl))
        for (auto &i : pl.items) m_liked.insert(itemKey(i));
}

void Player::setLiked(bool on) {
    std::lock_guard<std::mutex> lk(m_mtx);
    if (m_orderPos < 0 || m_orderPos >= (int)m_order.size()) return;
    const YtmTrack &t = m_queue[m_order[m_orderPos]];
    std::string key = likeKey(t);
    ytm::LocalPlaylist pl;
    if (!ytm::loadLocalPlaylist(ytm::kFavoritesId, pl)) {
        pl.id = ytm::kFavoritesId;
        pl.name = m_cfg.language == "tr" ? "Favoriler" : "Favorites";
    }
    pl.items.erase(std::remove_if(pl.items.begin(), pl.items.end(), [&](const ytm::Item &i) { return itemKey(i) == key; }),
                   pl.items.end());
    if (on) {
        ytm::Item it;
        it.type = ytm::ItemType::Song;
        it.title = t.title;
        it.artist = t.artist;
        it.album = t.album;
        it.thumb = t.thumb;
        it.videoId = t.id;
        it.durationMs = t.duration_ms;
        if (t.source == YtmSource_Local) it.localPath = t.path;
        if (!t.id[0] && !strncmp(t.path, ytm::kSpotifyPathPrefix, strlen(ytm::kSpotifyPathPrefix)))
            it.spotifyId = t.path + strlen(ytm::kSpotifyPathPrefix);
        pl.items.insert(pl.items.begin(), it);   // newest first
    }
    if (!ytm::saveLocalPlaylist(pl)) { ytm::logf("favorites: save failed"); return; }
    if (on) m_liked.insert(key); else m_liked.erase(key);
    if (t.id[0] && t.source == YtmSource_Stream) m_rateQueue.emplace_back(t.id, on);   // also on YouTube Music
}

void Player::setSleepTimer(u32 minutes) {
    std::lock_guard<std::mutex> lk(m_mtx);
    m_sleepAt = minutes ? armTicksToNs(armGetSystemTick()) / 1'000'000'000ULL + (u64)minutes * 60 : 0;
}

// Called ~50x/s from the audio thread: sleep timer and headphone unplug.
void Player::housekeeping() {
    if (m_sleepAt && armTicksToNs(armGetSystemTick()) / 1'000'000'000ULL >= m_sleepAt) {
        m_sleepAt = 0;
        ytm::logf("sleep timer: pausing");
        pause();
    }
    if (++m_hpTick % 10) return;           // headphone jack every ~0.2 s
    if (!m_gpioOk) {
        if (m_gpioTried) return;
        m_gpioTried = true;
        // Headphone-detect pad (0x15): low = plugged in, high = unplugged.
        m_gpioOk = R_SUCCEEDED(gpioInitialize()) && R_SUCCEEDED(gpioOpenSession(&m_hpSession, (GpioPadName)0x15));
        if (m_gpioOk) gpioPadGetValue(&m_hpSession, &m_hpValue);
        return;
    }
    GpioValue v;
    if (R_FAILED(gpioPadGetValue(&m_hpSession, &v))) return;
    bool unplugged = m_hpValue == GpioValue_Low && v == GpioValue_High;
    m_hpValue = v;
    bool enabled;
    { std::lock_guard<std::mutex> lk(m_mtx); enabled = m_cfg.headphonePause; }
    if (unplugged && enabled && m_state == YtmState_Playing) { ytm::logf("headphones unplugged: pausing"); pause(); }
}

// Can this queue entry play without a network (local file or downloaded copy)?
bool Player::playableOffline(int queueIdx) {
    const YtmTrack &t = m_queue[queueIdx];
    if (t.source == YtmSource_Local) return true;
    return t.id[0] && fileExists(std::string(ytm::kDownloadDir) + "/" + t.id + ".webm");
}

// ------------------------------------------------------------- audio thread

bool Player::openTrack(const YtmTrack &t, std::unique_ptr<Decoder> &dec, std::string &err, bool preload) {
    if (t.source == YtmSource_Local) {
        dec = openLocalFile(t.path, err);
        return dec != nullptr;
    }
    YtmTrack found;
    if (!t.id[0]) {
        // Song from a Spotify playlist copy: find it on YouTube Music
        // (cached by Spotify id, shared with the app).
        if (!t.title[0]) { err = "no song id"; return false; }
        std::string spId;
        if (!strncmp(t.path, ytm::kSpotifyPathPrefix, strlen(ytm::kSpotifyPathPrefix))) spId = t.path + strlen(ytm::kSpotifyPathPrefix);
        std::string vid;
        bool known = !spId.empty() && ytm::lookupMatch(spId, vid);
        if (known && vid.empty()) { err = "no match on YouTube Music"; return false; }
        if (!known) {
            ytm::InnerTube yt;
            { std::lock_guard<std::mutex> lk(m_mtx); yt.setLocale(m_cfg.hl, m_cfg.gl); }
            std::string artist = t.artist;
            artist = artist.substr(0, artist.find(", "));
            ytm::Page p = yt.search(std::string(t.title) + " " + artist, ytm::InnerTube::kFilterSongs);
            for (auto &s : p.shelves) { for (auto &i : s.items) if (!i.videoId.empty()) { vid = i.videoId; break; } if (!vid.empty()) break; }
            if (vid.empty()) { err = p.error.empty() ? "no match on YouTube Music" : p.error; return false; }
            if (!spId.empty()) ytm::storeMatch(spId, vid);
            ytm::logf("matched '%s' -> %s", t.title, vid.c_str());
        }
        found = t;
        strncpy(found.id, vid.c_str(), sizeof(found.id) - 1);
        found.path[0] = 0;
        {   // remember it in the queue so the next play needs no lookup
            std::lock_guard<std::mutex> lk(m_mtx);
            for (auto &q : m_queue)
                if (!q.id[0] && !strcmp(q.title, t.title) && !strcmp(q.artist, t.artist)) { strncpy(q.id, vid.c_str(), sizeof(q.id) - 1); q.path[0] = 0; }
        }
        return openTrack(found, dec, err, preload);
    }
    // Prefer a downloaded copy.
    std::string local = std::string(ytm::kDownloadDir) + "/" + t.id + ".webm";
    ytm::Config cfg;
    { std::lock_guard<std::mutex> lk(m_mtx); cfg = m_cfg; }
    if (fileExists(local)) {
        dec = openLocalFile(local, err);
        float db = 0;
        if (dec && cfg.normalize && sidecarLoudness(t.id, db)) dec->gain = loudnessGain(db);
        if (dec) return true;
    }
    ytm::StreamInfo info;
    if (!ytm::resolveStream(t.id, cfg, info)) { err = info.error; return false; }

    auto src = std::make_unique<HttpSource>(info);
    if (!src->start()) { err = "cannot start fetch thread"; return false; }
    ByteSource *&slot = preload ? m_preSrc : m_activeSrc;
    {
        std::lock_guard<std::mutex> lk(m_mtx);
        slot = src.get();
        bool cancelled = preload ? m_preWantPos < 0 : m_reqLoad != -1;
        if (cancelled) { slot = nullptr; err = "cancelled"; return false; }
    }
    ByteSource *raw = src.get();
    dec = openWebmOpus(std::move(src), err);
    if (!dec) {
        std::lock_guard<std::mutex> lk(m_mtx);
        if (slot == raw) slot = nullptr;
        return false;
    }
    if (cfg.normalize && info.hasLoudness) dec->gain = loudnessGain(info.loudnessDb);
    return true;
}

void Player::fetchAutoRadio(const std::string &videoId) {
    ytm::InnerTube yt;
    {
        std::lock_guard<std::mutex> lk(m_mtx);
        yt.setLocale(m_cfg.hl, m_cfg.gl);
    }
    yt.loadCookies(ytm::kCookieFile);
    std::string err;
    auto items = yt.watchPlaylist(videoId, "", "", &err);
    std::lock_guard<std::mutex> lk(m_mtx);
    std::set<std::string> have;
    for (auto &t : m_queue) have.insert(t.id);
    int added = 0;
    for (auto &it : items) {
        if (have.count(it.videoId) || m_queue.size() >= YTM_QUEUE_MAX) continue;
        if (m_cfg.hideExplicit && it.explicit_) continue;   // parental mode
        m_queue.push_back(it.toTrack());
        m_order.push_back((int)m_queue.size() - 1);
        added++;
    }
    if (added) {
        m_queueRev++;
        requestLoad(m_orderPos + 1);
    } else {
        ytm::logf("auto radio failed: %s", err.c_str());
        m_state = YtmState_Stopped;
    }
}

void Player::playPlaylist(const std::string &playlistId) {
    std::lock_guard<std::mutex> lk(m_mtx);
    m_reqPlaylist = playlistId;
    m_needRadio = false;
    m_state = YtmState_Loading;
    if (m_activeSrc) m_activeSrc->abort();
}

void Player::fetchPlaylist(const std::string &playlistId) {
    ytm::InnerTube yt;
    {
        std::lock_guard<std::mutex> lk(m_mtx);
        yt.setLocale(m_cfg.hl, m_cfg.gl);
    }
    yt.loadCookies(ytm::kCookieFile);
    std::string err;
    std::vector<YtmTrack> tracks;
    if (playlistId.rfind(ytm::kLocalPlaylistPrefix, 0) == 0) {
        // Playlist on the SD card (made in NXMusic, or a Spotify copy).
        ytm::LocalPlaylist pl;
        if (!ytm::loadLocalPlaylist(playlistId.substr(strlen(ytm::kLocalPlaylistPrefix)), pl)) err = "playlist not found";
        for (auto &it : pl.items) {
            if (!it.playable()) continue;
            YtmTrack t = it.toTrack();   // Spotify-only songs: no id yet, matched when played
            tracks.push_back(t);
            if (tracks.size() >= YTM_QUEUE_MAX) break;
        }
    } else {
        auto items = yt.watchPlaylist("", playlistId, "", &err);
        for (auto &it : items)
            if (!it.videoId.empty()) tracks.push_back(it.toTrack());
    }
    if (tracks.empty()) {
        ytm::logf("playlist %s failed: %s", playlistId.c_str(), err.c_str());
        std::lock_guard<std::mutex> lk(m_mtx);
        m_error = err.empty() ? "playlist is empty" : err;
        m_state = YtmState_Error;
        return;
    }
    setQueue(tracks.data(), (u32)tracks.size(), 0);
}

void Player::onTrackEnded() {
    if (m_repeat == YtmRepeat_One && m_orderPos >= 0) { requestLoad(m_orderPos); return; }
    int pos = m_orderPos + 1;
    if (pos < (int)m_order.size()) { requestLoad(pos); return; }
    if (m_repeat == YtmRepeat_All && !m_order.empty()) { requestLoad(0); return; }
    if (m_cfg.autoRadio && m_orderPos >= 0 && m_queue[m_order[m_orderPos]].source == YtmSource_Stream) {
        m_needRadio = true;
        return;
    }
    m_state = YtmState_Stopped;
}

void Player::run() {
    audoutStartAudioOut();

    AudioOutBuffer bufs[kNumBuffers];
    void *mem[kNumBuffers];
    u32 bufGen[kNumBuffers];
    bool inFlight[kNumBuffers] = {};
    YtmSpectrum bufSpec[kNumBuffers] = {};   // spectrum of each queued buffer, published when it plays
    u64 bufOrder[kNumBuffers] = {}, nextOrder = 0;
    for (int i = 0; i < kNumBuffers; i++) {
        mem[i] = aligned_alloc(0x1000, kBufferBytes);
        memset(mem[i], 0, kBufferBytes);
        bufs[i] = {};
        bufs[i].buffer = mem[i];
        bufs[i].buffer_size = kBufferBytes;
        bufGen[i] = 0;
    }

    std::unique_ptr<Decoder> dec;
    Resampler rs;
    Equalizer eq;
    SoundFx fx;
    TimeStretch stretch;
    std::vector<float> fbuf, outq;          // content block (48k stereo) / output waiting for a buffer
    fbuf.reserve(4096 * 2);
    outq.reserve(kBufferFrames * 4);
    std::vector<int16_t> tmp(4096 * 8);
    u32 bufContent[kNumBuffers] = {};       // song frames each queued buffer stands for (speed)
    u64 decFrames = 0;                      // song frames decoded since load/seek

    // Crossfade: the previous song keeps playing (fading out) for a while.
    std::unique_ptr<Decoder> outDec;
    Resampler outRs;
    std::vector<float> obuf;
    bool outEnded = false;
    u64 fadePos = 0, fadeLen = 0;

    auto reap = [&](u64 timeoutNs) {
        AudioOutBuffer *rel = nullptr;
        u32 cnt = 0;
        Result rc = timeoutNs ? audoutWaitPlayFinish(&rel, &cnt, timeoutNs)
                              : audoutGetReleasedAudioOutBuffer(&rel, &cnt);
        if (R_FAILED(rc) || !rel || cnt == 0) return;
        for (int i = 0; i < kNumBuffers; i++) {
            if (&bufs[i] == rel) {
                inFlight[i] = false;
                // The next queued buffer is now audible: publish its spectrum.
                int nxt = -1;
                for (int j = 0; j < kNumBuffers; j++)
                    if (inFlight[j] && (nxt < 0 || bufOrder[j] < bufOrder[nxt])) nxt = j;
                if (nxt >= 0) { std::lock_guard<std::mutex> lk(m_specMtx); u32 seq = m_spectrum.seq; m_spectrum = bufSpec[nxt]; m_spectrum.seq = seq + 1; }
                if (bufGen[i] == m_gen) m_playedFrames += bufContent[i];
            }
        }
    };
    auto resetPipeline = [&] {
        eq.reset();
        stretch.reset();
        fbuf.clear();
        outq.clear();
        decFrames = 0;
    };
    auto dropOutgoing = [&] { outDec.reset(); obuf.clear(); fadePos = fadeLen = 0; };
    // Lock held. Makes the preloaded next song current; true if it was ready.
    auto takePreloaded = [&](int pos) -> bool {
        if (!m_preDec || pos < 0 || m_preReadyPos != pos || pos >= (int)m_order.size() || m_order[pos] != m_preReadyIdx) return false;
        dec = std::move(m_preDec);
        m_activeSrc = m_preSrc;
        m_preSrc = nullptr;
        m_preWantPos = m_preWantIdx = m_preTriedPos = m_preTriedIdx = m_preReadyPos = m_preReadyIdx = -1;
        m_orderPos = pos;
        m_durationMs = dec->durationMs() ? dec->durationMs() : m_queue[m_order[pos]].duration_ms;
        m_baseMs = 0; m_playedFrames = 0; m_gen++;
        m_error.clear();
        m_consecutiveErrors = 0;
        rs.reset(dec->sampleRate(), dec->channels());
        decFrames = 0;
        return true;
    };

    while (m_running) {
        // ---- handle requests
        int loadPos = -1;
        YtmTrack track{};
        bool doRadio = false;
        std::string radioSeed, playlist;
        {
            std::lock_guard<std::mutex> lk(m_mtx);
            if (m_reqLoad == -2) {
                m_reqLoad = -1;
                m_activeSrc = nullptr;
                dec.reset();
                m_state = YtmState_Stopped;
                m_baseMs = 0; m_playedFrames = 0; m_gen++;
            } else if (m_reqLoad >= 0 && m_reqLoad < (int)m_order.size()) {
                loadPos = m_reqLoad;
                m_reqLoad = -1;
                track = m_queue[m_order[loadPos]];
                m_orderPos = loadPos;
                m_state = YtmState_Loading;
                m_error.clear();
                m_durationMs = track.duration_ms;
                m_baseMs = 0; m_playedFrames = 0; m_gen++;
                m_activeSrc = nullptr;
            } else if (m_reqLoad >= 0) {
                m_reqLoad = -1;
            }
            if (m_needRadio) {
                m_needRadio = false;
                if (m_orderPos >= 0 && m_orderPos < (int)m_order.size()) {
                    doRadio = true;
                    radioSeed = m_queue[m_order[m_orderPos]].id;
                    m_state = YtmState_Loading;
                }
            }
            if (m_eqDirty) { eq.configure(m_eqCfg); eq.reset(); m_eqDirty = false; }
            playlist.swap(m_reqPlaylist);
        }

        // The decoder owns the HttpSource m_activeSrc points to: clear the
        // pointer (under the lock getStatus uses) before destroying it.
        auto dropDecoder = [&] {
            { std::lock_guard<std::mutex> lk(m_mtx); m_activeSrc = nullptr; }
            dec.reset();
            dropOutgoing();
        };
        if (!playlist.empty()) { dropDecoder(); fetchPlaylist(playlist); continue; }
        if (doRadio) { dropDecoder(); fetchAutoRadio(radioSeed); continue; }
        if (m_state == YtmState_Stopped && outDec) dropOutgoing();

        if (loadPos >= 0) {
            dropDecoder();   // releases previous HttpSource
            std::string err;
            std::unique_ptr<Decoder> nd;
            bool ok = openTrack(track, nd, err);
            std::lock_guard<std::mutex> lk(m_mtx);
            if (m_reqLoad != -1) {   // superseded while loading
                // nd (and its stream) is destroyed at the end of this scope:
                // never leave m_activeSrc pointing at it.
                if (nd) m_activeSrc = nullptr;
                continue;
            }
            if (!ok) {
                m_activeSrc = nullptr;
                m_error = err;
                ytm::logf("load %s failed: %s", track.id[0] ? track.id : track.path, err.c_str());
                m_state = YtmState_Error;
                // No connection: carry on with the next song that plays offline.
                bool netErr = err.find("resolve") != std::string::npos || err.find("onnect") != std::string::npos ||
                              err.find("HTTP 0") != std::string::npos || err.find("network") != std::string::npos;
                if (netErr) {
                    for (int p = m_orderPos + 1; p < (int)m_order.size(); p++)
                        if (playableOffline(m_order[p])) { ytm::logf("offline: skipping to a downloaded song"); requestLoad(p); break; }
                    continue;
                }
                if (++m_consecutiveErrors < 5 && m_orderPos + 1 < (int)m_order.size()) requestLoad(m_orderPos + 1);
                continue;
            }
            m_consecutiveErrors = 0;
            dec = std::move(nd);
            if (dec->durationMs()) m_durationMs = dec->durationMs();
            {
                // Continue where we were: the restored queue position, or the
                // saved spot in a long track (podcast episode).
                int qi = m_order[loadPos];
                u32 at = 0;
                if (m_resumeIdx >= 0) { if (qi == m_resumeIdx) at = m_resumeMs; m_resumeIdx = -1; }
                else if (track.id[0]) { auto it = m_longPos.find(track.id); if (it != m_longPos.end()) at = it->second; }
                if (at > 3000 && (!m_durationMs || at + 5000 < m_durationMs)) {
                    dec->seekMs(at);
                    m_baseMs = at;
                }
            }
            rs.reset(dec->sampleRate(), dec->channels());
            resetPipeline();
            m_state = m_wantPlay ? YtmState_Playing : YtmState_Paused;
        }

        {
            std::lock_guard<std::mutex> lk(m_mtx);
            if (m_reqSeek && dec) {
                m_reqSeek = false;
                u32 ms = m_seekMs;
                if (m_durationMs && ms >= m_durationMs) ms = m_durationMs - 1000;
                dec->seekMs(ms);
                rs.reset(dec->sampleRate(), dec->channels());
                resetPipeline();
                dropOutgoing();
                m_baseMs = ms; m_playedFrames = 0; m_gen++;
                if (m_state == YtmState_Stopped) m_state = m_wantPlay ? YtmState_Playing : YtmState_Paused;
            }
        }

        housekeeping();
        if (m_state != YtmState_Playing || !dec) {
            reap(0);
            svcSleepThread(20'000'000ULL);
            continue;
        }

        // ---- find a free buffer
        int freeIdx = -1;
        for (int i = 0; i < kNumBuffers; i++) if (!inFlight[i]) { freeIdx = i; break; }
        if (freeIdx < 0) { reap(50'000'000ULL); continue; }

        float vol, speed;
        u64 cfMs;
        {
            std::lock_guard<std::mutex> lk(m_mtx);
            vol = m_volume;
            speed = m_speed;
            cfMs = (u64)m_cfg.crossfadeSec * 1000;
            fx.configure(m_cfg.effect, m_cfg.effectAmount, m_cfg.pitchSemitones);
            // Crossfade: open the next song ~20 s early, start mixing it in
            // `crossfadeSec` before this one ends.
            u64 decPos = m_baseMs + decFrames / 48;
            int nextPos = nextOrderPos();
            if (cfMs && m_durationMs > cfMs + 5000 && nextPos >= 0 && !outDec) {
                if (decPos + cfMs + 20000 >= m_durationMs && (m_preWantPos != nextPos || m_preWantIdx != m_order[nextPos])) {
                    m_preWantPos = nextPos;
                    m_preWantIdx = m_order[nextPos];
                }
                if (decPos + cfMs >= m_durationMs && m_preDec) {
                    std::unique_ptr<Decoder> old = std::move(dec);
                    Resampler oldRs = rs;
                    if (takePreloaded(nextPos)) {
                        outDec = std::move(old);   // keeps its own stream; m_activeSrc is the new one
                        outRs = oldRs;
                        outEnded = false;
                        obuf.clear();
                        fadePos = 0;
                        fadeLen = cfMs * 48;
                        ytm::logf("crossfade: next song");
                    } else {
                        dec = std::move(old);
                    }
                }
            }
        }
        stretch.setSpeed(speed);

        // ---- decode until we have one output buffer
        bool ended = false, failed = false;
        while ((int)outq.size() < kBufferFrames * 2 && !ended && !failed) {
            fbuf.clear();
            while ((int)fbuf.size() < 1024 * 2) {
                int n = dec->read(tmp.data(), 1024);
                if (n == 0) { ended = true; break; }
                if (n < 0) { failed = true; break; }
                rs.process(tmp.data(), n, fbuf);
            }
            int cf = (int)fbuf.size() / 2;
            if (cf == 0) break;
            if (dec->gain != 1.0f) for (auto &s : fbuf) s *= dec->gain;
            if (outDec) {
                // Mix in the outgoing song (equal-power fade).
                while ((int)obuf.size() < cf * 2 && !outEnded) {
                    int n = outDec->read(tmp.data(), 1024);
                    if (n <= 0) { outEnded = true; break; }
                    outRs.process(tmp.data(), n, obuf);
                }
                int on = std::min<int>(cf, (int)obuf.size() / 2);
                for (int i = 0; i < cf; i++) {
                    float p = fadeLen ? std::min(1.0f, (float)(fadePos + i) / (float)fadeLen) : 1.0f;
                    float gin = std::sin(p * 1.5707963f), gout = std::cos(p * 1.5707963f);
                    fbuf[i * 2] *= gin;
                    fbuf[i * 2 + 1] *= gin;
                    if (i < on) {
                        float og = gout * outDec->gain;
                        fbuf[i * 2] += obuf[i * 2] * og;
                        fbuf[i * 2 + 1] += obuf[i * 2 + 1] * og;
                    }
                }
                obuf.erase(obuf.begin(), obuf.begin() + on * 2);
                fadePos += cf;
                if (fadePos >= fadeLen || (outEnded && obuf.empty())) {
                    if (fadePos < fadeLen) {
                        // Old song ran out early: finish the fade-in quickly.
                        fadeLen = fadePos;
                    }
                    dropOutgoing();
                }
            }
            eq.process(fbuf.data(), cf);
            fx.process(fbuf.data(), cf);
            decFrames += cf;
            stretch.process(fbuf.data(), cf, outq);
        }

        int frames = std::min<int>((int)outq.size() / 2, kBufferFrames);
        if (frames > 0) {
            computeSpectrum(outq.data(), frames, bufSpec[freeIdx]);
            finalizeOutput(outq.data(), (int16_t *)mem[freeIdx], frames, vol);
            outq.erase(outq.begin(), outq.begin() + frames * 2);
            bufs[freeIdx].data_size = frames * 4;
            bufs[freeIdx].data_offset = 0;
            bufGen[freeIdx] = m_gen;
            bufContent[freeIdx] = (u32)std::lround(frames * speed);
            bufOrder[freeIdx] = nextOrder++;
            if (R_SUCCEEDED(audoutAppendAudioOutBuffer(&bufs[freeIdx]))) inFlight[freeIdx] = true;
        }

        if ((ended || failed) && outq.empty()) {
            std::lock_guard<std::mutex> lk(m_mtx);
            if (failed) { m_error = "stream error"; ytm::logf("decoder failed mid-stream"); }
            m_activeSrc = nullptr;
            dec.reset();
            dropOutgoing();
            // Gapless: continue straight into a preloaded next song.
            if (!failed && takePreloaded(nextOrderPos())) {
                stretch.reset();
                m_state = m_wantPlay ? YtmState_Playing : YtmState_Paused;
                continue;
            }
            onTrackEnded();
        }
    }

    audoutStopAudioOut();
    for (int i = 0; i < kNumBuffers; i++) free(mem[i]);
}
