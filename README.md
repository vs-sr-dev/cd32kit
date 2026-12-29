# cd32kit

A small Amiga CD32 in C++, for playing CD32 games on PC from the player's own disc.
A game's original 68000 code runs on it as it is, **interpreted**: this is not a
static recompiler, as [mdkit](https://github.com/vs-sr-dev/mdkit) and its siblings
are, and nothing of a game is translated or built into a program. What the kit
replaces is the machine under the game (processor, chipset, pad, saves) and its
system software: there is no Kickstart ROM, and AmigaOS is answered for.

It knows nothing of any game. What is one game's own (how it starts, its mouse, its
passwords) is in that game's port, which takes the kit as a submodule.

## Ports built on it

| Port | Game | What it asked of cd32kit |
|---|---|---|
| [pc-universe](https://github.com/vs-sr-dev/pc-universe) | Universe (Core Design, 1994) | everything a first game asks: the processor, the copper, the Blitter, sprites, the CD, the saves' memory chip. Played from beginning to end |
| [pc-dragonstone](https://github.com/vs-sr-dev/pc-dragonstone) | Dragonstone (Core Design, 1994/1995) | sound, two playfields, bitplanes fetched a unit at a time, the CD-ROM driver of four discs |
| [pc-banshee](https://github.com/vs-sr-dev/pc-banshee) | Banshee (Core Design, 1994) | the first pieces of AmigaOS, AGA's wide fetches and sprites, the Blitter's time |
| [pc-powerdrive](https://github.com/vs-sr-dev/pc-powerdrive) | Power Drive (U.S. Gold, 1994/1995) | the CD-ROM driver's other commands |
| [pc-liberation](https://github.com/vs-sr-dev/pc-liberation) | Liberation: Captive II (Mindscape, 1994) | an AmigaOS to live in: tasks, memory, screens, programs and libraries from the disc, `nonvolatile.library` |
| [pc-darkseed](https://github.com/vs-sr-dev/pc-darkseed) | Dark Seed (Cyberdreams, 1994) | `audio.device` with its queues, software interrupts, the mouse in the window |
| [pc-thesperislegacy](https://github.com/vs-sr-dev/pc-thesperislegacy) | The Speris Legacy (Binary Emotions / Team 17, 1995/1996) | the list of the saves, calls into supervisor mode, a program that resets the console |

## What is in it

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

## What is not

Most of AmigaOS, SuperHires, scan doubling, a sound channel modulating
another, Akiko's chunky-to-planar, the 68020's own instructions, a second pad, the
time the CD takes, and what the display and the Blitter take from the CPU.
What a game asks of them is reported on stderr.

`tests/paula.cpp` checks the sound by itself.

## BYOA — Bring Your Own Assets

Tools only: no game data, no executables, no Kickstart. The ports need your own
original discs.

MIT licence.
