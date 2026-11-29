// NXMusic Tesla overlay: control background playback from anywhere.
#define TESLA_INIT_IMPL
#include <tesla.hpp>
#include "placeholder_cover.h"
#include "ytm/effects.hpp"
#include <cstdio>
#include <string>
#include "ytm/client.h"
#include "ytm/eq_presets.hpp"
#include <vector>
#include <cstring>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "stb/stb_image.h"
#pragma GCC diagnostic pop

namespace {

YtmStatus g_status{};
bool      g_connected = false;
int       g_eqPreset = 0;

// Accent colour (same palette as the app), as Tesla's 4-bit RGBA.
tsl::Color g_accent = {0xF, 0x2, 0x3, 0xF};

tsl::Color toTsl(u32 rgb) { return tsl::Color{(u8)((rgb >> 20) & 0xF), (u8)((rgb >> 12) & 0xF), (u8)((rgb >> 4) & 0xF), 0xF}; }

void loadAccent() {
    FILE *f = fopen("sdmc:/config/nxmusic/config.json", "rb");
    if (!f) return;
    char buf[2048] = {0};
    fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    std::string j = buf, acc = "red";
    size_t p = j.find("\"accent\"");
    if (p != std::string::npos) {
        size_t q1 = j.find('"', j.find(':', p) + 1), q2 = q1 == std::string::npos ? q1 : j.find('"', q1 + 1);
        if (q2 != std::string::npos) acc = j.substr(q1 + 1, q2 - q1 - 1);
    }
    u32 c = 0xF0283C;
    if (acc == "green") c = 0x1ED760; else if (acc == "blue") c = 0x3B8BFF; else if (acc == "purple") c = 0xA66BFF;
    else if (acc == "orange") c = 0xFF8A2B; else if (acc == "pink") c = 0xFF5FA2; else if (acc == "cyan") c = 0x00C3E3;
    g_accent = toTsl(c);
    tsl::style::color::ColorHighlight = g_accent;
}

const char *fxName(u32 i) {
    static const char *names[] = {"Off", "Lo-fi", "Reverb", "Delay", "Pitch", "Chorus", "Deep", "Chipmunk", "Robot",
                                  "Auto-tune", "8D audio", "Vaporwave", "Telephone", "Underwater", "Karaoke"};
    static_assert(sizeof(names) / sizeof(names[0]) == ytm::kEffectCount, "effect names");
    return names[i < (u32)ytm::kEffectCount ? i : 0];
}

// Cover art (64x64 RGBA), refreshed when the track's thumbnail changes.
constexpr int kCover = 64;
std::vector<u8> g_cover;
std::string g_coverFor;

bool readFile(const std::string &path, std::vector<u8> &out) {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0 || n > 1024 * 1024) { fclose(f); return false; }
    out.resize(n);
    bool ok = fread(out.data(), 1, n, f) == (size_t)n;
    fclose(f);
    return ok;
}

