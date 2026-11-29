#include "visualizer.hpp"
#include "app.hpp"
#include "i18n.hpp"
#include "ytm/client.h"
#include "ytm/resolver.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <ctime>

namespace viz {

namespace {

const std::vector<std::string> kSchemes = {"accent", "cover", "rainbow", "white"};
const std::vector<std::string> kOnOff = {"off", "on"};
const std::vector<std::string> kBackdrops = {"gradient", "blurcover", "wallpaper", "video"};

Param intensity() { return {"intensity", 50, 200, 10, 100, {}}; }
Param scheme(int def) { return {"color", 0, 3, 1, def, kSchemes}; }
Param backdrop(int def) { return {"backdrop", 0, 3, 1, def, kBackdrops}; }
Param dim(int def) { return {"dim", 0, 80, 10, def, {}}; }

Color mix(Color a, Color b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return Color{(uint8_t)(a.r + (b.r - a.r) * t), (uint8_t)(a.g + (b.g - a.g) * t), (uint8_t)(a.b + (b.b - a.b) * t), 255};
}

Color hsv(float h, float s, float v, uint8_t a) {
    h = h - std::floor(h);
    float r = std::fabs(h * 6 - 3) - 1, g = 2 - std::fabs(h * 6 - 2), b = 2 - std::fabs(h * 6 - 4);
    auto c = [&](float x) { x = std::clamp(x, 0.0f, 1.0f); return (uint8_t)(((x - 1) * s + 1) * v * 255); };
    return Color{c(r), c(g), c(b), a};
}

SDL_Color sc(Color c) { return SDL_Color{c.r, c.g, c.b, c.a}; }

void geometry(SDL_Renderer *r, const std::vector<SDL_Vertex> &v, bool additive) {
    if (v.empty()) return;
    SDL_SetRenderDrawBlendMode(r, additive ? SDL_BLENDMODE_ADD : SDL_BLENDMODE_BLEND);
    SDL_RenderGeometry(r, nullptr, v.data(), (int)v.size(), nullptr, 0);
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
}

void tri(std::vector<SDL_Vertex> &v, float x0, float y0, Color c0, float x1, float y1, Color c1, float x2, float y2, Color c2) {
    v.push_back({{x0, y0}, sc(c0), {0, 0}});
    v.push_back({{x1, y1}, sc(c1), {0, 0}});
    v.push_back({{x2, y2}, sc(c2), {0, 0}});
}

void quad(std::vector<SDL_Vertex> &v, float ax, float ay, Color ac, float bx, float by, Color bc,
          float cx, float cy, Color cc, float dx, float dy, Color dc) {
    tri(v, ax, ay, ac, bx, by, bc, cx, cy, cc);
    tri(v, ax, ay, ac, cx, cy, cc, dx, dy, dc);
}


} // namespace

const std::vector<Mode> &modes() {
    static const std::vector<Mode> m = {
        {"color", {{"strength", 0, 100, 10, 60, {}}}, false},
        {"blur", {{"blur", 1, 5, 1, 4, {}}, dim(40), {"pulse", 0, 1, 1, 1, kOnOff}}, true},
        {"wallpaper", {{"blur", 0, 5, 1, 2, {}}, dim(40)}, false},
        {"video", {dim(35), {"blur", 0, 5, 1, 0, {}}}, false},
        {"spectrum", {intensity(), {"bars", 16, 64, 16, 48, {}}, scheme(0), {"mirror", 0, 1, 1, 0, kOnOff},
                      {"height", 20, 80, 10, 45, {}}, backdrop(0)}, true},
        {"circle", {intensity(), scheme(2), {"speed", 0, 10, 1, 3, {}}, {"glow", 0, 1, 1, 1, kOnOff}, backdrop(1)}, true},
        {"wave", {intensity(), {"layers", 1, 5, 1, 3, {}}, scheme(2), {"fill", 0, 1, 1, 1, kOnOff}, backdrop(0)}, true},
        {"aurora", {intensity(), {"speed", 1, 10, 1, 4, {}}, scheme(2), backdrop(0)}, true},
        {"clock", {{"24h", 0, 1, 1, 1, kOnOff}, {"seconds", 0, 1, 1, 0, kOnOff}, backdrop(1)}, false},
    };
    return m;
}

const Mode &mode(const std::string &id) {
    for (auto &m : modes()) if (m.id == id) return m;
    return modes()[0];
}

int get(const ytm::Config &cfg, const std::string &m, const std::string &key) {
    for (auto &p : mode(m).params)
        if (p.key == key) {
            auto it = cfg.viz.find(m + "." + key);
            return it == cfg.viz.end() ? p.def : std::clamp(it->second, p.min, p.max);
        }
    return 0;
}

void set(ytm::Config &cfg, const std::string &m, const std::string &key, int value) {
    for (auto &p : mode(m).params)
        if (p.key == key) cfg.viz[m + "." + key] = std::clamp(value, p.min, p.max);
}

std::string valueText(const Param &p, int v) {
    if (!p.names.empty()) return T("viz.v." + p.names[std::clamp(v - p.min, 0, (int)p.names.size() - 1)]);
    if (p.key == "intensity" || p.key == "height" || p.key == "dim" || p.key == "strength") return std::to_string(v) + "%";
    return std::to_string(v);
}

// ------------------------------------------------------------------ state

void Visualizer::update(App &app) {
    uint64_t now = SDL_GetTicks64();
    float dt = m_last ? std::min(0.1f, (now - m_last) / 1000.0f) : 0.016f;
    m_last = now;
    m_phase += dt;
    m_mode = app.cfg.vizMode;
    const Mode &md = mode(m_mode);
    updateVideo(app, m_mode == "video" || (md.audio && get(app.cfg, m_mode, "backdrop") == 3));

    YtmSpectrum s{};
    bool got = md.audio && app.service && R_SUCCEEDED(ytmcGetSpectrum(&s));
    float bass = 0;
    for (int i = 0; i < YTM_SPECTRUM_BANDS; i++) {
        float target = got ? s.bands[i] / 255.0f : 0.0f;
        // Bands below ~-45 dB are mostly noise floor; stretch the useful range.
        target = std::clamp((target - 0.25f) / 0.75f, 0.0f, 1.0f);
        float &b = m_bands[i];
        b = target > b ? b + (target - b) * 0.7f : b + (target - b) * std::min(1.0f, dt * 7.0f);
        m_peak[i] = std::max(b, m_peak[i] - dt * 0.6f);
        if (i < 6) bass += b / 6;
    }
    float lvl = got ? s.level / 255.0f : 0.0f;
    m_level += (lvl - m_level) * std::min(1.0f, dt * 10);
    if (bass > m_bass + 0.12f) m_beat = 1.0f;
    m_bass += (bass - m_bass) * std::min(1.0f, dt * 12);
    m_beat = std::max(0.0f, m_beat - dt * 3.5f);
}

Color Visualizer::colorAt(App &app, int scheme, float t, uint8_t a) const {
    switch (scheme) {
    case 0: return mix(app.th.accent, Color{255, 255, 255, 255}, 0.25f * t).withAlpha(a);
    case 1: {
        Color c = m_cover;
        // keep it vivid: push away from grey
        int mx = std::max({c.r, c.g, c.b});
        float k = mx ? 230.0f / mx : 1.0f;
        Color v{(uint8_t)std::min(255.0f, c.r * k), (uint8_t)std::min(255.0f, c.g * k), (uint8_t)std::min(255.0f, c.b * k), 255};
        return mix(v, Color{255, 255, 255, 255}, 0.3f * t).withAlpha(a);
    }
    case 2: return hsv(t + m_phase * 0.05f, 0.85f, 1.0f, a);
    default: return Color{255, 255, 255, a};
    }
}

// ------------------------------------------------------------------ backgrounds

void Visualizer::gradientBg(App &app, const Layout &l, int strength) {
    const Theme &th = app.th;
    Color grey = th.light ? rgb(0xBDBDBD) : rgb(0x3A3A3A);
    Color tint = m_haveCover ? (th.light ? mix(m_cover, rgb(0xFFFFFF), 0.55f) : mix(m_cover, rgb(0x000000), 0.45f)) : grey;
    Color base = mix(grey, tint, strength / 100.0f);
    m_bg = mix(m_bg, base, 0.08f);
    app.gfx.gradient(0, 0, l.areaW, l.areaH, m_bg, mix(m_bg, th.bg, 0.85f));
}

void Visualizer::backdrop(App &app, const std::string &cover, const Layout &l, int kind, int dimPct) {
    bool ok = false;
    if (kind == 1 && !cover.empty()) {
        int blur = m_mode == "blur" ? get(app.cfg, "blur", "blur") : 4;
        bool pulse = m_mode == "blur" ? get(app.cfg, "blur", "pulse") != 0 : false;
        float zoom = 1.15f + (pulse ? 0.08f * m_bass + 0.04f * m_beat : 0.0f);
        ok = app.drawBlurred(blur, [&](int w, int h) {
            int zw = (int)(w * zoom), zh = (int)(h * zoom);
            return app.gfx.image(cover, (w - zw) / 2, (h - zh) / 2, zw, zh, Color{0, 0, 0, 255});
        });
    } else if (kind == 2) {
        int blur = m_mode == "wallpaper" ? get(app.cfg, "wallpaper", "blur") : 3;
        ok = app.drawBlurred(blur, [&](int w, int h) { return app.bg.draw(app.renderer(), w, h); });
    }
    if (!ok) { gradientBg(app, l, 60); return; }
    m_bg = mix(m_bg, m_cover, 0.05f);
    app.gfx.rect(0, 0, l.areaW, l.areaH, Color{0, 0, 0, (uint8_t)(dimPct * 255 / 100)});
}

bool Visualizer::drawBack(App &app, const std::string &cover, const Layout &l) {
    Color avg;
    if (!cover.empty() && app.gfx.imageColor(cover, avg)) { m_cover = mix(m_cover, avg, 0.1f); m_haveCover = true; }
    const std::string &m = m_mode.empty() ? app.cfg.vizMode : m_mode;
    if (m == "blur") { backdrop(app, cover, l, 1, get(app.cfg, m, "dim")); return false; }
    if (m == "wallpaper") { backdrop(app, cover, l, 2, get(app.cfg, m, "dim")); return false; }
    if (m == "video") {
        if (!drawVideo(app, l, get(app.cfg, m, "dim"))) backdrop(app, cover, l, 1, 45);
        return false;
    }
    if (m == "clock") {
        int bd = get(app.cfg, m, "backdrop");
        if (bd == 3) { if (!drawVideo(app, l, 60)) backdrop(app, cover, l, 1, 60); }
        else if (bd == 0) gradientBg(app, l, 60);
        else backdrop(app, cover, l, bd, 60);
        clock(app, l);
        return true;   // the clock takes the cover's place
    }
    if (m == "color" || !mode(m).audio || mode(m).id != m) { gradientBg(app, l, get(app.cfg, "color", "strength")); return false; }

    int bd = get(app.cfg, m, "backdrop");
    if (bd == 3) { if (!drawVideo(app, l, 55)) backdrop(app, cover, l, 1, 55); }
    else if (bd == 0) gradientBg(app, l, 60);
    else backdrop(app, cover, l, bd, 55);
    if (m == "spectrum") spectrum(app, l);
    else if (m == "wave") wave(app, l);
    else if (m == "aurora") aurora(app, l);
    else if (m == "circle") { circle(app, cover, l); return true; }
    return false;
}

void Visualizer::drawFront(App &, const std::string &, const Layout &) {}

// ------------------------------------------------------------------ clock

void Visualizer::clock(App &app, const Layout &l) {
    Gfx &g = app.gfx;
    time_t t = time(nullptr);
    struct tm lt;
    localtime_r(&t, &lt);
    bool h24 = get(app.cfg, "clock", "24h") != 0, secs = get(app.cfg, "clock", "seconds") != 0;
    int hour = lt.tm_hour;
    std::string ampm;
    if (!h24) { ampm = hour < 12 ? "AM" : "PM"; hour = hour % 12; if (!hour) hour = 12; }
    char tbuf[16];
    if (secs) snprintf(tbuf, sizeof(tbuf), h24 ? "%02d:%02d:%02d" : "%d:%02d:%02d", hour, lt.tm_min, lt.tm_sec);
    else snprintf(tbuf, sizeof(tbuf), h24 ? "%02d:%02d" : "%d:%02d", hour, lt.tm_min);
    // Date: "Sunday, 29 November 2026" in the app language.
    std::string date = T("date.day" + std::to_string(lt.tm_wday)) + ", " + std::to_string(lt.tm_mday) + " " +
                       T("date.month" + std::to_string(lt.tm_mon)) + " " + std::to_string(lt.tm_year + 1900);

    int cx = l.artX + l.artS / 2, cy = l.artY + l.artS / 2;
    int size = secs ? 96 : 128;
    while (size > 40 && g.measure(tbuf, size) > l.artS + 120) size -= 8;
    int th = g.lineHeight(size), dh = g.lineHeight(26);
    int top = cy - (th + 6 + dh) / 2;
    Color white = rgb(0xFFFFFF), soft = Color{255, 255, 255, 190}, shadow = Color{0, 0, 0, 90};
    g.text(tbuf, cx + 2, top + 3, size, shadow, 0, Align::Center);
    int w = g.text(tbuf, cx, top, size, white, 0, Align::Center);
    if (!ampm.empty()) g.text(ampm, cx + w / 2 + 8, top + th - g.lineHeight(26) - th / 8, 26, soft);
    g.text(date, cx + 1, top + th + 7, 26, shadow, l.artS + 160, Align::Center);
    g.text(date, cx, top + th + 6, 26, soft, l.artS + 160, Align::Center);
}

// ------------------------------------------------------------------ music video

void Visualizer::updateVideo(App &app, bool wanted) {
    const YtmStatus &s = app.status;
    std::string id = (wanted && s.queue_index >= 0 && s.track.source == YtmSource_Stream) ? std::string(s.track.id) : "";
    if (id != m_videoFor) {
        m_videoFor = id;
        m_videoOk = false;
        m_video.clear();
        m_req.reset();
        if (id.empty() || !app.online) return;
        auto req = std::make_shared<VideoReq>();
        req->id = id;
        m_req = req;
        ytm::Config cfg = app.cfg;
        app.async([req, cfg] {
                      ytm::StreamInfo si;
                      // 360p H.264 keeps software decoding light on the Switch CPU.
                      if (ytm::resolveVideo(req->id, cfg, 360, si) && si.isMusicVideo) {
                          req->url = si.url; req->ua = si.userAgent; req->size = si.contentLength; req->ok = true;
                      }
                  },
                  [req] { req->done = true; });
    }
    if (m_req && m_req->done) {
        if (m_req->ok && m_req->id == m_videoFor) {
            m_video.loadUrl(m_req->url, m_req->ua, m_req->size, s.position_ms);
            m_videoOk = true;
        }
        m_req.reset();
    }
}

bool Visualizer::drawVideo(App &app, const Layout &l, int dimPct) {
    if (!m_videoOk) return false;
    int blur = m_mode == "video" ? get(app.cfg, "video", "blur") : 2;
    bool ok = app.drawBlurred(blur, [&](int w, int h) { return m_video.draw(app.renderer(), w, h); });
    if (!ok) return false;
    app.gfx.rect(0, 0, l.areaW, l.areaH, Color{0, 0, 0, (uint8_t)(dimPct * 255 / 100)});
    return true;
}

// ------------------------------------------------------------------ circle waves
// A thin glowing white ring with soft coloured blobs that swell in and out of
// it with the music (three overlapping colour layers).

void Visualizer::circle(App &app, const std::string &cover, const Layout &l) {
    float amp = get(app.cfg, "circle", "intensity") / 100.0f;
    int sch = get(app.cfg, "circle", "color");
    float speed = get(app.cfg, "circle", "speed") * 0.08f;
    bool glow = get(app.cfg, "circle", "glow") != 0;
    float cx = l.artX + l.artS / 2.0f, cy = l.artY + l.artS / 2.0f - 10;
    float R = l.artS * 0.40f;
    const int K = 200;
    const float TAU = 2.0f * (float)M_PI;

    // Layer colours: three distinct hues per scheme.
    auto layerColor = [&](int j) -> Color {
        switch (sch) {
        case 0: return colorAt(app, 0, j * 0.35f, 255);
        case 1: return colorAt(app, 1, j * 0.35f, 255);
        case 3: return Color{(uint8_t)(255 - j * 30), (uint8_t)(255 - j * 30), 255, 255};
        default: {
            static const float hues[3] = {0.88f, 0.14f, 0.52f};   // magenta, yellow, cyan
            return hsv(hues[j] + m_phase * 0.01f, 0.8f, 1.0f, 255);
        }
        }
    };
    // Smooth bump of half-width w (radians) around 0.
    auto bump = [](float d, float w) {
        d = std::fabs(std::remainder(d, 2.0f * (float)M_PI));
        if (d >= w) return 0.0f;
        float x = d / w;
        return 0.5f + 0.5f * std::cos(x * (float)M_PI);
    };
    std::vector<SDL_Vertex> v;
    for (int j = 2; j >= 0; j--) {
        // 4 blobs per layer at fixed spots that drift around the ring.
        float dir = j == 1 ? -1.0f : 1.0f;
        float rot = m_phase * speed * dir * (0.6f + 0.25f * j);
        float pos[4], a[4], w[4];
        for (int k = 0; k < 4; k++) {
            pos[k] = rot + (k * 0.25f + j * 0.083f) * TAU + 0.4f * std::sin(m_phase * 0.3f + k + j);
            int band = std::min(YTM_SPECTRUM_BANDS - 1, j * 10 + k * 3 + 1);   // layer 0 bass .. layer 2 highs
            a[k] = std::min(1.3f, m_bands[band] * amp * (1.0f + 0.4f * m_beat));
            w[k] = 0.32f + 0.12f * std::sin(m_phase * 0.7f + k * 1.7f + j);
        }
        Color c = layerColor(j).withAlpha(235);
        float prevIn = 0, prevOut = 0, prevA = 0;
        for (int i = 0; i <= K; i++) {
            float th = i * TAU / K;
            float d = 0;
            for (int k = 0; k < 4; k++) d += a[k] * bump(th - pos[k], w[k]);
            d = std::min(d, 1.4f);
            float out = R + 2 + d * R * 0.42f, in = R - 2 - d * R * 0.12f;
            if (i > 0 && (d > 0.01f || prevOut > R + 3)) {
                float ca = std::cos(prevA), sa = std::sin(prevA), cb = std::cos(th), sb = std::sin(th);
                quad(v, cx + ca * prevIn, cy + sa * prevIn, c, cx + ca * prevOut, cy + sa * prevOut, c,
                     cx + cb * out, cy + sb * out, c, cx + cb * in, cy + sb * in, c);
            }
            prevIn = in; prevOut = out; prevA = th;
        }
    }
    geometry(app.renderer(), v, false);

    // Cover inside the ring.
    int rr = (int)(R - 10);
    if (!app.gfx.imageRound(cover, (int)cx, (int)cy, rr, app.th.surface)) {
        int lh = rr, lw = 302 * lh / 329;
        app.gfx.asset("logo.png", (int)cx - lw / 2, (int)cy - lh / 2, lw, lh);
    }
    // Glowing white ring on top.
    int ri = (int)R;
    if (glow)
        for (int g = 4; g >= 1; g--)
            app.gfx.rrectOutline(ri * -1 + (int)cx - g * 3, (int)cy - ri - g * 3, 2 * ri + g * 6, 2 * ri + g * 6, ri + g * 3, 3,
                                 Color{255, 255, 255, (uint8_t)(22 + 10 * m_level)});
    app.gfx.rrectOutline((int)cx - ri - 3, (int)cy - ri - 3, 2 * ri + 6, 2 * ri + 6, ri + 3, 6, Color{255, 255, 255, 245});
}

// ------------------------------------------------------------------ effects

void Visualizer::spectrum(App &app, const Layout &l) {
    int n = get(app.cfg, "spectrum", "bars");
    float amp = get(app.cfg, "spectrum", "intensity") / 100.0f;
    int sch = get(app.cfg, "spectrum", "color");
    bool mirror = get(app.cfg, "spectrum", "mirror") != 0;
    float maxH = l.areaH * get(app.cfg, "spectrum", "height") / 100.0f;
    int x0 = 40, w = l.areaW - 80;
    float slot = (float)w / n, bw = std::max(2.0f, slot * 0.68f);
    int used = YTM_SPECTRUM_BANDS * 7 / 8;   // top bands are mostly empty
    for (int i = 0; i < n; i++) {
        int k = mirror ? std::abs(2 * i - (n - 1)) * used / (2 * n) : i * used / n;
        int k2 = std::max(k + 1, mirror ? k + used / (2 * n) : (i + 1) * used / n);
        float v = 0, pk = 0;
        for (int j = k; j < k2 && j < YTM_SPECTRUM_BANDS; j++) { v = std::max(v, m_bands[j]); pk = std::max(pk, m_peak[j]); }
        int h = std::max(3, (int)(std::min(1.0f, v * amp) * maxH));
        int x = x0 + (int)(i * slot + (slot - bw) / 2);
        float t = (float)i / std::max(1, n - 1);
        Color c = colorAt(app, sch, t, 210);
        app.gfx.rect(x, l.areaH - 6 - h, (int)bw, h, c);
        int ph = (int)(std::min(1.0f, pk * amp) * maxH);
        app.gfx.rect(x, l.areaH - 12 - ph, (int)bw, 3, c.withAlpha(160));
    }
}

void Visualizer::wave(App &app, const Layout &l) {
    int layers = get(app.cfg, "wave", "layers");
    float amp = get(app.cfg, "wave", "intensity") / 100.0f;
    int sch = get(app.cfg, "wave", "color");
    bool fill = get(app.cfg, "wave", "fill") != 0;
    const int P = 96, used = 44;
    std::vector<SDL_Vertex> v;
    for (int j = layers - 1; j >= 0; j--) {
        float baseY = l.areaH - 20 - j * 26;
        float H = l.areaH * (0.34f - j * 0.04f);
        auto yAt = [&](int k) {
            float t = (float)k / (P - 1);
            float f = t * (used - 1);
            int i = (int)f;
            float fr = f - i;
            float b = m_bands[i] + (m_bands[std::min(used - 1, i + 1)] - m_bands[i]) * fr;
            float wob = std::sin(t * 9.0f + m_phase * (1.2f + j * 0.4f) + j) * 0.06f;
            return baseY - std::max(0.02f, std::min(1.2f, b * amp + wob + 0.04f)) * H;
        };
        for (int k = 0; k + 1 < P; k++) {
            float x0 = l.areaW * (float)k / (P - 1), x1 = l.areaW * (float)(k + 1) / (P - 1);
            float y0 = yAt(k), y1 = yAt(k + 1);
            float t = (float)k / P + j * 0.18f;
            Color top = colorAt(app, sch, t, (uint8_t)(fill ? 150 - j * 20 : 230));
            if (fill) {
                Color bot = colorAt(app, sch, t, 0);
                quad(v, x0, y0, top, x1, y1, top, x1, (float)l.areaH, bot, x0, (float)l.areaH, bot);
            } else {
                quad(v, x0, y0 - 2, top, x1, y1 - 2, top, x1, y1 + 2, top, x0, y0 + 2, top);
            }
        }
    }
    geometry(app.renderer(), v, fill);
}

void Visualizer::aurora(App &app, const Layout &l) {
    float amp = get(app.cfg, "aurora", "intensity") / 100.0f;
    float speed = get(app.cfg, "aurora", "speed") * 0.12f;
    int sch = get(app.cfg, "aurora", "color");
    std::vector<SDL_Vertex> v;
    const int P = 80;
    for (int r = 0; r < 3; r++) {
        float cyBase = l.areaH * (0.28f + 0.18f * r);
        float thick = 70 + 110 * std::min(1.2f, m_level * amp) + 40 * m_beat;
        auto yAt = [&](float t) {
            return cyBase + std::sin(t * 6.0f + m_phase * speed * (1 + r * 0.3f) + r * 2.0f) * (40 + 60 * m_bass * amp)
                          + std::sin(t * 13.0f - m_phase * speed * 1.7f + r) * 18;
        };
        for (int k = 0; k + 1 < P; k++) {
            float t0 = (float)k / (P - 1), t1 = (float)(k + 1) / (P - 1);
            float x0 = l.areaW * t0, x1 = l.areaW * t1, y0 = yAt(t0), y1 = yAt(t1);
            int band = std::min(YTM_SPECTRUM_BANDS - 1, (int)(t0 * 40));
            float e = 0.5f + std::min(1.0f, m_bands[band] * amp);
            Color mid = colorAt(app, sch, t0 * 0.6f + r * 0.25f, (uint8_t)std::min(200.0f, 70 * e + 30));
            Color mid1 = colorAt(app, sch, t1 * 0.6f + r * 0.25f, (uint8_t)std::min(200.0f, 70 * e + 30));
            Color z = mid.withAlpha(0), z1 = mid1.withAlpha(0);
            quad(v, x0, y0 - thick, z, x1, y1 - thick, z1, x1, y1, mid1, x0, y0, mid);
            quad(v, x0, y0, mid, x1, y1, mid1, x1, y1 + thick * 0.5f, z1, x0, y0 + thick * 0.5f, z);
        }
    }
    geometry(app.renderer(), v, true);
}

} // namespace viz
