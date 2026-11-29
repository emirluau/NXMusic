#pragma once
#include <string>

namespace crash {
constexpr const char *kFile = "sdmc:/config/nxmusic/crash.txt";          // written when the app crashes
constexpr const char *kLastFile = "sdmc:/config/nxmusic/crash_last.txt"; // after the user has seen it
void install();                      // C++ terminate handler (the CPU exception handler is always on)
bool pending(std::string &text);     // a crash from the last run that was not reported yet
void archive();                      // crash.txt -> crash_last.txt
}