void updateCover() {
    std::string thumb = g_status.track.thumb;
    if (g_status.queue_index < 0 || thumb.empty()) { g_cover.clear(); g_coverFor.clear(); return; }
    if (thumb == g_coverFor) return;
    std::vector<u8> data;
    size_t dot = thumb.rfind('.');
    std::string ext = dot == std::string::npos ? "" : thumb.substr(dot + 1);
    for (auto &ch : ext) ch = (char)tolower((unsigned char)ch);
    bool audioFile = ext == "mp3" || ext == "flac" || ext == "ogg" || ext == "opus" || ext == "wav" || ext == "webm" || ext == "m4a";
    // Online covers and pictures embedded in song files come via the service.
    if (thumb.rfind("http", 0) == 0 || audioFile) {
        std::vector<u8> tag;
        if (!readFile("sdmc:/config/nxmusic/cover.txt", tag) || std::string(tag.begin(), tag.end()) != thumb) return;   // not fetched yet
        if (!readFile("sdmc:/config/nxmusic/cover.jpg", data)) return;
    } else {
        std::string path = thumb.rfind("sdmc:", 0) == 0 ? thumb : "sdmc:" + thumb;
        if (!readFile(path, data)) { g_coverFor = thumb; g_cover.clear(); return; }
    }
    g_coverFor = thumb;
    int w = 0, h = 0, c = 0;
    u8 *px = stbi_load_from_memory(data.data(), (int)data.size(), &w, &h, &c, 4);
    if (!px) { g_cover.clear(); return; }
    // centre-crop to a square, nearest-neighbour down to 64x64
    int side = std::min(w, h), ox = (w - side) / 2, oy = (h - side) / 2;
    g_cover.assign(kCover * kCover * 4, 0);
    for (int y = 0; y < kCover; y++)
        for (int x = 0; x < kCover; x++) {
            const u8 *s = px + ((size_t)(oy + y * side / kCover) * w + (ox + x * side / kCover)) * 4;
            memcpy(&g_cover[(y * kCover + x) * 4], s, 4);
        }
    stbi_image_free(px);
}

std::string fmtTime(u32 ms) {
    char b[16];
    u32 s = ms / 1000;
    snprintf(b, sizeof(b), "%u:%02u", s / 60, s % 60);
    return b;
}

const char *stateText(u32 st) {
    switch (st) {
    case YtmState_Loading: return "Loading...";
    case YtmState_Playing: return "Playing";
    case YtmState_Paused:  return "Paused";
    case YtmState_Error:   return "Error";
    default:               return "Stopped";
    }
}

const char *repeatText(u32 r) {
    return r == YtmRepeat_All ? "All" : r == YtmRepeat_One ? "One" : "Off";
}

std::string clip(const char *s, size_t n) {
    std::string str(s);
    if (str.size() > n) { str.resize(n - 3); str += "..."; }
    return str;
}

// Playlists / albums exported by the NXMusic app (kind \t playlistId \t title).
struct LibEntry { char kind; std::string id, title; };

std::string speedText(float v) {
    if (!(v > 0)) v = 1.0f;
    char b[16];
    snprintf(b, sizeof(b), "%.2fx", v);
    return b;
}

std::string sleepText(u32 s) {
    if (!s) return "Off";
    char b[16];
    snprintf(b, sizeof(b), "%u:%02u", s / 60, s % 60);
    return b;
}

std::vector<LibEntry> loadLibrary() {
    std::vector<LibEntry> out;
    FILE *f = fopen("sdmc:/config/nxmusic/overlay_playlists.txt", "rb");
    if (!f) return out;
    char line[512];
    while (fgets(line, sizeof(line), f) && out.size() < 200) {
        std::string l(line);
        while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
        size_t a = l.find('\t'), b = a == std::string::npos ? a : l.find('\t', a + 1);
        if (b == std::string::npos || a != 1) continue;
        out.push_back({l[0], l.substr(a + 1, b - a - 1), l.substr(b + 1)});
    }
    fclose(f);
    return out;
}

