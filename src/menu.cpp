// Menus: menu bar drawing, popup menus and tracking.
#include <algorithm>
#include <cstring>

#include "emu.h"
#include "win16.h"

namespace w16 {

Rect menuBarRect(Wnd* w);
static uint16_t g_popupWnd = 0;

Menu* menuGet(uint16_t h) {
    auto it = g_sys.menus.find(h);
    return it == g_sys.menus.end() ? nullptr : it->second.get();
}

static uint16_t newMenu(bool popup) {
    auto m = std::make_unique<Menu>();
    m->h = g_sys.nextMenu;
    g_sys.nextMenu += 4;
    m->isPopup = popup;
    uint16_t h = m->h;
    g_sys.menus[h] = std::move(m);
    return h;
}

static size_t parseItems(const std::vector<uint8_t>& d, size_t p, uint16_t hmenu) {
    while (p + 2 <= d.size()) {
        MenuItem it;
        it.flags = d[p] | (d[p + 1] << 8);
        p += 2;
        bool popup = it.flags & 0x10;
        if (!popup) { it.id = d[p] | (d[p + 1] << 8); p += 2; }
        while (p < d.size() && d[p]) it.text.push_back((char)d[p++]);
        p++;
        bool end = it.flags & 0x80;
        it.flags &= ~0x80;
        if (!popup && it.id == 0 && it.text.empty()) it.flags |= 0x800;  // separator
        if (popup) {
            it.popup = newMenu(true);
            p = parseItems(d, p, it.popup);
        }
        menuGet(hmenu)->items.push_back(it);
        if (end) break;
    }
    return p;
}

uint16_t menuLoad(const std::vector<uint8_t>& res) {
    if (res.size() < 4) return 0;
    uint16_t h = newMenu(false);
    size_t off = 4 + (res[2] | (res[3] << 8));
    parseItems(res, off, h);
    return h;
}

static std::string stripAmp(const std::string& s, int* ul = nullptr) {
    std::string o;
    if (ul) *ul = -1;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '&') {
            if (i + 1 < s.size() && s[i + 1] == '&') { o.push_back('&'); i++; continue; }
            if (ul) *ul = (int)o.size();
            continue;
        }
        o.push_back(s[i]);
    }
    return o;
}

int menuBarHeight(Wnd* w) {
    (void)w;
    return 19;
}

static void layoutBar(Wnd* w, Menu* m) {
    Rect bar = menuBarRect(w);
    FontInst* f = sysFont();
    int x = 0;
    for (auto& it : m->items) {
        std::string t = stripAmp(it.text);
        int iw = f->textWidth(t) + 16;
        it.rc = Rect(x, 0, x + iw, bar.h() - 1);
        x += iw;
    }
}

static void drawItemText(const Rect& r, const std::string& text, uint8_t color, FontInst* f, const Rect& clip, int leftPad) {
    int ul;
    std::string label = text, accel;
    size_t tab = label.find('\t');
    if (tab != std::string::npos) { accel = label.substr(tab + 1); label = label.substr(0, tab); }
    std::string t = stripAmp(label, &ul);
    int ty = r.t + (r.h() - f->height) / 2;
    drawTextScreen(r.l + leftPad, ty, t, color, f, clip);
    if (ul >= 0 && ul < (int)t.size()) {
        int ux = r.l + leftPad + f->textWidth(t.substr(0, ul));
        int uw = f->textWidth(t.substr(ul, 1));
        fillRectScreen(Rect(ux, ty + f->ascent + 1, ux + uw, ty + f->ascent + 2).inter(clip), color);
    }
    if (!accel.empty()) {
        int aw = f->textWidth(accel);
        drawTextScreen(r.r - aw - 8, ty, accel, color, f, clip);
    }
}

