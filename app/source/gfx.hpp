// 2D drawing layer on SDL2: shapes, cached text with font fallback and an
// asynchronous thumbnail cache.
#pragma once
#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <condition_variable>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include <atomic>

struct Color {
    uint8_t r = 0, g = 0, b = 0, a = 255;
    Color withAlpha(uint8_t na) const { return {r, g, b, na}; }
};
constexpr Color rgb(uint32_t hex, uint8_t a = 255) {
    return Color{(uint8_t)(hex >> 16), (uint8_t)(hex >> 8), (uint8_t)hex, a};
}

enum class Align { Left, Center, Right };

class Gfx {
public:
    bool init(SDL_Renderer *r);
    void shutdown();
    void beginFrame();
    SDL_Renderer *renderer() const { return m_r; }
    // UI scale: drawing uses logical units, text is rasterised at the real
    // pixel size so it stays sharp.
    void setScale(float s);
    float scale() const { return m_scale; }
    uint64_t frame() const { return m_frame; }

    // Shapes
    void rect(int x, int y, int w, int h, Color c);
    void rrect(int x, int y, int w, int h, int radius, Color c);
    void rrectOutline(int x, int y, int w, int h, int radius, int thickness, Color c);
    void circle(int cx, int cy, int radius, Color c);
    void clip(const SDL_Rect *r) { SDL_RenderSetClipRect(m_r, r); }

    // Text. `y` is the top of the line box. Returns drawn width.
    int  text(const std::string &s, int x, int y, int size, Color c, int maxW = 0, Align a = Align::Left);
    int  measure(const std::string &s, int size);
    int  lineHeight(int size);
    std::string ellipsize(const std::string &s, int size, int maxW);
    void setBold(bool b) { m_bold = b; }

    // Images (URLs or sdmc: paths). Draws a placeholder until loaded.
    bool image(const std::string &src, int x, int y, int w, int h, Color placeholder, uint8_t alpha = 255);
    void clearImageCache();
    // Cover-cropped image inside a circle (triangle fan). False until loaded.
    bool imageRound(const std::string &src, int cx, int cy, int r, Color placeholder);

    // Bundled romfs:/assets/<name> images (loaded once, kept for the app lifetime).
    // `tint` multiplies the colour: use it with white masks such as logo_mask.png.
    bool asset(const std::string &name, int x, int y, int w, int h, Color tint = {255, 255, 255, 255});
    bool assetSize(const std::string &name, int &w, int &h);
    SDL_Point assetSize(const std::string &name);

    // Icons: Lucide icon set (ISC licence) pre-rendered to romfs:/icons/*.png
    enum class Icon { Play, Pause, Prev, Next, Shuffle, Repeat, RepeatOne, Battery, Wifi, Search, Home, Library,
                      Download, Folder, Music, Settings, NowPlaying, Heart, Plus, Playlist,
                      HeartFill, Mic, Volume, VolumeMute, Maximize, Minimize, ChevronLeft, ChevronRight, User,
                      Check, Globe, Palette, QrCode, Cookie, Upload, Phone, Close, More, Radio, Sun, Moon, Trash,
                      Refresh, Languages, Account, Drive, ListPlus, Queue, LogOut, Sliders, PlayOutline, Pencil, Alert };
    void icon(Icon i, int x, int y, int size, Color c);

    // Vertical gradient.
    void gradient(int x, int y, int w, int h, Color top, Color bottom);
    // Average colour of a loaded image (false until it is loaded).
    bool imageColor(const std::string &src, Color &out);
    bool imageVivid(const std::string &src, Color &out);   // most saturated tone (for "cover" accent)
    // QR code with a white quiet zone; size is the outer square.
    void qr(const std::string &text, int x, int y, int size);

private:
    float m_scale = 1.0f;
    bool  m_bold = false;
    struct FontSet { std::vector<TTF_Font *> fonts; };
    TTF_Font *font(int size, int idx);
    SDL_Texture *ringTexture(int radius, int thickness);
    SDL_Texture *renderText(const std::string &s, int size, int &w, int &h);

    SDL_Renderer *m_r = nullptr;
    uint64_t m_frame = 0;
    std::vector<std::pair<const void *, size_t>> m_fontData;   // shared fonts, in fallback order
    std::map<int, FontSet> m_fonts;
    SDL_Texture *m_circle = nullptr;                            // 128px AA circle
    std::map<std::pair<int, int>, SDL_Texture *> m_rings;

    struct TextEntry { SDL_Texture *tex; int w, h; uint64_t used; };
    std::unordered_map<std::string, TextEntry> m_text;
    std::unordered_map<std::string, SDL_Texture *> m_assets;
    SDL_Texture *loadAsset(const std::string &name);

    // ---- image cache
    struct ImageEntry { SDL_Texture *tex = nullptr; int state = 0; uint64_t used = 0; };  // 0 queued 1 ready 2 failed
    std::unordered_map<std::string, ImageEntry> m_images;
    std::deque<std::string> m_imgQueue;                       // LIFO: newest first
    std::vector<std::pair<std::string, SDL_Surface *>> m_imgDone;
    std::unordered_map<std::string, Color> m_imgVivid;         // guarded by m_imgMtx
    std::unordered_map<std::string, Color> m_imgColors;        // guarded by m_imgMtx
    std::string m_qrText;
    std::vector<bool> m_qrMods;
    int m_qrSize = 0;
    std::mutex m_imgMtx;
    std::condition_variable m_imgCv;
    std::vector<std::thread> m_imgThreads;
    std::atomic<bool> m_imgRun{false};
    void imageWorker();
};

// UTF-8 helpers
uint32_t utf8Next(const std::string &s, size_t &i);
