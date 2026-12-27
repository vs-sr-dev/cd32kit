// A game in a window: the picture, the pad on the keyboard or a controller, the CD's music and Paula's sound.
#pragma once
#include <functional>
#include <string>
#include "amiga.h"
#include "cdaudio.h"

// Until it is closed or `ended`; the program's exit code.  `paste` gets the clipboard's text on Ctrl+V.
int window_run(Amiga& m, CdAudio& cd, const char* title, const std::function<void(const std::string&)>& paste = {},
               const std::function<bool()>& ended = {});
