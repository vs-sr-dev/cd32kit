#include "amigaos.h"
#include "hunk.h"
#include <algorithm>
#include <cstdio>
#include <cstring>

enum { VERTB = 5, SOFT = 2, PORTS = 3, EXTER = 13 };
static constexpr int INTENA = 0x09A, INTREQ = 0x09C, DMACON = 0x096;
static constexpr uint32_t TABLE = 0x400, DATA = 0x300;       // each library: its jumps below the base, its fields above

static std::string hex(uint32_t v) {
    char s[12];
    snprintf(s, sizeof s, "%06X", v);
    return s;
}

uint32_t AmigaOs::add_library(const std::string& name) {
    const uint32_t base = next_library + TABLE;
    next_library = base + DATA;
    libraries.push_back({name, base, {}});
    put16(base + 0x14, 40);                      // lib_Version
    const size_t which = libraries.size() - 1;
    for (int offset = 6; offset <= int(TABLE) - 6; offset += 6) {
        const uint32_t at = base - uint32_t(offset);
        put16(at, 0x4EF9);                       // a jump to itself: what waits, waits there
        put32(at + 2, at);
        m.trap(at, [this, at, which, offset](Amiga&) {
            if (m.long_at(at + 2) != at) return false;       // SetFunction has put another in its place
            Library& l = libraries[which];
            const auto c = l.calls.find(offset);
            if (trace && !now().waiting)
                printf("[frame %llu] %06X %s %s d0 %X d1 %X a0 %06X a1 %06X\n", (unsigned long long)m.frame, m.long_at(m.cpu.a[7]), l.name.c_str(),
                       c == l.calls.end() ? std::to_string(-offset).c_str() : c->second.first.c_str(), m.cpu.d[0], m.cpu.d[1], m.cpu.a[0], m.cpu.a[1]);
            if (c == l.calls.end()) {
                m.warn(l.name + " -" + std::to_string(offset) + " is not implemented (from $" + hex(m.long_at(m.cpu.a[7])) + ")");
                m.cpu.d[0] = 0;
            } else if (!c->second.second()) {
                if (m.cpu.pc != at) return true;             // it has gone elsewhere
                now().waiting = true;
                return give_way();                           // someone else's turn, if there is anyone
            }
            now().waiting = false;
            // programs look at the flags too: they are as the result would leave them
            m.cpu.sr = uint16_t((m.cpu.sr & ~0x0F) | (m.cpu.d[0] ? m.cpu.d[0] >> 31 << 3 : 4));
            m.ret();
            if (woken && frames.empty() && !(m.cpu.sr & SR_S) && urgent()) change(woken);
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
    threads.clear();
    threads[task];
    next_library = area + 0x180;
    exec = add_library("exec.library");
    put32(4, exec);
    put16(exec + 0x128, 0x0003);                 // AttnFlags: a 68020
    m.ram[exec + 0x212] = m.ram[exec + 0x213] = 50;          // VBlankFrequency, PowerSupplyFrequency
    put32(exec + 0x114, task);                   // ThisTask
    show_memory();
    exec_calls();
    dos_calls(add_library("dos.library"));
    other_calls();

    for (uint32_t v = 2; v < 64; v++) put32(v * 4, stub);
    // what AmigaOS would answer with a Guru Meditation
    for (uint32_t v = 2; v < 12; v++) {
        const uint32_t at = stub + 0x140 + v * 2;
        if (v == 9) continue;
        put32(v * 4, at);
        put16(at, 0x60FE);
        m.trap(at, [this, v](Amiga&) {
            const uint32_t frame = m.cpu.a[7] + (v < 4 ? 8 : 0), pc = m.long_at(frame + 2);          // address errors say more first
            char s[96];
            snprintf(s, sizeof s, "the program has crashed: exception %u at $%06X", v, pc);
            m.warn(s);
            ended = true;
            return false;
        });
    }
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
    put16(stub + 0x24, 0x4E71);
    m.trap(stub + 0x24, [this](Amiga&) {
        const std::function<void()> f = std::move(now().after.back());
        now().after.pop_back();
        f();
        return true;
    });
    put16(stub + 0x26, 0x60FE);
    m.trap(stub + 0x26, [this](Amiga&) { leave(); return true; });
    put32(task + 0xAC, (stub + 0x120) >> 2);      // pr_CLI: started from the shell, so there is no message from Workbench
    new_port(task + 0x5C, 8);
    put32(task + 0x3A, stack - 0x6000);          // tc_SPLower, tc_SPUpper
    put32(task + 0x3E, stack - 0x2000);

    m.poke(DMACON, 0x7FFF);
    m.poke(DMACON, 0x8200 | 0x0040);
    m.poke(INTENA, 0x7FFF);
    m.poke(INTREQ, 0x7FFF);
    m.poke(INTENA, 0xC000 | 1 << SOFT | 1 << PORTS | 1 << VERTB | 1 << EXTER);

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
        if (chain && f.next && !(c.sr & 4) && f.bit != VERTB && f.bit != SOFT) f.next = f.nodes.size();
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
        if (b >= 7 && b <= 10 && !voices[b - 7].queue.empty()) voice_again(b - 7);
        if (b == VERTB && playing && !audio.track()) { const uint32_t r = playing; playing = 0; finish_io(r, 0); }
        if (b == VERTB && !disc_servers.empty() && audio.track()) {
            disc_time += 75;
            disc_frames += disc_time / 50;
            disc_time %= 50;
            m.poke(INTREQ, 0x8000 | 1 << PORTS);
        }
        if (handler[b]) f.nodes.push_back(handler[b]);
        else {
            if (b == PORTS || b == EXTER) {
                const uint8_t icr = m.cia_peek(b == EXTER, 13);
                if (b == PORTS) for (; disc_frames; disc_frames--) f.nodes.insert(f.nodes.end(), disc_servers.begin(), disc_servers.end());
                for (int i = 0; i < 5; i++) if ((icr >> i & 1) && cia_handler[b == EXTER][i]) f.nodes.push_back(cia_handler[b == EXTER][i]);
            }
            for (const Server& s : servers[b]) f.nodes.push_back(s.node);
            if (b == SOFT) f.nodes.swap(caused);
        }
        next_server();
        return;
    }
    const uint32_t* r = f.reg;
    c.d[0] = r[0]; c.d[1] = r[1]; c.a[0] = r[2]; c.a[1] = r[3]; c.a[5] = r[4]; c.a[6] = r[5];
    frames.pop_back();
    c.pc = stub;                                 // RTE
    // something more urgent than what was interrupted has been waiting for this
    if (woken && frames.empty() && !(bus_r16(c, c.a[7]) & SR_S) && urgent()) {
        const uint16_t sr = bus_r16(c, c.a[7]);
        c.pc = m.long_at(c.a[7] + 2);
        c.a[7] += 6;
        m68k_set_sr(c, sr);
        change(woken);
    }
}

// ---- tasks: only one runs until it waits, or until a more important one has something to do ----

bool AmigaOs::urgent() const {
    return woken != task && threads.count(woken) && int8_t(m.ram[woken + 9]) > int8_t(m.ram[task + 9]);
}
void AmigaOs::signal(uint32_t t, uint32_t mask) {
    const auto to = threads.find(t);
    if (to == threads.end()) return;
    to->second.signals |= mask;
    if (t != task && (!threads.count(woken) || int8_t(m.ram[t + 9]) > int8_t(m.ram[woken + 9]))) woken = t;
}
void AmigaOs::change(uint32_t to) {
    M68K& c = m.cpu;
    if (const auto t = threads.find(task); t != threads.end()) {
        Thread& w = t->second;
        for (int i = 0; i < 8; i++) w.d[i] = c.d[i];
        for (int i = 0; i < 7; i++) w.a[i] = c.a[i];
        w.sp = c.a[7]; w.pc = c.pc; w.sr = c.sr;
    }
    if (woken == to) woken = 0;
    task = to;
    put32(exec + 0x114, task);
    const Thread& n = now();
    for (int i = 0; i < 8; i++) c.d[i] = n.d[i];
    for (int i = 0; i < 7; i++) c.a[i] = n.a[i];
    c.a[7] = n.sp; c.pc = n.pc;
    c.sr = uint16_t(n.sr & 0xFF1F);
}
// The next in turn runs.  One that waits looks again at what it waits for, and gives way in its turn.
bool AmigaOs::give_way() {
    if (threads.size() < 2 || !frames.empty() || (m.cpu.sr & SR_S)) return false;
    auto t = threads.upper_bound(task);
    if (t == threads.end()) t = threads.begin();
    change(t->first);
    return false;                                // time passes meanwhile
}
void AmigaOs::leave() {
    const uint32_t was = task;
    auto t = threads.upper_bound(task);
    if (t == threads.end()) t = threads.begin();
    if (t->first == was) { ended = true; return; }
    change(t->first);
    threads.erase(was);
}

// ---- exec.library ----

void AmigaOs::exec_calls() {
    M68K& c = m.cpu;
    const uint32_t e = exec;
    nothing(e, {{132, "Forbid"}, {138, "Permit"}, {360, "RemPort"}, {390, "FindPort"},
                {414, "CloseLibrary"}, {450, "CloseDevice"}, {636, "CacheClearU"}, {642, "CacheClearE"}});
    ports();
    add(e, 30, "Supervisor", [this, &c] {        // the routine at a5, which ends with an RTE
        const uint32_t back = m.long_at(c.a[7]);
        const uint16_t sr = c.sr;
        c.a[7] += 4;
        m68k_set_sr(c, uint16_t(sr | SR_S));
        push(back);
        c.a[7] -= 2;
        put16(c.a[7], sr);
        c.pc = c.a[5];
        return false;
    });
    add(e, 150, "SuperState", [this, &c] {       // on the caller's stack; the system's comes back in d0
        m.ret();
        const uint32_t stack = c.a[7];
        m68k_set_sr(c, uint16_t(c.sr | SR_S));
        d0() = c.a[7];
        c.a[7] = stack;
        return false;
    });
    add(e, 156, "UserState", [this, &c] {
        m.ret();
        const uint32_t stack = c.a[7];
        c.a[7] = d0();
        m68k_set_sr(c, uint16_t(c.sr & ~SR_S));
        c.a[7] = stack;
        return false;
    });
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
        const uint32_t n = c.d[0];
        d0() = c.d[1] & 4 ? 0 : allocate(n);                 // no fast memory
        if (d0() && (c.d[1] & 0x10000)) std::fill(m.ram.begin() + d0(), m.ram.begin() + d0() + ((n + 7) & ~7u), uint8_t(0));
        return true;
    });
    add(e, 180, "Cause", [this, &c] {            // a software interrupt: once, however often it is asked for before
        if (std::find(caused.begin(), caused.end(), c.a[1]) == caused.end()) caused.push_back(c.a[1]);
        m.poke(INTREQ, 0x8000 | 1 << SOFT);
        return true;
    });
    add(e, 204, "AllocAbs", [this, &c] {
        const uint32_t at = c.a[1] & ~7u, size = (c.d[0] + (c.a[1] & 7) + 7) & ~7u;
        auto b = blocks.upper_bound(at);
        d0() = 0;
        if (b == blocks.begin()) return true;
        --b;
        const uint32_t from = b->first, end = from + b->second;
        if (at + size > end) return true;
        blocks.erase(b);
        if (at > from) blocks[from] = at - from;
        if (end > at + size) blocks[at + size] = end - at - size;
        taken[at] = size;
        show_memory();
        d0() = at;
        return true;
    });
    add(e, 210, "FreeMem", [this, &c] {
        // a program may give back a piece of what it was given: the rest stays its own
        const uint32_t at = c.a[1] & ~7u, size = (c.d[0] + (c.a[1] & 7) + 7) & ~7u;
        auto t = taken.upper_bound(at);
        if (!at || !size) return true;
        if (t == taken.begin() || (--t)->first + t->second < at + size) { release(at); return true; }
        const uint32_t from = t->first, end = from + t->second;
        if (at > from) t->second = at - from;
        if (end > at + size) taken[at + size] = end - at - size;
        taken[at] = size;
        release(at);
        return true;
    });
    add(e, 684, "AllocVec", [this, &c] {
        const uint32_t n = c.d[0];
        d0() = c.d[1] & 4 ? 0 : allocate(n);
        if (d0() && (c.d[1] & 0x10000)) std::fill(m.ram.begin() + d0(), m.ram.begin() + d0() + ((n + 7) & ~7u), uint8_t(0));
        return true;
    });
    add(e, 690, "FreeVec", [this, &c] { release(c.a[1]); return true; });
    add(e, 216, "AvailMem", [this, &c] {
        uint32_t all = 0, largest = 0;
        for (const auto& b : blocks) { all += b.second; largest = std::max(largest, b.second); }
        d0() = c.d[1] & 4 ? 0 : c.d[1] & 0x20000 ? largest : all;
        return true;
    });
    add(e, 306, "SetSignal", [this, &c] {
        const uint32_t was = now().signals;
        now().signals = (was & ~c.d[1]) | (c.d[0] & c.d[1]);
        d0() = was;
        return true;
    });
    add(e, 318, "Wait", [this, &c] {
        if (!(now().signals & c.d[0])) return false;
        d0() &= now().signals;
        now().signals &= ~d0();
        return true;
    });
    add(e, 324, "Signal", [this, &c] { signal(c.a[1], c.d[0]); return true; });
    add(e, 336, "FreeSignal", [this, &c] { if (c.d[0] < 32) now().signals_used &= ~(1u << c.d[0]); return true; });
    add(e, 294, "FindTask", [this, &c] {
        uint32_t found = c.a[1] ? 0 : task;
        if (c.a[1]) for (const auto& t : threads) if (m.long_at(t.first + 10) && m.text(m.long_at(t.first + 10)) == m.text(c.a[1])) found = t.first;
        d0() = found;
        return true;
    });
    add(e, 300, "SetTaskPri", [this, &c] {
        const uint8_t was = m.ram[c.a[1] + 9];
        m.ram[c.a[1] + 9] = uint8_t(c.d[0]);
        d0() = was;
        return true;
    });
    add(e, 282, "AddTask", [this, &c] {
        const uint32_t t = c.a[1];
        Thread n;
        n.sp = m.long_at(t + 54) - 4;                        // tc_SPReg
        put32(n.sp, c.a[3] ? c.a[3] : stub + 0x26);          // where it goes when it returns
        n.pc = c.a[2];
        threads[t] = std::move(n);
        put32(t + 18, 0xFFFF);
        woken = t;
        d0() = t;
        return true;
    });
    add(e, 288, "RemTask", [this, &c] {
        const uint32_t t = c.a[1] ? c.a[1] : task;
        if (t != task) { threads.erase(t); return true; }
        leave();
        return false;
    });
    add(e, 330, "AllocSignal", [this, &c] {
        int bit = int8_t(c.d[0]);
        if (bit < 0) for (int b = 31; b >= 16; b--) if (!(now().signals_used >> b & 1)) { bit = b; break; }
        if (bit >= 0) { now().signals_used |= 1u << bit; now().signals &= ~(1u << bit); }
        d0() = uint32_t(bit);
        return true;
    });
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
        if (!d0() && open_library(name)) return false;
        if (!d0()) m.warn("there is no " + name);
        return true;
    };
    add(e, 408, "OldOpenLibrary", open);
    add(e, 552, "OpenLibrary", open);
    add(e, 498, "OpenResource", open);
    add(e, 444, "OpenDevice", [this, &c] {
        const std::string name = m.text(c.a[0]);
        if (name != "cd.device" && name != "input.device" && name != "audio.device" && name != "keyboard.device") { m.warn("there is no " + name); d0() = 0xFFFFFFFF; return true; }
        put32(c.a[1] + 0x14, device(name));
        put32(c.a[1] + 0x18, 0);
        m.ram[c.a[1] + 0x1F] = 0;
        if (name == "audio.device") channels(c.a[1]);
        d0() = 0;
        return true;
    });
    // A request that is not over when the call returns is answered later, at its port.
    add(e, 456, "DoIO", [this, &c] {
        if (!now().waiting) { m.ram[c.a[1] + 0x1E] |= 1; begin_io(c.a[1]); }
        if (!io_done(c.a[1])) return false;
        d0() = uint32_t(int32_t(int8_t(m.ram[c.a[1] + 0x1F])));
        return true;
    });
    add(e, 462, "SendIO", [this, &c] { m.ram[c.a[1] + 0x1E] &= 0xFE; begin_io(c.a[1]); return true; });
    add(e, 468, "CheckIO", [this, &c] { d0() = io_done(c.a[1]) ? c.a[1] : 0; return true; });
    add(e, 474, "WaitIO", [this, &c] {
        const uint32_t r = c.a[1];
        if (!io_done(r)) return false;
        if (m.ram[r + 8] == 7 && m.long_at(r) && m.long_at(r + 4)) {           // off its port, if it is there
            put32(m.long_at(r + 4), m.long_at(r));
            put32(m.long_at(r) + 4, m.long_at(r + 4));
            put32(r, 0);
        }
        d0() = uint32_t(int32_t(int8_t(m.ram[r + 0x1F])));
        return true;
    });
    add(e, 480, "AbortIO", [this, &c] { abort_io(c.a[1]); d0() = 0; return true; });
    add(e, 624, "CopyMem", [this, &c] {
        const uint32_t n = c.d[0];
        if (c.a[0] + n <= Amiga::CHIP_SIZE && c.a[1] + n <= Amiga::CHIP_SIZE) memmove(&m.ram[c.a[1]], &m.ram[c.a[0]], n);
        return true;
    });
}

