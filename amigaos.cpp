#include "amigaos.h"
#include <algorithm>
#include <cstdio>
#include <cstring>

enum { VERTB = 5, PORTS = 3, EXTER = 13 };
static constexpr int INTENA = 0x09A, INTREQ = 0x09C, DMACON = 0x096;
static constexpr uint32_t TABLE = 0x400, DATA = 0x300;       // each library: its jumps below the base, its fields above

uint32_t AmigaOs::add_library(const std::string& name) {
    const uint32_t base = next_library + TABLE;
    next_library = base + DATA;
    libraries.push_back({name, base, {}});
    const size_t which = libraries.size() - 1;
    for (int offset = 6; offset <= int(TABLE) - 6; offset += 6) {
        const uint32_t at = base - uint32_t(offset);
        put16(at, 0x4EF9);                       // a jump to itself: what waits, waits there
        put32(at + 2, at);
        m.trap(at, [this, at, which, offset](Amiga&) {
            if (m.long_at(at + 2) != at) return false;       // SetFunction has put another in its place
            Library& l = libraries[which];
            const auto c = l.calls.find(offset);
            if (c == l.calls.end()) {
                m.warn(l.name + " -" + std::to_string(offset) + " is not implemented (from " + std::to_string(m.long_at(m.cpu.a[7])) + ")");
                m.cpu.d[0] = 0;
            } else if (!c->second.second()) return false;
            // programs look at the flags too: they are as the result would leave them
            m.cpu.sr = uint16_t((m.cpu.sr & ~0x0F) | (m.cpu.d[0] ? m.cpu.d[0] >> 31 << 3 : 4));
            m.ret();
            return true;
        });
    }
    return base;
}

void AmigaOs::add(uint32_t base, int offset, const std::string& name, Call f) {
    for (Library& l : libraries) if (l.base == base) l.calls[offset] = {name, std::move(f)};
}
void AmigaOs::nothing(uint32_t base, std::initializer_list<std::pair<int, const char*>> calls) {
    for (const auto& c : calls) add(base, c.first, c.second, [this] { d0() = 0; return true; });
}

void AmigaOs::start(uint32_t area, uint32_t stack, uint32_t entry) {
    std::fill(m.ram.begin() + area, m.ram.begin() + area + SIZE, uint8_t(0));
    stub = area;                                 // +0 RTE; +2.. one address for each level; +$20 next server; +$22 the end
    put16(stub, 0x4E73);
    task = area + 0x40;
    next_library = area + 0x140;
    exec = add_library("exec.library");
    put32(4, exec);
    put16(exec + 0x128, 0x0003);                 // AttnFlags: a 68020
    m.ram[exec + 0x212] = m.ram[exec + 0x213] = 50;          // VBlankFrequency, PowerSupplyFrequency
    put32(exec + 0x114, task);                   // ThisTask
    exec_calls();
    dos_calls(add_library("dos.library"));
    other_calls();

    for (uint32_t v = 2; v < 64; v++) put32(v * 4, stub);
    for (int level = 1; level <= 7; level++) {
        const uint32_t at = stub + uint32_t(level) * 2;
        put32(0x60 + uint32_t(level) * 4, at);
        put16(at, 0x4E73);
        m.trap(at, [this, level](Amiga&) { interrupted(level); return true; });
    }
    put16(stub + 0x20, 0x4E71);
    m.trap(stub + 0x20, [this](Amiga&) { next_server(); return true; });
    put16(stub + 0x22, 0x60FE);
    m.trap(stub + 0x22, [this](Amiga&) { ended = true; return false; });

    m.poke(DMACON, 0x7FFF);
    m.poke(DMACON, 0x8200 | 0x0040);
    m.poke(INTENA, 0x7FFF);
    m.poke(INTREQ, 0x7FFF);
    m.poke(INTENA, 0xC000 | 1 << PORTS | 1 << VERTB | 1 << EXTER);

    put16(stub + 0x30, 0x0A00);                  // the command line: a new line
    M68K& c = m.cpu;
    for (int i = 0; i < 8; i++) c.d[i] = c.a[i] = 0;
    m68k_set_sps(c, stack - 0x2000, stack);
    m68k_set_sr(c, 0x0000);                      // user mode, on its own stack
    c.d[0] = 1;
    c.a[0] = stub + 0x30;
    push(stub + 0x22);
    c.pc = entry;
}

// ---- interrupts ----

void AmigaOs::interrupted(int level) {
    static const uint16_t MASK[8] = {0, 0x0007, 0x0008, 0x0070, 0x0780, 0x1800, 0x2000, 0};
    M68K& c = m.cpu;
    frames.push_back({{c.d[0], c.d[1], c.a[0], c.a[1], c.a[5], c.a[6]}, uint16_t(m.asked() & MASK[level]), {}, 0, -1});
    next_server();
}

