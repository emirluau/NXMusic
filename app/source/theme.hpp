// Colour themes: Switch "Basic Black / Basic White" tones arranged as
// rounded panels, Switch-cyan focus outline, user-selectable accent.
#pragma once
#include <string>
#include <vector>
#include "gfx.hpp"

struct Theme {
    Color bg,          // window background behind the panels
          panel,       // sidebar / main panel
          surface,     // cards, rows
          surfaceHi,   // hovered / selected rows
          chip, chipText, text, textDim, textFaint, divider,
          accent, accentText, focus, player, footer;
    Color sidebar;     // alias of panel (kept for older call sites)
    bool light = false;
};

Theme makeTheme(const std::string &theme, const std::string &accent);

const std::vector<std::string> &themeIds();
const std::vector<std::string> &accentIds();
Color accentColor(const std::string &accent);
