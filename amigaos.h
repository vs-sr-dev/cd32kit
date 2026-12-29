// As much of AmigaOS as a game uses that keeps it alive: libraries whose functions are answered here, the
// chains of interrupt servers, files from the disc, the CD's music, the program's tasks.
// What is not there is reported once on stderr, by its library and offset.
#pragma once
#include <deque>
#include <functional>
#include <map>
#include <set>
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
    bool trace = false;                          // every call the program makes, on stdout
    bool ended = false;                          // the program has returned to the shell

    AmigaOs(Amiga& machine, const Disc& d) : m(machine), disc(d), audio(d) {}
    // Puts the system in the RAM from `area` on (SIZE bytes), and the CPU at `entry` as the shell would.
    static constexpr uint32_t SIZE = 0xA000;
    void start(uint32_t area, uint32_t stack, uint32_t entry);
    // memory for AllocMem, for libraries on the disc and for load(), if the game has any use for it
    void heap(uint32_t from, uint32_t to) { blocks = {{from, to - from}}; }
    std::vector<uint32_t> load(const std::string& file, std::string& err);      // LoadSeg: the hunks' addresses
    // pixels of the RAM a screen of Intuition's shows, for tests
    uint32_t front_screen() const { return screens.empty() ? 0 : screens.front(); }

private:
    // false: not yet, ask again; or, with the CPU sent elsewhere, that it has seen to its own return
    using Call = std::function<bool()>;
    struct Library { std::string name; uint32_t base = 0; std::map<int, std::pair<std::string, Call>> calls; };
    std::vector<Library> libraries;
    uint32_t next_library = 0, exec = 0, task = 0, stub = 0;
    uint32_t add_library(const std::string& name);
    void add(uint32_t base, int offset, const std::string& name, Call f);
    void nothing(uint32_t base, std::initializer_list<std::pair<int, const char*>> calls);
    void put32(uint32_t a, uint32_t d) { put16(a, uint16_t(d >> 16)); put16(a + 2, uint16_t(d)); }
    void put16(uint32_t a, uint16_t d) { a &= Amiga::CHIP_SIZE - 2; m.ram[a] = uint8_t(d >> 8); m.ram[a + 1] = uint8_t(d); }
    uint16_t get16(uint32_t a) const { return uint16_t(m.long_at(a) >> 16); }
    uint32_t& d0() { return m.cpu.d[0]; }
    void push(uint32_t v) { m.cpu.a[7] -= 4; put32(m.cpu.a[7], v); }
    // runs a routine of the program's, then `then`, which leaves the CPU where it is to go on
    void run(uint32_t pc, std::function<void()> then);

    std::map<uint32_t, uint32_t> blocks, taken;  // free memory and memory given, by address
    uint32_t allocate(uint32_t size);
    void release(uint32_t at);
    void show_memory();

    void exec_calls();
    void ports();
    bool open_library(const std::string& name);  // from the disc
    void init_struct(uint32_t table, uint32_t to);

    // lists and message ports
    uint32_t rem_head(uint32_t list);
    void add_tail(uint32_t list, uint32_t node);
    void new_port(uint32_t port, int bit);
    void put_message(uint32_t port, uint32_t message);

    // Tasks, by the address of their structure; `task` is the one running.
    struct Thread {
        uint32_t d[8] = {}, a[7] = {}, sp = 0, pc = 0;
        uint16_t sr = 0;
        uint32_t signals = 0, signals_used = 0x0000FFFF;
        bool waiting = false;                    // in a call that has not been answered yet
        uint64_t until = 0;                      // ... for this frame
        std::vector<std::function<void()>> after;
    };
    std::map<uint32_t, Thread> threads;
    uint32_t woken = 0;                          // the most important of those with something new to do
    Thread& now() { return threads[task]; }
    void signal(uint32_t task, uint32_t mask);
    bool urgent() const;
    void change(uint32_t to);
    bool give_way();
    void leave();

    // Intuition's screens, the one in front first, and what they show
    std::vector<uint32_t> screens;
    uint32_t copper_list = 0;
    bool shown = false;
    void display_calls();
    uint32_t sprites[8] = {};                    // what each shows: two control words, its lines, and two more
    int sprites_taken = 0;
    void show();

    std::map<std::string, std::vector<uint8_t>> written;     // files the program has made
    std::map<std::string, std::vector<uint8_t>> memory() const;
    bool keep(const std::map<std::string, std::vector<uint8_t>>& kept);
    int io_error = 0;

    void dos_calls(uint32_t base);
    void other_calls();

    // interrupts: a chain of servers for some, one handler for the others
    struct Server { uint32_t node; int priority; };
    std::vector<Server> servers[14];
    uint32_t handler[14] = {}, cia_handler[2][5] = {};
    std::vector<uint32_t> caused;                // software interrupts still to be served
    struct Frame { uint32_t reg[6]; uint16_t todo; std::vector<uint32_t> nodes; size_t next; int bit; };
    std::vector<Frame> frames;                   // the interrupts being served, the innermost last
    void interrupted(int level);
    void next_server();
    void call_node(uint32_t node);
    int disabled = 0;

    struct File { std::vector<uint8_t> data; size_t at = 0; std::string name; bool changed = false; };
    std::map<uint32_t, File> files;
    uint32_t next_file = 1;

    std::map<uint32_t, std::string> devices;     // by their (made up) base
    uint32_t playing = 0;                        // the request a track is playing for
    bool do_io(uint32_t request);
    void channels(uint32_t request);
    uint32_t device(const std::string& name);
    std::set<uint32_t> pending;                  // requests not answered yet
    void begin_io(uint32_t request);
    void finish_io(uint32_t request, int error);
    void abort_io(uint32_t request);
    bool io_done(uint32_t request) const;
    struct Voice { std::deque<uint32_t> queue; uint32_t count = 0; } voices[4];         // audio.device's
    bool audio_io(uint32_t request, int command);
    void voice_load(int n, uint32_t request);
    void voice_level(int n, uint32_t request);
    void voice_start(int n);
    void voice_again(int n);
    void voice_next(int n);
    std::vector<uint32_t> disc_servers;          // called 75 times a second while the disc is read
    int disc_frames = 0, disc_time = 0;
};
