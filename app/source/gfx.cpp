#include "ytm/embedded_art.hpp"
#include "gfx.hpp"
#include "qrcodegen.hpp"
#include <SDL2/SDL_image.h>
#include <switch.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include "ytm/http.hpp"

uint32_t utf8Next(const std::string &s, size_t &i) {
    unsigned char c = (unsigned char)s[i];
    uint32_t cp; int extra;
    if (c < 0x80) { cp = c; extra = 0; }
    else if ((c >> 5) == 6) { cp = c & 0x1F; extra = 1; }
    else if ((c >> 4) == 14) { cp = c & 0x0F; extra = 2; }
    else if ((c >> 3) == 30) { cp = c & 0x07; extra = 3; }
    else { i++; return 0xFFFD; }
    i++;
    for (int k = 0; k < extra && i < s.size(); k++, i++) cp = (cp << 6) | ((unsigned char)s[i] & 0x3F);
    return cp;
}

static SDL_Texture *makeAlphaTexture(SDL_Renderer *r, int size, const std::function<float(float, float)> &alphaAt) {
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, size, size, 32, SDL_PIXELFORMAT_RGBA32);
    uint32_t *px = (uint32_t *)s->pixels;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            float a = std::clamp(alphaAt(x + 0.5f, y + 0.5f), 0.0f, 1.0f);
            px[y * (s->pitch / 4) + x] = SDL_MapRGBA(s->format, 255, 255, 255, (uint8_t)(a * 255));
        }
    SDL_Texture *t = SDL_CreateTextureFromSurface(r, s);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_FreeSurface(s);
    return t;
}

bool Gfx::init(SDL_Renderer *r) {
    m_r = r;
    if (TTF_Init() != 0) return false;
    IMG_Init(IMG_INIT_JPG | IMG_INIT_PNG | IMG_INIT_WEBP);

    // System shared fonts, in fallback order.
    const PlSharedFontType order[] = {PlSharedFontType_Standard, PlSharedFontType_NintendoExt,
                                      PlSharedFontType_ChineseSimplified, PlSharedFontType_ExtChineseSimplified,
                                      PlSharedFontType_ChineseTraditional, PlSharedFontType_KO};
    for (auto t : order) {
        PlFontData fd;
        if (R_SUCCEEDED(plGetSharedFontByType(&fd, t))) m_fontData.push_back({fd.address, fd.size});
    }
    if (m_fontData.empty()) return false;

    const float R = 64.0f;
    m_circle = makeAlphaTexture(r, 128, [R](float x, float y) {
        float d = std::sqrt((x - R) * (x - R) + (y - R) * (y - R));
        return R - d + 0.5f;
    });

    m_imgRun = true;
    for (int i = 0; i < 3; i++) m_imgThreads.emplace_back([this] { imageWorker(); });
    return true;
}

void Gfx::shutdown() {
    m_imgRun = false;
    m_imgCv.notify_all();
    for (auto &t : m_imgThreads) t.join();
    m_imgThreads.clear();
    for (auto &d : m_imgDone) SDL_FreeSurface(d.second);
    clearImageCache();
    for (auto &kv : m_text) SDL_DestroyTexture(kv.second.tex);
    m_text.clear();
    for (auto &kv : m_assets) if (kv.second) SDL_DestroyTexture(kv.second);
    m_assets.clear();
    for (auto &kv : m_rings) SDL_DestroyTexture(kv.second);
    if (m_circle) SDL_DestroyTexture(m_circle);
    for (auto &kv : m_fonts) for (auto *f : kv.second.fonts) if (f) TTF_CloseFont(f);
    m_fonts.clear();
    IMG_Quit();
    TTF_Quit();
}

TTF_Font *Gfx::font(int size, int idx) {
    // Bold faces live in their own cache slots (synthetic bold via SDL_ttf).
    FontSet &fs = m_fonts[m_bold ? -size : size];
    if (fs.fonts.empty()) fs.fonts.resize(m_fontData.size(), nullptr);
    if (idx < 0 || idx >= (int)fs.fonts.size()) return nullptr;
    if (!fs.fonts[idx]) {
        SDL_RWops *rw = SDL_RWFromConstMem(m_fontData[idx].first, (int)m_fontData[idx].second);
        fs.fonts[idx] = TTF_OpenFontRW(rw, 1, size);
        if (fs.fonts[idx] && m_bold) TTF_SetFontStyle(fs.fonts[idx], TTF_STYLE_BOLD);
    }
    return fs.fonts[idx];
}

