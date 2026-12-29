// What every port's main does: open the disc, start the game, then a window, or without one, with --frames,
// presses from the command line and pictures.
#pragma once
#include <functional>
#include <memory>
#include <string>
#include "amiga.h"
#include "cdaudio.h"
#include "disc.h"

struct Game {
    virtual ~Game() = default;
    virtual bool boot(std::string& err) = 0;
    virtual CdAudio& cd() = 0;
    virtual void verbose() {}
    virtual void paste(const std::string&) {}    // Ctrl+V in the window
    virtual bool ended() { return false; }       // the program is over
    virtual bool uses_mouse() { return false; }  // it can take the mouse, when `mouse` says so
    bool mouse = false;
    virtual Amiga::View view() const { return {}; }          // the part of the picture to show
    virtual bool saves() { return false; }       // it uses the console's memory: kept in nvram/ beside the program
};

int run_game(int argc, char** argv, const char* name, const std::function<std::unique_ptr<Game>(Amiga&, const Disc&)>& make);
