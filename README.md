# cd32kit

A small Amiga CD32 in C++, for PC ports of games that take the machine over: the
game's own 68000 code runs on it, from the player's own disc. It knows nothing
of any game.

| | |
|---|---|
| `m68k.*` | the 68000, from [mdkit](https://github.com/vs-sr-dev/mdkit) |
| `amiga.*` | chip RAM, copper, Blitter, bitplanes, two playfields, sprites, CIAs, interrupts, the CD32 pad, a mouse; traps, to stand in for a routine at an address |
| `paula.*` | the four sound channels |
| `eeprom.*` | the CD32's non-volatile memory, on its two wires |
| `disc.*`, `cdaudio.*` | cue sheets, ISO 9660, audio tracks |
| `cdio.*` | the CD-ROM driver that Dragonstone, Universe, Myth and Power Drive carry, replaced |
| `hunk.*` | AmigaDOS load files |
| `window.*` | an SDL window: picture, pad, sound |
| `png.*` | pictures, for tests |

Used by [pc-universe](https://github.com/vs-sr-dev/pc-universe), where it was
born, and pc-dragonstone.

Missing: AmigaOS, FMODE other than 0, SuperHires, a sound channel modulating
another, Akiko's chunky-to-planar, the 68020's own instructions, the time a blit
or the CD takes. What a game asks of them is reported on stderr.

`tests/paula.cpp` checks the sound by itself.

MIT licence.
