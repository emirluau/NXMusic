// Offline downloads: resolves the audio stream and saves it as
// <downloads>/<videoId>.webm with a JSON sidecar and cover art.
#pragma once
#include <atomic>
#include <deque>
#include <mutex>
#include <condition_variable>
#include <string>
#include <thread>
#include <vector>
#include "ytm/config.hpp"
#include "ytm/innertube.hpp"

struct DownloadJob {
    ytm::Item item;
    float progress = 0;        // 0..1
    int   state = 0;           // 0 queued, 1 running, 2 done, 3 failed
    std::string error;
};

class DownloadManager {
public:
    void start();
    void stop();
    void setConfig(const ytm::Config &cfg);
    void enqueue(const ytm::Item &item);
    std::vector<DownloadJob> jobs();
    bool busy();
    void clearFinished();

    static bool isDownloaded(const std::string &videoId);
    static std::string audioPath(const std::string &videoId);
    static bool remove(const std::string &videoId);
    // Downloaded tracks as playable items (localPath set, videoId kept).
    static std::vector<ytm::Item> list();
    // Audio files under sdmc:/music (recursive).
    static std::vector<ytm::Item> scanMusicFolder(bool cached = false);
    // Songs under sdmc:/music grouped by "folder", "artist" or "album" (items open "nx:local:<kind>:<key>").
    static std::vector<ytm::Item> musicGroups(const std::string &kind);
    static std::vector<ytm::Item> musicGroupSongs(const std::string &kind, const std::string &key);

private:
    void loop();
    bool runJob(DownloadJob &job, const ytm::Config &cfg);

    std::deque<DownloadJob> m_jobs;
    std::mutex m_mtx;
    std::condition_variable m_cv;
    std::thread m_thread;
    std::atomic<bool> m_run{false};
    ytm::Config m_cfg;
};
