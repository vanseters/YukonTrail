// First-run screen: asks for the CD image and imports it.
#include <SDL.h>

#include <algorithm>
#include <filesystem>
#include <thread>
#include <atomic>

#include "host.h"
#include "importer.h"
#include "win16.h"

namespace fs = std::filesystem;

namespace w16 {

void present();

static std::vector<std::string> candidateImages() {
    std::vector<std::string> dirs;
    if (char* b = SDL_GetBasePath()) {
        dirs.push_back(b);
        fs::path p(b);
        // macOS: also look next to the .app bundle
        for (int i = 0; i < 3 && p.has_parent_path(); i++) { p = p.parent_path(); dirs.push_back(p.string()); }
        SDL_free(b);
    }
    const char* home = getenv("HOME");
#ifdef _WIN32
    if (!home) home = getenv("USERPROFILE");
#endif
    if (home) for (const char* sub : {"Downloads", "Desktop", "Documents"}) dirs.push_back(std::string(home) + "/" + sub);
    std::vector<std::string> out;
    for (auto& d : dirs) {
        std::error_code ec;
        for (auto& e : fs::directory_iterator(d, ec)) {
            std::string n = e.path().filename().string();
            std::string l = n;
            for (auto& c : l) c = (char)tolower((unsigned char)c);
            if (l.find("yukon") == std::string::npos) continue;
            if (l.size() > 4 && (l.substr(l.size() - 4) == ".iso" || l.substr(l.size() - 4) == ".cue")) out.push_back(e.path().string());
        }
    }
    return out;
}

static void drawCentered(int y, const std::string& s, uint8_t color, FontInst* f) {
    int w = f->textWidth(s);
    drawTextScreen((Sys::W - w) / 2, y, s, color, f, Rect(0, 0, Sys::W, Sys::H));
}

static void drawScreen(const std::string& status, float progress, bool busy, const Rect& button, bool hover) {
    // palette: use static colours only
    uint8_t bg = C_DKBLUE, fg = C_WHITE;
    fillRectScreen(Rect(0, 0, Sys::W, Sys::H), bg);
    uint8_t lf[50] = {};
    auto mk = [&](int h, int weight, const char* face) {
        memset(lf, 0, sizeof lf);
        lf[0] = (uint8_t)(-h); lf[1] = 0xff;
        lf[8] = (uint8_t)weight; lf[9] = (uint8_t)(weight >> 8);
        strncpy((char*)&lf[18], face, 31);
        return fontCreate(lf);
    };
    static auto title = mk(40, 700, "Times New Roman");
    static auto body = mk(15, 400, "Arial");
    static auto bold = mk(15, 700, "Arial");
    drawCentered(70, "The Yukon Trail", C_YELLOW, title.get());
    drawCentered(130, "Welcome! This is a native version of MECC's 1994 classic.", fg, body.get());
    drawCentered(165, "To play, choose the image of your original CD:", fg, body.get());
    drawCentered(187, "YUKONCD.ISO, or the .cue file of a .cue/.bin pair.", fg, body.get());
    if (!busy) {
        fillRectScreen(button, hover ? C_LTGRAY : C_WHITE);
        frameRectScreen(button, C_BLACK);
        frameRectScreen(button.inflate(-1), C_DKGRAY);
        int tw = bold->textWidth("Choose CD image...");
        drawTextScreen(button.l + (button.w() - tw) / 2, button.t + (button.h() - bold->height) / 2, "Choose CD image...",
                       C_BLACK, bold.get(), button);
        drawCentered(button.b + 16, "You can also drag the file onto this window.", C_SKYBLUE, body.get());
    } else {
        Rect bar(170, 260, 470, 280);
        frameRectScreen(bar, C_WHITE);
        fillRectScreen(Rect(bar.l + 2, bar.t + 2, bar.l + 2 + (int)((bar.w() - 4) * progress), bar.b - 2), C_YELLOW);
    }
    if (!status.empty()) {
        // wrap status at ~70 chars per line
        int y = 330;
        std::string s = status, line;
        size_t p = 0;
        while (p < s.size()) {
            size_t nl = s.find('\n', p);
            std::string seg = s.substr(p, nl == std::string::npos ? std::string::npos : nl - p);
            p = nl == std::string::npos ? s.size() : nl + 1;
            while (!seg.empty()) {
                std::string piece = seg;
                while (body->textWidth(piece) > 560) {
                    size_t sp = piece.rfind(' ');
                    if (sp == std::string::npos) break;
                    piece = piece.substr(0, sp);
                }
                drawCentered(y, piece, C_WHITE, body.get());
                y += body->height + 2;
                seg = seg.size() > piece.size() ? seg.substr(piece.size() + 1) : "";
            }
        }
    }
    drawCentered(440, "The Yukon Trail (C) 1994 MECC. This program needs your own copy of the CD.", C_SKYBLUE, body.get());
}

void writeScreenshot(const std::string& path);
void welcomeShot(const std::string& path) {
    drawScreen("", 0, false, Rect(220, 220, 420, 252), false);
    writeScreenshot(path);
}

bool runWelcome(const std::string& dataDir, std::string& error) {
    g_sys.cursor = 0;
    Rect button(220, 220, 420, 252);
    std::string status;
    auto doImport = [&](const std::string& path) -> bool {
        std::atomic<float> prog{0};
        std::atomic<bool> fin{false};
        bool ok = false;
        std::string err;
        std::thread t([&] {
            ok = importCD(path, dataDir, [&](float f) { prog = f; }, err);
            fin = true;
        });
        while (!fin) {
            host::Event ev;
            while (host::poll(ev)) {}
            drawScreen("Copying the game files from your CD image...", prog, true, button, false);
            present();
            host::wait(30);
        }
        t.join();
        if (!ok) status = err;
        return ok;
    };
    // auto-detect
    for (auto& c : candidateImages()) {
        status = "Found " + fs::path(c).filename().string();
        if (doImport(c)) return true;
    }
    status.clear();
    bool hover = false;
    for (;;) {
        host::Event ev;
        while (host::poll(ev)) {
            if (ev.type == host::Event::Quit) return false;
            if (ev.type == host::Event::MouseMove) { g_sys.mouseX = ev.x; g_sys.mouseY = ev.y; hover = button.contains(ev.x, ev.y); }
            if (ev.type == host::Event::Drop) { if (doImport(ev.text)) return true; }
            if ((ev.type == host::Event::MouseUp && ev.button == 1 && button.contains(ev.x, ev.y)) ||
                (ev.type == host::Event::KeyDown && ev.vk == 0x0d)) {
                std::string p = host::pickFile("Choose The Yukon Trail CD image");
                if (!p.empty() && doImport(p)) return true;
            }
        }
        drawScreen(status, 0, false, button, hover);
        present();
        host::wait(30);
    }
    (void)error;
}

}  // namespace w16