void menuDrawBar(Wnd* w) {
    Menu* m = menuGet(w->hmenu);
    Rect bar = menuBarRect(w);
    fillRectScreen(bar, C_WHITE);
    fillRectScreen(Rect(bar.l, bar.b - 1, bar.r, bar.b), C_BLACK);
    if (!m) return;
    layoutBar(w, m);
    FontInst* f = sysFont();
    for (size_t i = 0; i < m->items.size(); i++) {
        auto& it = m->items[i];
        Rect r = it.rc.offset(bar.l, bar.t).inter(bar);
        bool open = g_sys.menuWnd == w->h && g_sys.menuOpen == (int)i;
        if (open) fillRectScreen(r, C_DKBLUE);
        uint8_t col = (it.flags & 1) ? C_DKGRAY : (open ? C_WHITE : C_BLACK);
        drawItemText(r, it.text, col, f, bar, 8);
    }
}

// ---------------------------------------------------------------------------
// popup window
static Menu* openPopupMenu() {
    Wnd* w = wndGet(g_sys.menuWnd);
    if (!w) return nullptr;
    Menu* bar = menuGet(w->hmenu);
    if (!bar || g_sys.menuOpen < 0 || g_sys.menuOpen >= (int)bar->items.size()) return nullptr;
    return menuGet(bar->items[g_sys.menuOpen].popup);
}

static int itemHeight(const MenuItem& it) { return (it.flags & 0x800) ? 9 : sysFont()->height + 2; }

static uint32_t popupProc(Wnd* w, uint16_t msg, uint16_t wp, uint32_t lp) {
    if (msg == WM_PAINT) {
        Menu* m = openPopupMenu();
        Rect r = w->cr;
        fillRectScreen(Rect(r.l, r.t, r.r - 2, r.b - 2), C_WHITE);
        frameRectScreen(Rect(r.l, r.t, r.r - 2, r.b - 2), C_BLACK);
        fillRectScreen(Rect(r.r - 2, r.t + 2, r.r, r.b), C_DKGRAY);
        fillRectScreen(Rect(r.l + 2, r.b - 2, r.r, r.b), C_DKGRAY);
        if (m) {
            FontInst* f = sysFont();
            int y = r.t + 1;
            for (size_t i = 0; i < m->items.size(); i++) {
                auto& it = m->items[i];
                int ih = itemHeight(it);
                Rect ir(r.l + 1, y, r.r - 3, y + ih);
                if (it.flags & 0x800) fillRectScreen(Rect(ir.l, y + 4, ir.r, y + 5), C_BLACK);
                else {
                    bool hot = g_sys.menuHot == (int)i;
                    if (hot) fillRectScreen(ir, C_DKBLUE);
                    uint8_t col = (it.flags & 1) ? C_DKGRAY : (hot ? C_WHITE : C_BLACK);
                    if (it.flags & 8) {  // checkmark
                        int cx = ir.l + 4, cy = ir.t + ih / 2;
                        for (int k = 0; k < 3; k++) fillRectScreen(Rect(cx + k, cy + k - 1, cx + k + 1, cy + k + 2), col);
                        for (int k = 0; k < 5; k++) fillRectScreen(Rect(cx + 3 + k, cy + 1 - k, cx + 4 + k, cy + 4 - k), col);
                    }
                    drawItemText(ir, it.text, col, f, ir, 18);
                }
                y += ih;
            }
        }
        w->invalid = Region();
        w->erase = false;
        return 0;
    }
    if (msg == WM_ERASEBKGND) return 1;
    return defWindowProc(w, msg, wp, lp);
}

static void closePopup() {
    if (g_popupWnd) { destroyWindow(g_popupWnd); g_popupWnd = 0; }
}

void menuEnd() {
    closePopup();
    Wnd* w = wndGet(g_sys.menuWnd);
    g_sys.menuWnd = 0;
    g_sys.menuOpen = -1;
    g_sys.menuHot = -1;
    if (w) w->ncDirty = true;
}

