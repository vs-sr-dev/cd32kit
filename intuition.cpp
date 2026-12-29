// The screens and windows of AmigaOs: enough for a program that opens one screen and draws in its bitmap by itself.
#include <algorithm>
#include <cstdio>
#include "amigaos.h"

enum { NEW_LEFT = 0, NEW_TOP = 2, NEW_WIDTH = 4, NEW_HEIGHT = 6, NEW_DEPTH = 8, NEW_MODES = 12, NEW_BITMAP = 28 };
enum { VIEWPORT = 44, RASTPORT = 84, BITMAP = 184, COPLIST = 0x108, PLANES = 0x130, OWN = 0x150, SCREEN_SIZE = 0x180, COLORMAP = 0x40, WINDOW_SIZE = 0xA0 };

void AmigaOs::display_calls() {
    M68K& c = m.cpu;
    uint32_t g = 0;
    for (const Library& l : libraries) if (l.name == "graphics.library") g = l.base;
    copper_list = next_library;                  // up to 256 colours at 24 bits, and the rest
    next_library += 0x1000;

    // The colours are in the ViewPort's ColorMap, four bits of each component in one table and the other four in
    // another: there are programs that write there by themselves.
    const auto colour = [this](uint32_t vp, uint32_t i, uint32_t rgb) {
        const uint32_t map = m.long_at(vp + 4);
        if (i > 255 || !map || map >= Amiga::CHIP_SIZE) return;
        const auto nibbles = [](uint32_t x) { return uint16_t((x >> 8 & 0xF00) | (x >> 4 & 0xF0) | (x & 15)); };
        put16(m.long_at(map + 4) + i * 2, nibbles(rgb >> 4));
        put16(m.long_at(map + 12) + i * 2, nibbles(rgb));
    };
    add(g, 192, "LoadRGB4", [this, &c, colour] {
        for (uint32_t i = 0; i < std::min(c.d[0] & 0xFFFF, 256u); i++) {
            const uint32_t w = get16(c.a[1] + i * 2);
            colour(c.a[0], i, ((w & 0xF00) << 8 | (w & 0xF0) << 4 | (w & 15)) * 17);
        }
        show();
        return true;
    });
    // groups of colours: how many and from which, then three longs each, whose top bytes are what counts
    add(g, 882, "LoadRGB32", [this, &c, colour] {
        uint32_t t = c.a[1];
        while (const uint32_t n = get16(t)) {
            const uint32_t first = get16(t + 2);
            t += 4;
            for (uint32_t i = 0; i < n; i++, t += 12) colour(c.a[0], first + i, uint32_t(m.ram[t]) << 16 | m.ram[t + 4] << 8 | m.ram[t + 8]);
        }
        show();
        return true;
    });
    // sprites: their structure is where the picture is, height, x, y and number
    add(g, 408, "GetSprite", [this, &c] {
        int n = int16_t(c.d[0]);
        if (n < 0) for (n = 0; n < 7 && (sprites_taken >> n & 1);) n++;
        const bool free = n < 8 && !(sprites_taken >> n & 1);
        if (free) sprites_taken |= 1 << n;
        d0() = free ? uint32_t(n) : 0xFFFFFFFF;
        put16(c.a[0] + 10, uint16_t(d0()));
        return true;
    });
    add(g, 414, "FreeSprite", [this, &c] {
        const int n = c.d[0] & 7;
        sprites_taken &= ~(1 << n);
        sprites[n] = 0;
        show();
        return true;
    });
    const auto place = [this](uint32_t vp, uint32_t s) {
        const uint32_t data = m.long_at(s), n = get16(s + 10);
        if (n > 7 || !data) return;
        uint32_t screen = 0;
        for (const uint32_t o : screens) if (vp == o + VIEWPORT) screen = o;
        const int x = int16_t(get16(s + 6)) + 0x80 + (screen ? int16_t(get16(screen + 8)) : 0), y = int16_t(get16(s + 8)) + 0x2C + (screen ? int16_t(get16(screen + 10)) : 0);
        const int end = y + get16(s + 4);
        put16(data, uint16_t((y & 0xFF) << 8 | (x >> 1 & 0xFF)));
        put16(data + 2, uint16_t((end & 0xFF) << 8 | (get16(data + 2) & 0x80) | (y >> 8 & 1) << 2 | (end >> 8 & 1) << 1 | (x & 1)));
        if (sprites[n] != data) { sprites[n] = data; show(); }
    };
    add(g, 420, "ChangeSprite", [this, &c, place] { put32(c.a[1], c.a[2]); place(c.a[0], c.a[1]); return true; });
    add(g, 426, "MoveSprite", [this, &c, place] {
        put16(c.a[1] + 6, uint16_t(c.d[0]));
        put16(c.a[1] + 8, uint16_t(c.d[1]));
        place(c.a[0], c.a[1]);
        return true;
    });

    const uint32_t i = add_library("intuition.library");
    add(i, 198, "OpenScreen", [this, &c, i] {
        const uint32_t n = c.a[0], s = allocate(SCREEN_SIZE);
        std::fill_n(m.ram.begin() + s, SCREEN_SIZE, uint8_t(0));
        const int width = int16_t(get16(n + NEW_WIDTH)), height = int16_t(get16(n + NEW_HEIGHT)) > 0 ? get16(n + NEW_HEIGHT) : 256;
        const int depth = std::clamp<int>(get16(n + NEW_DEPTH), 1, 8);
        if (verbose) printf("[frame %llu] screen %d x %d, %d planes, modes $%04X\n", (unsigned long long)m.frame, width, height, depth, get16(n + NEW_MODES));
        put16(s + 8, get16(n + NEW_LEFT));
        put16(s + 10, get16(n + NEW_TOP));
        put16(s + 12, uint16_t(width));
        put16(s + 14, uint16_t(height));
        uint32_t bitmap = (get16(n + 14) & 0x40) ? m.long_at(n + NEW_BITMAP) : 0;
        if (bitmap) for (uint32_t b = 0; b < 40; b += 4) put32(s + BITMAP + b, m.long_at(bitmap + b));
        else {
            const uint32_t row = uint32_t(width + 15) / 16 * 2;
            put16(s + BITMAP, uint16_t(row));
            put16(s + BITMAP + 2, uint16_t(height));
            m.ram[s + BITMAP + 5] = m.ram[s + OWN] = uint8_t(depth);
            for (int p = 0; p < depth; p++) {
                const uint32_t plane = allocate(row * uint32_t(height));
                std::fill_n(m.ram.begin() + plane, row * uint32_t(height), uint8_t(0));
                put32(s + BITMAP + 8 + uint32_t(p) * 4, plane);
                put32(s + PLANES + uint32_t(p) * 4, plane);
            }
            bitmap = s + BITMAP;
        }
        const uint32_t info = s + 0x160;         // the ViewPort's RasInfo
        put32(info + 4, bitmap);
        put32(s + VIEWPORT + 36, info);
        const uint32_t map = allocate(COLORMAP + 1024);
        std::fill_n(m.ram.begin() + map, COLORMAP + 1024, uint8_t(0));
        put16(map + 2, 256);
        put32(map + 4, map + COLORMAP);
        put32(map + 12, map + COLORMAP + 512);
        put32(s + VIEWPORT + 4, map);
        put16(s + VIEWPORT + 24, uint16_t(width));
        put16(s + VIEWPORT + 26, uint16_t(height));
        put16(s + VIEWPORT + 32, get16(n + NEW_MODES));
        put32(s + RASTPORT + 4, bitmap);
        screens.insert(screens.begin(), s);
        put32(i + 60, s);                        // FirstScreen, ActiveScreen
        put32(i + 56, s);
        show();
        d0() = s;
        return true;
    });
    add(i, 474, "QueryOverscan", [this, &c] {    // a PAL screen, lores or hires, without its borders
        const uint32_t mode = c.a[0], r = c.a[1];
        put16(r, 0);
        put16(r + 2, 0);
        put16(r + 4, mode & 0x8000 ? 639 : 319);
        put16(r + 6, mode & 4 ? 511 : 255);
        d0() = 1;
        return true;
    });
    add(i, 66, "CloseScreen", [this, &c] {
        const uint32_t s = c.a[0];
        const auto at = std::find(screens.begin(), screens.end(), s);
        d0() = 1;
        if (at == screens.end()) return true;
        screens.erase(at);
        show();
        if (m.ram[s + OWN]) for (uint32_t p = 0; p < m.ram[s + OWN]; p++) release(m.long_at(s + PLANES + p * 4));
        release(m.long_at(s + VIEWPORT + 4));
        release(s);
        return true;
    });
    add(i, 204, "OpenWindow", [this, &c, i] {
        const uint32_t n = c.a[0], w = allocate(WINDOW_SIZE + 0x40);
        std::fill_n(m.ram.begin() + w, WINDOW_SIZE + 0x40, uint8_t(0));
        for (uint32_t b = 0; b < 8; b += 2) put16(w + 4 + b, get16(n + b));
        const uint32_t s = m.long_at(n + 30), port = w + WINDOW_SIZE;
        put32(w + 24, m.long_at(n + 14));
        put32(w + 46, s);
        put32(w + 50, s ? s + RASTPORT : 0);
        put32(w + 82, m.long_at(n + 10));
        if (m.long_at(n + 10)) {
            int bit = 31;
            while (bit > 16 && (now().signals_used >> bit & 1)) bit--;
            now().signals_used |= 1u << bit;
            new_port(port, bit);
            put32(w + 86, port);
        }
        if (s) put32(s + 4, w);
        put32(i + 52, w);
        d0() = w;
        return true;
    });
    add(i, 72, "CloseWindow", [this, &c] { release(c.a[0]); return true; });
    add(i, 162, "MoveScreen", [this, &c] {
        put16(c.a[0] + 8, uint16_t(get16(c.a[0] + 8) + c.d[0]));
        put16(c.a[0] + 10, uint16_t(get16(c.a[0] + 10) + c.d[1]));
        show();
        return true;
    });
    const auto order = [this, &c](bool front) {
        const uint32_t s = c.a[0];
        if (std::find(screens.begin(), screens.end(), s) == screens.end()) return true;      // not one of the program's
        screens.erase(std::remove(screens.begin(), screens.end(), s), screens.end());
        screens.insert(front ? screens.begin() : screens.end(), s);
        show();
        return true;
    };
    add(i, 246, "ScreenToBack", [order] { return order(false); });
    add(i, 252, "ScreenToFront", [order] { return order(true); });
    for (const auto& r : {std::pair{378, "MakeScreen"}, std::pair{384, "RemakeDisplay"}, std::pair{390, "RethinkDisplay"}})
        add(i, r.first, r.second, [this] { show(); d0() = 0; return true; });
    add(i, 132, "GetPrefs", [this, &c] {         // of all there is, where the screen begins
        uint8_t prefs[232] = {};
        prefs[0x79] = 0x81;                      // ViewInitX, ViewInitY
        prefs[0x7B] = 0x2C;
        if (c.a[0] < Amiga::CHIP_SIZE - sizeof prefs) std::copy_n(prefs, std::min<size_t>(c.d[0], sizeof prefs), m.ram.begin() + c.a[0]);
        d0() = c.a[0];
        return true;
    });
    nothing(i, {{60, "ClearPointer"}, {78, "CloseWorkBench"}, {210, "OpenWorkBench"}, {264, "SetMenuStrip"}, {414, "LockIBase"}, {420, "UnlockIBase"}, {270, "SetPointer"}});
}