class PlaylistGui : public tsl::Gui {
public:
    tsl::elm::Element *createUI() override {
        auto *frame = new tsl::elm::OverlayFrame("NXMusic", "Your library");
        auto *list = new tsl::elm::List();
        auto lib = loadLibrary();
        if (lib.empty()) {
            list->addItem(new tsl::elm::CustomDrawer([](tsl::gfx::Renderer *r, s32 x, s32 y, s32 w, s32 h) {
                r->drawString("No playlists yet.", false, x + 8, y + 30, 18, r->a(tsl::style::color::ColorText));
                r->drawString("Open NXMusic once to list your", false, x + 8, y + 58, 15, r->a(tsl::style::color::ColorDescription));
                r->drawString("playlists (YouTube, Spotify, local).", false, x + 8, y + 80, 15, r->a(tsl::style::color::ColorDescription));
            }), 100);
        }
        static const char kinds[] = {'L', 'S', 'P', 'A'};
        static const char *heads[] = {"My playlists", "Spotify", "YouTube Music playlists", "Albums"};
        for (int k = 0; k < 4; k++) {
            char kind = kinds[k];
            bool header = false;
            for (auto &e : lib) {
                if (e.kind != kind) continue;
                if (!header) { list->addItem(new tsl::elm::CategoryHeader(heads[k])); header = true; }
                auto *item = new tsl::elm::ListItem(clip(e.title.c_str(), 34));
                std::string id = e.id;
                item->setClickListener([item, id](u64 keys) {
                    if (!(keys & HidNpadButton_A)) return false;
                    if (R_SUCCEEDED(ytmcPlayPlaylist(id.c_str()))) item->setValue("Loading...");
                    else item->setValue("Failed");
                    return true;
                });
                list->addItem(item);
            }
        }
        frame->setContent(list);
        return frame;
    }
};

class QueueGui : public tsl::Gui {
public:
    tsl::elm::Element *createUI() override {
        auto *frame = new tsl::elm::OverlayFrame("NXMusic", "Queue");
        auto *list = new tsl::elm::List();
        YtmStatus st{};
        ytmcGetStatus(&st);
        std::vector<YtmTrack> q;
        u32 off = 0;
        YtmTrack buf[16];
        while (off < st.queue_length && off < 200) {
            u32 n = 0;
            if (R_FAILED(ytmcGetQueue(off, buf, 16, &n)) || n == 0) break;
            q.insert(q.end(), buf, buf + n);
            off += n;
        }
        if (q.empty()) {
            list->addItem(new tsl::elm::CustomDrawer([](tsl::gfx::Renderer *r, s32 x, s32 y, s32 w, s32 h) {
                r->drawString("The queue is empty.", false, x + 8, y + 30, 18, r->a(tsl::style::color::ColorText));
            }), 60);
        }
        for (u32 i = 0; i < q.size(); i++) {
            std::string label = (s32)i == st.queue_index ? std::string("\u25B6 ") + clip(q[i].title, 30) : clip(q[i].title, 32);
            auto *item = new tsl::elm::ListItem(label, clip(q[i].artist, 14));
            item->setClickListener([i](u64 k) {
                if (!(k & HidNpadButton_A)) return false;
                ytmcJumpTo(i);
                tsl::goBack();
                return true;
            });
            list->addItem(item);
        }
        frame->setContent(list);
        return frame;
    }
};