void AmigaOs::call_node(uint32_t node) {
    M68K& c = m.cpu;
    c.d[1] = m.asked();
    c.a[0] = 0xDFF000;
    c.a[1] = m.long_at(node + 14);               // is_Data, is_Code
    c.a[5] = m.long_at(node + 18);
    c.a[6] = exec;
    push(stub + 0x20);
    c.pc = c.a[5];
}

void AmigaOs::next_server() {
    Frame& f = frames.back();
    M68K& c = m.cpu;
    if (f.bit >= 0) {
        // a server that returns with Z clear has seen to it: the rest of the chain is not asked
        const bool chain = !handler[f.bit];
        if (chain && f.next && !(c.sr & 4) && f.bit != VERTB) f.next = f.nodes.size();
        if (f.next < f.nodes.size()) { call_node(f.nodes[f.next++]); return; }
        if (chain) m.poke(INTREQ, uint16_t(1 << f.bit));
        f.bit = -1;
    }
    for (int b = 13; b >= 0; b--) {
        if (!(f.todo >> b & 1)) continue;
        f.todo &= uint16_t(~(1 << b));
        f.bit = b;
        f.next = 0;
        f.nodes.clear();
        if (handler[b]) f.nodes.push_back(handler[b]);
        else {
            if (b == PORTS || b == EXTER) {
                const uint8_t icr = m.cia_peek(b == EXTER, 13);
                for (int i = 0; i < 5; i++) if ((icr >> i & 1) && cia_handler[b == EXTER][i]) f.nodes.push_back(cia_handler[b == EXTER][i]);
            }
            for (const Server& s : servers[b]) f.nodes.push_back(s.node);
        }
        next_server();
        return;
    }
    const uint32_t* r = f.reg;
    c.d[0] = r[0]; c.d[1] = r[1]; c.a[0] = r[2]; c.a[1] = r[3]; c.a[5] = r[4]; c.a[6] = r[5];
    frames.pop_back();
    c.pc = stub;                                 // RTE
}

// ---- exec.library ----

void AmigaOs::exec_calls() {
    M68K& c = m.cpu;
    const uint32_t e = exec;
    nothing(e, {{132, "Forbid"}, {138, "Permit"}, {210, "FreeMem"}, {336, "FreeSignal"}, {354, "AddPort"}, {360, "RemPort"},
                {414, "CloseLibrary"}, {450, "CloseDevice"}, {636, "CacheClearU"}, {642, "CacheClearE"}, {324, "Signal"}, {300, "SetTaskPri"}});
    add(e, 120, "Disable", [this] { disabled++; m.poke(INTENA, 0x4000); return true; });
    add(e, 126, "Enable", [this] { if (--disabled <= 0) { disabled = 0; m.poke(INTENA, 0xC000); } return true; });
    add(e, 162, "SetIntVector", [this, &c] {
        const int b = int(c.d[0] & 15);
        const uint32_t was = b < 14 ? handler[b] : 0;
        if (b < 14) handler[b] = c.a[1];
        d0() = was;
        return true;
    });
    add(e, 168, "AddIntServer", [this, &c] {
        const int b = int(c.d[0] & 15);
        const Server s = {c.a[1], int8_t(m.ram[c.a[1] + 9])};
        auto& l = servers[b % 14];
        l.insert(std::find_if(l.begin(), l.end(), [&](const Server& o) { return o.priority < s.priority; }), s);
        m.poke(INTENA, uint16_t(0x8000 | 1 << b));
        return true;
    });
    add(e, 174, "RemIntServer", [this, &c] {
        auto& l = servers[(c.d[0] & 15) % 14];
        l.erase(std::remove_if(l.begin(), l.end(), [&](const Server& o) { return o.node == c.a[1]; }), l.end());
        return true;
    });
    add(e, 198, "AllocMem", [this, &c] {
        const uint32_t n = (c.d[0] + 7) & ~7u;
        if (heap_at + n > heap_end) { m.warn("AllocMem: no room for " + std::to_string(n) + " bytes"); d0() = 0; return true; }
        d0() = heap_at;
        if (c.d[1] & 0x10000) std::fill(m.ram.begin() + heap_at, m.ram.begin() + heap_at + n, uint8_t(0));
        heap_at += n;
        return true;
    });
    add(e, 294, "FindTask", [this] { d0() = task; return true; });
    add(e, 330, "AllocSignal", [this] { d0() = 16; return true; });
    add(e, 420, "SetFunction", [this, &c] {
        const uint32_t at = c.a[1] + uint32_t(int32_t(int16_t(c.a[0])));
        const uint32_t was = m.long_at(at + 2);
        put16(at, 0x4EF9);
        put32(at + 2, c.d[0]);
        d0() = was;
        return true;
    });
    const auto open = [this, &c] {
        const std::string name = m.text(c.a[1]);
        d0() = 0;
        for (const Library& l : libraries) if (l.name == name) d0() = l.base;
        if (!d0()) m.warn("there is no " + name);
        return true;
    };
    add(e, 408, "OldOpenLibrary", open);
    add(e, 552, "OpenLibrary", open);
    add(e, 498, "OpenResource", open);
    add(e, 444, "OpenDevice", [this, &c] {
        const std::string name = m.text(c.a[0]);
        if (name != "cd.device" && name != "input.device" && name != "audio.device") { m.warn("there is no " + name); d0() = 0xFFFFFFFF; return true; }
        const uint32_t base = stub + 0x100 + uint32_t(name[0]);                  // only told apart
        devices[base] = name;
        put32(c.a[1] + 0x14, base);
        put32(c.a[1] + 0x18, 0);
        m.ram[c.a[1] + 0x1F] = 0;
        d0() = 0;
        return true;
    });
    add(e, 456, "DoIO", [this, &c] { do_io(c.a[1]); d0() = 0; return true; });
    add(e, 462, "SendIO", [this, &c] { do_io(c.a[1]); return true; });
    add(e, 468, "CheckIO", [this, &c] { d0() = c.a[1] == playing && audio.track() ? 0 : c.a[1]; return true; });
    add(e, 474, "WaitIO", [this, &c] { if (c.a[1] == playing && audio.track()) return false; d0() = 0; return true; });
    add(e, 480, "AbortIO", [this, &c] {
        if (c.a[1] == playing) {
            audio.stop();
            playing = 0;
            if (verbose) printf("[frame %llu] stop\n", (unsigned long long)m.frame);
        }
        d0() = 0;
        return true;
    });
    add(e, 624, "CopyMem", [this, &c] {
        const uint32_t n = c.d[0];
        if (c.a[0] + n <= Amiga::CHIP_SIZE && c.a[1] + n <= Amiga::CHIP_SIZE) memmove(&m.ram[c.a[1]], &m.ram[c.a[0]], n);
        return true;
    });
}

