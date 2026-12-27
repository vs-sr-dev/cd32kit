// Paula alone: a square wave has the pitch its period asks for, on its own side; interrupts come at each restart.
#include "../paula.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

static void check(bool ok, const char* what) { if (!ok) { printf("FAILED: %s\n", what); exit(1); } }

int main() {
    const uint16_t wave[4] = {0x7F7F, 0x7F7F, 0x8181, 0x8181};       // eight samples: one turn
    int asked[4] = {};
    Paula p;
    p.fetch = [&](uint32_t a) { return wave[(a - 0x1000) / 2 & 3]; };
    p.interrupt = [&](int n) { asked[n]++; };
    const auto second = [&] { p.out.clear(); for (int i = 0; i < Paula::CLOCK; i += 227) p.run(227); };
    const auto turns = [&](int side) {
        int t = 0;
        for (size_t i = 2 + side; i < p.out.size(); i += 2) t += p.out[i - 2] < 0 && p.out[i] >= 0;
        return t;
    };
    p.write(0, 0, 0); p.write(0, 2, 0x1000); p.write(0, 4, 4); p.write(0, 6, 428); p.write(0, 8, 64);
    second();
    check(p.out.size() / 2 >= 44100 && p.out.size() / 2 <= 44103 && p.out[2000] == 0, "a second of silence");
    p.dma(1);
    check(asked[0] == 1, "an interrupt at the start");
    second();
    const double pitch = double(Paula::CLOCK) / 428 / 8;             // 1035.9 turns
    check(std::abs(turns(0) - pitch) < 2 && turns(1) == 0, "the pitch, on the left only");
    check(std::abs(asked[0] - 1 - pitch) < 2, "an interrupt at each restart");
    int top = 0;
    for (const int16_t s : p.out) top = std::max<int>(top, s);
    check(top == 127 * 64, "the level");
    p.write(0, 8, 32); second(); top = 0;
    for (const int16_t s : p.out) top = std::max<int>(top, s);
    check(top == 127 * 32, "half the volume");
    p.dma(0); second();
    check(p.out[2000] == 0, "silence with its DMA off");
    p.write(1, 6, 1000); p.write(1, 8, 64); p.write(1, 10, 0x4040);  // two samples by hand
    check(asked[1] == 1, "an interrupt for the next word");
    second();
    check(p.out[21] == 0x40 * 64 && p.out[2001] == 0 && p.out[20] == 0, "two samples by hand, on the right");
    puts("paula: ok");
}
