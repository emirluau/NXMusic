#pragma once
#include <switch.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include <set>
#include <map>
#include <utility>
#include "ytm/ipc.h"
#include "ytm/config.hpp"
#include "decoders.hpp"
#include "dsp.hpp"

class Player {
public:
    bool start();
    void shutdown();

    void setQueue(const YtmTrack *tracks, u32 count, u32 startIndex);
    void appendQueue(const YtmTrack *tracks, u32 count);
    void clearQueue();
    void playPlaylist(const std::string &playlistId);   // fetched on the audio thread
    u32  getQueue(u32 offset, YtmTrack *out, u32 max);

    void play();
    void pause();
    void togglePause();
    void stop();
    void next();
    void prev();
    void seek(u32 ms);
    void jumpTo(u32 index);
    bool editQueue(u32 op, u32 from, u32 to);   // remove / move one song (not the one playing)
    void setVolume(float v);
    void setEq(const YtmEqConfig &eq);
    YtmEqConfig getEq();
    YtmSpectrum getSpectrum();
    // Console sleep / wake (psc): stop and restart the audio output.
    // The app polls status ~5x/s while it is open; the overlay only while shown.
    void touchApp() { m_lastPoll = armGetSystemTick(); }
    bool appOpen() const { return armTicksToNs(armGetSystemTick() - m_lastPoll) < 2'000'000'000ULL; }
    bool notifyEnabled() { std::lock_guard<std::mutex> lk(m_mtx); return m_cfg.notifyTrack; }
    void setShuffle(bool on);
    void setRepeat(u32 mode);
    void reloadConfig();
    void setSleepTimer(u32 minutes);
    void setSpeed(float speed);
    void setEffect(u32 index);
    void setLiked(bool liked);
    void getStatus(YtmStatus &out);

private:
    static void threadEntry(void *arg);
    void run();
    void requestLoad(int orderPos);           // call with lock held
    bool openTrack(const YtmTrack &t, std::unique_ptr<Decoder> &dec, std::string &err, bool preload = false);
    void onTrackEnded();                       // call with lock held
    void rebuildOrder(bool keepCurrent);       // call with lock held
    void spreadArtists();                      // smart shuffle, lock held
    void persistAudioSettings();
    void fetchAutoRadio(const std::string &videoId);
    void fetchPlaylist(const std::string &playlistId);

    void housekeeping();
    int  nextOrderPos();                 // lock held; -1 = nothing follows automatically
    void cancelPreload();                // lock held
    static void preloadEntry(void *arg);
    void preloadLoop();
    void loadFavorites();
    void loadSavedQueue();               // at start: last queue, paused at the saved position
    void saveStateIfNeeded();            // preload thread: queue + long-track positions
    std::map<std::string, u32> m_longPos;   // videoId -> ms for long tracks (podcasts)
    bool m_longPosDirty = false;
    int  m_resumeIdx = -1;               // queue index to seek to m_resumeMs on its first load
    u32  m_resumeMs = 0;
    u32  m_savedRev = ~0u;
    int  m_savedPos = -2;
    u32  m_savedState = ~0u;
    u64  m_savedAt = 0;
    static std::string likeKey(const YtmTrack &t);
    bool playableOffline(int queueIdx);
    // Crossfade: the next song is opened ahead of time on its own thread.
    int  m_preWantPos = -1, m_preWantIdx = -1;   // order pos / queue index wanted
    int  m_preTriedPos = -1, m_preTriedIdx = -1;
    int  m_preReadyPos = -1, m_preReadyIdx = -1;
    std::unique_ptr<Decoder> m_preDec;
    ByteSource *m_preSrc = nullptr;
    Thread m_preThread{};
    bool   m_preThreadOk = false;
    float  m_speed = 1.0f;
    std::set<std::string> m_liked;       // likeKey() of the songs in Favorites
    std::vector<std::pair<std::string, bool>> m_rateQueue;   // YouTube likes to send (videoId, like)
    u64 m_sleepAt = 0;                  // seconds (system tick clock), 0 = off
    GpioPadSession m_hpSession{};
    GpioValue m_hpValue = GpioValue_Low;
    bool m_gpioOk = false, m_gpioTried = false;
    u32 m_hpTick = 0;
    std::mutex m_mtx;
    ytm::Config m_cfg;
    std::vector<YtmTrack> m_queue;
    std::vector<int> m_order;
    int  m_orderPos = -1;
    u32  m_queueRev = 0;

    // Requests to the audio thread (guarded by m_mtx)
    int  m_reqLoad = -1;
    bool m_reqSeek = false;
    u32  m_seekMs = 0;
    bool m_needRadio = false;
    std::string m_reqPlaylist;
    std::atomic<u64> m_lastPoll{0};
    std::mutex  m_specMtx;
    YtmSpectrum m_spectrum{};

    // State
    std::atomic<u32> m_state{YtmState_Stopped};
    bool  m_wantPlay = true;
    float m_volume = 1.0f;
    bool  m_shuffle = false;
    u32   m_repeat = YtmRepeat_Off;
    u32   m_durationMs = 0;
    u64   m_baseMs = 0;               // position at load/seek
    std::atomic<u64> m_playedFrames{0};
    u32   m_gen = 0;                  // bumps on load/seek so stale buffers don't count
    std::string m_error;
    int   m_consecutiveErrors = 0;
    ByteSource *m_activeSrc = nullptr;   // for abort / buffer stats
    YtmEqConfig m_eqCfg{};
    bool  m_eqDirty = true;

    std::atomic<bool> m_running{false};
    Thread m_thread{};
};
