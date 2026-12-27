// Paula's four sound channels, as 44.1 kHz stereo: 0 and 3 on the left, 1 and 2 on the right.
// Each plays words from chip RAM by itself (DMA), or the ones the CPU gives it, and asks for an
// interrupt when it starts over.  Not there: one channel modulating the next (ADKCON's low byte).
#pragma once
#include <cstdint>
#include <functional>
#include <vector>

struct Paula {
    static constexpr int CLOCK = 3546895, RATE = 44100;      // colour clocks a second (PAL); samples
    std::vector<int16_t> out;                    // what has been played: left, right...

    std::function<uint16_t(uint32_t)> fetch;     // a word of chip RAM
    std::function<void(int)> interrupt;          // channel n's

    void write(int n, int r, uint16_t d);        // channel n's register: 0 LCH, 2 LCL, 4 LEN, 6 PER, 8 VOL, 10 DAT
    void dma(int bits);                          // the channels it is on for
    void run(int clocks);

private:
    struct Channel {
        uint32_t start = 0, at = 0;
        uint16_t len = 0, per = 0, data = 0;
        int left = 0, wait = 0, vol = 0;
        int8_t level = 0;
        bool dma = false, busy = false, second = false, given = false;
        int period() const { return per ? per < 113 ? 113 : per : 65536; }
        int words() const { return len ? len : 65536; }
    } ch[4];
    void word(Channel& c, uint16_t d) { c.data = d; c.second = false; c.level = int8_t(d >> 8); }
    void next(int n);
    int64_t sum[2] = {};
    int summed = 0, phase = 0;
};
