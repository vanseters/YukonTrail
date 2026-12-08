// SDL2 platform layer (also provides a headless mode for automated testing).
#include <SDL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>

#include "host.h"

namespace host {

static bool g_headless = false;
static SDL_Window* g_win = nullptr;
static SDL_Renderer* g_ren = nullptr;
static SDL_Texture* g_tex = nullptr;
static std::deque<Event> g_injected;
static auto g_t0 = std::chrono::steady_clock::now();
static int g_lastX = 320, g_lastY = 240;
static int g_cropX = 0, g_cropY = 0, g_cropW = 640, g_cropH = 480;
static int g_scale = 2;
static bool g_userResized = false;

bool isHeadless() { return g_headless; }

static double g_timeScale = 1.0;
void setTimeScale(double s) { g_timeScale = s; }
uint64_t ticks() {
    return (uint64_t)(g_timeScale * (double)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - g_t0).count() / 1000.0);
}

bool init(const std::string& title, bool headless, int scale) {
    g_headless = headless;
    if (headless) {
        SDL_Init(0);
        return true;
    }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
#ifdef SDL_HINT_WINDOWS_DPI_AWARENESS
    SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
#endif
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_EVENTS) != 0) return false;
    if (scale < 1) {
        SDL_DisplayMode dm;
        scale = 2;
        if (SDL_GetDesktopDisplayMode(0, &dm) == 0) {
            while (scale > 1 && (640 * scale > dm.w * 0.9 || 480 * scale > dm.h * 0.85)) scale--;
        }
    }
    g_scale = scale;
    g_win = SDL_CreateWindow(title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 640 * scale, 480 * scale,
                             SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!g_win) return false;
    g_ren = SDL_CreateRenderer(g_win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!g_ren) g_ren = SDL_CreateRenderer(g_win, -1, 0);
    if (!g_ren) return false;
    SDL_RenderSetLogicalSize(g_ren, 640, 480);
    g_tex = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, 640, 480);
    SDL_ShowCursor(SDL_DISABLE);
    SDL_StartTextInput();
    return true;
}

void setTitle(const std::string& t) { if (g_win) SDL_SetWindowTitle(g_win, t.c_str()); }

void setIcon(const uint32_t* argb, int w, int h) {
    if (!g_win) return;
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormatFrom((void*)argb, w, h, 32, w * 4, SDL_PIXELFORMAT_ARGB8888);
    if (s) { SDL_SetWindowIcon(g_win, s); SDL_FreeSurface(s); }
}

void shutdown() {
    audioClose();
    if (g_tex) SDL_DestroyTexture(g_tex);
    if (g_ren) SDL_DestroyRenderer(g_ren);
    if (g_win) SDL_DestroyWindow(g_win);
    SDL_Quit();
}

static int vkFromSdl(SDL_Keycode k) {
    if (k >= SDLK_a && k <= SDLK_z) return 'A' + (k - SDLK_a);
    if (k >= SDLK_0 && k <= SDLK_9) return '0' + (k - SDLK_0);
    if (k >= SDLK_F1 && k <= SDLK_F12) return 0x70 + (k - SDLK_F1);
    if (k >= SDLK_KP_1 && k <= SDLK_KP_9) return 0x61 + (k - SDLK_KP_1);
    switch (k) {
        case SDLK_BACKSPACE: return 0x08;
        case SDLK_TAB: return 0x09;
        case SDLK_RETURN: case SDLK_KP_ENTER: return 0x0d;
        case SDLK_LSHIFT: case SDLK_RSHIFT: return 0x10;
        case SDLK_LCTRL: case SDLK_RCTRL: return 0x11;
        case SDLK_LALT: case SDLK_RALT: return 0x12;
        case SDLK_PAUSE: return 0x13;
        case SDLK_CAPSLOCK: return 0x14;
        case SDLK_ESCAPE: return 0x1b;
        case SDLK_SPACE: return 0x20;
        case SDLK_PAGEUP: return 0x21;
        case SDLK_PAGEDOWN: return 0x22;
        case SDLK_END: return 0x23;
        case SDLK_HOME: return 0x24;
        case SDLK_LEFT: return 0x25;
        case SDLK_UP: return 0x26;
        case SDLK_RIGHT: return 0x27;
        case SDLK_DOWN: return 0x28;
        case SDLK_INSERT: return 0x2d;
        case SDLK_DELETE: return 0x2e;
        case SDLK_KP_0: return 0x60;
        case SDLK_KP_MULTIPLY: return 0x6a;
        case SDLK_KP_PLUS: return 0x6b;
        case SDLK_KP_MINUS: return 0x6d;
        case SDLK_KP_PERIOD: return 0x6e;
        case SDLK_KP_DIVIDE: return 0x6f;
        case SDLK_SEMICOLON: return 0xba;
        case SDLK_EQUALS: return 0xbb;
        case SDLK_COMMA: return 0xbc;
        case SDLK_MINUS: return 0xbd;
        case SDLK_PERIOD: return 0xbe;
        case SDLK_SLASH: return 0xbf;
        case SDLK_BACKQUOTE: return 0xc0;
        case SDLK_LEFTBRACKET: return 0xdb;
        case SDLK_BACKSLASH: return 0xdc;
        case SDLK_RIGHTBRACKET: return 0xdd;
        case SDLK_QUOTE: return 0xde;
    }
    return 0;
}