// ---- devices ----

// A device is a library with two more functions, that programs in a hurry call by themselves.
uint32_t AmigaOs::device(const std::string& name) {
    for (const auto& d : devices) if (d.second == name) return d.first;
    const uint32_t base = add_library(name);
    devices[base] = name;
    add(base, 30, "BeginIO", [this] { begin_io(m.cpu.a[1]); return true; });
    add(base, 36, "AbortIO", [this] { abort_io(m.cpu.a[1]); d0() = 0; return true; });
    return base;
}

void AmigaOs::begin_io(uint32_t r) {
    m.ram[r + 8] = 5;                            // NT_MESSAGE: on its way
    put32(r, 0);
    pending.erase(r);
    if (do_io(r) && pending.count(r)) {
        m.ram[r + 0x1E] &= 0xFE;                 // it could not be done in a hurry: it will be answered
        return;
    }
    finish_io(r, int8_t(m.ram[r + 0x1F]));
}
bool AmigaOs::io_done(uint32_t r) const { return !pending.count(r); }
void AmigaOs::finish_io(uint32_t r, int error) {
    pending.erase(r);
    m.ram[r + 0x1F] = uint8_t(error);
    m.ram[r + 8] = 7;                            // NT_REPLYMSG
    if (m.ram[r + 0x1E] & 1) return;             // asked for in a hurry: no answer
    if (const uint32_t p = m.long_at(r + 14); p && p < Amiga::CHIP_SIZE && m.long_at(p + 20)) put_message(p, r);
}
void AmigaOs::abort_io(uint32_t r) {
    if (!pending.count(r)) return;
    if (r == playing) {
        audio.stop();
        playing = 0;
        if (verbose) printf("[frame %llu] stop\n", (unsigned long long)m.frame);
    }
    for (int n = 0; n < 4; n++) {
        auto& q = voices[n].queue;
        const auto at = std::find(q.begin(), q.end(), r);
        if (at == q.end()) continue;
        const bool first = at == q.begin();
        q.erase(at);
        if (first) { m.poke(DMACON, uint16_t(1 << n)); if (!q.empty()) voice_start(n); }
    }
    finish_io(r, -2);                            // IOERR_ABORTED
}

