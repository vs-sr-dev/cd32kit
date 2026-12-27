#include "paula.h"
#include <algorithm>

void Paula::write(int n, int r, uint16_t d) {
    Channel& c = ch[n];
    switch (r) {
    case 0: c.start = (c.start & 0xFFFF) | uint32_t(d) << 16; break;
    case 2: c.start = (c.start & 0xFFFF0000) | (d & 0xFFFE); break;
    case 4: c.len = d; break;
    case 6: c.per = d; break;
    case 8: c.vol = d & 0x40 ? 64 : d & 0x3F; break;
    case 10:
        if (c.dma) break;
        if (c.busy) { c.data = d; c.given = true; break; }
        word(c, d);
        c.busy = true;
        c.wait = c.period();
        interrupt(n);
        break;
    default: break;
    }
}

void Paula::dma(int bits) {
    for (int n = 0; n < 4; n++) {
        Channel& c = ch[n];
        const bool on = bits >> n & 1;
        if (on == c.dma) continue;
        c.dma = on;
        c.busy = on;
        c.given = false;
        c.level = 0;
        if (!on) continue;
        c.at = c.start;
        c.left = c.words();
        c.wait = c.period();
        word(c, fetch(c.at));
        interrupt(n);
    }
}

// the sample is over
void Paula::next(int n) {
    Channel& c = ch[n];
    c.wait += c.period();
    if (!c.second) { c.second = true; c.level = int8_t(c.data); return; }
    if (c.dma) {
        c.at += 2;
        if (--c.left <= 0) { c.at = c.start; c.left = c.words(); interrupt(n); }
        word(c, fetch(c.at));
    } else if (c.given) {
        c.given = false;
        word(c, c.data);
        interrupt(n);
    } else { c.busy = false; c.level = 0; }
}

void Paula::run(int clocks) {
    while (clocks > 0) {
        int step = std::min(clocks, (CLOCK - phase + RATE - 1) / RATE);
        for (const Channel& c : ch) if (c.busy) step = std::min(step, std::max(c.wait, 1));
        sum[0] += int64_t(ch[0].level * ch[0].vol + ch[3].level * ch[3].vol) * step;
        sum[1] += int64_t(ch[1].level * ch[1].vol + ch[2].level * ch[2].vol) * step;
        summed += step;
        clocks -= step;
        phase += step * RATE;
        if (phase >= CLOCK) {
            phase -= CLOCK;
            for (int64_t& s : sum) { out.push_back(int16_t(s / summed)); s = 0; }
            summed = 0;
        }
        for (int n = 0; n < 4; n++) if (ch[n].busy && (ch[n].wait -= step) <= 0) next(n);
    }
}
