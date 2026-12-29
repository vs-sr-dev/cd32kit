#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <set>
#include <sstream>
#include "png.h"
#include "runner.h"
#include "window.h"

struct Press { uint64_t from, to; uint32_t button; int dx, dy; };
enum : uint32_t { MOUSE_LEFT = 1u << 30, MOUSE_RIGHT = 1u << 31 };

static uint32_t button(const std::string& s) {
    static const std::pair<const char*, uint32_t> names[] = {
        {"red", PAD_RED}, {"blue", PAD_BLUE}, {"green", PAD_GREEN}, {"yellow", PAD_YELLOW}, {"play", PAD_PLAY},
        {"rw", PAD_RW}, {"ff", PAD_FF}, {"up", PAD_UP}, {"down", PAD_DOWN}, {"left", PAD_LEFT}, {"right", PAD_RIGHT},
        {"lmb", MOUSE_LEFT}, {"rmb", MOUSE_RIGHT}};
    for (const auto& n : names) if (s == n.first) return n.second;
    return 0;
}

static int usage(const char* name) {
    fprintf(stderr, "%s DISC.cue [--mouse] [--nvram FILE] [--verbose]    play, in a window\n"
                    "%s DISC.cue --frames N [--snap N,N,...] [--every N] [--out DIR]\n"
                    "    [--press FRAME+COUNT:BUTTON;...] [--ram FILE] [--wav FILE] [--paste FRAME:TEXT] [--poke FRAME:ADDRESS=LONG] [--mouse] [--nvram FILE] [--verbose]\n"
                    "buttons: red blue green yellow play rw ff up down left right lmb rmb, and mDX,DY\n", name, name);
    return 2;
}

