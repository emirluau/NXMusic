// Custom wallpaper behind the UI: still images (png, jpg/jpeg, bmp, webp,
// tga, psd, ...), animated GIFs, and - when built with ffmpeg - videos
// (mp4, webm, mkv, mov, avi, m4v). Files live in sdmc:/config/nxmusic/backgrounds.
#pragma once
#include <SDL2/SDL.h>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class Background {
public:
    ~Background() { clear(); }
    void load(const std::string &path);   // async; "" clears
    // Streams a remote (googlevideo) video, starting at startMs; loops at the end.
    void loadUrl(const std::string &url, const std::string &userAgent, int64_t size, uint32_t startMs);
    void clear();
    bool active() const { return m_active; }
    // Draws cover-fitted over the whole screen. Returns false if nothing drawn.
    bool draw(SDL_Renderer *r, int w, int h);
    std::string error() { std::lock_guard<std::mutex> lk(m_mtx); return m_error; }

    static bool videoSupported();
    static bool isSupported(const std::string &name);
    static std::vector<std::string> list();   // file names in the folder, sorted

private:
    enum Kind { None, Still, Gif, Video };
    void loadWorker(std::string path, unsigned gen);
    void videoWorker(std::string path, unsigned gen);
    void freeTextures();

    std::mutex m_mtx;
    std::thread m_thread;
    std::atomic<bool> m_stop{false};
    std::atomic<uint64_t> m_lastDraw{0};   // ms; the video pauses while nobody draws it
    std::atomic<unsigned> m_gen{0};
    bool m_active = false;
    Kind m_kind = None;
    std::string m_error;

    // decoded on the worker, uploaded on the render thread
    int m_w = 0, m_h = 0;
    std::vector<std::vector<uint8_t>> m_frames;   // RGBA
    std::vector<int> m_delays;                     // ms per frame (GIF)
    bool m_ready = false;                          // frames waiting for upload
    std::vector<SDL_Texture *> m_tex;
    uint64_t m_frameStart = 0;
    size_t m_cur = 0;
    // video
    std::vector<uint8_t> m_videoFrame;
    std::string m_ua;
    int64_t     m_size = -1;
    uint32_t    m_startMs = 0;
    bool m_videoNew = false;
    SDL_Texture *m_videoTex = nullptr;
};
