#define SDL_MAIN_HANDLED
#include "window.h"
#include "click.h"
#include <SDL2/SDL.h>
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

static uint32_t pad_state(SDL_GameController* gc) {
    const uint8_t* k = SDL_GetKeyboardState(nullptr);
    static const std::pair<int, uint32_t> keys[] = {
        {SDL_SCANCODE_UP, PAD_UP}, {SDL_SCANCODE_DOWN, PAD_DOWN}, {SDL_SCANCODE_LEFT, PAD_LEFT}, {SDL_SCANCODE_RIGHT, PAD_RIGHT},
        {SDL_SCANCODE_Z, PAD_RED}, {SDL_SCANCODE_X, PAD_BLUE}, {SDL_SCANCODE_A, PAD_GREEN}, {SDL_SCANCODE_S, PAD_YELLOW},
        {SDL_SCANCODE_Q, PAD_RW}, {SDL_SCANCODE_W, PAD_FF}, {SDL_SCANCODE_RETURN, PAD_PLAY}};
    static const std::pair<SDL_GameControllerButton, uint32_t> buttons[] = {
        {SDL_CONTROLLER_BUTTON_DPAD_UP, PAD_UP}, {SDL_CONTROLLER_BUTTON_DPAD_DOWN, PAD_DOWN},
        {SDL_CONTROLLER_BUTTON_DPAD_LEFT, PAD_LEFT}, {SDL_CONTROLLER_BUTTON_DPAD_RIGHT, PAD_RIGHT},
        {SDL_CONTROLLER_BUTTON_A, PAD_RED}, {SDL_CONTROLLER_BUTTON_B, PAD_BLUE},
        {SDL_CONTROLLER_BUTTON_X, PAD_GREEN}, {SDL_CONTROLLER_BUTTON_Y, PAD_YELLOW},
        {SDL_CONTROLLER_BUTTON_LEFTSHOULDER, PAD_RW}, {SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, PAD_FF},
        {SDL_CONTROLLER_BUTTON_START, PAD_PLAY}};
    uint32_t p = 0;
    const bool alt = SDL_GetModState() & KMOD_ALT;
    for (const auto& b : keys) if (k[b.first] && !(alt && b.first == SDL_SCANCODE_RETURN)) p |= b.second;
    if (gc) {
        for (const auto& b : buttons) if (SDL_GameControllerGetButton(gc, b.first)) p |= b.second;
        const int x = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTX), y = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTY);
        if (x < -12000) p |= PAD_LEFT;
        if (x > 12000) p |= PAD_RIGHT;
        if (y < -12000) p |= PAD_UP;
        if (y > 12000) p |= PAD_DOWN;
    }
    return p;
}