static void openItem(Wnd* w, int idx) {
    closePopup();
    Menu* bar = menuGet(w->hmenu);
    g_sys.menuOpen = idx;
    g_sys.menuHot = -1;
    w->ncDirty = true;
    if (!bar || idx < 0 || idx >= (int)bar->items.size()) return;
    MenuItem& it = bar->items[idx];
    if (!(it.flags & 0x10)) return;
    sendMessage(w->h, WM_INITMENUPOPUP, it.popup, (uint32_t)idx);
    Menu* pm = menuGet(it.popup);
    if (!pm) return;
    FontInst* f = sysFont();
    int width = 0, height = 2;
    for (auto& pi : pm->items) {
        std::string label = pi.text, accel;
        size_t tab = label.find('\t');
        if (tab != std::string::npos) { accel = label.substr(tab + 1); label = label.substr(0, tab); }
        int iw = f->textWidth(stripAmp(label)) + 18 + 16 + (accel.empty() ? 0 : f->textWidth(accel) + 24);
        width = std::max(width, iw);
        height += itemHeight(pi);
    }
    Rect barR = menuBarRect(w);
    int x = barR.l + it.rc.l, y = barR.b;
    width += 4;
    height += 2;
    if (x + width > Sys::W) x = Sys::W - width;
    static bool reg = false;
    if (!reg) {
        reg = true;
        auto c = std::make_unique<WndClass>();
        c->name = "#32768";
        c->builtin = false;
        c->wndProc = g_emu->makeNativeProc(10, [](Emu& e, Args& a) {
            uint16_t h = a.w(), msg = a.w(), wp = a.w();
            uint32_t lp = a.l();
            Wnd* w = wndGet(h);
            e.retl(w ? popupProc(w, msg, wp, lp) : 0);
        });
        extern std::map<int, NativeWndProc> g_nativeWndProcs;
        g_nativeWndProcs[g_emu->nativeIndex(c->wndProc)] = popupProc;
        g_sys.classes["#32768"] = std::move(c);
    }
    g_popupWnd = createWindow(0, "#32768", "", WS_POPUP | WS_VISIBLE, x, y, width, height, w->h, 0, 0, 0);
    // don't steal activation from the owner
}

bool menuMouse(int type, int x, int y) {
    if (!g_sys.menuWnd) {
        if (type != 1) return false;
        // start tracking if click is on a menu bar
        int hit;
        uint16_t h = windowFromPoint(x, y, &hit);
        Wnd* w = wndGet(h);
        if (!w || hit != 5 || !w->hmenu) return false;
        Menu* bar = menuGet(w->hmenu);
        if (!bar) return false;
        Rect br = menuBarRect(w);
        layoutBar(w, bar);
        for (size_t i = 0; i < bar->items.size(); i++) {
            if (bar->items[i].rc.offset(br.l, br.t).contains(x, y)) {
                g_sys.menuWnd = h;
                sendMessage(h, WM_INITMENU, w->hmenu, 0);
                openItem(w, (int)i);
                return true;
            }
        }
        return false;
    }
    Wnd* w = wndGet(g_sys.menuWnd);
    if (!w) { menuEnd(); return false; }
    Menu* bar = menuGet(w->hmenu);
    Rect br = menuBarRect(w);
    // over the bar?
    if (bar && br.contains(x, y)) {
        for (size_t i = 0; i < bar->items.size(); i++) {
            if (bar->items[i].rc.offset(br.l, br.t).contains(x, y)) {
                if ((int)i != g_sys.menuOpen && ((type == 0 && g_sys.menuOpen >= 0) || type == 1)) openItem(w, (int)i);
                else if (type == 1 && (int)i == g_sys.menuOpen) { menuEnd(); }
                return true;
            }
        }
        if (type == 1) menuEnd();
        return true;
    }
    Wnd* pw = wndGet(g_popupWnd);
    Menu* pm = openPopupMenu();
    if (pw && pm && pw->wr.contains(x, y)) {
        int yy = pw->cr.t + 1;
        int hot = -1;
        for (size_t i = 0; i < pm->items.size(); i++) {
            int ih = itemHeight(pm->items[i]);
            if (y >= yy && y < yy + ih && !(pm->items[i].flags & 0x800)) hot = (int)i;
            yy += ih;
        }
        if (hot != g_sys.menuHot) {
            g_sys.menuHot = hot;
            invalidate(pw, nullptr, false);
            if (hot >= 0) sendMessage(w->h, WM_MENUSELECT, pm->items[hot].id, ((uint32_t)pm->h << 16) | pm->items[hot].flags);
        }
        if (type == 2 && hot >= 0) {
            MenuItem it = pm->items[hot];
            uint16_t owner = w->h;
            menuEnd();
            if (!(it.flags & 3)) postMessage(owner, WM_COMMAND, it.id, 0);
        }
        return true;
    }
    if (type == 1) { menuEnd(); return true; }
    if (type == 0 && g_sys.menuHot >= 0 && pw) { g_sys.menuHot = -1; invalidate(pw, nullptr, false); }
    return type != 0 || true;
}