void Gfx::beginFrame() {
    m_frame++;
    // Upload finished thumbnails (a few per frame to avoid hitches).
    std::vector<std::pair<std::string, SDL_Surface *>> done;
    {
        std::lock_guard<std::mutex> lk(m_imgMtx);
        size_t n = std::min<size_t>(m_imgDone.size(), 6);
        done.assign(m_imgDone.begin(), m_imgDone.begin() + n);
        m_imgDone.erase(m_imgDone.begin(), m_imgDone.begin() + n);
    }
    for (auto &d : done) {
        auto it = m_images.find(d.first);
        if (it == m_images.end()) { if (d.second) SDL_FreeSurface(d.second); continue; }
        if (d.second) {
            it->second.tex = SDL_CreateTextureFromSurface(m_r, d.second);
            SDL_FreeSurface(d.second);
            it->second.state = it->second.tex ? 1 : 2;
        } else {
            it->second.state = 2;
        }
    }
    // LRU eviction
    if (m_images.size() > 180) {
        std::vector<std::pair<uint64_t, std::string>> ready;
        for (auto &kv : m_images) if (kv.second.state != 0 && kv.second.used + 2 < m_frame) ready.push_back({kv.second.used, kv.first});
        std::sort(ready.begin(), ready.end());
        for (size_t i = 0; i < ready.size() && m_images.size() > 140; i++) {
            auto it = m_images.find(ready[i].second);
            if (it->second.tex) SDL_DestroyTexture(it->second.tex);
            m_images.erase(it);
        }
    }
    if (m_text.size() > 600) {
        std::vector<std::pair<uint64_t, std::string>> all;
        for (auto &kv : m_text) all.push_back({kv.second.used, kv.first});
        std::sort(all.begin(), all.end());
        for (size_t i = 0; i < 250; i++) {
            auto it = m_text.find(all[i].second);
            SDL_DestroyTexture(it->second.tex);
            m_text.erase(it);
        }
    }
}

// ------------------------------------------------------------------ shapes

