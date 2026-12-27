// A game in a window: the picture, the pad on the keyboard or a controller, the CD's music and Paula's sound.
#pragma once
#include "amiga.h"
#include "cdaudio.h"

int window_run(Amiga& m, CdAudio& cd, const char* title);      // until it is closed; the program's exit code