bool menuKey(uint16_t vk, bool alt) {
    if (!g_sys.menuWnd) {
        if (!vk || !alt) return false;
        // Alt+letter opens a menu
        Wnd* w = wndGet(g_sys.active);
        while (w && (w->style & 0x40000000u)) w = wndGet(w->parent);
        if (!w || !w->hmenu || !isEnabledDeep(w)) return false;
        Menu* bar = menuGet(w->hmenu);
        if (!bar) return false;
        if (vk == 0x79) {  // F10
            g_sys.menuWnd = w->h;
            sendMessage(w->h, WM_INITMENU, w->hmenu, 0);
            openItem(w, 0);
            return true;
        }
        for (size_t i = 0; i < bar->items.size(); i++) {
            int ul;
            std::string t = stripAmp(bar->items[i].text, &ul);
            if (ul >= 0 && toupper((unsigned char)t[ul]) == vk) {
                g_sys.menuWnd = w->h;
                sendMessage(w->h, WM_INITMENU, w->hmenu, 0);
                openItem(w, (int)i);
                return true;
            }
        }
        return false;
    }
    if (!vk) return true;
    Wnd* w = wndGet(g_sys.menuWnd);
    Menu* bar = w ? menuGet(w->hmenu) : nullptr;
    Menu* pm = openPopupMenu();
    if (!w || !bar) { menuEnd(); return true; }
    int n = (int)bar->items.size();
    switch (vk) {
        case 0x1b: menuEnd(); return true;
        case 0x25: openItem(w, (g_sys.menuOpen + n - 1) % n); return true;
        case 0x27: openItem(w, (g_sys.menuOpen + 1) % n); return true;
        case 0x26: case 0x28: {
            if (!pm || pm->items.empty()) return true;
            int c = (int)pm->items.size();
            int h = g_sys.menuHot;
            for (int k = 0; k < c; k++) {
                h = vk == 0x28 ? (h + 1) % c : (h - 1 + c) % c;
                if (!(pm->items[h].flags & 0x800)) break;
            }
            g_sys.menuHot = h;
            if (Wnd* pw = wndGet(g_popupWnd)) invalidate(pw, nullptr, false);
            return true;
        }
        case 0x0d: {
            if (pm && g_sys.menuHot >= 0) {
                MenuItem it = pm->items[g_sys.menuHot];
                uint16_t owner = w->h;
                menuEnd();
                if (!(it.flags & 3)) postMessage(owner, WM_COMMAND, it.id, 0);
            }
            return true;
        }
    }
    if (pm && vk >= '0' && vk <= 'Z') {
        for (size_t i = 0; i < pm->items.size(); i++) {
            int ul;
            std::string t = stripAmp(pm->items[i].text, &ul);
            if (ul >= 0 && toupper((unsigned char)t[ul]) == vk) {
                MenuItem it = pm->items[i];
                uint16_t owner = w->h;
                menuEnd();
                if (!(it.flags & 3)) postMessage(owner, WM_COMMAND, it.id, 0);
                return true;
            }
        }
    }
    return true;
}

}  // namespace w16