static void toLogical(int wx, int wy, int& x, int& y) {
    // SDL already maps to logical coordinates when RenderSetLogicalSize is active
    x = std::max(0, std::min(g_cropW - 1, wx)) + g_cropX;
    y = std::max(0, std::min(g_cropH - 1, wy)) + g_cropY;
}

bool poll(Event& ev) {
    if (!g_injected.empty()) {
        ev = g_injected.front();
        g_injected.pop_front();
        return true;
    }
    if (g_headless) return false;
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        ev = Event();
        SDL_Keymod mod = SDL_GetModState();
        ev.alt = mod & KMOD_ALT;
        ev.shift = mod & KMOD_SHIFT;
        ev.ctrl = mod & KMOD_CTRL;
        switch (e.type) {
            case SDL_QUIT: ev.type = Event::Quit; return true;
            case SDL_MOUSEMOTION:
                ev.type = Event::MouseMove;
                toLogical(e.motion.x, e.motion.y, ev.x, ev.y);
                g_lastX = ev.x; g_lastY = ev.y;
                return true;
            case SDL_MOUSEBUTTONDOWN:
            case SDL_MOUSEBUTTONUP:
                if (e.button.button != SDL_BUTTON_LEFT && e.button.button != SDL_BUTTON_RIGHT) continue;
                ev.type = e.type == SDL_MOUSEBUTTONDOWN ? Event::MouseDown : Event::MouseUp;
                ev.button = e.button.button == SDL_BUTTON_LEFT ? 1 : 2;
                toLogical(e.button.x, e.button.y, ev.x, ev.y);
                return true;
            case SDL_KEYDOWN:
            case SDL_KEYUP: {
                SDL_Keycode k = e.key.keysym.sym;
                bool down = e.type == SDL_KEYDOWN;
                if (down && ((k == SDLK_RETURN && (mod & KMOD_ALT)) || k == SDLK_F11)) {
                    Uint32 fl = SDL_GetWindowFlags(g_win);
                    SDL_SetWindowFullscreen(g_win, (fl & SDL_WINDOW_FULLSCREEN_DESKTOP) ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
                    continue;
                }
#ifdef __APPLE__
                if (down && k == SDLK_q && (mod & KMOD_GUI)) { ev.type = Event::Quit; return true; }
                if (down && k == SDLK_f && (mod & KMOD_GUI) && (mod & KMOD_CTRL)) {
                    Uint32 fl = SDL_GetWindowFlags(g_win);
                    SDL_SetWindowFullscreen(g_win, (fl & SDL_WINDOW_FULLSCREEN_DESKTOP) ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
                    continue;
                }
#endif
                ev.type = down ? Event::KeyDown : Event::KeyUp;
                ev.vk = vkFromSdl(k);
                ev.repeat = e.key.repeat != 0;
                if (!ev.vk) continue;
                return true;
            }
            case SDL_TEXTINPUT:
                ev.type = Event::Text;
                ev.text = e.text.text;
                return true;
            case SDL_DROPFILE:
                ev.type = Event::Drop;
                ev.text = e.drop.file;
                SDL_free(e.drop.file);
                return true;
            case SDL_WINDOWEVENT:
                if (e.window.event == SDL_WINDOWEVENT_LEAVE) SDL_ShowCursor(SDL_ENABLE);
                if (e.window.event == SDL_WINDOWEVENT_ENTER) SDL_ShowCursor(SDL_DISABLE);
                if (e.window.event == SDL_WINDOWEVENT_RESIZED) {
                    int w, h;
                    SDL_GetWindowSize(g_win, &w, &h);
                    if (w != g_cropW * g_scale || h != g_cropH * g_scale) g_userResized = true;
                }
                continue;
        }
    }
    return false;
}

void inject(const Event& ev) { g_injected.push_back(ev); }

void wait(int ms) {
    if (ms <= 0) return;
    if (g_headless) { std::this_thread::sleep_for(std::chrono::milliseconds(std::min(ms, 2))); return; }
    SDL_WaitEventTimeout(nullptr, ms);
}

void present(const uint32_t* rgba, int w, int h, int cx, int cy, int cw, int ch) {
    if (g_headless || !g_tex) return;
    if (cw != g_cropW || ch != g_cropH) {
        SDL_RenderSetLogicalSize(g_ren, cw, ch);
        // fit the window to the game's aspect ratio until the user resizes it themselves
        if (!g_userResized && !(SDL_GetWindowFlags(g_win) & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED))) {
            int ox, oy, ow, oh;
            SDL_GetWindowPosition(g_win, &ox, &oy);
            SDL_GetWindowSize(g_win, &ow, &oh);
            int nw = cw * g_scale, nh = ch * g_scale;
            SDL_SetWindowSize(g_win, nw, nh);
            SDL_SetWindowPosition(g_win, ox + (ow - nw) / 2, oy + (oh - nh) / 2);
        }
    }
    g_cropX = cx; g_cropY = cy; g_cropW = cw; g_cropH = ch;
    SDL_UpdateTexture(g_tex, nullptr, rgba, w * 4);
    SDL_SetRenderDrawColor(g_ren, 0, 0, 0, 255);
    SDL_RenderClear(g_ren);
    SDL_Rect src{cx, cy, cw, ch};
    SDL_RenderCopy(g_ren, g_tex, &src, nullptr);
    SDL_RenderPresent(g_ren);
    (void)h;
}