int run_game(int argc, char** argv, const char* name, const std::function<std::unique_ptr<Game>(Amiga&, const Disc&)>& make) {
    std::string cue, ram, wav, paste, nvram, out = ".";
    uint64_t frames = 0, every = 0, paste_at = 0;
    std::set<uint64_t> snaps;
    std::vector<Press> presses;
    struct Poke { uint64_t frame; uint32_t at, value; };
    std::vector<Poke> pokes;                     // long words to put in RAM, to see what is far into a game
    bool verbose = false, mouse = false;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        const bool more = i + 1 < argc;
        if (a == "--verbose") verbose = true;
        else if (a == "--mouse") mouse = true;
        else if (a == "--frames" && more) frames = strtoull(argv[++i], nullptr, 10);
        else if (a == "--every" && more) every = strtoull(argv[++i], nullptr, 10);
        else if (a == "--out" && more) out = argv[++i];
        else if (a == "--ram" && more) ram = argv[++i];
        else if (a == "--nvram" && more) nvram = argv[++i];
        else if (a == "--paste" && more) {
            char* text = nullptr;
            paste_at = strtoull(argv[++i], &text, 10);
            if (*text != ':') return usage(name);
            paste = text + 1;
        } else if (a == "--poke" && more) {
            unsigned long long at = 0;
            unsigned address = 0, value = 0;
            if (sscanf(argv[++i], "%llu:%x=%x", &at, &address, &value) != 3) return usage(name);
            pokes.push_back({at, address & (Amiga::CHIP_SIZE - 2), value});
        } else if (a == "--wav" && more) wav = argv[++i];
        else if (a == "--snap" && more) {
            std::stringstream s(argv[++i]);
            for (std::string x; std::getline(s, x, ',');) snaps.insert(strtoull(x.c_str(), nullptr, 10));
        } else if (a == "--press" && more) {
            std::stringstream s(argv[++i]);
            for (std::string x; std::getline(s, x, ';');) {
                unsigned long long at = 0, n = 0;
                char what[16] = {};
                if (sscanf(x.c_str(), "%llu+%llu:%15s", &at, &n, what) != 3) return usage(name);
                Press p = {at, at + n, button(what), 0, 0};
                if (!p.button && sscanf(what, "m%d,%d", &p.dx, &p.dy) != 2) return usage(name);
                presses.push_back(p);
            }
        } else if (a[0] != '-' && cue.empty()) cue = a;
        else return usage(name);
    }
    if (cue.empty()) return usage(name);

    Disc disc;
    std::string err;
    if (!disc.open(cue, err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    Amiga m;
    m.cpu.on_reset = [](void* p) { auto& a = *static_cast<Amiga*>(p); a.reset = a.cpu.halted = true; };     // the console starts again, once the frame is over
    const Amiga off = m;
    std::unique_ptr<Game> game = make(m, disc);
    if (mouse && !game->uses_mouse()) fprintf(stderr, "%s has no use for the mouse\n", name);
    game->mouse = mouse = mouse && game->uses_mouse();
    if (verbose) { setvbuf(stdout, nullptr, _IONBF, 0); game->verbose(); }
    if (!game->boot(err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    if (nvram.empty() && !frames && game->saves()) {
        std::string file = name;
        for (char& c : file) c = c == ' ' ? '-' : char(tolower(static_cast<unsigned char>(c)));
        nvram = (std::filesystem::absolute(argv[0]).parent_path() / "nvram" / (file + ".nvr")).string();
    }
    if (!nvram.empty() && std::filesystem::exists(nvram) && !m.eeprom.load(nvram)) {
        fprintf(stderr, "%s is not a CD32 memory (1024 bytes)\n", nvram.c_str());       // and would be overwritten
        return 1;
    }
    // to disk once the game has left it alone for half a second
    std::vector<uint8_t> written;
    int quiet = 0;
    bool told = false;
    const auto keep = [&](bool now) {
        if (nvram.empty() || !m.eeprom.dirty) return;
        if (!now && (written != m.eeprom.mem || ++quiet < 25)) { if (written != m.eeprom.mem) quiet = 0; written = m.eeprom.mem; return; }
        quiet = 0;
        if (!m.eeprom.save_keeping(nvram) && !told) { told = true; fprintf(stderr, "cannot write %s\n", nvram.c_str()); }
    };
    const Amiga::View view = game->view();
    // between frames: true when there is no more to play
    const auto over = [&] {
        keep(false);
        if (m.reset) {
            const Eeprom memory = m.eeprom;
            const uint64_t frame = m.frame, instructions = m.instructions;
            game.reset();
            m = off;
            m.eeprom = memory;
            m.frame = frame;
            m.instructions = instructions;
            game = make(m, disc);
            if (verbose) { printf("[frame %llu] the console starts again\n", (unsigned long long)frame); game->verbose(); }
            if (!game->boot(err)) { fprintf(stderr, "%s\n", err.c_str()); return true; }
        }
        game->mouse = mouse;
        return game->ended();
    };
    if (!frames) {
        const int code = window_run(m, [&]() -> CdAudio& { return game->cd(); }, name, [&](const std::string& s) { game->paste(s); }, over,
                                    game->uses_mouse() ? &mouse : nullptr, view);
        keep(true);
        return code;
    }
    std::filesystem::create_directories(out);
    std::vector<int16_t> sound;

    const auto t0 = std::chrono::steady_clock::now();
    bool alive = true;
    while (alive && !over() && m.frame < frames) {
        if (!paste.empty() && m.frame == paste_at) game->paste(paste);
        for (const Poke& p : pokes) if (p.frame == m.frame) for (int i = 0; i < 4; i++) m.ram[p.at + uint32_t(i)] = uint8_t(p.value >> (24 - i * 8));
        uint32_t held = 0;
        for (const Press& p : presses) {
            if (m.frame < p.from || m.frame >= p.to) continue;
            held |= p.button;
            m.mouse_x = uint8_t(m.mouse_x + p.dx);
            m.mouse_y = uint8_t(m.mouse_y + p.dy);
        }
        m.pad = held & ~(MOUSE_LEFT | MOUSE_RIGHT);
        m.mouse_left = held & MOUSE_LEFT;
        m.mouse_right = held & MOUSE_RIGHT;
        alive = m.run_frame();
        if (!wav.empty()) sound.insert(sound.end(), m.paula.out.begin(), m.paula.out.end());
        if (snaps.count(m.frame) || (every && m.frame % every == 0)) {
            std::vector<uint32_t> px(size_t(view.w) * size_t(view.h) * 2);       // each line twice: square pixels
            for (int y = 0; y < view.h * 2; y++)
                memcpy(&px[size_t(y) * size_t(view.w)], &m.fb[size_t(view.y + y / 2) * Amiga::FB_W + size_t(view.x)],
                       size_t(view.w) * sizeof(uint32_t));
            char file[32];
            snprintf(file, sizeof file, "/f%05llu.png", (unsigned long long)m.frame);
            if (!png_write(out + file, px.data(), view.w, view.h * 2, view.w)) { fprintf(stderr, "cannot write %s\n", (out + file).c_str()); return 1; }
        }
    }
    if (verbose) {
        printf("stack:");
        for (int i = 0; i < 8; i++) printf(" %06X", m.long_at(m.cpu.a[7] + uint32_t(i) * 4));
        printf("\ncustom:");
        for (const int r : {0x08E, 0x090, 0x092, 0x094, 0x096, 0x09A, 0x100, 0x102, 0x104, 0x106, 0x108, 0x10A, 0x10C, 0x1FC}) printf(" %03X=%04X", r, m.written(r));
        printf("\non: DMACON %04X INTENA %04X INTREQ %04X", m.dma(), m.enabled(), m.pending());
        printf("\ncop1 %06X cop2 %06X planes", m.pointer(0x080), m.pointer(0x084));
        for (int i = 0; i < 8; i++) printf(" %06X", m.pointer(0x0E0 + i * 4));
        printf("\n");
    }
    if (!wav.empty()) if (FILE* f = fopen(wav.c_str(), "wb")) {              // Paula alone, without the CD
        const uint32_t n = uint32_t(sound.size() * 2), head[11] = {0x46464952, n + 36, 0x45564157, 0x20746D66, 16, 0x00020001, Paula::RATE, Paula::RATE * 4, 0x00100004, 0x61746164, n};
        fwrite(head, 1, sizeof head, f);
        fwrite(sound.data(), 2, sound.size(), f);
        fclose(f);
    }
    if (!ram.empty()) if (FILE* f = fopen(ram.c_str(), "wb")) { fwrite(m.ram.data(), 1, m.ram.size(), f); fclose(f); }
    keep(true);
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    printf("%llu frames, %llu instructions, %.1f s (%.0f frames/s); pc $%06X sr $%04X\n", (unsigned long long)m.frame,
           (unsigned long long)m.instructions, s, double(m.frame) / s, m.cpu.pc, m.cpu.sr);
    if (game->ended()) printf("the program has ended\n");
    if (!alive) { fprintf(stderr, "the CPU has halted\n"); return 1; }
    return 0;
}
