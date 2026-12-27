#include "cdio.h"
#include <algorithm>
#include <cstdio>

void CdIo::at(uint32_t entry) {
    // movem.l d0/a0-a3/a5-a6,-(a7); lea $b80000,a5
    m.trap(entry, [this, entry](Amiga&) {
        if (m.long_at(entry) != 0x48E700F6 || m.long_at(entry + 4) != 0x4BF900B8) return false;
        // its last instruction but the RTS, or but what a wrapper around it still has to do
        uint32_t end = entry;
        while (end < entry + 0x200 && m.long_at(end) != 0x4CDF6F00) end += 2;            // movem.l (a7)+,a0-a3/a5-a6
        if (m.long_at(end) != 0x4CDF6F00) { m.warn("this CD driver is not like the others"); return false; }
        call();
        m.cpu.pc = end + 4;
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
    case 4: {                                       // d2 sectors from sector d1, to a1
        uint8_t sector[2048];
        for (uint32_t i = 0; i < d2; i++) {
            const uint32_t to = c.a[1] + i * 2048;
            if (to > Amiga::CHIP_SIZE - 2048 || !disc.read_sector(d1 + i, sector)) {
                m.warn("cannot read sector " + std::to_string(d1 + i));
                c.d[0] = 0xFFFFFFF8;
                break;
            }
            std::copy(sector, sector + 2048, m.ram.begin() + to);
        }
        break;
    }
    case 6: {                                       // a0 = name: its first sector and its size
        const std::string name = m.text(c.a[0]);
        const DiscFile* f = disc.find(name);
        if (!f) { m.warn("cannot find " + name); c.d[0] = 0xFFFFFFE6; break; }
        c.d[1] = f->extent;
        c.d[2] = f->size;
        if (verbose) printf("[frame %llu] find %s\n", (unsigned long long)m.frame, name.c_str());
        break;
    }
    case 8:                                         // the first track and the last
        c.d[1] = 1;
        c.d[2] = uint32_t(disc.tracks.size());
        break;
    case 14: break;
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
    case 2: case 3: break;                          // orders to the drive itself, before the first file
    case 11: case 12:                               // pause, resume
        audio.pause(cmd == 11);
        break;
    default:
        m.warn("CD driver command " + std::to_string(cmd) + " is not implemented (d1 " + std::to_string(d1) + ", d2 " + std::to_string(d2) + ")");
        c.d[0] = 0xFFFFFFF6;
    }
    // the routine's own end sets N from d0's low word through TST.W: the callers test d0 themselves
}