void errorBox(const std::string& title, const std::string& msg) {
    if (g_headless) { fprintf(stderr, "%s: %s\n", title.c_str(), msg.c_str()); return; }
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title.c_str(), msg.c_str(), g_win);
}

// ---------------------------------------------------------------------------
// audio
struct Buf {
    uint32_t id;
    std::vector<uint8_t> data;
    size_t pos = 0;
};
static std::mutex g_amx;
static std::deque<Buf> g_aq;
static std::vector<uint32_t> g_done;
static uint32_t g_nextId = 1;
static SDL_AudioDeviceID g_dev = 0;
static int g_bits = 8, g_ch = 1, g_rate = 11025;
static std::atomic<uint64_t> g_played{0};
static float g_volL = 1, g_volR = 1;
static std::thread g_fakeThread;
static std::atomic<bool> g_fakeRun{false};

static void consume(uint8_t* out, int len) {
    std::lock_guard<std::mutex> lk(g_amx);
    int filled = 0;
    while (filled < len && !g_aq.empty()) {
        Buf& b = g_aq.front();
        size_t n = std::min<size_t>((size_t)(len - filled), b.data.size() - b.pos);
        if (out) {
            if (g_bits == 8) {
                for (size_t i = 0; i < n; i++) {
                    int v = (int)b.data[b.pos + i] - 128;
                    float vol = (g_ch == 2 && (i & 1)) ? g_volR : g_volL;
                    out[filled + i] = (uint8_t)(128 + (int)(v * vol));
                }
            } else memcpy(out + filled, &b.data[b.pos], n);
        }
        b.pos += n;
        filled += (int)n;
        g_played += n;
        if (b.pos >= b.data.size()) {
            g_done.push_back(b.id);
            g_aq.pop_front();
        }
    }
    if (out && filled < len) memset(out + filled, g_bits == 8 ? 0x80 : 0, (size_t)(len - filled));
}

static void SDLCALL audioCb(void*, Uint8* stream, int len) { consume(stream, len); }

bool audioOpen(int rate, int bits, int channels) {
    audioClose();
    g_bits = bits;
    g_ch = channels;
    g_rate = rate;
    g_played = 0;
    if (g_headless) {
        g_fakeRun = true;
        g_fakeThread = std::thread([] {
            int bps = g_rate * g_ch * g_bits / 8;
            while (g_fakeRun) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                consume(nullptr, (int)(bps / 50 * g_timeScale));
            }
        });
        return true;
    }
    SDL_AudioSpec want{}, have{};
    want.freq = rate;
    want.format = bits == 8 ? AUDIO_U8 : AUDIO_S16LSB;
    want.channels = (Uint8)channels;
    want.samples = rate >= 22050 ? 1024 : 512;
    want.callback = audioCb;
    g_dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (!g_dev) return false;
    SDL_PauseAudioDevice(g_dev, 0);
    return true;
}

void audioClose() {
    if (g_fakeRun) { g_fakeRun = false; if (g_fakeThread.joinable()) g_fakeThread.join(); }
    if (g_dev) { SDL_CloseAudioDevice(g_dev); g_dev = 0; }
    std::lock_guard<std::mutex> lk(g_amx);
    g_aq.clear();
}

uint32_t audioQueue(const uint8_t* data, size_t bytes) {
    static FILE* dump = getenv("YUKON_WAVDUMP") ? fopen(getenv("YUKON_WAVDUMP"), "wb") : nullptr;
    if (dump && data) { fwrite(data, 1, bytes, dump); fflush(dump); }
    std::lock_guard<std::mutex> lk(g_amx);
    Buf b;
    b.id = g_nextId++;
    if (data && bytes) b.data.assign(data, data + bytes);
    if (b.data.empty()) { g_done.push_back(b.id); return b.id; }
    g_aq.push_back(std::move(b));
    return g_nextId - 1;
}

std::vector<uint32_t> audioDone() {
    std::lock_guard<std::mutex> lk(g_amx);
    std::vector<uint32_t> d;
    d.swap(g_done);
    return d;
}

void audioReset() {
    std::lock_guard<std::mutex> lk(g_amx);
    g_aq.clear();
}

uint64_t audioPlayedBytes() { return g_played; }

void audioSetVolume(float l, float r) { g_volL = l; g_volR = r; }

}  // namespace host
