#include "theme.hpp"

const std::vector<std::string> &themeIds() {
    static const std::vector<std::string> v = {"dark", "light", "oled", "graphite", "midnight", "nord", "dracula", "forest"};
    return v;
}

const std::vector<std::string> &accentIds() {
    static const std::vector<std::string> v = {"red", "green", "blue", "purple", "orange", "pink", "cyan", "cover"};
    return v;
}

Color accentColor(const std::string &a) {
    if (a == "green") return rgb(0x1ED760);
    if (a == "blue") return rgb(0x3B8BFF);
    if (a == "purple") return rgb(0xA66BFF);
    if (a == "orange") return rgb(0xFF8A2B);
    if (a == "pink") return rgb(0xFF5FA2);
    if (a == "cyan") return rgb(0x00C3E3);
    return rgb(0xF0283C);   // red (default)
}

namespace {
struct Pal { uint32_t bg, panel, surface, surfaceHi, chip, text, textDim, textFaint, divider, focus; bool light; };

Pal palette(const std::string &id) {
    //                bg        panel     surface   surfHi    chip      text      dim       faint     divider   focus
    if (id == "light")    return {0xEBEBEB, 0xF5F5F5, 0xFFFFFF, 0xDCDCDC, 0xE1E1E1, 0x2D2D2D, 0x5A5A5A, 0x8C8C8C, 0xCDCDCD, 0x00B4E6, true};
    if (id == "oled")     return {0x000000, 0x0B0B0B, 0x161616, 0x262626, 0x1E1E1E, 0xFFFFFF, 0xB4B4B4, 0x7D7D7D, 0x2A2A2A, 0x00D2E6, false};
    if (id == "graphite") return {0x0F1013, 0x1A1C21, 0x24272D, 0x30333A, 0x2B2E35, 0xFFFFFF, 0xB4B7BD, 0x7D8087, 0x33363D, 0x00C3E3, false};
    if (id == "midnight") return {0x0B1020, 0x121A30, 0x1B2540, 0x26324F, 0x202B47, 0xF0F4FF, 0xA9B4D0, 0x6F7A96, 0x2A3552, 0x5AA0FF, false};
    if (id == "nord")     return {0x242933, 0x2E3440, 0x3B4252, 0x434C5E, 0x3B4252, 0xECEFF4, 0xC0C8D6, 0x8690A2, 0x4C566A, 0x88C0D0, false};
    if (id == "dracula")  return {0x1E1F29, 0x282A36, 0x343746, 0x44475A, 0x373A4B, 0xF8F8F2, 0xC6C7D4, 0x8A8CA3, 0x44475A, 0xBD93F9, false};
    if (id == "forest")   return {0x141A16, 0x1C241F, 0x26302A, 0x313D35, 0x2A352E, 0xF1F5EF, 0xB5C2B8, 0x7D8C81, 0x34403A, 0x7DD87D, false};
    // "dark": the Switch's Basic Black palette.
    return {0x2D2D2D, 0x353535, 0x464646, 0x535353, 0x4B4B4B, 0xFFFFFF, 0xC3C3C3, 0x8C8C8C, 0x505050, 0x00D2E6, false};
}
} // namespace

Theme makeTheme(const std::string &theme, const std::string &accent) {
    Theme t{};
    t.accent = accentColor(accent);
    bool darkOnAccent = accent == "green" || accent == "cyan" || accent == "orange";
    t.accentText = darkOnAccent ? rgb(0x0B0B0B) : rgb(0xFFFFFF);
    Pal p = palette(theme);
    t.light     = p.light;
    t.bg        = rgb(p.bg);
    t.panel     = rgb(p.panel);
    t.surface   = rgb(p.surface);
    t.surfaceHi = rgb(p.surfaceHi);
    t.chip      = rgb(p.chip);
    t.chipText  = rgb(p.text);
    t.text      = rgb(p.text);
    t.textDim   = rgb(p.textDim);
    t.textFaint = rgb(p.textFaint);
    t.divider   = rgb(p.divider);
    t.focus     = rgb(p.focus);
    t.player    = t.bg;
    t.footer    = t.bg;
    t.sidebar   = t.panel;
    return t;
}