// an IORequest: +$14 device, +$1c command, +$1f error, +$20 actual, +$24 length, +$28 data, +$2c offset
bool AmigaOs::do_io(uint32_t r) {
    const std::string& name = devices[m.long_at(r + 0x14)];
    const int command = get16(r + 0x1C);
    const uint32_t length = m.long_at(r + 0x24), data = m.long_at(r + 0x28), offset = m.long_at(r + 0x2C);
    m.ram[r + 0x1F] = 0;
    if (name == "cd.device") {
        switch (command) {
        case 32: {                               // CD_INFO: its status word: closed, disc, spinning, table of contents, data, playing
            const uint16_t status = uint16_t(0x1F | (audio.track() ? 0x20 : 0));
            for (uint32_t i = 0; i < std::min(length, 34u); i += 2) put16(data + i, i == 0x18 ? status : i <= 4 || i == 0x14 ? 75 : i == 6 ? 2048 : 0);
            put32(r + 0x20, std::min(length, 34u));
            return true;
        }
        case 37:                                 // CD_PLAYTRACK
            if (verbose) printf("[frame %llu] play track %u\n", (unsigned long long)m.frame, offset);
            if (audio.play(int(offset), int(length))) playing = r; else m.ram[r + 0x1F] = 0xEC;
            return true;
        case 35: audio.pause(length != 0); return true;      // CD_PAUSE
        case 44: return true;                    // CD_ATTENUATE
        default: break;
        }
    } else if (name == "input.device" && (command == 9 || command == 10)) return true;   // a handler: there is no input to give it
    m.warn((name.empty() ? "a device not opened" : name) + ": command " + std::to_string(command) + " is not implemented");
    m.ram[r + 0x1F] = 0xFD;
    return false;
}

// ---- dos.library: files on the disc, whole ----

