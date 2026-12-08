// The Yukon Trail - native runtime entry point.
#include <SDL.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "emu.h"
#include "host.h"
#include "importer.h"
#include "vfs.h"
#include "win16.h"

namespace fs = std::filesystem;
using namespace w16;

namespace w16 {
void userInit();
void registerDialogApi(Emu& e);
void setLogFile(FILE* f);
void writeScreenshot(const std::string& path);
bool runWelcome(const std::string& dataDir, std::string& error);
Wnd* mainAppWindow();
void welcomeShot(const std::string& path);
}  // namespace w16

static std::string g_dataDir;

// Sets the window icon from the game's own YUKON.ICO (16-colour Windows icon).
static void loadWindowIcon(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {});
    if (d.size() < 6 + 16) return;
    auto r16 = [&](size_t o) { return (uint32_t)(d[o] | (d[o + 1] << 8)); };
    auto r32 = [&](size_t o) { return r16(o) | (r16(o + 2) << 16); };
    uint32_t off = r32(6 + 12);
    if (off + 40 > d.size()) return;
    int w = (int)r32(off + 4), h = (int)r32(off + 8) / 2, bpp = (int)r16(off + 14);
    if (w <= 0 || h <= 0 || w > 256 || h > 256 || (bpp != 4 && bpp != 8 && bpp != 1)) return;
    int nc = 1 << bpp;
    size_t pal = off + r32(off), xr = pal + 4 * nc;
    int xs = ((w * bpp + 31) / 32) * 4, as = ((w + 31) / 32) * 4;
    size_t an = xr + (size_t)xs * h;
    if (an + (size_t)as * h > d.size()) return;
    std::vector<uint32_t> px((size_t)w * h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int sy = h - 1 - y;
            int v = bpp == 4 ? ((d[xr + sy * xs + x / 2] >> ((x & 1) ? 0 : 4)) & 15)
                  : bpp == 8 ? d[xr + sy * xs + x] : ((d[xr + sy * xs + x / 8] >> (7 - (x & 7))) & 1);
            bool transparent = (d[an + sy * as + x / 8] >> (7 - (x & 7))) & 1;
            size_t c = pal + 4 * v;
            px[y * w + x] = transparent ? 0 : (0xff000000u | (d[c + 2] << 16) | (d[c + 1] << 8) | d[c]);
        }
    host::setIcon(px.data(), w, h);
}

namespace w16 { void composeFrame(std::vector<uint32_t>& rgba); }
static void writePPM(const std::string& path) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return;
    std::vector<uint32_t> rgba;
    composeFrame(rgba);
    fprintf(f, "P6\n%d %d\n255\n", Sys::W, Sys::H);
    for (uint32_t p : rgba) { uint8_t c[3] = {(uint8_t)(p >> 16), (uint8_t)(p >> 8), (uint8_t)p}; fwrite(c, 1, 3, f); }
    fclose(f);
}
void w16::writeScreenshot(const std::string& path) { writePPM(path); }

struct ScriptStep {
    uint32_t t;
    std::string cmd;
    int a = 0, b = 0;
    std::string s;
};