class MainGui : public tsl::Gui {
public:
    tsl::elm::Element *createUI() override {
        auto *frame = new tsl::elm::OverlayFrame("NXMusic", "Background player");
        auto *list = new tsl::elm::List();

        if (!g_connected) {
            list->addItem(new tsl::elm::CustomDrawer([](tsl::gfx::Renderer *r, s32 x, s32 y, s32 w, s32 h) {
                r->drawString("Service (nxmsvc) is not running.", false, x + 5, y + 30, 18, r->a(0xF88F));
                r->drawString("Start it below or reboot after install.", false, x + 5, y + 55, 16, r->a(0xFCCC));
            }), 80);
            auto *start = new tsl::elm::ListItem("Start service");
            start->setClickListener([](u64 keys) {
                if (!(keys & HidNpadButton_A)) return false;
                ytmcLaunchSysmodule();
                svcSleepThread(500'000'000ULL);
                g_connected = R_SUCCEEDED(ytmcInitialize());
                if (g_connected) tsl::changeTo<MainGui>();
                return true;
            });
            list->addItem(start);
            frame->setContent(list);
            return frame;
        }

        // Now playing card
        list->addItem(new tsl::elm::CustomDrawer([](tsl::gfx::Renderer *r, s32 x, s32 y, s32 w, s32 h) {
            const YtmStatus &s = g_status;
            if (s.queue_index < 0) {
                r->drawBitmap(x + 5, y + 6, kCover, kCover, kPlaceholderCover);
                r->drawString("Nothing is playing", false, x + 5 + kCover + 12, y + 32, 21, r->a(0xFFFF));
                r->drawString("Open NXMusic to pick music", false, x + 5 + kCover + 12, y + 58, 16, r->a(0xFAAA));
                return;
            }
            s32 tx = x + 5;
            if (!g_cover.empty()) {
                r->drawBitmap(x + 5, y + 6, kCover, kCover, g_cover.data());
                tx = x + 5 + kCover + 12;
            } else {
                r->drawBitmap(x + 5, y + 6, kCover, kCover, kPlaceholderCover);
                tx = x + 5 + kCover + 12;
            }
            r->drawString(clip(s.track.title, 26).c_str(), false, tx, y + 32, 21, r->a(0xFFFF));
            r->drawString(clip(s.track.artist, 32).c_str(), false, tx, y + 58, 16, r->a(0xFBBB));
            // progress bar
            s32 barY = y + 70, barW = w - 10;
            (void)barW;
            r->drawString(fmtTime(s.position_ms).c_str(), false, x + 5, barY + 25, 15, r->a(0xFAAA));
            std::string dur = fmtTime(s.duration_ms);
            r->drawString(dur.c_str(), false, x + w - 10 - (s32)dur.size() * 9, barY + 25, 15, r->a(0xFAAA));
            char st[64];
            snprintf(st, sizeof(st), "%s  •  %d/%u", stateText(s.state), s.queue_index + 1, s.queue_length);
            r->drawString(st, false, x + w / 2 - 60, barY + 25, 15, r->a(g_accent));
        }), 112);

        // Seekable position, right under the song (left/right to move).
        m_seek = new tsl::elm::TrackBar("");
        m_seek->setProgress(g_status.duration_ms ? (u8)((u64)g_status.position_ms * 100 / g_status.duration_ms) : 0);
        m_seek->setValueChangedListener([this](u8 v) {
            // Debounced: the seek is sent once the slider stops moving.
            m_seekPct = v; m_seekHold = 20;
        });
        list->addItem(m_seek);

        m_playPause = new tsl::elm::ListItem("Play / Pause");
        m_playPause->setClickListener([](u64 k) { if (!(k & HidNpadButton_A)) return false; ytmcTogglePause(); return true; });
        list->addItem(m_playPause);

        auto *next = new tsl::elm::ListItem("Next");
        next->setClickListener([](u64 k) { if (!(k & HidNpadButton_A)) return false; ytmcNext(); return true; });
        list->addItem(next);

        auto *prev = new tsl::elm::ListItem("Previous");
        prev->setClickListener([](u64 k) { if (!(k & HidNpadButton_A)) return false; ytmcPrev(); return true; });
        list->addItem(prev);

        m_like = new tsl::elm::ListItem(g_status.liked ? "Remove from Favorites" : "Add to Favorites");
        m_like->setClickListener([this](u64 k) {
            if (!(k & HidNpadButton_A) || g_status.queue_index < 0) return false;
            bool on = !g_status.liked;
            if (R_SUCCEEDED(ytmcSetLiked(on))) g_status.liked = on;
            m_like->setText(g_status.liked ? "Remove from Favorites" : "Add to Favorites");
            return true;
        });
        list->addItem(m_like);

        auto *lib = new tsl::elm::ListItem("Playlists", ">");
        lib->setClickListener([](u64 k) { if (!(k & HidNpadButton_A)) return false; tsl::changeTo<PlaylistGui>(); return true; });
        list->addItem(lib);

        auto *queue = new tsl::elm::ListItem("Queue", ">");
        queue->setClickListener([](u64 k) { if (!(k & HidNpadButton_A)) return false; tsl::changeTo<QueueGui>(); return true; });
        list->addItem(queue);

        list->addItem(new tsl::elm::CategoryHeader("Volume"));
        m_volume = new tsl::elm::TrackBar("♫");
        m_volume->setProgress((u8)std::min(100.0f, g_status.volume * 100.0f));
        m_volume->setValueChangedListener([](u8 v) { ytmcSetVolume(v / 100.0f); });
        list->addItem(m_volume);

        list->addItem(new tsl::elm::CategoryHeader("Playback"));
        m_shuffle = new tsl::elm::ToggleListItem("Shuffle", g_status.shuffle != 0);
        m_shuffle->setStateChangedListener([](bool on) { ytmcSetShuffle(on); });
        list->addItem(m_shuffle);

        m_repeat = new tsl::elm::ListItem("Repeat");
        m_repeat->setValue(repeatText(g_status.repeat));
        m_repeat->setClickListener([this](u64 k) {
            if (!(k & HidNpadButton_A)) return false;
            u32 r = (g_status.repeat + 1) % 3;
            ytmcSetRepeat(r);
            g_status.repeat = r;
            m_repeat->setValue(repeatText(r));
            return true;
        });
        list->addItem(m_repeat);

        m_eq = new tsl::elm::ListItem("Equalizer");
        m_eq->setValue(ytm::kEqPresets[g_eqPreset].id);
        m_eq->setClickListener([this](u64 k) {
            if (!(k & HidNpadButton_A)) return false;
            g_eqPreset = (g_eqPreset + 1) % ytm::kEqPresetCount;
            YtmEqConfig eq{};
            ytm::applyEqPreset(eq, g_eqPreset);
            ytmcSetEq(&eq);
            m_eq->setValue(ytm::kEqPresets[g_eqPreset].id);
            return true;
        });
        list->addItem(m_eq);

        m_fx = new tsl::elm::ListItem("Sound effect");
        m_fx->setValue(fxName(g_status.effect));
        m_fx->setClickListener([this](u64 k) {
            if (!(k & (HidNpadButton_A | HidNpadButton_Y))) return false;
            u32 i = (g_status.effect + ((k & HidNpadButton_Y) ? ytm::kEffectCount - 1 : 1)) % ytm::kEffectCount;   // Y: back
            ytmcSetEffect(i);
            g_status.effect = i;
            m_fx->setValue(fxName(i));
            return true;
        });
        list->addItem(m_fx);

        m_sleep = new tsl::elm::ListItem("Sleep timer");
        m_sleep->setValue(sleepText(g_status.sleep_left_s));
        m_sleep->setClickListener([this](u64 k) {
            if (!(k & HidNpadButton_A)) return false;
            static const u32 steps[] = {0, 15, 30, 45, 60, 90};
            // next step after the time that is left now
            u32 left = (g_status.sleep_left_s + 59) / 60, next = 15;
            for (u32 st : steps) if (st > left) { next = st; break; }
            if (left >= 90) next = 0;
            ytmcSetSleepTimer(next);
            g_status.sleep_left_s = next * 60;
            m_sleep->setValue(sleepText(g_status.sleep_left_s));
            return true;
        });
        list->addItem(m_sleep);

        m_speed = new tsl::elm::ListItem("Speed");
        m_speed->setValue(speedText(g_status.speed));
        m_speed->setClickListener([this](u64 k) {
            if (!(k & HidNpadButton_A)) return false;
            static const float steps[] = {0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 1.75f, 2.0f};
            float cur = g_status.speed > 0 ? g_status.speed : 1.0f, next = 0.5f;
            for (float st : steps) if (st > cur + 0.01f) { next = st; break; }
            ytmcSetSpeed(next);
            g_status.speed = next;
            m_speed->setValue(speedText(next));
            return true;
        });
        list->addItem(m_speed);

        auto *stop = new tsl::elm::ListItem("Stop & clear queue");
        stop->setClickListener([](u64 k) { if (!(k & HidNpadButton_A)) return false; ytmcClearQueue(); return true; });
        list->addItem(stop);

        frame->setContent(list);
        return frame;
    }

