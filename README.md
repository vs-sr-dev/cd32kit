# cd32kit

A small Amiga CD32 in C++, for PC ports of games that take the machine over: the
game's own 68000 code runs on it, from the player's own disc. It knows nothing
of any game.

| | |
|---|---|
| `m68k.*` | the 68000, from [mdkit](https://github.com/vs-sr-dev/mdkit) |
| `amiga.*` | chip RAM, copper, Blitter, bitplanes and sprites with AGA's colours and wide fetches, two playfields, CIAs, interrupts, the CD32 pad, a mouse; traps, to stand in for a routine at an address |
| `paula.*` | the four sound channels |
| `eeprom.*` | the CD32's non-volatile memory, on its two wires |
| `disc.*`, `cdaudio.*` | cue sheets or a bare `.iso`, ISO 9660, audio tracks |
| `cdio.*` | the CD-ROM driver that Dragonstone, Universe, Myth and Power Drive carry, replaced |
| `amigaos.*` | for the games that keep the system: the functions they call, interrupt servers, tasks, memory, files, libraries from the disc, saves, `cd.device`, `audio.device` |
| `intuition.cpp` | ... and its screens, colours and sprites |
| `hunk.*` | AmigaDOS load files |
| `runner.*` | a port's `main`: the window, or `--frames` for tests |
| `window.*` | an SDL window: picture, pad, sound, and the mouse for a port that takes it |
| `png.*` | pictures, for tests |

Used by [pc-universe](https://github.com/vs-sr-dev/pc-universe), where it was
born, pc-dragonstone, pc-banshee, pc-powerdrive, pc-liberation and pc-darkseed.

Missing: most of AmigaOS, SuperHires, scan doubling, a sound channel modulating
another, Akiko's chunky-to-planar, the 68020's own instructions, a second pad, the
time the CD takes, and what the display and the Blitter take from the CPU. What a game asks of them is reported on stderr.

`tests/paula.cpp` checks the sound by itself.

MIT licence.