// the copper list of the screen in front
void AmigaOs::show() {
    if (screens.empty() && !shown) return;
    uint32_t at = copper_list;
    const auto move = [&](int r, uint32_t d) { put16(at, uint16_t(r)); put16(at + 2, uint16_t(d)); at += 4; };
    move(0x100, 0x0200);
    move(0x1FC, 0);
    for (int n = 0; n < 8; n++) {
        const uint32_t data = sprites[n] ? sprites[n] : stub + 0x138;            // or nothing
        move(0x120 + n * 4, data >> 16);
        move(0x122 + n * 4, data & 0xFFFF);
    }
    if (!screens.empty()) {
        const uint32_t s = screens.front(), vp = s + VIEWPORT, bitmap = m.long_at(m.long_at(vp + 36) + 4);
        const int depth = std::min<int>(m.ram[bitmap + 5], 8), modes = get16(vp + 32), width = get16(s + 12), row = get16(bitmap);
        const bool hires = modes & 0x8000;
        move(0x104, modes & 0x80 ? 0x0024 : 0x0224);         // six planes are 64 colours, unless half brightness is asked for
        const uint32_t map = m.long_at(vp + 4), high = m.long_at(map + 4), lows = m.long_at(map + 12);
        for (int low = 0; low < 2; low++)
            for (int i = 0; i < 1 << depth; i++) {
                if (!(i & 31)) move(0x106, uint32_t(i >> 5) << 13 | uint32_t(low) << 9 | 0x0C00);
                move(0x180 + (i & 31) * 2, get16((low ? lows : high) + uint32_t(i) * 2));
            }
        const int left = 0x81 + int16_t(get16(s + 8)) / (hires ? 2 : 1), top = 0x2C + int16_t(get16(s + 10)), shown_width = width / (hires ? 2 : 1);
        const int bottom = std::min(top + get16(s + 14), 0x138), right = left + shown_width, words = width / 16;
        const int first = left / 2 - 8, last = hires ? first + (words - 2) * 4 : first + (words - 1) * 8;
        move(0x08E, uint32_t(std::clamp(top, 0x1A, 0xFF)) << 8 | uint32_t(left & 0xFF));
        move(0x090, uint32_t(bottom & 0xFF) << 8 | uint32_t(right & 0xFF));
        move(0x092, uint32_t(first));
        move(0x094, uint32_t(last));
        move(0x102, 0);
        move(0x10C, 0x0011);
        move(0x108, uint32_t(row - words * 2));
        move(0x10A, uint32_t(row - words * 2));
        for (int i = 0; i < depth; i++) {
            const uint32_t plane = m.long_at(bitmap + 8 + uint32_t(i) * 4);
            move(0x0E0 + i * 4, plane >> 16);
            move(0x0E2 + i * 4, plane & 0xFFFF);
        }
        move(0x100, uint32_t(depth & 7) << 12 | uint32_t(depth >> 3) << 4 | 0x0201 | uint32_t(modes & 0x8C04));
    }
    put32(at, 0xFFFFFFFE);
    // the ViewPort leads to its instructions, and some programs change them where they are: planes and colours
    if (!screens.empty()) {
        const uint32_t s = screens.front();
        put32(s + VIEWPORT + 8, s + COPLIST);
        put32(s + COPLIST + 20, copper_list);    // CopLStart, Count
        put16(s + COPLIST + 30, uint16_t((at - copper_list) / 4));
    }
    m.poke(0x080, uint16_t(copper_list >> 16));
    m.poke(0x082, uint16_t(copper_list));
    if (!shown) { shown = true; m.poke(0x096, 0x83A0); }
}