    void update() override {
        if (!g_connected) return;
        if (m_seekHold > 0 && --m_seekHold == 0 && g_status.duration_ms) {
            u32 ms = (u32)((u64)g_status.duration_ms * m_seekPct / 100);
            ytmcSeek(ms);
            g_status.position_ms = ms;
            m_seekGuard = 90;    // don't let stale status move the slider back
        }
        if (m_seekGuard > 0) m_seekGuard--;
        if (++m_tick % 15 != 0) return;     // ~4 Hz at 60 fps
        if (R_FAILED(ytmcGetStatus(&g_status))) return;
        updateCover();
        if (m_seek && m_seekHold == 0 && m_seekGuard == 0)
            m_seek->setProgress(g_status.duration_ms ? (u8)std::min<u64>(100, (u64)g_status.position_ms * 100 / g_status.duration_ms) : 0);
        if (m_shuffle) m_shuffle->setState(g_status.shuffle != 0);
        if (m_sleep) m_sleep->setValue(sleepText(g_status.sleep_left_s));
        if (m_speed) m_speed->setValue(speedText(g_status.speed));
        if (m_like) m_like->setText(g_status.liked ? "Remove from Favorites" : "Add to Favorites");
        if (m_repeat) m_repeat->setValue(repeatText(g_status.repeat));
        if (m_playPause) m_playPause->setText(g_status.state == YtmState_Playing ? "Pause" : "Play");
    }

