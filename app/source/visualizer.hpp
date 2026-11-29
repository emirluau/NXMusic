// Full-screen player visualizers. Audio-reactive modes read the live spectrum
// the background service computes (ytmcGetSpectrum).
#pragma once
#include "gfx.hpp"
#include "background.hpp"
#include <memory>
#include "ytm/config.hpp"
#include "ytm/ipc.h"
#include <string>
#include <vector>

class App;

namespace viz {

struct Param {
    std::string key;                    // config key part ("intensity")
    int min, max, step, def;
    std::vector<std::string> names;     // optional value names (i18n keys "viz.v.<name>")
};
struct Mode {
    std::string id;                     // i18n "viz.<id>"
    std::vector<Param> params;
    bool audio;                         // needs the spectrum
};

const std::vector<Mode> &modes();
const Mode &mode(const std::string &id);
int  get(const ytm::Config &cfg, const std::string &mode, const std::string &key);
void set(ytm::Config &cfg, const std::string &mode, const std::string &key, int value);
std::string valueText(const Param &p, int v);   // "Rainbow", "On", "120%" ...

// Where the full-screen player puts the cover; modes draw around it.
struct Layout { int artX, artY, artS, areaW, areaH; };

class Visualizer {
public:
    // Call once per frame while the player is visible.
    void update(App &app);
    // Background (+ effects behind the cover). Returns true when the mode
    // draws the cover itself (round cover in the circle mode).
    bool drawBack(App &app, const std::string &cover, const Layout &l);
    // Effects in front of the cover (circle ring etc.).
    void drawFront(App &app, const std::string &cover, const Layout &l);
    Color baseColor() const { return m_bg; }

private:
    Color colorAt(App &app, int scheme, float t, uint8_t a) const;   // t 0..1 along the effect
    void backdrop(App &app, const std::string &cover, const Layout &l, int kind, int dim);
    void gradientBg(App &app, const Layout &l, int strength);
    void spectrum(App &app, const Layout &l);
    void circle(App &app, const std::string &cover, const Layout &l);
    void clock(App &app, const Layout &l);
    bool drawVideo(App &app, const Layout &l, int dimPct);
    void updateVideo(App &app, bool wanted);
    void wave(App &app, const Layout &l);
    void aurora(App &app, const Layout &l);

    float m_bands[YTM_SPECTRUM_BANDS] = {};
    float m_peak[YTM_SPECTRUM_BANDS] = {};
    float m_level = 0, m_bass = 0, m_beat = 0;
    float m_phase = 0;
    uint64_t m_last = 0;
    uint32_t m_seq = 0;
    Color m_bg{58, 58, 58, 255}, m_cover{120, 120, 120, 255};
    bool m_haveCover = false;
    std::string m_mode;
    // Music video of the current track (backdrop), resolved on the worker.
    struct VideoReq { std::string id; bool done = false, ok = false; std::string url, ua; int64_t size = -1; };
    std::shared_ptr<VideoReq> m_req;
    std::string m_videoFor;      // track id the video belongs to
    bool m_videoOk = false;
    Background m_video;
};

} // namespace viz
