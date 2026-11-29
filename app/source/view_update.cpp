// "Update available" page: the release notes from GitHub, then install.
#include "app.hpp"
#include "views.hpp"
#include "i18n.hpp"
#include "updater.hpp"
#include <algorithm>

namespace {

class UpdateView : public View {
public:
    UpdateView(std::shared_ptr<updater::Release> rel, std::function<void()> install)
        : m_rel(std::move(rel)), m_install(std::move(install)) {}

    std::string title() override { return T("update.available") + " " + m_rel->tag; }
    std::string subtitle() override { return "v" APP_VERSION_STR " \xE2\x86\x92 " + m_rel->tag; }

    bool scrollBy(App &, int, int, int, int dy) override { m_scroll = std::max(0, m_scroll - dy); return dy != 0; }

    bool handleInput(App &app, const Input &in) override {
        if (in.repeat(HidNpadButton_AnyUp)) { m_scroll = std::max(0, m_scroll - 40); return true; }
        if (in.repeat(HidNpadButton_AnyDown)) { m_scroll += 40; return true; }
        if (in.pressed(HidNpadButton_A)) { auto f = m_install; app.pop(); if (f) f(); return true; }
        return false;   // B pops
    }

    std::vector<std::pair<std::string, std::string>> hints() override { return {{GLYPH_A, T("update.install")}}; }

    void draw(App &app, int top) override {
        Gfx &g = app.gfx;
        const Theme &th = app.th;
        int x = kContentX + 12, w = kContentW - 24;
        if (m_lines.empty()) wrap(g, w);
        int btnY = kPlayerY - 76, viewTop = top + 8, viewH = btnY - 16 - viewTop;
        int lh = g.lineHeight(19) + 6;
        int total = (int)m_lines.size() * lh;
        m_scroll = std::clamp(m_scroll, 0, std::max(0, total - viewH));
        SDL_Rect clip{kContentX, viewTop, kContentW, viewH};
        g.clip(&clip);
        int y = viewTop - m_scroll;
        for (auto &l : m_lines) {
            if (y + lh > viewTop && y < viewTop + viewH)
                g.text(l.text, x + l.indent, y, l.head ? 22 : 19, l.head ? th.text : th.textDim, w - l.indent);
            y += l.head ? lh + 4 : lh;
        }
        g.clip(nullptr);
        int bw = 300, bx = kContentX + kContentW / 2 - bw / 2;
        g.rrect(bx, btnY, bw, 50, 25, th.accent);
        g.text(T("update.install"), bx + bw / 2, btnY + 13, 20, th.accentText, 0, Align::Center);
        app.drawFocus(bx, btnY, bw, 50, 25);
        app.hit(bx, btnY, bw, 50, [this, &app] { auto f = m_install; app.pop(); if (f) f(); });
    }

private:
    struct Line { std::string text; int indent = 0; bool head = false; };

    void wrap(Gfx &g, int w) {
        std::string notes = m_rel->notes.empty() ? T("update.no_notes") : m_rel->notes;
        size_t p = 0;
        while (p <= notes.size()) {
            size_t e = notes.find('\n', p);
            std::string raw = notes.substr(p, e == std::string::npos ? std::string::npos : e - p);
            p = e == std::string::npos ? notes.size() + 1 : e + 1;
            if (!raw.empty() && raw.back() == '\r') raw.pop_back();
            // Light Markdown: headings, bullets, **bold** markers.
            Line base;
            std::string t = raw;
            while (!t.empty() && t[0] == ' ') t.erase(0, 1);
            if (t.rfind("#", 0) == 0) { while (!t.empty() && (t[0] == '#' || t[0] == ' ')) t.erase(0, 1); base.head = true; }
            else if (t.rfind("- ", 0) == 0 || t.rfind("* ", 0) == 0) { t = "\xE2\x80\xA2 " + t.substr(2); }
            for (size_t k; (k = t.find("**")) != std::string::npos;) t.erase(k, 2);
            for (size_t k; (k = t.find('`')) != std::string::npos;) t.erase(k, 1);
            if (t.empty()) { m_lines.push_back({"", 0, false}); continue; }
            int size = base.head ? 22 : 19;
            std::string line, word;
            bool first = true;
            auto flush = [&] {
                m_lines.push_back({line, first ? 0 : 22, base.head});
                first = false;
                line.clear();
            };
            size_t i = 0;
            while (i <= t.size()) {
                size_t sp = t.find(' ', i);
                word = t.substr(i, sp == std::string::npos ? std::string::npos : sp - i);
                i = sp == std::string::npos ? t.size() + 1 : sp + 1;
                std::string cand = line.empty() ? word : line + " " + word;
                if (!line.empty() && g.measure(cand, size) > w - (first ? 0 : 22)) { flush(); line = word; }
                else line = cand;
            }
            if (!line.empty()) flush();
        }
        while (!m_lines.empty() && m_lines.back().text.empty()) m_lines.pop_back();
    }

    std::shared_ptr<updater::Release> m_rel;
    std::function<void()> m_install;
    std::vector<Line> m_lines;
    int m_scroll = 0;
};

} // namespace

ViewPtr makeUpdateView(std::shared_ptr<updater::Release> rel, std::function<void()> install) {
    return std::make_shared<UpdateView>(std::move(rel), std::move(install));
}