// audio.device's writes: a queue for each channel.  Paula asks for an interrupt each time she starts a sound over,
// and by then the next one's address and length must already be in her registers.
void AmigaOs::voice_load(int n, uint32_t r) {
    const int at = 0xA0 + n * 16;
    m.poke(at, get16(r + 0x22));
    m.poke(at + 2, get16(r + 0x24));
    m.poke(at + 4, uint16_t(m.long_at(r + 0x26) / 2));
}
void AmigaOs::voice_level(int n, uint32_t r) {
    if (!(m.ram[r + 0x1E] & 0x10)) return;       // ADIOF_PERVOL
    m.poke(0xA6 + n * 16, get16(r + 0x2A));
    m.poke(0xA8 + n * 16, get16(r + 0x2C));
}
void AmigaOs::voice_start(int n) {
    const uint32_t r = voices[n].queue.front();
    voices[n].count = 0;
    voice_load(n, r);
    voice_level(n, r);
    m.poke(INTREQ, uint16_t(0x80 << n));
    m.poke(INTENA, uint16_t(0x8000 | 0x80 << n));
    m.poke(DMACON, uint16_t(0x8200 | 1 << n));
}
void AmigaOs::voice_again(int n) {
    Voice& v = voices[n];
    if (v.queue.empty()) return;
    const uint32_t r = v.queue.front(), cycles = get16(r + 0x2E);
    v.count++;
    if (cycles && v.count > cycles) {
        v.queue.pop_front();
        if (v.queue.empty()) m.poke(DMACON, uint16_t(1 << n));
        else { v.count = 1; voice_level(n, v.queue.front()); }
        finish_io(r, 0);
        if (v.queue.empty()) return;
    }
    voice_next(n);
}
void AmigaOs::voice_next(int n) {                // in the last cycle of one: the one after it
    Voice& v = voices[n];
    const uint32_t cycles = v.queue.empty() ? 0 : get16(v.queue.front() + 0x2E);
    if (cycles && v.count == cycles && v.queue.size() > 1) voice_load(n, v.queue[1]);
}
bool AmigaOs::audio_io(uint32_t r, int command) {
    if (trace) printf("[frame %llu]   audio %06X: command %d, channels %X, flags %02X, from %06X, %u bytes, period %u, volume %u, cycles %u\n", (unsigned long long)m.frame, r, command, m.ram[r + 0x1B],
                      m.ram[r + 0x1E], m.long_at(r + 0x22), m.long_at(r + 0x26), get16(r + 0x2A), get16(r + 0x2C), get16(r + 0x2E));
    const int channel = m.ram[r + 0x1B] & 15;    // io_Unit: a bit for each
    if (command == 32) { channels(r); return true; }         // ADCMD_ALLOCATE
    if (command == 9 || command == 10 || command == 13 || command == 5 || command == 4) return true;       // there is nobody to share with
    for (int n = 0; n < 4; n++) {
        if (!(channel >> n & 1)) continue;
        Voice& v = voices[n];
        switch (command) {
        case 3:                                  // CMD_WRITE
            v.queue.push_back(r);
            pending.insert(r);
            if (const uint32_t w = m.ram[r + 0x1E] & 0x40 ? m.long_at(r + 0x30 + 14) : 0) put_message(w, r + 0x30);
            if (v.queue.size() == 1) voice_start(n); else voice_next(n);
            return true;                         // a sound has one channel
        case 2: put32(r + 0x22, v.queue.empty() ? 0 : v.queue.front()); return true;             // CMD_READ: the one being played
        case 12: voice_level(n, (m.ram[r + 0x1E] |= 0x10, r)); break;          // ADCMD_PERVOL
        case 11: if (!v.queue.empty()) abort_io(v.queue.front()); break;       // ADCMD_FINISH
        case 1: case 8: while (!v.queue.empty()) abort_io(v.queue.back()); break;                          // CMD_RESET, CMD_FLUSH
        case 6: m.poke(DMACON, uint16_t(1 << n)); break;                       // CMD_STOP, CMD_START
        case 7: if (!v.queue.empty()) voice_start(n); break;
        case 14: break;                          // ADCMD_WAITCYCLE: a little early
        default: return false;
        }
    }
    return true;
}

