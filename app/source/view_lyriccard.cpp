// Lyric card: a square image with the cover, a few chosen lyric lines and the
// NXMusic wordmark. Opened from the full-screen player (LS); X saves it as a
// PNG to sdmc:/music/lyric_cards/.
#include "app.hpp"
#include "views.hpp"
#include "i18n.hpp"
#include <SDL2/SDL_image.h>
#include <algorithm>
#include <cstdio>
#include <ctime>
#include <sys/stat.h>

namespace {

constexpr const char *kCardDir = "sdmc:/music/lyric_cards";
constexpr int kCardPx = 720;   // saved image size

class LyricCardView : public View {
public:
    explicit LyricCardView(int start) : m_start(std::max(0, start)) {}

    std::string title() override { return T("card.title"); }
    bool fullscreen() override { return true; }

    std::vector<std::pair<std::string, std::string>> hints() override {
        return {{GLYPH_DPAD, T("card.pick")}, {GLYPH_L GLYPH_R, T("card.lines")}, {GLYPH_Y, T("card.style")},
                {GLYPH_X, T("card.save")}, {GLYPH_B, T("hint.back")}};
    }

    bool handleInput(App &app, const Input &in) override {
        int n = (int)app.lyrics.lines.size();
        if (in.pressed(HidNpadButton_B)) { app.pop(); return true; }
        if (in.repeat(HidNpadButton_AnyUp) && m_start > 0) m_start--;
        if (in.repeat(HidNpadButton_AnyDown) && m_start + 1 < n) m_start++;
        if (in.repeat(HidNpadButton_L) && m_count > 1) m_count--;
        if (in.repeat(HidNpadButton_R) && m_count < 4) m_count++;
        if (in.pressed(HidNpadButton_Y)) m_style = (m_style + 1) % 3;
        if (in.pressed(HidNpadButton_X)) m_save = true;
        return true;
    }

    bool scrollBy(App &app, int, int, int, int dy) override {
        m_drag += dy;
        int n = (int)app.lyrics.lines.size();
        while (m_drag <= -50 && m_start + 1 < n) { m_start++; m_drag += 50; }
        while (m_drag >= 50 && m_start > 0) { m_start--; m_drag -= 50; }
        if (std::abs(m_drag) >= 50) m_drag = 0;
        return true;
    }

    void draw(App &app, int) override {
        Gfx &g = app.gfx;
        const Theme &th = app.th;
        if (m_save) { m_save = false; save(app); }
        g.rect(0, 0, kScreenW, kScreenH, th.bg);
        int size = std::min(kScreenW - 80, kFooterY - 40);
        int x = (kScreenW - size) / 2, y = 14;
        drawCard(app, x, y, size);
        g.rrectOutline(x - 3, y - 3, size + 6, size + 6, 6, 2, th.textFaint.withAlpha(120));
    }

private:
    int m_start, m_count = 2, m_style = 0, m_drag = 0;
    bool m_save = false;

    std::vector<std::string> chosen(App &app) {
        std::vector<std::string> v;
        auto &ls = app.lyrics.lines;
        for (int i = m_start; i < (int)ls.size() && (int)v.size() < m_count; i++)
            if (!ls[i].text.empty()) v.push_back(ls[i].text);
        return v;
    }

    static std::vector<std::string> wrap(Gfx &g, const std::string &text, int size, int maxW) {
        std::vector<std::string> out;
        std::string line, word;
        auto flush = [&] {
            if (word.empty()) return;
            std::string cand = line.empty() ? word : line + " " + word;
            if (!line.empty() && g.measure(cand, size) > maxW) { out.push_back(line); line = word; }
            else line = cand;
            word.clear();
        };
        for (char ch : text) { if (ch == ' ') flush(); else word += ch; }
        flush();
        if (!line.empty()) out.push_back(line);
        return out;
    }

