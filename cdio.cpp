#include "cdio.h"
#include <algorithm>
#include <cstdio>

void CdIo::at(uint32_t entry) {
    // movem.l d0/a0-a3/a5-a6,-(a7); lea $b80000,a5
    m.trap(entry, [this, entry](Amiga&) {
        if (m.long_at(entry) != 0x48E700F6 || m.long_at(entry + 4) != 0x4BF900B8) return false;
        call();
        return true;
    });
}

void CdIo::call() {
    M68K& c = m.cpu;
    const int cmd = int(c.d[0] & 0xFFFF);
    const uint32_t d1 = c.d[1], d2 = c.d[2];
    c.d[0] = 0;
    switch (cmd) {
    case 5: {                                       // a0 = name, a1 = where: a whole file
        const std::string name = m.text(c.a[0]);
        const DiscFile* f = disc.find(name);
        std::vector<uint8_t> data;
        if (!f || !disc.read(*f, data) || c.a[1] >= Amiga::CHIP_SIZE || data.size() > Amiga::CHIP_SIZE - c.a[1]) {
            m.warn("cannot load " + name);
            c.d[0] = 0xFFFFFFE6;                    // what the driver answers for a file it does not find
            break;
        }
        std::copy(data.begin(), data.end(), m.ram.begin() + c.a[1]);
        c.d[1] = uint32_t(data.size());
        if (verbose) printf("[frame %llu] load %s to $%06X, %u bytes\n", (unsigned long long)m.frame, name.c_str(), c.a[1], c.d[1]);
        break;
    }
    case 7:                                         // play d2 tracks from track d1
        if (verbose) printf("[frame %llu] play track %u\n", (unsigned long long)m.frame, d1 & 0xFF);
        if (!audio.play(int(d1 & 0xFF), int(d2 & 0xFF))) c.d[0] = 0xFFFFFFED;
        break;
    case 9: {                                       // a track's start and length, in sectors
        const Track* t = disc.track(int(d1 & 0xFF));
        if (!t) { c.d[0] = 0xFFFFFFED; break; }
        c.d[1] = t->lba;
        c.d[2] = t->sectors;
        break;
    }
    case 0: case 1: case 13:                        // status, close, stop
        if (cmd) audio.stop();
        if (verbose && cmd) printf("[frame %llu] CD command %d\n", (unsigned long long)m.frame, cmd);
        break;
    case 11: case 12:                               // pause, resume
        audio.pause(cmd == 11);
        break;
    default:
        m.warn("CD driver command " + std::to_string(cmd) + " is not implemented (d1 " + std::to_string(d1) + ", d2 " + std::to_string(d2) + ")");
        c.d[0] = 0xFFFFFFF6;
    }
    // the routine's own end sets N from d0's low word through TST.W: the callers test d0 themselves
    m.ret();
}
