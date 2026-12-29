// A game in a window: the picture, the pad on the keyboard or a controller, the CD's music and Paula's sound.
#pragma once
#include <functional>
#include <string>
#include "amiga.h"
#include "cdaudio.h"

// Until it is closed or `ended`; the program's exit code.  `paste` gets the clipboard's text on Ctrl+V.
// `cd`: the player, asked for at each frame, since a game that starts again has another.
// `mouse`: whether the mouse is the console's, for a game that has a use for it; M changes it.
int window_run(Amiga& m, const std::function<CdAudio&()>& cd, const char* title, const std::function<void(const std::string&)>& paste = {},
               const std::function<bool()>& ended = {}, bool* mouse = nullptr, const Amiga::View& view = {});
inline int window_run(Amiga& m, CdAudio& cd, const char* title, const std::function<void(const std::string&)>& paste = {},
                      const std::function<bool()>& ended = {}, bool* mouse = nullptr) {
    return window_run(m, [&]() -> CdAudio& { return cd; }, title, paste, ended, mouse);
}