// Audio channels asked for, by a list of the combinations that would do: the first, as nobody else has any.
void AmigaOs::channels(uint32_t r) {
    if (m.long_at(r + 0x26)) put32(r + 0x18, m.ram[m.long_at(r + 0x22) & (Amiga::CHIP_SIZE - 1)] & 15);
    put16(r + 0x20, 1);                          // the key they are held by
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
            if (audio.play(int(offset), int(length))) { playing = r; pending.insert(r); } else m.ram[r + 0x1F] = 0xEC;
            return true;
        case 34: case 35: {                      // the table of contents, in minutes, seconds and frames, or in sectors
            const auto position = [&](uint32_t lba) { return command == 35 ? lba : (lba + 150) / 4500 << 16 | (lba + 150) / 75 % 60 << 8 | (lba + 150) % 75; };
            uint32_t n = 0;
            for (uint32_t e = offset; n < length && e <= disc.tracks.size(); e++, n++) {
                const uint32_t to = data + n * 6;
                const Track& t = disc.tracks[e ? e - 1 : disc.tracks.size() - 1];
                m.ram[to] = uint8_t(e ? t.audio ? 0x01 : 0x41 : 1);
                m.ram[to + 1] = uint8_t(e ? e : disc.tracks.size());
                put32(to + 2, position(e ? t.lba : t.lba + t.sectors));
            }
            put32(r + 0x20, n);
            return true;
        }
        case 40: audio.pause(length != 0); return true;      // CD_PAUSE
        case 41: return true;                    // CD_SEARCH: at the normal speed again
        case 33: return true;                    // CD_CONFIG
        case 45: disc_servers.push_back(data); pending.insert(r); return true;  // CD_ADDFRAMEINT: one at each of the disc's frames
        case 46: disc_servers.erase(std::remove(disc_servers.begin(), disc_servers.end(), data), disc_servers.end()); return true;
        case 44: return true;                    // CD_ATTENUATE
        default: break;
        }
    } else if (name == "input.device" && (command == 9 || command == 10)) return true;   // a handler: there is no input to give it
    else if (name == "keyboard.device") {
        if (command == 10) std::fill_n(m.ram.begin() + data, std::min(length, 16u), uint8_t(0));             // no key is down
        if (command >= 10 && command <= 13) return true;
    } else if (name == "audio.device") { if (audio_io(r, command)) return true; }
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
        for (char& ch : name) ch = char(toupper(static_cast<unsigned char>(ch)));
        File file;
        file.name = name;
        d0() = 0;
        if (int32_t(c.d[2]) == 1006) file.changed = true;    // a new one
        else if (const auto w = written.find(name); w != written.end()) file.data = w->second;
        else {
            const DiscFile* f = disc.find(name);
            if (!f || !disc.read(*f, file.data)) {
                if (verbose) printf("[frame %llu] there is no file %s\n", (unsigned long long)m.frame, name.c_str());
                io_error = 205;
                return true;
            }
            file.data.resize(f->size);
        }
        if (verbose) printf("[frame %llu] open %s, %u bytes\n", (unsigned long long)m.frame, name.c_str(), unsigned(file.data.size()));
        files[next_file] = std::move(file);
        d0() = next_file++;
        return true;
    });
    add(base, 36, "Close", [this, &c] {
        if (const auto f = files.find(c.d[1]); f != files.end()) {
            if (f->second.changed) written[f->second.name] = f->second.data;
            files.erase(f);
        }
        d0() = 0xFFFFFFFF;
        return true;
    });
    add(base, 48, "Write", [this, &c] {
        const auto f = files.find(c.d[1]);
        if (f == files.end() || c.d[2] >= Amiga::CHIP_SIZE || c.d[3] > Amiga::CHIP_SIZE - c.d[2]) { d0() = 0xFFFFFFFF; return true; }
        File& w = f->second;
        if (w.data.size() < w.at + c.d[3]) w.data.resize(w.at + c.d[3]);
        std::copy_n(m.ram.begin() + c.d[2], c.d[3], w.data.begin() + int64_t(w.at));
        w.at += c.d[3];
        w.changed = true;
        d0() = c.d[3];
        return true;
    });
    // a lock is on a file or on a directory; it is known by a number like an open file's
    add(base, 84, "Lock", [this, &c] {
        std::string name = m.text(c.d[1], 256);
        if (const size_t colon = name.find(':'); colon != std::string::npos) name.erase(0, colon + 1);
        for (char& ch : name) ch = char(toupper(static_cast<unsigned char>(ch)));
        File file;
        file.name = name;
        d0() = 0;
        if (!name.empty() && !written.count(name)) {
            const DiscFile* f = disc.find(name);
            bool directory = false;
            for (const DiscFile& o : disc.files) directory |= o.path.compare(0, name.size() + 1, name + "/") == 0;
            if (!f && !directory) {
                if (verbose) printf("[frame %llu] there is no file %s\n", (unsigned long long)m.frame, name.c_str());
                io_error = 205;
                return true;
            }
            if (f) file.data.resize(f->size);
        }
        files[next_file] = std::move(file);
        d0() = next_file++;
        return true;
    });
    // the list of drives, for the programs that look for a floppy: there are none
    add(base, 654, "LockDosList", [this, base] { d0() = base; return true; });
    nothing(base, {{660, "UnLockDosList"}, {684, "FindDosEntry"}, {690, "NextDosEntry"}});
    add(base, 90, "UnLock", [this, &c] { files.erase(c.d[1]); return true; });
    add(base, 102, "Examine", [this, &c] {
        const auto f = files.find(c.d[1]);
        d0() = 0;
        if (f == files.end()) return true;
        std::fill_n(m.ram.begin() + c.d[2], 260, uint8_t(0));
        const bool directory = f->second.name.empty() || (!disc.find(f->second.name) && !written.count(f->second.name));
        put32(c.d[2] + 4, directory ? 2 : 0xFFFFFFFD);
        put32(c.d[2] + 120, directory ? 2 : 0xFFFFFFFD);
        std::copy(f->second.name.begin(), f->second.name.begin() + int64_t(std::min<size_t>(f->second.name.size(), 100)), m.ram.begin() + c.d[2] + 8);
        put32(c.d[2] + 124, uint32_t(f->second.data.size()));
        put32(c.d[2] + 128, uint32_t(f->second.data.size() + 511) / 512);
        d0() = 0xFFFFFFFF;
        return true;
    });
    add(base, 108, "ExNext", [this] { io_error = 232; d0() = 0; return true; });         // no more entries
    add(base, 114, "Info", [this, &c] {
        std::fill_n(m.ram.begin() + c.d[2], 36, uint8_t(0));
        put32(c.d[2] + 8, 80);                   // write protected
        put32(c.d[2] + 20, 2048);
        d0() = 0xFFFFFFFF;
        return true;
    });
    add(base, 132, "IoErr", [this] { d0() = uint32_t(io_error); return true; });
    add(base, 150, "LoadSeg", [this, &c] {
        std::string name = m.text(c.d[1], 256), err;
        if (const size_t colon = name.find(':'); colon != std::string::npos) name.erase(0, colon + 1);
        const std::vector<uint32_t> hunks = load(name, err);
        if (hunks.empty()) { io_error = 205; if (verbose) printf("[frame %llu] LoadSeg: %s\n", (unsigned long long)m.frame, err.c_str()); }
        else if (verbose) printf("[frame %llu] program %s at $%06X\n", (unsigned long long)m.frame, name.c_str(), hunks[0]);
        d0() = hunks.empty() ? 0 : (hunks[0] - 4) >> 2;
        return true;
    });
    add(base, 156, "UnLoadSeg", [this, &c] { if (c.d[1]) release((c.d[1] << 2) - 4); d0() = 0xFFFFFFFF; return true; });
    add(base, 198, "Delay", [this, &c] {
        if (!now().waiting) now().until = m.frame + c.d[1];
        return m.frame >= now().until;
    });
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
    nothing(base, {{54, "Input"}, {60, "Output"}, {126, "CurrentDir"}, {180, "SetComment"}});
}