    void drawCard(App &app, int x, int y, int S) {
        Gfx &g = app.gfx;
        const YtmStatus &s = app.status;
        auto K = [S](float v) { return (int)std::lround(v * S / (float)kCardPx); };
        std::string cover = s.queue_index >= 0 ? std::string(s.track.thumb) : "";

        // Background: cover colour, theme accent or plain dark.
        Color base{24, 24, 28, 255}, c;
        if (m_style == 0 && !cover.empty() && (g.imageVivid(cover, c) || g.imageColor(cover, c))) base = c;
        else if (m_style == 1) base = app.th.accent;
        auto dim = [](Color c, float f) { return Color{(uint8_t)(c.r * f), (uint8_t)(c.g * f), (uint8_t)(c.b * f), 255}; };
        g.gradient(x, y, S, S, dim(base, m_style == 2 ? 1.0f : 0.62f), dim(base, m_style == 2 ? 0.6f : 0.28f));

        // Header: cover + title / artist.
        int pad = K(52), cs = K(104);
        g.image(cover, x + pad, y + pad, cs, cs, Color{0, 0, 0, 90});
        int tx = x + pad + cs + K(24), tw = S - (tx - x) - pad;
        Color white{255, 255, 255, 255}, soft{255, 255, 255, 190};
        g.setBold(true);
        g.text(s.queue_index >= 0 ? std::string(s.track.title) : "", tx, y + pad + K(18), K(30), white, tw);
        g.setBold(false);
        g.text(s.queue_index >= 0 ? std::string(s.track.artist) : "", tx, y + pad + K(60), K(22), soft, tw);

        // Lyric lines, shrunk until they fit.
        auto lines = chosen(app);
        int top = y + pad + cs + K(56), bottom = y + S - K(120), maxW = S - pad * 2;
        int fs = K(48);
        std::vector<std::string> wrapped;
        for (;;) {
            wrapped.clear();
            for (auto &l : lines) for (auto &w : wrap(g, l, fs, maxW)) wrapped.push_back(w);
            int h = (int)wrapped.size() * (g.lineHeight(fs) + K(6));
            if (h <= bottom - top || fs <= K(24)) break;
            fs -= K(2) > 0 ? K(2) : 1;
        }
        if (wrapped.empty()) wrapped.push_back(T("card.no_lyrics"));
        g.setBold(true);
        int ly = top;
        for (auto &w : wrapped) {
            if (ly + g.lineHeight(fs) > bottom) break;
            g.text(w, x + pad, ly, fs, white, maxW);
            ly += g.lineHeight(fs) + K(6);
        }
        g.setBold(false);

        // Footer: wordmark.
        SDL_Point ws = g.assetSize("wordmark_60.png");
        int wh = K(34), ww = ws.y > 0 ? ws.x * wh / ws.y : wh * 4;
        g.asset("wordmark_60.png", x + pad, y + S - pad - wh, ww, wh, soft);
    }

    void save(App &app) {
        SDL_Renderer *r = app.renderer();
        SDL_Texture *t = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET, kCardPx, kCardPx);
        SDL_Surface *surf = SDL_CreateRGBSurfaceWithFormat(0, kCardPx, kCardPx, 32, SDL_PIXELFORMAT_ABGR8888);
        bool ok = false;
        if (t && surf && SDL_SetRenderTarget(r, t) == 0) {
            float old = app.gfx.scale();
            app.gfx.setScale(1.0f);
            SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
            SDL_RenderClear(r);
            drawCard(app, 0, 0, kCardPx);
            ok = SDL_RenderReadPixels(r, nullptr, SDL_PIXELFORMAT_ABGR8888, surf->pixels, surf->pitch) == 0;
            SDL_SetRenderTarget(r, nullptr);
            app.gfx.setScale(old);
        }
        std::string path;
        if (ok) {
            mkdir("sdmc:/music", 0777);
            mkdir(kCardDir, 0777);
            char name[64];
            time_t now = time(nullptr);
            strftime(name, sizeof(name), "/card_%Y%m%d_%H%M%S.png", localtime(&now));
            path = std::string(kCardDir) + name;
            ok = IMG_SavePNG(surf, path.c_str()) == 0;
        }
        if (surf) SDL_FreeSurface(surf);
        if (t) SDL_DestroyTexture(t);
        app.toast(ok ? i18n::trf("card.saved", path) : T("toast.failed"));
    }
};

} // namespace

ViewPtr makeLyricCardView(int startLine) { return std::make_shared<LyricCardView>(startLine); }
