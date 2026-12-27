// The CD-ROM driver that games without AmigaDOS carry, replaced by the disc image.  Dragonstone,
// Universe, Myth and Power Drive have the same one, up to its label CDIOEND: one entry point,
// d0 = the command (0 status, 1 close, 2 and 3 the motor, 4 sectors, 5 a file, 6 where a file is, 7 play,
// 8 and 9 the table of contents, 11 pause, 12 resume, 13 stop, 15 a directory), d0 < 0 for an error.  A program has its own copy: trap each where it runs.
#pragma once
#include "amiga.h"
#include "cdaudio.h"
#include "disc.h"

struct CdIo {
    Amiga& m;
    const Disc& disc;
    CdAudio audio;
    bool verbose = false;

    CdIo(Amiga& machine, const Disc& d) : m(machine), disc(d), audio(d) {}
    void at(uint32_t entry);         // the address of its first instruction; nothing is done until the code is there

private:
    void call();
};