// ---- graphics, intuition, lowlevel, freeanim, the CIAs ----

void AmigaOs::other_calls() {
    M68K& c = m.cpu;
    const uint32_t g = add_library("graphics.library");
    put16(g + 0xCE, 0x0004);                     // DisplayFlags: PAL
    put16(g + 0xD4, 311);                        // MaxDisplayRow, MaxDisplayColumn, NormalDisplayRows, NormalDisplayColumns
    put16(g + 0xD6, 455);
    put16(g + 0xD8, 256);
    put16(g + 0xDA, 640);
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
    display_calls();
    add(g, 270, "WaitTOF", [this] {
        if (!now().waiting) now().until = m.frame;
        return m.frame != now().until;
    });
    add_library("freeanim.library");
    const uint32_t low = add_library("lowlevel.library");
    nothing(low, {{54, "QueryKeys"}, {66, "RemKBInt"}, {72, "SystemControlA"}});
    add(low, 36, "GetLanguageSelection", [this] { d0() = 1; return true; });             // American English
    add(low, 48, "GetKey", [this] { d0() = 0xFF; return true; });
    add(low, 60, "AddKBInt", [this] { d0() = task; return true; });                      // there are no keys: any handle will do
    add(low, 132, "SetJoyPortAttrsA", [this] { d0() = 1; return true; });
    add(low, 108, "AddVBlankInt", [this, &c] {
        const uint32_t node = allocate(22);
        if (node) {
            std::fill_n(m.ram.begin() + node, 22, uint8_t(0));
            put32(node + 14, c.a[1]);
            put32(node + 18, c.a[0]);
            servers[VERTB].push_back({node, 0});
        }
        d0() = node;
        return true;
    });
    add(low, 114, "RemVBlankInt", [this, &c] {
        auto& l = servers[VERTB];
        l.erase(std::remove_if(l.begin(), l.end(), [&](const Server& o) { return o.node == c.a[1]; }), l.end());
        release(c.a[1]);
        return true;
    });
    const uint32_t nv = add_library("nonvolatile.library");
    const auto item = [this, &c] { return m.text(c.a[0]) + "/" + m.text(c.a[1]); };
    add(nv, 30, "GetCopyNV", [this, item] {
        const auto kept = memory();
        const auto w = kept.find(item());
        d0() = 0;
        if (w == kept.end()) return true;
        d0() = allocate(uint32_t(w->second.size()));
        if (d0()) std::copy(w->second.begin(), w->second.end(), m.ram.begin() + d0());
        return true;
    });
    add(nv, 36, "FreeNVData", [this, &c] { release(c.a[0]); return true; });
    add(nv, 42, "StoreNV", [this, &c, item] {
        auto kept = memory();
        const uint32_t n = (c.d[0] & 0xFFFF) * 10;         // in tens of bytes; a division's remainder may be above
        if (n && n <= m.eeprom.mem.size() && c.a[2] + n <= Amiga::CHIP_SIZE) {
            kept[item()].assign(m.ram.begin() + c.a[2], m.ram.begin() + c.a[2] + n);
            d0() = keep(kept) ? 0 : 3;           // NVERR_FAIL: no room
        } else d0() = 3;
        if (verbose) printf("[frame %llu] %s, %u bytes, %s\n", (unsigned long long)m.frame, item().c_str(), n, d0() ? "not kept" : "kept in the console's memory");
        return true;
    });
    add(nv, 48, "DeleteNV", [this, item] {
        auto kept = memory();
        d0() = kept.erase(item()) ? 1 : 0;
        keep(kept);
        return true;
    });
    add(nv, 54, "GetNVInfo", [this] {
        uint32_t used = 0;
        for (const auto& k : memory()) used += uint32_t(k.first.size() + 3 + k.second.size());
        const uint32_t all = uint32_t(m.eeprom.mem.size()) - 24;               // the mark, the end and a name
        d0() = allocate(8);
        // both in tens of bytes, as in StoreNV
        if (d0()) { put32(d0(), all / 10); put32(d0() + 4, all > used ? (all - used) / 10 : 0); }
        return true;
    });
    // The items of one program or, with no name, everything there is, each program's name before its items. The
    // list and what it points to are one piece of memory, freed with FreeNVData.
    add(nv, 60, "GetNVList", [this, &c] {
        struct Entry { std::string name; uint32_t size, flags; };
        std::vector<Entry> all;
        const std::string mine = c.a[0] ? m.text(c.a[0]) : "";
        std::string program;
        for (const auto& k : memory()) {
            const size_t cut = k.first.find('/');
            const std::string owner = k.first.substr(0, cut);
            if (c.a[0] && owner != mine) continue;
            if (!c.a[0] && owner != program) all.push_back({program = owner, 0, 0x80000000});
            all.push_back({k.first.substr(cut + 1), uint32_t(k.second.size() / 10), 0});
        }
        uint32_t room = 12;
        for (const Entry& e : all) room += 20 + uint32_t(e.name.size()) + 1;
        const uint32_t list = d0() = allocate(room);
        if (!list) return true;
        put32(list, list + 4);
        put32(list + 4, 0);
        put32(list + 8, list);
        uint32_t node = list + 12, name = node + 20 * uint32_t(all.size());
        for (const Entry& e : all) {
            std::copy(e.name.begin(), e.name.end(), m.ram.begin() + name);
            m.ram[name + e.name.size()] = 0;
            put32(node + 8, name);
            put32(node + 12, e.size);
            put32(node + 16, e.flags);
            add_tail(list, node);
            node += 20;
            name += uint32_t(e.name.size()) + 1;
        }
        return true;
    });
    add(nv, 66, "SetNVProtection", [this, &c, item] {        // nothing here is protected: only taking it away works
        if (c.d[2] & 1) m.warn("an item protected from deletion is not implemented");
        d0() = memory().count(item()) ? 1 : 0;
        return true;
    });
    add(low, 30, "ReadJoyPort", [this, &c] {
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

// ---- memory ----

// The free memory as Exec's own lists have it, for the programs that look there by themselves: a node for all of
// it, and in each free piece the address of the next and its size.
void AmigaOs::show_memory() {
    if (!exec || blocks.empty()) return;
    const uint32_t node = stub + 0x160, list = exec + 0x142;
    put32(list, node); put32(list + 4, 0); put32(list + 8, node);
    put32(node, list + 4); put32(node + 4, list);
    m.ram[node + 8] = 10;                        // NT_MEMORY
    put16(node + 14, 0x0003);                    // MEMF_CHIP and MEMF_PUBLIC
    put32(node + 16, blocks.begin()->first);
    uint32_t all = 0, last = 0, low = blocks.begin()->first, high = blocks.rbegin()->first + blocks.rbegin()->second;
    for (const auto& b : blocks) {
        if (last) put32(last, b.first);
        put32(b.first, 0);
        put32(b.first + 4, b.second);
        last = b.first;
        all += b.second;
    }
    if (!taken.empty()) { low = std::min(low, taken.begin()->first); high = std::max(high, taken.rbegin()->first + taken.rbegin()->second); }
    put32(node + 20, low);
    put32(node + 24, high);
    put32(node + 28, all);
}

uint32_t AmigaOs::allocate(uint32_t size) {
    size = std::max((size + 7) & ~7u, 8u);
    for (auto b = blocks.begin(); b != blocks.end(); ++b) {
        if (b->second < size) continue;
        const uint32_t at = b->first, left = b->second - size;
        blocks.erase(b);
        if (left) blocks[at + size] = left;
        taken[at] = size;
        show_memory();
        return at;
    }
    if (verbose) printf("[frame %llu] no room for %u bytes\n", (unsigned long long)m.frame, size);
    return 0;
}

void AmigaOs::release(uint32_t at) {
    const auto t = taken.find(at);
    if (t == taken.end()) { if (at) m.warn("memory freed that was not given"); return; }
    auto b = blocks.emplace(at, t->second).first;
    taken.erase(t);
    if (const auto n = std::next(b); n != blocks.end() && b->first + b->second == n->first) { b->second += n->second; blocks.erase(n); }
    if (b != blocks.begin()) if (const auto p = std::prev(b); p->first + p->second == b->first) { p->second += b->second; blocks.erase(b); }
    show_memory();
}

void AmigaOs::run(uint32_t pc, std::function<void()> then) {
    now().after.push_back(std::move(then));
    push(stub + 0x24);
    m.cpu.pc = pc;
}

// ---- programs and libraries on the disc ----

std::vector<uint32_t> AmigaOs::load(const std::string& name, std::string& err) {
    const DiscFile* f = disc.find(name);
    std::vector<uint8_t> file;
    if (!f || !disc.read(*f, file)) { err = name + " is not on the disc"; return {}; }
    file.resize(f->size);
    uint32_t size = 0;
    const auto word = [&](size_t i) { return i * 4 + 4 <= file.size() ? uint32_t(file[i * 4]) << 24 | file[i * 4 + 1] << 16 | file[i * 4 + 2] << 8 | file[i * 4 + 3] : 0; };
    for (uint32_t i = 0; i < std::min(word(2), 4096u); i++) size += (word(5 + i) & 0x3FFFFFFF) * 4 + 8;
    const uint32_t at = allocate(size + 8);      // the link to a next segment comes before each: there is none
    if (!at) { err = "no room for " + name; return {}; }
    put32(at, size + 8);
    put32(at + 4, 0);
    return hunk_load(file, m.ram.data(), at + 8 + size, at + 8, err);
}

void AmigaOs::init_struct(uint32_t t, uint32_t to) {
    uint32_t at = to;
    while (const uint8_t k = m.ram[t]) {
        const int way = k >> 6, kind = k >> 4 & 3, count = (k & 15) + 1, size = kind == 0 ? 4 : kind == 1 ? 2 : 1;
        t++;
        if (way == 2) at = to + m.ram[t++];
        else if (way == 3) { at = to + (uint32_t(m.ram[t]) << 16 | m.ram[t + 1] << 8 | m.ram[t + 2]); t += 3; }
        if (size > 1) t = (t + 1) & ~1u;
        for (int i = 0; i < count; i++) {
            for (int b = 0; b < size; b++) m.ram[at + uint32_t(b)] = m.ram[t + uint32_t(b)];
            at += uint32_t(size);
            if (way != 1) t += uint32_t(size);
        }
        if (way == 1) t += uint32_t(size);
        t = (t + 1) & ~1u;
    }
}

// LoadSeg, the library's tag, its functions, its own start, its Open: the caller of OpenLibrary gets the end of it
bool AmigaOs::open_library(const std::string& name) {
    std::string err;
    const std::vector<uint32_t> hunks = disc.find("libs/" + name) ? load("libs/" + name, err) : std::vector<uint32_t>();
    if (hunks.empty()) return false;
    M68K& c = m.cpu;
    uint32_t tag = 0;
    for (uint32_t a = hunks[0]; !tag && a < hunks[0] + taken[hunks[0] - 8] - 8; a += 2) if (get16(a) == 0x4AFC && m.long_at(a + 2) == a) tag = a;
    if (!tag) { m.warn(name + " has no tag"); return false; }
    if (verbose) printf("[frame %llu] library %s at $%06X\n", (unsigned long long)m.frame, name.c_str(), hunks[0]);
    uint32_t init = m.long_at(tag + 22), base = 0;
    if (m.ram[tag + 10] & 0x80) {
        const uint32_t positive = m.long_at(init), functions = m.long_at(init + 4), data = m.long_at(init + 8);
        init = m.long_at(init + 12);
        std::vector<uint32_t> f;
        if (get16(functions) == 0xFFFF) for (uint32_t a = functions + 2; get16(a) != 0xFFFF; a += 2) f.push_back(functions + uint32_t(int32_t(int16_t(get16(a)))));
        else for (uint32_t a = functions; m.long_at(a) != 0xFFFFFFFF; a += 4) f.push_back(m.long_at(a));
        const uint32_t negative = (uint32_t(f.size()) * 6 + 7) & ~7u, at = allocate(negative + positive);
        if (!at) return false;
        std::fill(m.ram.begin() + at, m.ram.begin() + at + negative + positive, uint8_t(0));
        base = at + negative;
        for (size_t i = 0; i < f.size(); i++) { put16(base - uint32_t(i + 1) * 6, 0x4EF9); put32(base - uint32_t(i + 1) * 6 + 2, f[i]); }
        put16(base + 16, uint16_t(negative));
        put16(base + 18, uint16_t(positive));
        put32(base + 10, m.long_at(tag + 14));
        put16(base + 20, m.ram[tag + 11]);
        if (data) init_struct(data, base);
    }
    const uint32_t a6 = c.a[6];
    const auto opened = [this, name, a6](uint32_t library) {
        if (library) libraries.push_back({name, library, {}});
        m.cpu.a[6] = a6;
        d0() = library;
        m.ret();
    };
    const auto open = [this, opened](uint32_t library) {
        if (!library) { opened(0); return; }
        m.cpu.a[6] = library;
        d0() = 0;
        run(library - 6, [this, opened] { opened(d0()); });
    };
    c.d[0] = base;
    c.a[0] = hunks[0];
    c.a[6] = exec;
    if (init) run(init, [this, open] { open(d0()); }); else open(base);
    return true;
}

// ---- what the programs keep in the console's memory: "program/item" and its bytes ----

static const uint8_t MEMORY_MARK[4] = {'k', 'i', 't', 1};
std::map<std::string, std::vector<uint8_t>> AmigaOs::memory() const {
    const std::vector<uint8_t>& e = m.eeprom.mem;
    std::map<std::string, std::vector<uint8_t>> kept;
    if (!std::equal(MEMORY_MARK, MEMORY_MARK + 4, e.begin())) return kept;
    for (size_t at = 4; at < e.size() && e[at];) {
        std::string name;
        while (at < e.size() && e[at]) name += char(e[at++]);
        if (at + 3 > e.size()) break;
        const size_t n = size_t(e[at + 1] << 8 | e[at + 2]);
        at += 3;
        if (at + n > e.size()) break;
        kept[name].assign(e.begin() + int64_t(at), e.begin() + int64_t(at + n));
        at += n;
    }
    return kept;
}
bool AmigaOs::keep(const std::map<std::string, std::vector<uint8_t>>& kept) {
    std::vector<uint8_t> e(MEMORY_MARK, MEMORY_MARK + 4);
    for (const auto& k : kept) {
        e.insert(e.end(), k.first.begin(), k.first.end());
        e.push_back(0);
        e.push_back(uint8_t(k.second.size() >> 8));
        e.push_back(uint8_t(k.second.size()));
        e.insert(e.end(), k.second.begin(), k.second.end());
    }
    if (e.size() >= m.eeprom.mem.size()) return false;
    e.resize(m.eeprom.mem.size());
    m.eeprom.mem = std::move(e);
    m.eeprom.dirty = true;
    return true;
}

// ---- lists and message ports ----

uint32_t AmigaOs::rem_head(uint32_t list) {
    const uint32_t node = m.long_at(list), next = node ? m.long_at(node) : 0;
    if (!next) return 0;
    put32(list, next);
    put32(next + 4, list);
    return node;
}
void AmigaOs::add_tail(uint32_t list, uint32_t node) {
    const uint32_t tail = list + 4, last = m.long_at(list + 8);
    put32(node, tail);
    put32(node + 4, last);
    put32(last, node);
    put32(list + 8, node);
}
void AmigaOs::new_port(uint32_t p, int bit) {
    m.ram[p + 8] = 4;                            // a message port, that signals this task
    m.ram[p + 15] = uint8_t(bit);
    put32(p + 16, task);
    put32(p + 20, p + 24);                       // its list, empty
    put32(p + 24, 0);
    put32(p + 28, p + 20);
}
void AmigaOs::put_message(uint32_t p, uint32_t message) {
    add_tail(p + 20, message);
    if (!(m.ram[p + 14] & 3)) signal(m.long_at(p + 16), 1u << (m.ram[p + 15] & 31));
}

void AmigaOs::ports() {
    M68K& c = m.cpu;
    const uint32_t e = exec;
    add(e, 354, "AddPort", [this, &c] { new_port(c.a[1], m.ram[c.a[1] + 15]); return true; });
    add(e, 366, "PutMsg", [this, &c] { put_message(c.a[0], c.a[1]); return true; });
    add(e, 372, "GetMsg", [this, &c] { d0() = c.a[0] ? rem_head(c.a[0] + 20) : 0; return true; });
    add(e, 378, "ReplyMsg", [this, &c] { if (const uint32_t p = m.long_at(c.a[1] + 14)) put_message(p, c.a[1]); return true; });
    add(e, 384, "WaitPort", [this, &c] {
        const uint32_t first = m.long_at(c.a[0] + 20);
        if (!m.long_at(first)) return false;
        d0() = first;
        return true;
    });
    add(e, 270, "RemTail", [this] { m.warn("RemTail is not implemented"); d0() = 0; return true; });
    add(e, 258, "RemHead", [this, &c] { d0() = rem_head(c.a[0]); return true; });
    add(e, 246, "AddTail", [this, &c] { add_tail(c.a[0], c.a[1]); return true; });
    add(e, 252, "Remove", [this, &c] {
        const uint32_t next = m.long_at(c.a[1]), last = m.long_at(c.a[1] + 4);
        put32(last, next);
        put32(next + 4, last);
        return true;
    });
}
