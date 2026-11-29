// Translations loaded from romfs:/lang/<code>.json with English fallback.
#pragma once
#include <string>
#include <vector>

namespace i18n {

struct Lang { std::string code, name; };

const std::vector<Lang> &available();
// "auto" picks the console language when a translation exists.
void load(const std::string &code);
std::string current();
const std::string &tr(const std::string &key);
std::string trf(const std::string &key, const std::string &arg);   // replaces {}

} // namespace i18n

inline const std::string &T(const std::string &key) { return i18n::tr(key); }
