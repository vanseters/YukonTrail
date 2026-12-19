// The Yukon Trail - native runtime entry point.
#include <SDL.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "emu.h"
#include "gameicon.h"
#include "host.h"
#include "importer.h"
#include "vfs.h"
#include "win16.h"

#ifndef YT_VERSION
#define YT_VERSION "dev"
#endif

namespace fs = std::filesystem;
using namespace w16;

namespace w16 {
void userInit();
void registerDialogApi(Emu& e);
void setLogFile(FILE* f);
void writeScreenshot(const std::string& path);
bool runWelcome(const std::string& dataDir, std::string& error);
Wnd* mainAppWindow();
}  // namespace w16

static std::string g_dataDir;

// The game's own icon from the imported files: window and taskbar on Windows/Linux; on the Mac the Dock while
// running and the .app's icon in Finder (set once per copy of the app).
static void applyGameIcon(const std::string& icoPath) {
    Icon icon;
    if (!loadGameIcon(icoPath, icon)) return;
#ifdef __APPLE__
    Icon tile = macTile(icon);
    host::setIcon(tile.argb.data(), tile.w, tile.h);
    host::setAppFileIcon(tile.argb.data(), tile.w, tile.h);
#else
    Icon big = scaleIcon(icon, 2);  // Windows picks 16/32/48 px from this
    host::setIcon(big.argb.data(), big.w, big.h);
#endif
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
    std::string importPath, scriptPath;
    int scale = 0;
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
    applyGameIcon(g_vfs.toHost("C:\\MECC\\YUKON\\YUKON.ICO"));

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
    uint32_t fnv = 2166136261u;  // identifies the game build in bug reports
    for (uint8_t c : image) fnv = (fnv ^ c) * 16777619u;
    logf("The Yukon Trail port %s; YUKON.EXE %zu bytes, FNV-1a %08x", YT_VERSION, image.size(), fnv);
    if (image.empty() || !emu.loadNE(image, "C:\\MECC\\YUKON\\YUKON.EXE")) {
        host::errorBox("The Yukon Trail", "YUKON.EXE could not be loaded. Try importing the CD image again.");
        return 1;
    }

    // headless scripting (testing): see README "Building from source"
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
            } else if (st.cmd == "shot") {  // "shot file.ppm"
                writePPM(st.s);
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
        if (maxMs && t > maxMs) emu.quit = true;
    };

    emu.cpu->periodic = [&]() {  // --max-ms: stop a headless run even if the game is busy
        if (maxMs && nowMs() > maxMs + 3000) {
            logf("watchdog: still running at %s, stopping", emu.cpu->where().c_str());
            emu.cpu->halted = true;
        }
    };
    emu.cpu->run();
    if (!emu.cpu->fault.empty() && !emu.quit) {
        logf("emulation stopped: %s", emu.cpu->fault.c_str());
        host::errorBox("The Yukon Trail", "The game stopped unexpectedly:\n" + emu.cpu->fault +
                                              "\n\nDetails are in yukon.log in:\n" + g_dataDir);
    }
    host::shutdown();
    if (lf) fclose(lf);
    return emu.exitCode;
}