void Gfx::rect(int x, int y, int w, int h, Color c) {
    SDL_SetRenderDrawBlendMode(m_r, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(m_r, c.r, c.g, c.b, c.a);
    SDL_Rect rc{x, y, w, h};
    SDL_RenderFillRect(m_r, &rc);
}

void Gfx::rrect(int x, int y, int w, int h, int r, Color c) {
    r = std::min({r, w / 2, h / 2});
    if (r <= 0) { rect(x, y, w, h, c); return; }
    SDL_SetTextureColorMod(m_circle, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(m_circle, c.a);
    SDL_Rect q[4] = {{0, 0, 64, 64}, {64, 0, 64, 64}, {0, 64, 64, 64}, {64, 64, 64, 64}};
    SDL_Rect d[4] = {{x, y, r, r}, {x + w - r, y, r, r}, {x, y + h - r, r, r}, {x + w - r, y + h - r, r, r}};
    for (int i = 0; i < 4; i++) SDL_RenderCopy(m_r, m_circle, &q[i], &d[i]);
    rect(x + r, y, w - 2 * r, h, c);
    rect(x, y + r, r, h - 2 * r, c);
    rect(x + w - r, y + r, r, h - 2 * r, c);
}

SDL_Texture *Gfx::ringTexture(int radius, int thickness) {
    auto key = std::make_pair(radius, thickness);
    auto it = m_rings.find(key);
    if (it != m_rings.end()) return it->second;
    float R = (float)radius, T = (float)thickness;
    SDL_Texture *t = makeAlphaTexture(m_r, radius * 2, [R, T](float x, float y) {
        float d = std::sqrt((x - R) * (x - R) + (y - R) * (y - R));
        float outer = R - d + 0.5f;
        float inner = d - (R - T) + 0.5f;
        return std::min(outer, inner);
    });
    m_rings[key] = t;
    return t;
}

void Gfx::rrectOutline(int x, int y, int w, int h, int r, int t, Color c) {
    r = std::max(std::min({r, w / 2, h / 2}), t);
    SDL_Texture *ring = ringTexture(r, t);
    SDL_SetTextureColorMod(ring, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(ring, c.a);
    SDL_Rect q[4] = {{0, 0, r, r}, {r, 0, r, r}, {0, r, r, r}, {r, r, r, r}};
    SDL_Rect d[4] = {{x, y, r, r}, {x + w - r, y, r, r}, {x, y + h - r, r, r}, {x + w - r, y + h - r, r, r}};
    for (int i = 0; i < 4; i++) SDL_RenderCopy(m_r, ring, &q[i], &d[i]);
    rect(x + r, y, w - 2 * r, t, c);
    rect(x + r, y + h - t, w - 2 * r, t, c);
    rect(x, y + r, t, h - 2 * r, c);
    rect(x + w - t, y + r, t, h - 2 * r, c);
}

void Gfx::circle(int cx, int cy, int radius, Color c) { rrect(cx - radius, cy - radius, radius * 2, radius * 2, radius, c); }

// ------------------------------------------------------------------ text

int Gfx::lineHeight(int size) {
    TTF_Font *f = font(size, 0);
    return f ? TTF_FontHeight(f) : size;
}

void Gfx::setScale(float s) {
    m_scale = s;
    SDL_RenderSetScale(m_r, s, s);
}

int Gfx::measure(const std::string &s, int size) {
    if (s.empty()) return 0;
    int ps = std::max(1, (int)std::lround(size * m_scale));
    std::string key = std::to_string(m_bold ? -ps : ps) + "\x01" + s;
    auto it = m_text.find(key);
    if (it != m_text.end()) return (int)std::lround(it->second.w / m_scale);
    int w = 0, h = 0;
    TTF_Font *f = font(ps, 0);
    if (f) TTF_SizeUTF8(f, s.c_str(), &w, &h);
    return (int)std::lround(w / m_scale);
}

std::string Gfx::ellipsize(const std::string &s, int size, int maxW) {
    if (maxW <= 0 || measure(s, size) <= maxW) return s;
    std::vector<size_t> bounds;
    for (size_t i = 0; i < s.size();) { bounds.push_back(i); utf8Next(s, i); }
    bounds.push_back(s.size());
    size_t lo = 0, hi = bounds.size() - 1;
    while (lo < hi) {
        size_t mid = (lo + hi + 1) / 2;
        if (measure(s.substr(0, bounds[mid]) + "\xE2\x80\xA6", size) <= maxW) lo = mid; else hi = mid - 1;
    }
    std::string out = s.substr(0, bounds[lo]);
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out + "\xE2\x80\xA6";
}

SDL_Texture *Gfx::renderText(const std::string &s, int size, int &outW, int &outH) {
    // Split into runs per font so CJK/Korean/button glyphs render via fallbacks.
    struct Run { int font; std::string text; };
    std::vector<Run> runs;
    for (size_t i = 0; i < s.size();) {
        size_t start = i;
        uint32_t cp = utf8Next(s, i);
        int fi = -1;
        for (int k = 0; k < (int)m_fontData.size(); k++) {
            TTF_Font *f = font(size, k);
            if (f && TTF_GlyphIsProvided32(f, cp)) { fi = k; break; }
        }
        // No font has it (emoji, rare symbols): leave it out instead of drawing a box.
        if (fi < 0) { if (cp < 0x80) fi = 0; else continue; }
        if (runs.empty() || runs.back().font != fi) runs.push_back({fi, ""});
        runs.back().text.append(s, start, i - start);
    }
    TTF_Font *base = font(size, 0);
    int baseAscent = TTF_FontAscent(base);
    std::vector<std::pair<SDL_Surface *, int>> surfaces;
    int totalW = 0, maxH = TTF_FontHeight(base);
    for (auto &r : runs) {
        TTF_Font *f = font(size, r.font);
        SDL_Surface *surf = TTF_RenderUTF8_Blended(f, r.text.c_str(), SDL_Color{255, 255, 255, 255});
        if (!surf) continue;
        int yoff = baseAscent - TTF_FontAscent(f);
        surfaces.push_back({surf, yoff});
        totalW += surf->w;
        maxH = std::max(maxH, surf->h + std::max(0, yoff));
    }
    if (surfaces.empty()) return nullptr;
    SDL_Surface *out;
    if (surfaces.size() == 1 && surfaces[0].second == 0) {
        out = surfaces[0].first;
    } else {
        out = SDL_CreateRGBSurfaceWithFormat(0, totalW, maxH, 32, SDL_PIXELFORMAT_RGBA32);
        SDL_FillRect(out, nullptr, SDL_MapRGBA(out->format, 255, 255, 255, 0));
        int x = 0;
        for (auto &p : surfaces) {
            SDL_SetSurfaceBlendMode(p.first, SDL_BLENDMODE_NONE);
            SDL_Rect dst{x, std::max(0, p.second), p.first->w, p.first->h};
            SDL_BlitSurface(p.first, nullptr, out, &dst);
            x += p.first->w;
            SDL_FreeSurface(p.first);
        }
    }
    SDL_Texture *t = SDL_CreateTextureFromSurface(m_r, out);
    outW = out->w; outH = out->h;
    SDL_FreeSurface(out);
    if (t) SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    return t;
}

int Gfx::text(const std::string &str, int x, int y, int size, Color c, int maxW, Align a) {
    if (str.empty()) return 0;
    std::string s = maxW > 0 ? ellipsize(str, size, maxW) : str;
    int ps = std::max(1, (int)std::lround(size * m_scale));
    std::string key = std::to_string(m_bold ? -ps : ps) + "\x01" + s;
    auto it = m_text.find(key);
    if (it == m_text.end()) {
        TextEntry e{};
        e.tex = renderText(s, ps, e.w, e.h);
        if (!e.tex) return 0;
        it = m_text.emplace(key, e).first;
    }
    TextEntry &e = it->second;
    e.used = m_frame;
    float lw = e.w / m_scale, lh = e.h / m_scale;
    float dx = (float)x;
    if (a == Align::Center) dx = x - lw / 2;
    else if (a == Align::Right) dx = x - lw;
    SDL_SetTextureColorMod(e.tex, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(e.tex, c.a);
    SDL_FRect dst{dx, (float)y, lw, lh};
    SDL_RenderCopyF(m_r, e.tex, nullptr, &dst);
    return (int)std::lround(lw);
}

// ------------------------------------------------------------------ images

void Gfx::imageWorker() {
    while (m_imgRun) {
        std::string src;
        {
            std::unique_lock<std::mutex> lk(m_imgMtx);
            m_imgCv.wait(lk, [&] { return !m_imgRun || !m_imgQueue.empty(); });
            if (!m_imgRun) return;
            src = m_imgQueue.front();
            m_imgQueue.pop_front();
        }
        std::string data;
        if (src.rfind("http", 0) == 0) {
            ytm::http::Request req;
            req.url = src;
            req.timeoutSec = 15;
            req.headers = {"Accept: image/jpeg,image/png,image/webp,*/*"};
            auto resp = ytm::http::perform(req);
            if (resp.ok()) data = std::move(resp.body);
        } else if (ytm::isAudioPath(src)) {
            ytm::readEmbeddedArt(src, data);   // cover stored in the song file
        } else {
            FILE *f = fopen(src.c_str(), "rb");
            if (f) {
                char buf[16384]; size_t n;
                while ((n = fread(buf, 1, sizeof(buf), f)) > 0) data.append(buf, n);
                fclose(f);
            }
        }
        SDL_Surface *surf = nullptr;
        if (!data.empty()) {
            SDL_RWops *rw = SDL_RWFromConstMem(data.data(), (int)data.size());
            surf = IMG_Load_RW(rw, 1);
        }
        Color avg{40, 40, 40, 255}, vivid{};
        bool haveVivid = false;
        if (surf) {
            // Average colour (sampled) for backgrounds behind the cover.
            SDL_Surface *rgba = SDL_ConvertSurfaceFormat(surf, SDL_PIXELFORMAT_RGBA32, 0);
            if (rgba) {
                uint64_t r = 0, g = 0, b = 0, n = 0;
                double vr = 0, vg = 0, vb = 0, vw = 0;   // saturation-weighted ("vivid") colour
                SDL_LockSurface(rgba);
                for (int yy = 0; yy < rgba->h; yy += 8) {
                    const uint8_t *row = (const uint8_t *)rgba->pixels + yy * rgba->pitch;
                    for (int xx = 0; xx < rgba->w; xx += 8) {
                        int pr = row[xx * 4], pg = row[xx * 4 + 1], pb = row[xx * 4 + 2];
                        r += pr; g += pg; b += pb; n++;
                        int mx = std::max({pr, pg, pb}), mn = std::min({pr, pg, pb});
                        if (mx < 60) continue;
                        double sat = (mx - mn) / (double)mx, w = sat * sat * sat * (mx / 255.0);
                        vr += pr * w; vg += pg * w; vb += pb * w; vw += w;
                    }
                }
                if (vw > 0.5) {
                    // Normalise brightness so the accent stays readable on dark and light themes.
                    double cr = vr / vw, cg = vg / vw, cb = vb / vw, mx = std::max({cr, cg, cb, 1.0});
                    double k = 225.0 / mx;
                    vivid = Color{(uint8_t)std::min(255.0, cr * k), (uint8_t)std::min(255.0, cg * k), (uint8_t)std::min(255.0, cb * k), 255};
                    haveVivid = true;
                }
                SDL_UnlockSurface(rgba);
                SDL_FreeSurface(rgba);
                if (n) avg = Color{(uint8_t)(r / n), (uint8_t)(g / n), (uint8_t)(b / n), 255};
            }
        }
        std::lock_guard<std::mutex> lk(m_imgMtx);
        if (surf) m_imgColors[src] = avg;
        if (haveVivid) m_imgVivid[src] = vivid;
        m_imgDone.push_back({src, surf});
    }
}

bool Gfx::image(const std::string &src, int x, int y, int w, int h, Color placeholder, uint8_t alpha) {
    // No cover (or it could not be loaded): the NXMusic placeholder.
    auto noCover = [&] { rect(x, y, w, h, placeholder); asset("placeholder.png", x, y, w, h, Color{255, 255, 255, alpha}); };
    if (src.empty()) { noCover(); return false; }
    if (src.rfind("collage:", 0) == 0) {   // 2x2 grid of covers (playlist art)
        std::string rest = src.substr(8);
        std::string parts[4];
        for (int i = 0; i < 4; i++) {
            size_t p = rest.find('|');
            parts[i] = rest.substr(0, p);
            rest = p == std::string::npos ? "" : rest.substr(p + 1);
        }
        int hw = w / 2, hh = h / 2;
        bool all = true;
        for (int i = 0; i < 4; i++)
            all &= image(parts[i], x + (i % 2) * hw, y + (i / 2) * hh, i % 2 ? w - hw : hw, i / 2 ? h - hh : hh, placeholder, alpha);
        return all;
    }
    auto it = m_images.find(src);
    if (it == m_images.end()) {
        it = m_images.emplace(src, ImageEntry{}).first;
        std::lock_guard<std::mutex> lk(m_imgMtx);
        m_imgQueue.push_front(src);
        while (m_imgQueue.size() > 48) {   // forget requests that scrolled away
            m_images.erase(m_imgQueue.back());
            m_imgQueue.pop_back();
        }
        m_imgCv.notify_one();
        it = m_images.find(src);
        if (it == m_images.end()) { rect(x, y, w, h, placeholder); return false; }
    }
    it->second.used = m_frame;
    if (it->second.state == 2) { noCover(); return false; }
    if (it->second.state != 1) { rect(x, y, w, h, placeholder); return false; }
    SDL_SetTextureAlphaMod(it->second.tex, alpha);
    // "cover" fit: crop the source to the destination aspect ratio.
    int tw, th;
    SDL_QueryTexture(it->second.tex, nullptr, nullptr, &tw, &th);
    SDL_Rect sr{0, 0, tw, th};
    if (tw * h > th * w) { sr.w = th * w / h; sr.x = (tw - sr.w) / 2; }
    else if (tw * h < th * w) { sr.h = tw * h / w; sr.y = (th - sr.h) / 2; }
    SDL_Rect dst{x, y, w, h};
    SDL_RenderCopy(m_r, it->second.tex, &sr, &dst);
    return true;
}

bool Gfx::imageRound(const std::string &src, int cx, int cy, int r, Color placeholder) {
    auto it = m_images.find(src);
    // A failed load is retried every ~10 s (e.g. the network was not up yet).
    if (it != m_images.end() && it->second.state == 2) {
        if (!it->second.used) it->second.used = m_frame;
        else if (m_frame - it->second.used > 600) { m_images.erase(it); it = m_images.end(); }
    }
    if (it != m_images.end() && it->second.state == 0) it->second.used = m_frame;
    if (src.empty() || it == m_images.end() || it->second.state != 1) {
        if (!src.empty() && it == m_images.end()) image(src, -10000, -10000, 1, 1, placeholder);   // queue it
        circle(cx, cy, r, placeholder);
        return false;
    }
    it->second.used = m_frame;
    SDL_Texture *tex = it->second.tex;
    SDL_SetTextureAlphaMod(tex, 255);
    int tw, th;
    SDL_QueryTexture(tex, nullptr, nullptr, &tw, &th);
    float u0 = 0, v0 = 0, us = 1, vs = 1;           // centred square crop
    if (tw > th) { us = (float)th / tw; u0 = (1 - us) / 2; }
    else if (th > tw) { vs = (float)tw / th; v0 = (1 - vs) / 2; }
    const int N = 96;
    std::vector<SDL_Vertex> v;
    v.reserve(N * 3);
    SDL_Color white{255, 255, 255, 255};
    auto pt = [&](int k) {
        float a = k * 2.0f * (float)M_PI / N;
        float c = std::cos(a), s = std::sin(a);
        return SDL_Vertex{{cx + c * r, cy + s * r}, white, {u0 + (0.5f + 0.5f * c) * us, v0 + (0.5f + 0.5f * s) * vs}};
    };
    SDL_Vertex center{{(float)cx, (float)cy}, white, {u0 + 0.5f * us, v0 + 0.5f * vs}};
    for (int k = 0; k < N; k++) { v.push_back(center); v.push_back(pt(k)); v.push_back(pt(k + 1)); }
    SDL_RenderGeometry(m_r, tex, v.data(), (int)v.size(), nullptr, 0);
    return true;
}

void Gfx::clearImageCache() {
    {
        std::lock_guard<std::mutex> lk(m_imgMtx);
        m_imgQueue.clear();
    }
    for (auto &kv : m_images) if (kv.second.tex) SDL_DestroyTexture(kv.second.tex);
    m_images.clear();
}

// ------------------------------------------------------------------ icons

void Gfx::icon(Icon i, int x, int y, int s, Color c) {
    static const char *names[] = {
        "play-fill", "pause-fill", "skip-back-fill", "skip-forward-fill", "shuffle", "repeat", "repeat-1",
        "battery-full", "wifi", "search", "house", "library", "download", "folder", "music", "settings", "disc-3",
        "heart", "plus", "list-music", "heart-fill", "mic-vocal", "volume-2", "volume-x", "maximize-2", "minimize-2",
        "chevron-left", "chevron-right", "user", "check", "globe", "palette", "qr-code", "cookie", "upload",
        "smartphone", "x", "ellipsis", "radio", "sun", "moon", "trash-2", "refresh-cw", "languages", "circle-user",
        "hard-drive", "list-plus", "list-ordered", "log-out", "sliders-horizontal", "play", "pencil", "circle-alert",
    };
    size_t idx = (size_t)i;
    if (idx >= sizeof(names) / sizeof(names[0])) return;
    asset(std::string("icons/") + names[idx] + ".png", x, y, s, s, c);
}

void Gfx::gradient(int x, int y, int w, int h, Color top, Color bottom) {
    SDL_Vertex v[4] = {
        {{(float)x, (float)y}, {top.r, top.g, top.b, top.a}, {0, 0}},
        {{(float)(x + w), (float)y}, {top.r, top.g, top.b, top.a}, {0, 0}},
        {{(float)(x + w), (float)(y + h)}, {bottom.r, bottom.g, bottom.b, bottom.a}, {0, 0}},
        {{(float)x, (float)(y + h)}, {bottom.r, bottom.g, bottom.b, bottom.a}, {0, 0}},
    };
    int idx[6] = {0, 1, 2, 0, 2, 3};
    SDL_RenderGeometry(m_r, nullptr, v, 4, idx, 6);
}

bool Gfx::imageColor(const std::string &src, Color &out) {
    std::lock_guard<std::mutex> lk(m_imgMtx);
    auto it = m_imgColors.find(src);
    if (it == m_imgColors.end()) return false;
    out = it->second;
    return true;
}

bool Gfx::imageVivid(const std::string &src, Color &out) {
    std::lock_guard<std::mutex> lk(m_imgMtx);
    auto it = m_imgVivid.find(src);
    if (it == m_imgVivid.end()) return false;
    out = it->second;
    return true;
}

void Gfx::qr(const std::string &text, int x, int y, int size) {
    if (text != m_qrText) {
        m_qrText = text;
        m_qrMods.clear();
        m_qrSize = 0;
        try {
            auto q = qrcodegen::QrCode::encodeText(text.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
            m_qrSize = q.getSize();
            m_qrMods.resize(m_qrSize * m_qrSize);
            for (int yy = 0; yy < m_qrSize; yy++)
                for (int xx = 0; xx < m_qrSize; xx++) m_qrMods[yy * m_qrSize + xx] = q.getModule(xx, yy);
        } catch (...) {}
    }
    rrect(x, y, size, size, 10, rgb(0xFFFFFF));
    if (!m_qrSize) return;
    int cell = (size - 16) / (m_qrSize + 2);
    int off = (size - cell * m_qrSize) / 2;
    for (int yy = 0; yy < m_qrSize; yy++)
        for (int xx = 0; xx < m_qrSize; xx++)
            if (m_qrMods[yy * m_qrSize + xx]) rect(x + off + xx * cell, y + off + yy * cell, cell, cell, rgb(0x000000));
}

// ------------------------------------------------------------------ assets

SDL_Texture *Gfx::loadAsset(const std::string &name) {
    auto it = m_assets.find(name);
    if (it != m_assets.end()) return it->second;
    std::string path = name.find('/') != std::string::npos ? "romfs:/" + name : "romfs:/assets/" + name;
    SDL_Surface *s = IMG_Load(path.c_str());
    SDL_Texture *t = s ? SDL_CreateTextureFromSurface(m_r, s) : nullptr;
    if (s) SDL_FreeSurface(s);
    if (t) {
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
    }
    m_assets[name] = t;
    return t;
}

SDL_Point Gfx::assetSize(const std::string &name) {
    SDL_Point p{0, 0};
    if (SDL_Texture *t = loadAsset(name)) SDL_QueryTexture(t, nullptr, nullptr, &p.x, &p.y);
    return p;
}

bool Gfx::assetSize(const std::string &name, int &w, int &h) {
    SDL_Texture *t = loadAsset(name);
    w = h = 0;
    return t && SDL_QueryTexture(t, nullptr, nullptr, &w, &h) == 0;
}

bool Gfx::asset(const std::string &name, int x, int y, int w, int h, Color tint) {
    SDL_Texture *t = loadAsset(name);
    if (!t) return false;
    SDL_SetTextureColorMod(t, tint.r, tint.g, tint.b);
    SDL_SetTextureAlphaMod(t, tint.a);
    SDL_Rect dst{x, y, w, h};
    SDL_RenderCopy(m_r, t, nullptr, &dst);
    return true;
}