void AmigaOs::dos_calls(uint32_t base) {
    M68K& c = m.cpu;
    add(base, 30, "Open", [this, &c] {
        std::string name = m.text(c.d[1], 256);
        if (const size_t colon = name.find(':'); colon != std::string::npos) name.erase(0, colon + 1);
        File file;
        const DiscFile* f = disc.find(name);
        d0() = 0;
        if (!f || !disc.read(*f, file.data)) { m.warn("there is no file " + name); return true; }
        file.data.resize(f->size);
        if (verbose) printf("[frame %llu] open %s, %u bytes\n", (unsigned long long)m.frame, name.c_str(), f->size);
        files[next_file] = std::move(file);
        d0() = next_file++;
        return true;
    });
    add(base, 36, "Close", [this, &c] { files.erase(c.d[1]); d0() = 0xFFFFFFFF; return true; });
    add(base, 42, "Read", [this, &c] {
        const auto f = files.find(c.d[1]);
        if (f == files.end() || c.d[2] >= Amiga::CHIP_SIZE) { d0() = 0xFFFFFFFF; return true; }
        const size_t n = std::min({size_t(c.d[3]), f->second.data.size() - f->second.at, size_t(Amiga::CHIP_SIZE - c.d[2])});
        std::copy_n(f->second.data.begin() + int64_t(f->second.at), n, m.ram.begin() + c.d[2]);
        f->second.at += n;
        d0() = uint32_t(n);
        return true;
    });
    add(base, 66, "Seek", [this, &c] {
        const auto f = files.find(c.d[1]);
        if (f == files.end()) { d0() = 0xFFFFFFFF; return true; }
        const int64_t from = int32_t(c.d[3]) < 0 ? 0 : c.d[3] == 0 ? int64_t(f->second.at) : int64_t(f->second.data.size()), to = from + int32_t(c.d[2]);
        const uint32_t was = uint32_t(f->second.at);
        if (to < 0 || to > int64_t(f->second.data.size())) { d0() = 0xFFFFFFFF; return true; }
        f->second.at = size_t(to);
        d0() = was;
        return true;
    });
    nothing(base, {{132, "IoErr"}, {198, "Delay"}});
}

// ---- graphics, intuition, lowlevel, freeanim, the CIAs ----

void AmigaOs::other_calls() {
    M68K& c = m.cpu;
    const uint32_t g = add_library("graphics.library");
    m.ram[g + 0xEC] = 0x0F;                      // ChipRevBits0: Alice and Lisa
    put32(g + 0x26, stub + 0x38);                // copinit, LOFlist, SHFlist: a list that ends at once
    put32(g + 0x32, stub + 0x38);
    put32(g + 0x36, stub + 0x38);
    put32(stub + 0x38, 0xFFFFFFFE);
    // they keep every register, and WaitBlit leaves Z set: the Blitter is not busy
    add(g, 228, "WaitBlit", [this, &c] { m.ret(); c.sr = uint16_t((c.sr & ~0x0F) | 4); return false; });
    add(g, 456, "OwnBlitter", [this] { m.ret(); return false; });
    add(g, 462, "DisownBlitter", [this] { m.ret(); return false; });
    add(g, 222, "LoadView", [this, &c] { put32(libraries[2].base + 0x22, c.a[1]); return true; });
    add(g, 270, "WaitTOF", [this] {
        if (!waiting) { waiting = true; tof = m.frame; }
        if (m.frame == tof) return false;
        waiting = false;
        return true;
    });
    nothing(add_library("intuition.library"), {{384, "RemakeDisplay"}, {390, "RethinkDisplay"}, {78, "CloseWorkBench"}, {210, "OpenWorkBench"}});
    add_library("freeanim.library");
    add(add_library("lowlevel.library"), 30, "ReadJoyPort", [this, &c] {
        if (c.d[0] != 1) { d0() = 0; return true; }          // nothing in the other port
        static const std::pair<uint32_t, int> bits[] = {
            {PAD_RIGHT, 0}, {PAD_LEFT, 1}, {PAD_DOWN, 2}, {PAD_UP, 3}, {PAD_PLAY, 17}, {PAD_RW, 18}, {PAD_FF, 19},
            {PAD_GREEN, 20}, {PAD_YELLOW, 21}, {PAD_RED, 22}, {PAD_BLUE, 23}};
        d0() = 0x10000000;                       // a CD32 pad
        for (const auto& b : bits) if (m.pad & b.first) d0() |= 1u << b.second;
        return true;
    });
    for (int which = 0; which < 2; which++) {
        const uint32_t r = add_library(which ? "ciab.resource" : "ciaa.resource");
        add(r, 6, "AddICRVector", [this, &c, which] {
            uint32_t& h = cia_handler[which][(c.d[0] & 7) % 5];
            d0() = h;
            if (!h) { h = c.a[1]; m.cia_poke(which, 13, uint8_t(0x80 | 1 << (c.d[0] & 7) )); }
            return true;
        });
        add(r, 12, "RemICRVector", [this, &c, which] {
            cia_handler[which][(c.d[0] & 7) % 5] = 0;
            m.cia_poke(which, 13, uint8_t(1 << (c.d[0] & 7)));
            return true;
        });
        add(r, 18, "AbleICR", [this, &c, which] { m.cia_poke(which, 13, uint8_t(c.d[0])); d0() = 0; return true; });
        nothing(r, {{24, "SetICR"}});
    }
}