int window_run(Amiga& m, const std::function<CdAudio&()>& cd, const char* title, const std::function<void(const std::string&)>& paste, const std::function<bool()>& ended, bool* mouse, const Amiga::View& view) {
    SDL_SetMainReady();
    SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER)) { fprintf(stderr, "%s\n", SDL_GetError()); return 1; }
    const int w = view.w, h = view.h * 2;
    SDL_Window* win = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w * 3 / 2, h * 3 / 2, SDL_WINDOW_RESIZABLE);
    SDL_Renderer* ren = win ? SDL_CreateRenderer(win, -1, 0) : nullptr;
    SDL_Texture* tex = ren ? SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB888, SDL_TEXTUREACCESS_STREAMING, w, view.h) : nullptr;
    if (!tex) { fprintf(stderr, "%s\n", SDL_GetError()); SDL_Quit(); return 1; }
    SDL_RenderSetLogicalSize(ren, w, h);

    SDL_AudioSpec want = {};
    want.freq = Paula::RATE;
    want.format = AUDIO_S16LSB;
    want.channels = 2;
    want.samples = 512;
    const SDL_AudioDeviceID audio = SDL_OpenAudioDevice(nullptr, 0, &want, nullptr, 0);
    if (!audio) fprintf(stderr, "no sound: %s\n", SDL_GetError());
    static constexpr uint32_t A_FRAME = Paula::RATE / 50 * 4, FULL = A_FRAME * 6;      // bytes queued
    std::vector<int16_t> mix;

    SDL_GameController* gc = nullptr;
    // PAL: 3546895 colour clocks a second
    const double frame_s = double(Amiga::LINE_CCK) * Amiga::LINES / Paula::CLOCK, tick = double(SDL_GetPerformanceFrequency());
    double due = double(SDL_GetPerformanceCounter()) / tick;
    bool open = true, alive = true, started = false;
    double mx = 0, my = 0;                       // of the mouse's way, what has not made a whole pixel yet
    Click left, right;
    const auto set_mouse = [&](bool on) {
        if (!mouse) return;
        left.clear();
        right.clear();
        *mouse = on && !SDL_SetRelativeMouseMode(SDL_TRUE);
        if (!*mouse) SDL_SetRelativeMouseMode(SDL_FALSE);
        SDL_GetRelativeMouseState(nullptr, nullptr);
        SDL_SetWindowTitle(win, (std::string(title) + " (M: mouse " + (*mouse ? "off)" : "on)")).c_str());
    };
    set_mouse(mouse && *mouse);
    while (open && alive && !(ended && ended())) {
        for (SDL_Event e; SDL_PollEvent(&e);) {
            if (e.type == SDL_QUIT) open = false;
            else if (e.type == SDL_CONTROLLERDEVICEADDED && !gc) gc = SDL_GameControllerOpen(e.cdevice.which);
            else if (e.type == SDL_CONTROLLERDEVICEREMOVED && gc && e.cdevice.which == SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(gc))) {
                SDL_GameControllerClose(gc);
                gc = nullptr;
            } else if (e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEBUTTONUP) {
                if (e.button.button != SDL_BUTTON_LEFT && e.button.button != SDL_BUTTON_RIGHT) continue;
                Click& b = e.button.button == SDL_BUTTON_LEFT ? left : right;
                if (e.type == SDL_MOUSEBUTTONUP) b.release(); else if (mouse && *mouse) b.press();
            } else if (e.type == SDL_KEYDOWN && !e.key.repeat) {
                const bool full = SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN_DESKTOP;
                const bool alt_enter = e.key.keysym.sym == SDLK_RETURN && (e.key.keysym.mod & KMOD_ALT);
                if (e.key.keysym.sym == SDLK_F11 || alt_enter) SDL_SetWindowFullscreen(win, full ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
                else if (e.key.keysym.sym == SDLK_m && mouse) set_mouse(!*mouse);
                else if (e.key.keysym.sym == SDLK_v && (e.key.keysym.mod & KMOD_CTRL) && paste) {
                    if (char* s = SDL_GetClipboardText()) { paste(s); SDL_free(s); }
                } else if (e.key.keysym.sym == SDLK_ESCAPE) { if (full) SDL_SetWindowFullscreen(win, 0); else open = false; }
            }
        }
        m.pad = pad_state(gc);
        if (mouse) {
            int rx = 0, ry = 0;
            SDL_GetRelativeMouseState(&rx, &ry);
            if (*mouse) {
                float sx = 1, sy = 1;
                SDL_RenderGetScale(ren, &sx, &sy);                   // a pixel of the game is two of the picture's
                mx += rx / (sx * 2.0);
                my += ry / (sy * 2.0);
                const int px = std::clamp(int(mx), -100, 100), py = std::clamp(int(my), -100, 100);     // the counters are bytes
                m.mouse_x = uint8_t(m.mouse_x + px);
                m.mouse_y = uint8_t(m.mouse_y + py);
                mx -= px;
                my -= py;
            }
            m.mouse_left = left.frame() && *mouse;
            m.mouse_right = right.frame() && *mouse;
        }
        alive = m.run_frame();
        if (audio) {
            // the frame's sound over the CD's; if the queue has grown, the window has stalled: leave one out
            mix.resize(m.paula.out.size());
            cd().read(mix.data(), mix.size() / 2);
            for (size_t i = 0; i < mix.size(); i++) mix[i] = int16_t(std::clamp(mix[i] + m.paula.out[i], -32768, 32767));
            if (SDL_GetQueuedAudioSize(audio) < FULL) SDL_QueueAudio(audio, mix.data(), uint32_t(mix.size() * 2));
            if (!started && SDL_GetQueuedAudioSize(audio) >= A_FRAME * 2) { started = true; SDL_PauseAudioDevice(audio, 0); }
        }
        SDL_UpdateTexture(tex, nullptr, &m.fb[size_t(view.y) * Amiga::FB_W + size_t(view.x)], Amiga::FB_W * int(sizeof(uint32_t)));
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        SDL_RenderCopy(ren, tex, nullptr, nullptr);
        SDL_RenderPresent(ren);
        due += frame_s;
        const double now = double(SDL_GetPerformanceCounter()) / tick;
        if (now < due) SDL_Delay(Uint32((due - now) * 1000)); else if (now > due + 0.25) due = now;    // after a stall, do not rush
    }
    if (audio) SDL_CloseAudioDevice(audio);
    if (gc) SDL_GameControllerClose(gc);
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    if (!alive) fprintf(stderr, "the CPU has halted\n");
    return alive ? 0 : 1;
}