int main(int argc, char** argv) {
    bool headless = false;
    std::string importPath, framesDir, scriptPath;
    int scale = 0;
    int frameEvery = 1000;
    uint32_t maxMs = 0;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--headless") headless = true;
        else if (a == "--trace") g_trace = true;
        else if (a == "--trace-api" && i + 1 < argc) {
            std::stringstream ss(argv[++i]);
            std::string n;
            while (std::getline(ss, n, ',')) g_traceApis.insert(n);
        }
        else if (a == "--data" && i + 1 < argc) g_dataDir = argv[++i];
        else if (a == "--import" && i + 1 < argc) importPath = argv[++i];
        else if (a == "--frames" && i + 1 < argc) framesDir = argv[++i];
        else if (a == "--frame-every" && i + 1 < argc) frameEvery = atoi(argv[++i]);
        else if (a == "--script" && i + 1 < argc) scriptPath = argv[++i];
        else if (a == "--scale" && i + 1 < argc) scale = atoi(argv[++i]);
        else if (a == "--max-ms" && i + 1 < argc) maxMs = (uint32_t)atoi(argv[++i]);
        else if (a == "--timescale" && i + 1 < argc) host::setTimeScale(atof(argv[++i]));
        else if (a.size() > 4 && (a.substr(a.size() - 4) == ".iso" || a.substr(a.size() - 4) == ".cue" ||
                                  a.substr(a.size() - 4) == ".bin" || a.substr(a.size() - 4) == ".ISO"))
            importPath = a;
    }
    if (g_dataDir.empty()) {
        char* pp = SDL_GetPrefPath("MECC", "The Yukon Trail");
        g_dataDir = pp ? pp : "./yukon-data/";
        if (pp) SDL_free(pp);
    }
    while (!g_dataDir.empty() && (g_dataDir.back() == '/' || g_dataDir.back() == '\\')) g_dataDir.pop_back();
    fs::create_directories(g_dataDir);
    FILE* lf = fopen((g_dataDir + "/yukon.log").c_str(), "w");
    if (lf && !headless) setLogFile(lf);

    if (!host::init("The Yukon Trail", headless, scale)) {
        fprintf(stderr, "could not initialise video: %s\n", SDL_GetError());
        return 1;
    }

    fontInit("");
    setStaticColors();
    if (const char* ws = getenv("YUKON_WELCOME_SHOT")) {  // developer: render the first-run screen to a file
        welcomeShot(ws);
        return 0;
    }

    // first-run import of the CD image
    if (!importPath.empty()) {
        std::string err;
        if (!importCD(importPath, g_dataDir, nullptr, err)) {
            host::errorBox("The Yukon Trail", "Could not import the CD image:\n" + err);
            if (headless) return 1;
        }
    }
    if (!cdImported(g_dataDir)) {
        if (headless) { fprintf(stderr, "no CD imported (use --import)\n"); return 1; }
        std::string err;
        if (!runWelcome(g_dataDir, err)) { host::shutdown(); return 0; }
    }
    prepareDrives(g_dataDir);

    g_vfs.drives['C'] = g_dataDir + "/C";
    g_vfs.curDrive = 'C';
    g_vfs.curDir['C'] = "\\MECC\\YUKON";

    fontInit(g_vfs.toHost("C:\\MECC\\YUKON\\YUF_____.TTF"));
    loadWindowIcon(g_vfs.toHost("C:\\MECC\\YUKON\\YUKON.ICO"));

    Emu emu;
    registerKernel(emu);
    registerUser(emu);
    registerDialogApi(emu);
    registerGdi(emu);
    registerMmsystem(emu);
    registerCommdlg(emu);
    gdiInitStock();
    userInit();

    std::ifstream ef(g_vfs.toHost("C:\\MECC\\YUKON\\YUKON.EXE"), std::ios::binary);
    std::vector<uint8_t> image((std::istreambuf_iterator<char>(ef)), {});
    if (image.empty() || !emu.loadNE(image, "C:\\MECC\\YUKON\\YUKON.EXE")) {
        host::errorBox("The Yukon Trail", "YUKON.EXE could not be loaded. Try importing the CD image again.");
        return 1;
    }

    // headless scripting / frame capture
    std::vector<ScriptStep> script;
    if (!scriptPath.empty()) {
        std::ifstream sf(scriptPath);
        std::string line;
        while (std::getline(sf, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream is(line);
            ScriptStep st;
            is >> st.t >> st.cmd;
            if (st.cmd == "click" || st.cmd == "rclick" || st.cmd == "move") is >> st.a >> st.b;
            else if (st.cmd == "key") is >> st.a;
            else if (st.cmd == "type" || st.cmd == "shot" || st.cmd == "menu") { std::getline(is, st.s); if (!st.s.empty() && st.s[0] == ' ') st.s = st.s.substr(1); }
            script.push_back(st);
        }
    }
    size_t scriptPos = 0;
    uint32_t nextFrame = 0;
    int frameNo = 0;
    emu.idleHook = [&]() {
        uint32_t t = nowMs();
        while (scriptPos < script.size() && script[scriptPos].t <= t) {
            ScriptStep& st = script[scriptPos++];
            host::Event ev;
            if (st.cmd == "click" || st.cmd == "rclick") {
                ev.type = host::Event::MouseMove; ev.x = st.a; ev.y = st.b; host::inject(ev);
                ev.type = host::Event::MouseDown; ev.button = st.cmd == "click" ? 1 : 2; host::inject(ev);
                ev.type = host::Event::MouseUp; host::inject(ev);
            } else if (st.cmd == "move") {
                ev.type = host::Event::MouseMove; ev.x = st.a; ev.y = st.b; host::inject(ev);
            } else if (st.cmd == "key") {
                ev.type = host::Event::KeyDown; ev.vk = st.a; host::inject(ev);
                ev.type = host::Event::KeyUp; host::inject(ev);
            } else if (st.cmd == "type") {
                for (char c : st.s) {
                    ev = host::Event();
                    ev.type = host::Event::KeyDown;
                    ev.vk = toupper((unsigned char)c);
                    if (c == ' ') ev.vk = 0x20;
                    host::inject(ev);
                    host::Event tx; tx.type = host::Event::Text; tx.text = std::string(1, c); host::inject(tx);
                    ev.type = host::Event::KeyUp; host::inject(ev);
                }
            } else if (st.cmd == "shot" && !framesDir.empty()) {
                writePPM(framesDir + "/" + st.s + ".ppm");
            } else if (st.cmd == "menu") {
                // "menu Help/Help Contents" - chooses a menu command by name
                Wnd* mw = mainAppWindow();
                Menu* bar = mw ? menuGet(mw->hmenu) : nullptr;
                auto norm = [](std::string t) {
                    std::string o;
                    for (char c : t) { if (c == '\t') break; if (c != '&' && c != '.') o.push_back((char)tolower((unsigned char)c)); }
                    while (!o.empty() && o.back() == ' ') o.pop_back();
                    return o;
                };
                size_t sl = st.s.find('/');
                std::string top = norm(st.s.substr(0, sl)), item = norm(st.s.substr(sl + 1));
                bool done = false;
                if (bar) {
                    sendMessage(mw->h, WM_INITMENU, mw->hmenu, 0);
                    for (size_t i = 0; i < bar->items.size() && !done; i++) {
                        if (norm(bar->items[i].text) != top) continue;
                        sendMessage(mw->h, WM_INITMENUPOPUP, bar->items[i].popup, (uint32_t)i);
                        Menu* pm = menuGet(bar->items[i].popup);
                        if (pm) for (auto& it : pm->items) if (norm(it.text) == item) { postMessage(mw->h, WM_COMMAND, it.id, 0); done = true; break; }
                    }
                }
                if (!done) logf("script: menu item '%s' not found", st.s.c_str());
            } else if (st.cmd == "tree") {
                std::function<void(uint16_t, int)> dump = [&](uint16_t h, int d) {
                    Wnd* w = wndGet(h);
                    if (!w) return;
                    logf("%*s%04X %s '%s' style %08X wr %d,%d-%d,%d cr %d,%d-%d,%d id %d inv %zu", d * 2, "", h,
                         w->cls ? w->cls->name.c_str() : "?", w->text.c_str(), w->style, w->wr.l, w->wr.t, w->wr.r, w->wr.b,
                         w->cr.l, w->cr.t, w->cr.r, w->cr.b, w->id, w->invalid.rects.size());
                    for (uint16_t c : w->children) dump(c, d + 1);
                };
                dump(g_sys.desktop, 0);
                logf("focus %04X active %04X capture %04X", g_sys.focus, g_sys.active, g_sys.capture);
            } else if (st.cmd == "quit") {
                emu.quit = true;
            }
        }
        if (!framesDir.empty() && frameEvery > 0 && t >= nextFrame) {
            char name[64];
            snprintf(name, sizeof name, "/f%04d.ppm", frameNo++);
            writePPM(framesDir + name);
            nextFrame = t + (uint32_t)frameEvery;
        }
        if (maxMs && t > maxMs) emu.quit = true;
    };

    if (const char* tr = getenv("YUKON_TRACE")) {
        unsigned sel, lo, hi, n = 2000;
        if (sscanf(tr, "%x:%x-%x:%u", &sel, &lo, &hi, &n) >= 3) {
            emu.cpu->dbgSel = (uint16_t)sel; emu.cpu->dbgLo = (uint16_t)lo; emu.cpu->dbgHi = (uint16_t)hi; emu.cpu->dbgCount = (int)n;
        }
    }
    uint32_t quitAt = 0;
    emu.cpu->periodic = [&]() {
        uint32_t t = nowMs();
        if (maxMs && t > maxMs + 3000) {
            logf("watchdog: still running at %s, stopping", emu.cpu->where().c_str());
            emu.cpu->halted = true;
        }
        if (emu.quit && !quitAt) quitAt = t;
        (void)quitAt;
    };
    emu.cpu->run();
    if (!emu.cpu->fault.empty() && !emu.quit) {
        logf("emulation stopped: %s", emu.cpu->fault.c_str());
        if (!framesDir.empty()) writePPM(framesDir + "/fault.ppm");
        host::errorBox("The Yukon Trail", "The game stopped unexpectedly:\n" + emu.cpu->fault +
                                              "\n\nDetails are in yukon.log in:\n" + g_dataDir);
    }
    host::shutdown();
    if (lf) fclose(lf);
    return emu.exitCode;
}
