// As much of AmigaOS as a game uses that keeps it alive: libraries whose functions are answered here, the
// chains of interrupt servers, files from the disc, the CD's music.  One program, no multitasking.
// What is not there is reported once on stderr, by its library and offset.
#pragma once
#include <functional>
#include <map>
#include <string>
#include <vector>
#include "amiga.h"
#include "cdaudio.h"
#include "disc.h"

struct AmigaOs {
    Amiga& m;
    const Disc& disc;
    CdAudio audio;
    bool verbose = false;
    bool ended = false;                          // the program has returned to the shell

    AmigaOs(Amiga& machine, const Disc& d) : m(machine), disc(d), audio(d) {}
    // Puts the system in the RAM from `area` on (SIZE bytes), and the CPU at `entry` as the shell would.
    static constexpr uint32_t SIZE = 0x8000;
    void start(uint32_t area, uint32_t stack, uint32_t entry);
    // memory for AllocMem, if the game has any use for it
    void heap(uint32_t from, uint32_t to) { heap_at = from; heap_end = to; }

private:
    using Call = std::function<bool()>;          // false: not yet, ask again
    struct Library { std::string name; uint32_t base = 0; std::map<int, std::pair<std::string, Call>> calls; };
    std::vector<Library> libraries;
    uint32_t next_library = 0, exec = 0, task = 0, stub = 0, heap_at = 0, heap_end = 0;
    uint32_t add_library(const std::string& name);
    void add(uint32_t base, int offset, const std::string& name, Call f);
    void nothing(uint32_t base, std::initializer_list<std::pair<int, const char*>> calls);
    void put32(uint32_t a, uint32_t d) { put16(a, uint16_t(d >> 16)); put16(a + 2, uint16_t(d)); }
    void put16(uint32_t a, uint16_t d) { m.ram[a] = uint8_t(d >> 8); m.ram[a + 1] = uint8_t(d); }
    uint16_t get16(uint32_t a) const { return uint16_t(m.long_at(a) >> 16); }
    uint32_t& d0() { return m.cpu.d[0]; }
    void push(uint32_t v) { m.cpu.a[7] -= 4; put32(m.cpu.a[7], v); }
    void exec_calls();
    void dos_calls(uint32_t base);
    void other_calls();

    // interrupts: a chain of servers for some, one handler for the others
    struct Server { uint32_t node; int priority; };
    std::vector<Server> servers[14];
    uint32_t handler[14] = {}, cia_handler[2][5] = {};
    struct Frame { uint32_t reg[6]; uint16_t todo; std::vector<uint32_t> nodes; size_t next; int bit; };
    std::vector<Frame> frames;                   // the interrupts being served, the innermost last
    void interrupted(int level);
    void next_server();
    void call_node(uint32_t node);
    int disabled = 0;

    struct File { std::vector<uint8_t> data; size_t at = 0; };
    std::map<uint32_t, File> files;
    uint32_t next_file = 1;

    std::map<uint32_t, std::string> devices;     // by their (made up) base
    uint32_t playing = 0;                        // the request a track is playing for
    bool do_io(uint32_t request);
    uint64_t tof = 0;
    bool waiting = false;
};