    bool handleInput(u64 keysDown, u64 keysHeld, const HidTouchState &touch, HidAnalogStickState left, HidAnalogStickState right) override {
        (void)keysHeld; (void)touch; (void)left; (void)right;
        if (!g_connected) return false;
        // Shoulder buttons as quick media keys.
        if (keysDown & HidNpadButton_ZR) { ytmcNext(); return true; }
        if (keysDown & HidNpadButton_ZL) { ytmcPrev(); return true; }
        if (keysDown & HidNpadButton_Y) { ytmcTogglePause(); return true; }
        return false;
    }

private:
    tsl::elm::ListItem *m_playPause = nullptr;
    tsl::elm::TrackBar *m_volume = nullptr;
    tsl::elm::TrackBar *m_seek = nullptr;
    tsl::elm::ListItem *m_sleep = nullptr;
    tsl::elm::ListItem *m_speed = nullptr;
    tsl::elm::ListItem *m_like = nullptr;
    u8 m_seekPct = 0;
    int m_seekHold = 0, m_seekGuard = 0;
    tsl::elm::ToggleListItem *m_shuffle = nullptr;
    tsl::elm::ListItem *m_repeat = nullptr;
    tsl::elm::ListItem *m_eq = nullptr;
    tsl::elm::ListItem *m_fx = nullptr;
    u32 m_tick = 0;
};

class YtmOverlay : public tsl::Overlay {
public:
    void initServices() override {
        // Tesla does not keep the SD card mounted; the overlay reads the
        // accent from config.json and the cover the service saves there.
        fsdevMountSdmc();
        loadAccent();
        g_connected = R_SUCCEEDED(ytmcInitialize());
        if (g_connected) {
            ytmcGetStatus(&g_status);
            updateCover();
            YtmEqConfig eq{};
            if (R_SUCCEEDED(ytmcGetEq(&eq))) {
                g_eqPreset = 0;
                for (int i = 0; i < ytm::kEqPresetCount; i++)
                    if (memcmp(eq.gains_db, ytm::kEqPresets[i].gains, sizeof(eq.gains_db)) == 0) { g_eqPreset = i; break; }
            }
        }
    }
    void exitServices() override {
        ytmcExit();
        fsdevUnmountDevice("sdmc");
    }
    std::unique_ptr<tsl::Gui> loadInitialGui() override { return initially<MainGui>(); }
};

} // namespace

int main(int argc, char **argv) {
    return tsl::loop<YtmOverlay>(argc, argv);
}
