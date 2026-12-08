// USER: windows, messages, painting, input, timers.
#include <algorithm>
#include <cstring>

#include "emu.h"
#include "host.h"
#include "vfs.h"
#include "win16.h"

namespace w16 {

int findResource(Emu& e, const std::string& name, const std::string& type);
std::vector<uint8_t> resourceData(Emu& e, int idx);
void invertRectDC(DC* dc, const Rect& r);
void scrollDC(DC* dc, int dx, int dy, const Rect& scroll, const Rect& clip);
uint32_t nativeControlProc(Wnd* w, uint16_t msg, uint16_t wp, uint32_t lp);
void winHelp(const std::string& file, uint16_t cmd, uint32_t data);
extern std::map<int, NativeWndProc> g_nativeWndProcs;
std::map<int, NativeWndProc> g_nativeWndProcs;

uint32_t nowMs() { return (uint32_t)(host::ticks() - g_sys.startMs); }

Wnd* wndGet(uint16_t h) {
    auto it = g_sys.wnds.find(h);
    return (it == g_sys.wnds.end() || it->second->destroyed) ? nullptr : it->second.get();
}

bool isVisible(Wnd* w) {
    while (w) {
        if (!(w->style & WS_VISIBLE)) return false;
        if (!(w->style & WS_CHILD)) return true;
        w = wndGet(w->parent);
    }
    return false;
}

bool isEnabledDeep(Wnd* w) {
    while (w) {
        if (w->style & WS_DISABLED) return false;
        if (!(w->style & WS_CHILD)) return true;
        w = wndGet(w->parent);
    }
    return true;
}

static Wnd* topLevel(Wnd* w) {
    while (w && (w->style & WS_CHILD)) w = wndGet(w->parent);
    return w;
}

// ---------------------------------------------------------------------------
// messages
uint32_t sendMessage(uint16_t hwnd, uint16_t msg, uint16_t wp, uint32_t lp) {
    Wnd* w = wndGet(hwnd);
    if (!w) return 0;
    uint32_t proc = w->wndProc;
    Emu& e = *g_emu;
    if (e.isNativeProc(proc)) {
        auto it = g_nativeWndProcs.find(e.nativeIndex(proc));
        if (it != g_nativeWndProcs.end()) return it->second(w, msg, wp, lp);
        return defWindowProc(w, msg, wp, lp);
    }
    if (g_trace && msg != WM_MOUSEMOVE && msg != WM_SETCURSOR && msg != WM_NCHITTEST)
        logf("  SendMessage %04X msg %04X wp %04X lp %08X", hwnd, msg, wp, lp);
    return e.call16(proc, {Emu::W(hwnd), Emu::W(msg), Emu::W(wp), Emu::L(lp)});
}

void postMessage(uint16_t hwnd, uint16_t msg, uint16_t wp, uint32_t lp) {
    Msg m;
    m.hwnd = hwnd;
    m.message = msg;
    m.wParam = wp;
    m.lParam = lp;
    m.time = nowMs();
    m.x = (int16_t)g_sys.mouseX;
    m.y = (int16_t)g_sys.mouseY;
    g_sys.queue.push_back(m);
}

// ---------------------------------------------------------------------------
// geometry and non-client layout
struct NcLayout {
    int border = 0, caption = 0, menu = 0, vscroll = 0, hscroll = 0;
};

static bool isDlgFrame(Wnd* w) {
    return (w->exStyle & 1) || (w->isDialog && (w->style & 0x80)) ||
           ((w->style & WS_DLGFRAME) && !(w->style & WS_BORDER));
}

static NcLayout ncLayout(Wnd* w) {
    NcLayout n;
    if (w->style & WS_THICKFRAME) n.border = 4;
    else if (isDlgFrame(w)) n.border = 4;
    else if (w->style & WS_BORDER) n.border = 1;
    if ((w->style & WS_CAPTION) == WS_CAPTION) {
        n.caption = 19;
        if (n.border == 4 && !(w->style & WS_THICKFRAME)) n.caption = 19;
    }
    if (w->hmenu && !(w->style & WS_CHILD)) n.menu = menuBarHeight(w);
    if (w->style & WS_VSCROLL) n.vscroll = 17;
    if (w->style & WS_HSCROLL) n.hscroll = 17;
    return n;
}

void recalcClient(Wnd* w) {
    NcLayout n = ncLayout(w);
    int capBorder = (n.caption && n.border == 1) ? 0 : 0;
    w->cr = Rect(w->wr.l + n.border, w->wr.t + n.border + n.caption + n.menu + capBorder, w->wr.r - n.border - n.vscroll,
                 w->wr.b - n.border - n.hscroll);
    if (w->cr.r < w->cr.l) w->cr.r = w->cr.l;
    if (w->cr.b < w->cr.t) w->cr.b = w->cr.t;
}

Rect captionRect(Wnd* w) {
    NcLayout n = ncLayout(w);
    return Rect(w->wr.l + n.border, w->wr.t + n.border, w->wr.r - n.border, w->wr.t + n.border + n.caption - 1);
}

Rect menuBarRect(Wnd* w) {
    NcLayout n = ncLayout(w);
    int top = w->wr.t + n.border + n.caption;
    return Rect(w->wr.l + n.border, top, w->wr.r - n.border, top + n.menu);
}

static Rect vscrollRect(Wnd* w) {
    NcLayout n = ncLayout(w);
    if (!n.vscroll) return Rect();
    return Rect(w->cr.r, w->cr.t, w->cr.r + n.vscroll, w->cr.b);
}

static Rect hscrollRect(Wnd* w) {
    NcLayout n = ncLayout(w);
    if (!n.hscroll) return Rect();
    return Rect(w->cr.l, w->cr.b, w->cr.r, w->cr.b + n.hscroll);
}

// ---------------------------------------------------------------------------
// painting helpers
static void draw3dBox(const Rect& r, bool pressed) {
    fillRectScreen(r, C_LTGRAY);
    frameRectScreen(r, C_BLACK);
    Rect in = r.inflate(-1);
    if (!pressed) {
        fillRectScreen(Rect(in.l, in.t, in.r - 1, in.t + 1), C_WHITE);
        fillRectScreen(Rect(in.l, in.t, in.l + 1, in.b - 1), C_WHITE);
        fillRectScreen(Rect(in.l + 1, in.b - 1, in.r, in.b), C_MEDGRAY == 247 ? C_DKGRAY : C_DKGRAY);
        fillRectScreen(Rect(in.r - 1, in.t + 1, in.r, in.b), C_DKGRAY);
    } else {
        fillRectScreen(Rect(in.l, in.t, in.r, in.t + 1), C_DKGRAY);
        fillRectScreen(Rect(in.l, in.t, in.l + 1, in.b), C_DKGRAY);
    }
}

static void drawArrow(const Rect& r, int dir, uint8_t c) {
    int cx = (r.l + r.r) / 2, cy = (r.t + r.b) / 2;
    for (int i = 0; i < 4; i++) {
        switch (dir) {
            case 0: fillRectScreen(Rect(cx - i, cy - 2 + i, cx + i + 1, cy - 1 + i), c); break;  // up
            case 1: fillRectScreen(Rect(cx - 3 + i, cy - 1 + i, cx + 4 - i, cy + i), c); break;  // down
            case 2: fillRectScreen(Rect(cx - 2 + i, cy - i, cx - 1 + i, cy + i + 1), c); break;  // left
            case 3: fillRectScreen(Rect(cx + 1 - i, cy - 3 + i, cx + 2 - i, cy + 4 - i), c); break;  // right
        }
    }
}

void drawScrollBar(const Rect& r, bool vert, const ScrollInfo& si, bool enabled) {
    if (r.empty()) return;
    fillRectScreen(r, C_LTGRAY == 7 ? 7 : 7);
    // Windows 3.1 scroll bar trough is light gray dither; use plain light gray
    frameRectScreen(r, C_BLACK);
    int sz = vert ? r.w() : r.h();
    Rect a1 = vert ? Rect(r.l, r.t, r.r, r.t + sz) : Rect(r.l, r.t, r.l + sz, r.b);
    Rect a2 = vert ? Rect(r.l, r.b - sz, r.r, r.b) : Rect(r.r - sz, r.t, r.r, r.b);
    draw3dBox(a1, false);
    draw3dBox(a2, false);
    drawArrow(a1, vert ? 0 : 2, enabled ? C_BLACK : C_DKGRAY);
    drawArrow(a2, vert ? 1 : 3, enabled ? C_BLACK : C_DKGRAY);
    int range = si.max - si.min;
    if (range > 0 && enabled) {
        int track = (vert ? r.h() : r.w()) - 2 * sz;
        int pos = sz + (int)((int64_t)(si.pos - si.min) * (track - sz) / range);
        Rect th = vert ? Rect(r.l, r.t + pos, r.r, r.t + pos + sz) : Rect(r.l + pos, r.t, r.l + pos + sz, r.b);
        draw3dBox(th, false);
    }
}

void paintNC(Wnd* w) {
    if (!isVisible(w)) return;
    w->ncDirty = false;
    NcLayout n = ncLayout(w);
    Region vis = visibleRegion(w, false).subtract(w->cr);
    if (vis.empty()) return;
    Rect clip = vis.bounds();
    (void)clip;
    // We draw to the screen directly but must respect visibility; render into a temporary copy and mask.
    std::vector<uint8_t> save = g_sys.screen;
    Rect wr = w->wr;
    bool active = topLevel(w) && topLevel(w)->h == g_sys.active;
    if (n.border == 4) {
        fillRectScreen(wr, (w->style & WS_THICKFRAME) ? C_LTGRAY : (active ? C_LTGRAY : C_LTGRAY));
        frameRectScreen(wr, C_BLACK);
        if (isDlgFrame(w) && !(w->style & WS_THICKFRAME)) {
            // dialog frame: blue (active caption colour) band in Win 3.1
            Rect b = wr.inflate(-1);
            for (int i = 0; i < 3; i++) frameRectScreen(b.inflate(-i), active ? C_DKBLUE : C_WHITE);
        }
        frameRectScreen(wr.inflate(-3), C_BLACK);
        if (w->style & WS_THICKFRAME) {
            // corner notches
            int c = n.caption ? 22 : 20;
            fillRectScreen(Rect(wr.l, wr.t + c, wr.l + 4, wr.t + c + 1), C_BLACK);
            fillRectScreen(Rect(wr.r - 4, wr.t + c, wr.r, wr.t + c + 1), C_BLACK);
            fillRectScreen(Rect(wr.l, wr.b - c - 1, wr.l + 4, wr.b - c), C_BLACK);
            fillRectScreen(Rect(wr.r - 4, wr.b - c - 1, wr.r, wr.b - c), C_BLACK);
            fillRectScreen(Rect(wr.l + c, wr.t, wr.l + c + 1, wr.t + 4), C_BLACK);
            fillRectScreen(Rect(wr.r - c - 1, wr.t, wr.r - c, wr.t + 4), C_BLACK);
            fillRectScreen(Rect(wr.l + c, wr.b - 4, wr.l + c + 1, wr.b), C_BLACK);
            fillRectScreen(Rect(wr.r - c - 1, wr.b - 4, wr.r - c, wr.b), C_BLACK);
        }
    } else if (n.border == 1) {
        frameRectScreen(wr, C_BLACK);
    }
    if (n.caption) {
        Rect cr = captionRect(w);
        fillRectScreen(cr, active ? C_DKBLUE : C_WHITE);
        fillRectScreen(Rect(cr.l, cr.b, cr.r, cr.b + 1), C_BLACK);
        int bx = 18;
        Rect textR = cr;
        if (w->style & WS_SYSMENU) {
            Rect sb(cr.l, cr.t, cr.l + bx, cr.b);
            fillRectScreen(sb, C_LTGRAY);
            fillRectScreen(Rect(sb.r, sb.t, sb.r + 1, sb.b), C_BLACK);
            Rect bar(sb.l + 3, (sb.t + sb.b) / 2 - 1, sb.r - 3, (sb.t + sb.b) / 2 + 2);
            fillRectScreen(bar.offset(1, 1), C_DKGRAY);
            fillRectScreen(bar, C_WHITE);
            frameRectScreen(bar, C_BLACK);
            textR.l = sb.r + 1;
        }
        int right = cr.r;
        if (w->style & 0x00010000u && !(w->style & WS_CHILD) && !w->isDialog) {  // maximize box
            Rect mb(right - bx, cr.t, right, cr.b);
            draw3dBox(mb, false);
            drawArrow(mb, 0, C_BLACK);
            right = mb.l;
        }
        if (w->style & 0x00020000u && !(w->style & WS_CHILD) && !w->isDialog) {  // minimize box
            Rect mb(right - bx, cr.t, right, cr.b);
            draw3dBox(mb, false);
            drawArrow(mb, 1, C_BLACK);
            right = mb.l;
        }
        textR.r = right;
        FontInst* f = sysFont();
        int tw = f->textWidth(w->text);
        int tx = textR.l + std::max(0, (textR.w() - tw) / 2);
        drawTextScreen(tx, cr.t + (cr.h() - f->height) / 2 + 1, w->text, active ? C_WHITE : C_BLACK, f, textR);
    }
    if (n.menu) menuDrawBar(w);
    if (n.vscroll) {
        bool en = w->vscroll.max > w->vscroll.min;
        drawScrollBar(vscrollRect(w), true, w->vscroll, en);
    }
    if (n.hscroll) drawScrollBar(hscrollRect(w), false, w->hscroll, w->hscroll.max > w->hscroll.min);
    if (n.vscroll && n.hscroll) fillRectScreen(Rect(w->cr.r, w->cr.b, w->cr.r + 17, w->cr.b + 17), C_LTGRAY);
    // restore pixels outside the visible non-client region
    Region keep = Region(Rect(0, 0, Sys::W, Sys::H)).subtract(vis);
    for (auto& r : keep.rects)
        for (int y = r.t; y < r.b; y++) memcpy(&g_sys.screen[y * Sys::W + r.l], &save[y * Sys::W + r.l], r.w());
}

void redrawAll() {
    fillRectScreen(Rect(0, 0, Sys::W, Sys::H), C_BLACK);
    for (auto& kv : g_sys.wnds) {
        Wnd* w = kv.second.get();
        if (w->destroyed || !isVisible(w)) continue;
        w->ncDirty = true;
        invalidate(w, nullptr, true);
    }
}

// ---------------------------------------------------------------------------
// invalidation
void invalidate(Wnd* w, const Rect* rc, bool erase) {
    if (!w) return;
    Rect cl(0, 0, w->cr.w(), w->cr.h());
    Rect r = rc ? rc->inter(cl) : cl;
    if (r.empty()) return;
    w->invalid.addRect(r);
    if (w->invalid.rects.size() > 32) w->invalid = Region(w->invalid.bounds());
    if (erase) w->erase = true;
}

static void invalidateTree(Wnd* w, const Rect& scr) {
    if (!w || !isVisible(w)) return;
    if (!scr.inter(w->wr).empty()) {
        Rect c = scr.inter(w->cr);
        if (!c.empty()) {
            Rect cc = c.offset(-w->cr.l, -w->cr.t);
            invalidate(w, &cc, true);
        }
        Region nc = Region(w->wr).subtract(w->cr);
        if (!nc.intersect(scr).empty()) w->ncDirty = true;
    }
    for (uint16_t ch : w->children) invalidateTree(wndGet(ch), scr);
}

void invalidateScreenRect(const Rect& scr) {
    Wnd* desk = wndGet(g_sys.desktop);
    if (!desk) return;
    // desktop background for uncovered areas
    Region uncovered(scr.inter(Rect(0, 0, Sys::W, Sys::H)));
    for (uint16_t h : desk->children) {
        Wnd* w = wndGet(h);
        if (w && isVisible(w)) uncovered = uncovered.subtract(w->wr);
    }
    for (auto& r : uncovered.rects) fillRectScreen(r, C_BLACK);
    for (uint16_t h : desk->children) invalidateTree(wndGet(h), scr);
}

// ---------------------------------------------------------------------------
// window creation / destruction
static WndClass* findClass(const std::string& name) {
    auto it = g_sys.classes.find(upper(name));
    return it == g_sys.classes.end() ? nullptr : it->second.get();
}

void bringToTop(Wnd* w) {
    Wnd* p = wndGet(w->parent);
    if (!p) return;
    auto& v = p->children;
    auto it = std::find(v.begin(), v.end(), w->h);
    if (it == v.begin() || it == v.end()) return;
    v.erase(it);
    // owned popups stay above their owner: insert at front
    v.insert(v.begin(), w->h);
    if (isVisible(w)) {
        invalidateTree(w, w->wr);
        w->ncDirty = true;
    }
}

static void setActive(uint16_t h) {
    if (g_sys.active == h) return;
    uint16_t old = g_sys.active;
    g_sys.active = h;
    if (Wnd* ow = wndGet(old)) {
        sendMessage(old, WM_NCACTIVATE, 0, 0);
        sendMessage(old, WM_ACTIVATE, 0, h);
        ow->ncDirty = true;
    }
    if (Wnd* nw = wndGet(h)) {
        sendMessage(h, WM_QUERYNEWPALETTE, 0, 0);
        sendMessage(h, WM_NCACTIVATE, 1, 0);
        sendMessage(h, WM_ACTIVATE, 1, old);
        nw->ncDirty = true;
    }
}

uint16_t createWindow(uint32_t exStyle, const std::string& clsName, const std::string& title, uint32_t style, int x,
                      int y, int cx, int cy, uint16_t parent, uint16_t menuOrId, uint16_t hInst, uint32_t param) {
    Emu& e = *g_emu;
    WndClass* cls = findClass(clsName);
    if (!cls) {
        logf("CreateWindow: unknown class '%s'", clsName.c_str());
        return 0;
    }
    auto wp = std::make_unique<Wnd>();
    Wnd* w = wp.get();
    w->h = g_sys.nextWnd;
    g_sys.nextWnd += 4;
    w->cls = cls;
    w->style = style;
    w->exStyle = exStyle;
    w->text = title;
    w->wndProc = cls->wndProc;
    w->hInstance = hInst;
    w->extra.assign(cls->wndExtra, 0);
    bool child = style & WS_CHILD;
    Wnd* par = wndGet(parent);
    if (child && !par) { logf("CreateWindow: child without parent"); return 0; }
    if (child) { w->parent = parent; w->id = menuOrId; }
    else {
        w->parent = g_sys.desktop;
        w->owner = parent;
        if (!(style & WS_POPUP)) w->style |= WS_CLIPSIBLINGS | WS_CAPTION;
        w->hmenu = menuOrId;
        if (!w->hmenu && !cls->menuName.empty()) {
            int ri = findResource(e, cls->menuName[0] == '#' ? cls->menuName : upper(cls->menuName), "#4");
            if (ri >= 0) w->hmenu = menuLoad(resourceData(e, ri));
        }
    }
    const int CWD = (int16_t)0x8000;
    if (!child) {
        if (x == CWD) { x = 0; y = 0; }
        if (cx == CWD) { cx = Sys::W; cy = Sys::H; }
    } else {
        if (x == CWD) x = y = 0;
        if (cx == CWD) cx = cy = 0;
    }
    int ox = child ? par->cr.l : 0, oy = child ? par->cr.t : 0;
    w->wr = Rect(ox + x, oy + y, ox + x + cx, oy + y + cy);
    recalcClient(w);
    g_sys.wnds[w->h] = std::move(wp);
    // Windows puts new child windows at the bottom of the z-order (so creation order = tab order)
    // and new top-level windows at the top.
    Wnd* pw = wndGet(w->parent);
    if (pw) {
        if (child) pw->children.push_back(w->h);
        else pw->children.insert(pw->children.begin(), w->h);
    }
    if (cls->builtin) nativeControlProc(w, 0xffff, 0, 0);  // allocate control state

    uint32_t mark = e.scratchTop;
    uint32_t sName = e.scratchAlloc((uint32_t)title.size() + 1);
    e.wstr(sName, title, title.size() + 1);
    uint32_t sCls = e.scratchAlloc((uint32_t)clsName.size() + 1);
    e.wstr(sCls, clsName, clsName.size() + 1);
    uint32_t cs = e.scratchAlloc(34);
    e.wd(cs, param);
    e.ww(cs + 4, hInst);
    e.ww(cs + 6, child ? menuOrId : w->hmenu);
    e.ww(cs + 8, parent);
    e.ww(cs + 10, (uint16_t)cy);
    e.ww(cs + 12, (uint16_t)cx);
    e.ww(cs + 14, (uint16_t)y);
    e.ww(cs + 16, (uint16_t)x);
    e.wd(cs + 18, style);
    e.wd(cs + 22, sName);
    e.wd(cs + 26, sCls);
    e.wd(cs + 30, exStyle);
    uint16_t h = w->h;
    if (!sendMessage(h, WM_NCCREATE, 0, cs)) {
        logf("WM_NCCREATE failed for %s", clsName.c_str());
    }
    uint32_t r = sendMessage(h, WM_CREATE, 0, cs);
    e.scratchRelease(mark);
    if ((int16_t)r == -1) { destroyWindow(h); return 0; }
    w = wndGet(h);
    if (!w) return 0;
    sendMessage(h, WM_SIZE, 0, ((uint32_t)w->cr.h() << 16) | (uint16_t)w->cr.w());
    sendMessage(h, WM_MOVE, 0, ((uint32_t)(uint16_t)(w->cr.t - oy) << 16) | (uint16_t)(w->cr.l - ox));
    if (child && par) sendMessage(parent, WM_PARENTNOTIFY, WM_CREATE, ((uint32_t)menuOrId << 16) | h);
    w = wndGet(h);
    if (w && (w->style & WS_VISIBLE)) {
        w->style &= ~WS_VISIBLE;
        showWindow(w, (style & WS_MAXIMIZE) ? 3 : 5);
    }
    return h;
}

void destroyWindow(uint16_t h) {
    Wnd* w = wndGet(h);
    if (!w) return;
    bool wasVisible = isVisible(w);
    Rect wr = w->wr;
    if (wasVisible && !(w->style & WS_CHILD)) w->style &= ~WS_VISIBLE;
    // destroy owned popups first
    std::vector<uint16_t> owned;
    for (auto& kv : g_sys.wnds) if (!kv.second->destroyed && kv.second->owner == h) owned.push_back(kv.first);
    for (uint16_t o : owned) destroyWindow(o);
    sendMessage(h, WM_DESTROY, 0, 0);
    w = wndGet(h);
    if (!w) return;
    std::vector<uint16_t> kids = w->children;
    for (uint16_t c : kids) destroyWindow(c);
    sendMessage(h, WM_NCDESTROY, 0, 0);
    w = wndGet(h);
    if (!w) return;
    w->destroyed = true;
    w->style &= ~WS_VISIBLE;
    if (Wnd* p = wndGet(w->parent)) {
        auto& v = p->children;
        v.erase(std::remove(v.begin(), v.end(), h), v.end());
    }
    g_sys.timers.erase(std::remove_if(g_sys.timers.begin(), g_sys.timers.end(), [h](const Timer& t) { return t.hwnd == h; }),
                       g_sys.timers.end());
    if (g_sys.focus == h) g_sys.focus = 0;
    if (g_sys.capture == h) g_sys.capture = 0;
    if (g_sys.active == h) {
        g_sys.active = 0;
        // activate owner or next top-level
        Wnd* desk = wndGet(g_sys.desktop);
        uint16_t next = w->owner;
        if (!wndGet(next) && desk) for (uint16_t c : desk->children) { Wnd* cw = wndGet(c); if (cw && isVisible(cw)) { next = c; break; } }
        if (wndGet(next)) setActive(next);
    }
    if (wasVisible) invalidateScreenRect(wr);
    // keep the object around briefly (handles may still be referenced); erase lazily
}

void showWindow(Wnd* w, int cmd) {
    bool show = cmd != 0;
    bool was = (w->style & WS_VISIBLE) != 0;
    if (cmd == 3 && !(w->style & WS_CHILD)) {  // maximize
        w->style |= WS_MAXIMIZE;
        NcLayout n = ncLayout(w);
        moveWindow(w, -n.border, -n.border, Sys::W + 2 * n.border, Sys::H + 2 * n.border, false);
    }
    if (show == was) return;
    sendMessage(w->h, WM_SHOWWINDOW, show, 0);
    if (show) {
        w->style |= WS_VISIBLE;
        if (!(w->style & WS_CHILD)) bringToTop(w);
        w->ncDirty = true;
        invalidateTree(w, w->wr);
        if (!(w->style & WS_CHILD) && cmd != 4 && cmd != 8 && !(w->style & WS_DISABLED)) setActive(w->h);
    } else {
        w->style &= ~WS_VISIBLE;
        invalidateScreenRect(w->wr);
        if (g_sys.active == w->h) {
            Wnd* desk = wndGet(g_sys.desktop);
            uint16_t next = w->owner;
            if (!wndGet(next) && desk)
                for (uint16_t c : desk->children) { Wnd* cw = wndGet(c); if (cw && isVisible(cw)) { next = c; break; } }
            g_sys.active = 0;
            if (wndGet(next)) setActive(next);
        }
        if (g_sys.focus == w->h) g_sys.focus = 0;
    }
}

static void offsetTree(Wnd* w, int dx, int dy) {
    for (uint16_t c : w->children) {
        Wnd* cw = wndGet(c);
        if (!cw) continue;
        cw->wr = cw->wr.offset(dx, dy);
        cw->cr = cw->cr.offset(dx, dy);
        offsetTree(cw, dx, dy);
    }
}

void moveWindow(Wnd* w, int x, int y, int cx, int cy, bool repaint) {
    Wnd* p = (w->style & WS_CHILD) ? wndGet(w->parent) : nullptr;
    int ox = p ? p->cr.l : 0, oy = p ? p->cr.t : 0;
    Rect old = w->wr;
    Rect nr(ox + x, oy + y, ox + x + cx, oy + y + cy);
    bool sized = nr.w() != old.w() || nr.h() != old.h();
    bool moved = nr.l != old.l || nr.t != old.t;
    if (!sized && !moved) return;
    Rect oldCr = w->cr;
    w->wr = nr;
    recalcClient(w);
    offsetTree(w, w->cr.l - oldCr.l, w->cr.t - oldCr.t);
    if (isVisible(w)) {
        invalidateScreenRect(old);
        w->ncDirty = true;
        invalidateTree(w, w->wr);
    }
    (void)repaint;
    if (moved) sendMessage(w->h, WM_MOVE, 0, ((uint32_t)(uint16_t)(w->cr.t - oy) << 16) | (uint16_t)(w->cr.l - ox));
    if (sized) sendMessage(w->h, WM_SIZE, 0, ((uint32_t)w->cr.h() << 16) | (uint16_t)w->cr.w());
}

void setFocus(uint16_t h) {
    if (g_sys.focus == h) return;
    uint16_t old = g_sys.focus;
    g_sys.focus = h;
    if (wndGet(old)) sendMessage(old, WM_KILLFOCUS, h, 0);
    if (wndGet(h) && g_sys.focus == h) sendMessage(h, WM_SETFOCUS, old, 0);
}

// ---------------------------------------------------------------------------
// hit testing
static int ncHitTest(Wnd* w, int x, int y) {
    if (!w->wr.contains(x, y)) return 0;
    if (w->cr.contains(x, y)) return 1;  // HTCLIENT
    NcLayout n = ncLayout(w);
    if (n.caption && captionRect(w).contains(x, y)) {
        if ((w->style & WS_SYSMENU) && x < captionRect(w).l + 18) return 3;  // HTSYSMENU
        return 2;                                                              // HTCAPTION
    }
    if (n.menu && menuBarRect(w).contains(x, y)) return 5;  // HTMENU
    if (n.vscroll && vscrollRect(w).contains(x, y)) return 7;
    if (n.hscroll && hscrollRect(w).contains(x, y)) return 6;
    return 18;  // HTBORDER
}

static uint16_t childFromPoint(Wnd* w, int x, int y, int* hit) {
    for (uint16_t c : w->children) {
        Wnd* cw = wndGet(c);
        if (!cw || !isVisible(cw) || !cw->wr.contains(x, y)) continue;
        if (cw->cr.contains(x, y)) {
            uint16_t deeper = childFromPoint(cw, x, y, hit);
            if (deeper) return deeper;
        }
        // static controls and group boxes are transparent to hit testing (HTTRANSPARENT)
        if (cw->cls && upper(cw->cls->name) == "STATIC") continue;
        if (cw->cls && upper(cw->cls->name) == "BUTTON" && (cw->style & 0x0f) == 7) continue;
        *hit = ncHitTest(cw, x, y);
        return c;
    }
    return 0;
}

uint16_t windowFromPoint(int x, int y, int* hit) {
    Wnd* desk = wndGet(g_sys.desktop);
    if (!desk) return 0;
    for (uint16_t h : desk->children) {
        Wnd* w = wndGet(h);
        if (!w || !isVisible(w) || !w->wr.contains(x, y)) continue;
        if (w->cr.contains(x, y)) {
            uint16_t c = childFromPoint(w, x, y, hit);
            if (c) return c;
        }
        *hit = ncHitTest(w, x, y);
        return h;
    }
    *hit = 0;
    return 0;
}

// ---------------------------------------------------------------------------
// DefWindowProc
void scrollBarClick(Wnd* w, bool vert, int x, int y);

// BeginPaint/EndPaint without drawing: erases the background if requested and validates.
void defaultPaint(Wnd* w) {
    uint16_t h = w->h;
    bool erase = w->erase;
    Region inv = w->invalid;
    w->invalid = Region();
    w->erase = false;
    if (erase && !inv.empty()) {
        uint16_t hdc = dcCreateForWindow(h, true, true);
        DC* dc = dcGet(hdc);
        dc->hasPaintRgn = true;
        dc->paintRgn = inv.offset(w->cr.l, w->cr.t);
        sendMessage(h, WM_ERASEBKGND, hdc, 0);
        dcRelease(hdc);
    }
}

uint32_t defWindowProc(Wnd* w, uint16_t msg, uint16_t wp, uint32_t lp) {
    Emu& e = *g_emu;
    switch (msg) {
        case WM_NCCREATE: return 1;
        case WM_NCPAINT: paintNC(w); return 0;
        case WM_NCACTIVATE: w->ncDirty = true; return 1;
        case WM_ERASEBKGND: {
            uint16_t br = w->cls ? w->cls->hbrBackground : 0;
            if (!br) return 0;
            DC* dc = dcGet(wp);
            if (!dc) return 0;
            fillRectDC(dc, Rect(0, 0, w->cr.w(), w->cr.h()), br);
            return 1;
        }
        case WM_PAINT: defaultPaint(w); return 0;
        case WM_CLOSE: destroyWindow(w->h); return 0;
        case WM_SETTEXT: w->text = e.str(lp); w->ncDirty = true; return 1;
        case WM_GETTEXT: e.wstr(lp, w->text, wp); return (uint32_t)std::min<size_t>(w->text.size(), wp ? wp - 1 : 0);
        case WM_GETTEXTLENGTH: return (uint32_t)w->text.size();
        case WM_SETCURSOR: {
            int hit = (int16_t)lp;
            if (hit == 1 && w->cls && w->cls->hCursor) { g_sys.cursor = w->cls->hCursor; return 1; }
            if (hit == 1 && (w->style & WS_CHILD)) {
                // let the parent decide first (Windows sends to parent before child)
                return 0;
            }
            g_sys.cursor = 0;
            return 1;
        }
        case WM_MOUSEACTIVATE: return 1;
        case WM_ACTIVATE:
            if (wp && !(w->style & WS_CHILD)) setFocus(w->h);
            return 0;
        case WM_SYSCOMMAND:
            if ((wp & 0xfff0) == 0xf060) postMessage(w->h, WM_CLOSE, 0, 0);
            return 0;
        case WM_NCLBUTTONDOWN: {
            int hit = wp;
            int x = (int16_t)lp, y = (int16_t)(lp >> 16);
            if (hit == 5) { menuMouse(1, x, y); return 0; }
            if (hit == 3) { sendMessage(w->h, WM_SYSCOMMAND, 0xf060, 0); return 0; }
            if (hit == 7) { scrollBarClick(w, true, x, y); return 0; }
            if (hit == 6) { scrollBarClick(w, false, x, y); return 0; }
            return 0;
        }
        case WM_SYSKEYDOWN:
            if (wp == 0x73) postMessage(topLevel(w)->h, WM_CLOSE, 0, 0);  // Alt+F4
            else menuKey(wp, true);
            return 0;
        case WM_KEYDOWN:
            if (wp == 0x79) menuKey(wp, true);  // F10
            return 0;
        case WM_CTLCOLOR: {
            DC* dc = dcGet(wp);
            if (dc) { dc->textColor = 0; dc->bkColor = 0xffffff; }
            return stockObject(0);
        }
        case WM_QUERYENDSESSION: return 1;
        case WM_GETFONT: return w->font;
        case WM_SETFONT: w->font = wp; return 0;
        case WM_NCHITTEST: return (uint32_t)ncHitTest(w, (int16_t)lp, (int16_t)(lp >> 16));
    }
    return 0;
}

// ---------------------------------------------------------------------------
// scroll bars on windows (WS_VSCROLL / WS_HSCROLL)
void scrollBarClick(Wnd* w, bool vert, int x, int y) {
    Rect r = vert ? vscrollRect(w) : hscrollRect(w);
    ScrollInfo& si = vert ? w->vscroll : w->hscroll;
    int sz = vert ? r.w() : r.h();
    int p = vert ? y - r.t : x - r.l;
    int len = vert ? r.h() : r.w();
    uint16_t msg = vert ? WM_VSCROLL : WM_HSCROLL;
    int range = si.max - si.min;
    int track = len - 2 * sz;
    int thumb = range > 0 ? sz + (int)((int64_t)(si.pos - si.min) * (track - sz) / range) : sz;
    int code;
    if (p < sz) code = 0;
    else if (p >= len - sz) code = 1;
    else if (p < thumb) code = 2;
    else if (p >= thumb + sz) code = 3;
    else {
        // drag thumb: track until button release
        int startP = p, startPos = si.pos;
        for (;;) {
            pumpHost(10);
            int np = vert ? g_sys.mouseY - r.t : g_sys.mouseX - r.l;
            int pos = startPos + (track - sz > 0 ? (np - startP) * range / (track - sz) : 0);
            pos = std::max(si.min, std::min(si.max, pos));
            sendMessage(w->h, msg, 5, (uint32_t)(uint16_t)pos);
            if (!(g_sys.mouseButtons & 1)) {
                sendMessage(w->h, msg, 4, (uint32_t)(uint16_t)pos);
                break;
            }
            present();
        }
        sendMessage(w->h, msg, 8, 0);
        return;
    }
    // auto-repeat while held
    uint32_t next = nowMs() + 350;
    sendMessage(w->h, msg, (uint16_t)code, 0);
    for (;;) {
        pumpHost(10);
        if (!(g_sys.mouseButtons & 1)) break;
        if (nowMs() >= next) { sendMessage(w->h, msg, (uint16_t)code, 0); next = nowMs() + 50; }
        present();
    }
    sendMessage(w->h, msg, 8, 0);
}

// ---------------------------------------------------------------------------
// input -> messages
static uint32_t g_lastClickTime = 0;
static int g_lastClickX = -100, g_lastClickY = -100;
static uint16_t g_lastClickWnd = 0;

static uint16_t keyFlags() {
    uint16_t f = 0;
    if (g_sys.mouseButtons & 1) f |= 1;
    if (g_sys.mouseButtons & 2) f |= 2;
    if (g_sys.keyState[0x10]) f |= 4;
    if (g_sys.keyState[0x11]) f |= 8;
    return f;
}

static Wnd* modalBlocker() {
    // a window is blocked if it is disabled
    return nullptr;
}

static void mouseEvent(int type, int x, int y, int button) {
    g_sys.mouseX = x;
    g_sys.mouseY = y;
    if (type == 1) g_sys.mouseButtons |= (button == 1 ? 1 : 2);
    if (type == 2) g_sys.mouseButtons &= ~(button == 1 ? 1 : 2);
    if (menuMouse(type == 0 ? 0 : (type == 1 ? 1 : 2), x, y)) return;
    int hit = 0;
    uint16_t h;
    if (g_sys.capture && wndGet(g_sys.capture)) { h = g_sys.capture; hit = 1; }
    else h = windowFromPoint(x, y, &hit);
    Wnd* w = wndGet(h);
    if (!w) return;
    (void)modalBlocker;
    if (!g_sys.capture) {
        // WM_SETCURSOR goes to the window; Windows sends it to the parent chain, we approximate
        uint16_t mm = type == 0 ? WM_MOUSEMOVE : (button == 1 ? (type == 1 ? WM_LBUTTONDOWN : WM_LBUTTONUP) : (type == 1 ? WM_RBUTTONDOWN : WM_RBUTTONUP));
        if (!isEnabledDeep(w)) {
            g_sys.cursor = 0;
            if (type == 1) {
                // clicking a disabled window activates its enabled popup (modal dialog)
                Wnd* desk = wndGet(g_sys.desktop);
                if (desk) for (uint16_t c : desk->children) { Wnd* cw = wndGet(c); if (cw && isVisible(cw) && isEnabledDeep(cw)) { bringToTop(cw); setActive(c); break; } }
            }
            return;
        }
        uint32_t handled = 0;
        Wnd* p = w;
        while (p && !handled) {
            handled = sendMessage(p->h, WM_SETCURSOR, h, ((uint32_t)mm << 16) | (uint16_t)hit);
            if (!(p->style & WS_CHILD)) break;
            Wnd* nx = wndGet(p->parent);
            if (handled || !nx) break;
            p = nx;
            if (!handled && p) { handled = 0; }
        }
        if (!handled) g_sys.cursor = w->cls ? w->cls->hCursor : 0;
        w = wndGet(h);
        if (!w) return;
    }
    if (type == 1) {
        Wnd* top = topLevel(w);
        if (top && top->h != g_sys.active && isEnabledDeep(top)) {
            bringToTop(top);
            setActive(top->h);
        }
    }
    if (hit == 1) {
        int cx = x - w->cr.l, cy = y - w->cr.t;
        uint32_t lp = ((uint32_t)(uint16_t)cy << 16) | (uint16_t)cx;
        uint16_t msg;
        if (type == 0) msg = WM_MOUSEMOVE;
        else if (type == 1) {
            msg = button == 1 ? WM_LBUTTONDOWN : WM_RBUTTONDOWN;
            uint32_t t = nowMs();
            if (button == 1 && (w->cls && (w->cls->style & 8)) && h == g_lastClickWnd && t - g_lastClickTime < 500 &&
                abs(x - g_lastClickX) < 4 && abs(y - g_lastClickY) < 4) {
                msg = WM_LBUTTONDBLCLK;
                g_lastClickTime = 0;
            } else if (button == 1) {
                g_lastClickTime = t;
                g_lastClickX = x;
                g_lastClickY = y;
                g_lastClickWnd = h;
            }
        } else msg = button == 1 ? WM_LBUTTONUP : WM_RBUTTONUP;
        // coalesce mouse moves
        if (msg == WM_MOUSEMOVE && !g_sys.queue.empty() && g_sys.queue.back().message == WM_MOUSEMOVE &&
            g_sys.queue.back().hwnd == h) {
            g_sys.queue.back().lParam = lp;
            g_sys.queue.back().wParam = keyFlags();
            return;
        }
        postMessage(h, msg, keyFlags(), lp);
    } else if (hit) {
        uint32_t lp = ((uint32_t)(uint16_t)y << 16) | (uint16_t)x;
        if (type == 1 && button == 1) postMessage(h, WM_NCLBUTTONDOWN, (uint16_t)hit, lp);
        else if (type == 0) {
            if (!g_sys.queue.empty() && g_sys.queue.back().message == WM_NCMOUSEMOVE) g_sys.queue.pop_back();
            postMessage(h, WM_NCMOUSEMOVE, (uint16_t)hit, lp);
        }
    }
}

static void keyEvent(bool down, int vk, bool alt, bool repeat) {
    if (vk <= 0 || vk > 255) return;
    g_sys.keyState[vk] = down;
    if (vk == 0x12) return;  // Alt handled as modifier
    if (menuKey(down ? vk : 0, alt) && down) return;
    uint16_t target = g_sys.focus;
    if (!wndGet(target)) target = g_sys.active;
    if (!wndGet(target)) return;
    uint16_t msg = alt ? (down ? WM_SYSKEYDOWN : WM_SYSKEYUP) : (down ? WM_KEYDOWN : WM_KEYUP);
    uint32_t lp = 1 | (alt ? (1u << 29) : 0) | (repeat ? (1u << 30) : 0) | (down ? 0 : (3u << 30));
    postMessage(target, msg, (uint16_t)vk, lp);
}

void pumpHost(int waitMs) {
    host::Event ev;
    bool any = false;
    if (waitMs > 0) host::wait(waitMs);
    while (host::poll(ev)) {
        any = true;
        switch (ev.type) {
            case host::Event::Quit: {
                Wnd* desk = wndGet(g_sys.desktop);
                uint16_t main = 0;
                if (desk) for (uint16_t c : desk->children) { Wnd* w = wndGet(c); if (w && !w->owner) { main = c; } }
                if (wndGet(main)) postMessage(main, WM_CLOSE, 0, 0);
                else g_emu->quit = true;
                break;
            }
            case host::Event::MouseMove: mouseEvent(0, ev.x, ev.y, 0); break;
            case host::Event::MouseDown: mouseEvent(1, ev.x, ev.y, ev.button); break;
            case host::Event::MouseUp: mouseEvent(2, ev.x, ev.y, ev.button); break;
            case host::Event::KeyDown: keyEvent(true, ev.vk, ev.alt, ev.repeat); break;
            case host::Event::KeyUp: keyEvent(false, ev.vk, ev.alt, false); break;
            case host::Event::Text:
                for (unsigned char c : ev.text) if (c >= 32 && c < 128) g_sys.pendingChars.push_back({0, c});
                break;
            default: break;
        }
    }
    (void)any;
    mmPoll();
}

void translateMessage(const Msg& m) {
    if (m.message != WM_KEYDOWN && m.message != WM_SYSKEYDOWN) return;
    uint16_t vk = m.wParam;
    int ch = -1;
    bool shift = g_sys.keyState[0x10];
    if (vk == 8 || vk == 9 || vk == 13 || vk == 27) ch = vk;
    else if (!g_sys.pendingChars.empty()) {
        ch = g_sys.pendingChars.front().second;
        g_sys.pendingChars.pop_front();
    } else if (vk >= 'A' && vk <= 'Z') ch = shift ? vk : vk + 32;
    else if (vk >= '0' && vk <= '9' && !shift) ch = vk;
    else if (vk == ' ') ch = ' ';
    if (g_sys.keyState[0x11] && vk >= 'A' && vk <= 'Z') ch = vk - 'A' + 1;
    if (ch < 0) return;
    Msg c = m;
    c.message = m.message == WM_SYSKEYDOWN ? WM_SYSCHAR : WM_CHAR;
    c.wParam = (uint16_t)ch;
    g_sys.queue.push_front(c);
}

uint32_t dispatchMessage(const Msg& m) {
    if (m.message == WM_TIMER && m.lParam) {
        return g_emu->call16(m.lParam, {Emu::W(m.hwnd), Emu::W(WM_TIMER), Emu::W(m.wParam), Emu::L(nowMs())});
    }
    if (m.message == WM_PAINT) {
        Wnd* w = wndGet(m.hwnd);
        if (!w) return 0;
        Region painted = w->invalid.offset(w->cr.l, w->cr.t);
        if (w->ncDirty) sendMessage(m.hwnd, WM_NCPAINT, 0, 0);
        uint32_t r = sendMessage(m.hwnd, WM_PAINT, 0, 0);
        // children that were overdrawn by the parent (no WS_CLIPCHILDREN) must repaint, like Windows does
        w = wndGet(m.hwnd);
        if (w && !(w->style & WS_CLIPCHILDREN)) {
            for (uint16_t ch : w->children) {
                Wnd* c = wndGet(ch);
                if (!c || !isVisible(c)) continue;
                if (painted.intersect(c->wr).empty()) continue;
                c->ncDirty = true;
                Region part = painted.intersect(c->cr).offset(-c->cr.l, -c->cr.t);
                for (auto& rr : part.rects) invalidate(c, &rr, true);
            }
        }
        // If the app didn't validate, do it to avoid an endless paint loop.
        w = wndGet(m.hwnd);
        if (w && !w->invalid.empty()) { w->invalid = Region(); w->erase = false; }
        return r;
    }
    return sendMessage(m.hwnd, m.message, m.wParam, m.lParam);
}

// ---------------------------------------------------------------------------
// software cursor / caret overlay and presentation
struct CursorImg {
    int w = 32, h = 32, hx = 0, hy = 0;
    std::vector<uint8_t> and_, xor_;
};
static std::map<uint16_t, CursorImg> g_cursors;  // by resource handle
uint16_t g_arrowCursor = 0;

static CursorImg arrowCursor() {
    static const char* art[] = {
        "X           ", "XX          ", "X.X         ", "X..X        ", "X...X       ", "X....X      ",
        "X.....X     ", "X......X    ", "X.......X   ", "X........X  ", "X.....XXXXX ", "X..X..X     ",
        "X.X X..X    ", "XX  X..X    ", "X    X..X   ", "     X..X   ", "      X..X  ", "      XXX   "};
    CursorImg c;
    c.and_.assign(32 * 32, 1);
    c.xor_.assign(32 * 32, 0);
    for (int y = 0; y < 18; y++)
        for (int x = 0; x < 12; x++) {
            char ch = art[y][x];
            if (ch == 'X') { c.and_[y * 32 + x] = 0; c.xor_[y * 32 + x] = 0; }
            else if (ch == '.') { c.and_[y * 32 + x] = 0; c.xor_[y * 32 + x] = 1; }
        }
    return c;
}

uint16_t loadCursorResource(uint16_t id) {
    Emu& e = *g_emu;
    int gi = findResource(e, "#" + std::to_string(id), "#12");
    if (gi < 0) return 0;
    auto grp = resourceData(e, gi);
    if (grp.size() < 6 + 14) return 0;
    uint16_t cid = grp[6 + 12] | (grp[6 + 13] << 8);
    int ci = findResource(e, "#" + std::to_string(cid), "#1");
    if (ci < 0) return 0;
    auto d = resourceData(e, ci);
    if (d.size() < 4 + 40) return 0;
    CursorImg c;
    c.hx = d[0] | (d[1] << 8);
    c.hy = d[2] | (d[3] << 8);
    const uint8_t* bh = &d[4];
    int bw = bh[4] | (bh[5] << 8);
    int bhh = (bh[8] | (bh[9] << 8)) / 2;
    int ncol = 2;
    const uint8_t* xorBits = bh + 40 + ncol * 4;
    int stride = ((bw + 31) / 32) * 4;
    const uint8_t* andBits = xorBits + stride * bhh;
    if (andBits + stride * bhh > d.data() + d.size()) return 0;
    c.w = bw;
    c.h = bhh;
    c.and_.assign(bw * bhh, 1);
    c.xor_.assign(bw * bhh, 0);
    for (int y = 0; y < bhh; y++)
        for (int x = 0; x < bw; x++) {
            int sy = bhh - 1 - y;
            c.xor_[y * bw + x] = (xorBits[sy * stride + x / 8] >> (7 - (x & 7))) & 1;
            c.and_[y * bw + x] = (andBits[sy * stride + x / 8] >> (7 - (x & 7))) & 1;
        }
    uint16_t h = (uint16_t)(0x4000 + id);
    g_cursors[h] = c;
    return h;
}

static uint64_t g_lastPresent = 0;

// The application's main window: the first visible top-level window that has a menu bar.
Wnd* mainAppWindow() {
    Wnd* desk = wndGet(g_sys.desktop);
    if (!desk) return nullptr;
    for (uint16_t c : desk->children) {
        Wnd* w = wndGet(c);
        if (w && isVisible(w) && w->hmenu && !(w->style & WS_CHILD)) return w;
    }
    return nullptr;
}

// Renders the screen plus caret and cursor overlays into an RGBA buffer.
void composeFrame(std::vector<uint32_t>& rgba) {
    rgba.resize(Sys::W * Sys::H);
    uint32_t pal[256];
    for (int i = 0; i < 256; i++) pal[i] = 0xff000000u | (g_sys.syspal[i][0] << 16) | (g_sys.syspal[i][1] << 8) | g_sys.syspal[i][2];
    for (int i = 0; i < Sys::W * Sys::H; i++) rgba[i] = pal[g_sys.screen[i]];
    // caret
    if (g_sys.caretWnd && g_sys.caretHide <= 0 && ((nowMs() / 530) & 1) == 0) {
        Wnd* w = wndGet(g_sys.caretWnd);
        if (w && isVisible(w)) {
            Rect r = Rect(g_sys.caretX, g_sys.caretY, g_sys.caretX + std::max(1, g_sys.caretW), g_sys.caretY + g_sys.caretH)
                         .offset(w->cr.l, w->cr.t)
                         .inter(w->cr);
            for (int y = r.t; y < r.b; y++)
                for (int x = r.l; x < r.r; x++) rgba[y * Sys::W + x] ^= 0x00ffffff;
        }
    }
    // cursor
    if (g_sys.cursorShow >= 0) {
        CursorImg ci;
        auto it = g_cursors.find(g_sys.cursor);
        if (it != g_cursors.end()) ci = it->second;
        else { static CursorImg arrow = arrowCursor(); ci = arrow; }
        int ox = g_sys.mouseX - ci.hx, oy = g_sys.mouseY - ci.hy;
        for (int y = 0; y < ci.h; y++)
            for (int x = 0; x < ci.w; x++) {
                int px = ox + x, py = oy + y;
                if (px < 0 || py < 0 || px >= Sys::W || py >= Sys::H) continue;
                uint32_t& d = rgba[py * Sys::W + px];
                bool a = ci.and_[y * ci.w + x], xr = ci.xor_[y * ci.w + x];
                if (!a) d = xr ? 0xffffffffu : 0xff000000u;
                else if (xr) d ^= 0x00ffffff;
            }
    }
}

void present() {
    uint64_t t = host::ticks();
    if (t - g_lastPresent < 15 && !host::isHeadless()) return;
    g_lastPresent = t;
    if (host::isHeadless()) return;
    static std::vector<uint32_t> rgba;
    composeFrame(rgba);
    // Show only the game's main window (menu bar and client area); before it exists, the whole screen.
    Rect crop(0, 0, Sys::W, Sys::H);
    if (Wnd* mw = mainAppWindow()) {
        static std::string lastTitle;
        if (mw->text != lastTitle) { lastTitle = mw->text; host::setTitle(mw->text); }
        Rect mb = menuBarRect(mw);
        crop = Rect(mw->wr.l, mb.t, mw->wr.r, mw->wr.b).inter(Rect(0, 0, Sys::W, Sys::H));
        // grow to include any popup (dialog, menu) that sticks out
        Wnd* desk = wndGet(g_sys.desktop);
        if (desk) for (uint16_t c : desk->children) { Wnd* w = wndGet(c); if (w && w != mw && isVisible(w)) crop = crop.unite(w->wr.inter(Rect(0, 0, Sys::W, Sys::H))); }
    }
    host::present(rgba.data(), Sys::W, Sys::H, crop.l, crop.t, crop.w(), crop.h());
}

// ---------------------------------------------------------------------------
// message retrieval
static Wnd* findPaintWindow(Wnd* w) {
    if (!w || !isVisible(w)) return nullptr;
    if (!w->invalid.empty()) return w;
    for (uint16_t c : w->children) {
        Wnd* r = findPaintWindow(wndGet(c));
        if (r) return r;
    }
    return nullptr;
}

static void ncPaintTree(Wnd* w) {
    if (!w || !isVisible(w)) return;
    if (w->ncDirty) sendMessage(w->h, WM_NCPAINT, 0, 0);
    w = wndGet(w->h);
    if (!w) return;
    for (int i = (int)w->children.size() - 1; i >= 0; i--) ncPaintTree(wndGet(w->children[i]));
}

static uint16_t g_minMsg = 0, g_maxMsg = 0;
static bool inRange(uint16_t msg) { return (!g_minMsg && !g_maxMsg) || (msg >= g_minMsg && msg <= g_maxMsg); }
static bool matchFilter(const Msg& m, uint16_t filter) {
    if (!inRange(m.message)) return false;
    if (!filter) return true;
    return m.hwnd == filter;
}

bool getMessage(Msg& m, bool remove, bool wait, uint16_t filter, uint16_t minMsg, uint16_t maxMsg) {
    g_minMsg = minMsg;
    g_maxMsg = maxMsg;
    for (;;) {
        if (g_emu->quit && inRange(WM_QUIT)) { m = Msg(); m.message = WM_QUIT; return true; }
        if (g_emu->quit && !wait) return false;
        pumpHost(0);
        for (auto it = g_sys.queue.begin(); it != g_sys.queue.end(); ++it) {
            if (!matchFilter(*it, filter)) continue;
            m = *it;
            if (remove) g_sys.queue.erase(it);
            return true;
        }
        if (g_sys.quitPosted && !filter && inRange(WM_QUIT)) {
            m = Msg();
            m.message = WM_QUIT;
            m.wParam = (uint16_t)g_sys.quitCode;
            if (remove) g_sys.quitPosted = false;
            return true;
        }
        // non-client painting happens immediately
        Wnd* desk = wndGet(g_sys.desktop);
        if (desk) for (int i = (int)desk->children.size() - 1; i >= 0; i--) ncPaintTree(wndGet(desk->children[i]));
        // paint (back to front so that popups end on top)
        if (desk && inRange(WM_PAINT)) {
            Wnd* pw = nullptr;
            for (int i = (int)desk->children.size() - 1; i >= 0 && !pw; i--) {
                Wnd* tw = findPaintWindow(wndGet(desk->children[i]));
                if (tw && (!filter || tw->h == filter)) pw = tw;
            }
            if (pw) {
                m = Msg();
                m.hwnd = pw->h;
                m.message = WM_PAINT;
                m.time = nowMs();
                return true;
            }
        }
        // timers
        uint64_t now = nowMs();
        Timer* due = nullptr;
        if (inRange(WM_TIMER)) for (auto& t : g_sys.timers)
            if (t.next <= now && (!filter || t.hwnd == filter) && (!due || t.next < due->next)) due = &t;
        if (due) {
            m = Msg();
            m.hwnd = due->hwnd;
            m.message = WM_TIMER;
            m.wParam = due->id;
            m.lParam = due->proc;
            m.time = (uint32_t)now;
            if (remove) due->next = now + std::max<uint32_t>(due->interval, 1);
            return true;
        }
        present();
        if (!wait) {
            if (g_emu->idleHook) g_emu->idleHook();
            return false;
        }
        // sleep until the next timer or input
        uint64_t next = now + 16;
        for (auto& t : g_sys.timers) next = std::min<uint64_t>(next, t.next);
        int ms = (int)std::max<int64_t>(1, (int64_t)next - (int64_t)nowMs());
        if (host::isHeadless()) { if (g_emu->idleHook) g_emu->idleHook(); }
        pumpHost(std::min(ms, 16));
        if (!g_emu->cpu->fault.empty()) { m = Msg(); m.message = WM_QUIT; return true; }
    }
}

// ---------------------------------------------------------------------------
// menu / accelerator helpers
struct Accel { uint8_t flags; uint16_t key, id; };
static std::map<uint16_t, std::vector<Accel>> g_accels;

// ---------------------------------------------------------------------------
// API registration
static Rect readRect(Emu& e, uint32_t p) {
    return Rect((int16_t)e.rw(p), (int16_t)e.rw(p + 2), (int16_t)e.rw(p + 4), (int16_t)e.rw(p + 6));
}
static void writeRect(Emu& e, uint32_t p, const Rect& r) {
    e.ww(p, (uint16_t)r.l); e.ww(p + 2, (uint16_t)r.t); e.ww(p + 4, (uint16_t)r.r); e.ww(p + 6, (uint16_t)r.b);
}

static void writeMsg(Emu& e, uint32_t p, const Msg& m) {
    e.ww(p, m.hwnd);
    e.ww(p + 2, m.message);
    e.ww(p + 4, m.wParam);
    e.wd(p + 6, m.lParam);
    e.wd(p + 10, m.time);
    e.ww(p + 14, (uint16_t)m.x);
    e.ww(p + 16, (uint16_t)m.y);
}
static Msg readMsg(Emu& e, uint32_t p) {
    Msg m;
    m.hwnd = e.rw(p);
    m.message = e.rw(p + 2);
    m.wParam = e.rw(p + 4);
    m.lParam = e.rd(p + 6);
    m.time = e.rd(p + 10);
    m.x = (int16_t)e.rw(p + 14);
    m.y = (int16_t)e.rw(p + 16);
    return m;
}

static std::string strOrAtom(Emu& e, uint32_t p) {
    if ((p >> 16) == 0) return "#" + std::to_string(p & 0xffff);
    return e.str(p);
}

void registerUser(Emu& e) {
    auto U = [&](int ord, const char* name, int ab, std::function<void(Emu&, Args&)> fn) { e.registerApi("USER", ord, name, ab, fn); };

    U(1, "MessageBox", 12, [](Emu& e, Args& a) {
        uint16_t h = a.w();
        std::string text = e.str(a.l()), cap = e.str(a.l());
        uint16_t type = a.w();
        e.retw((uint16_t)messageBox(h, text, cap, type));
    });
    U(5, "InitApp", 2, [](Emu& e, Args& a) { a.w(); e.retw(1); });
    U(6, "PostQuitMessage", 2, [](Emu& e, Args& a) { g_sys.quitPosted = true; g_sys.quitCode = a.sw(); e.retw(0); });
    U(10, "SetTimer", 10, [](Emu& e, Args& a) {
        uint16_t h = a.w(), id = a.w(), ms = a.w();
        uint32_t proc = a.l();
        if (!h) {
            id = 1;
            for (auto& t : g_sys.timers) if (!t.hwnd && t.id >= id) id = (uint16_t)(t.id + 1);
        }
        for (auto& t : g_sys.timers)
            if (t.hwnd == h && t.id == id) { t.interval = ms; t.proc = proc; t.next = nowMs() + ms; e.retw(id ? id : 1); return; }
        g_sys.timers.push_back({h, id, ms, proc, nowMs() + ms});
        e.retw(id ? id : 1);
    });
    U(12, "KillTimer", 4, [](Emu& e, Args& a) {
        uint16_t h = a.w(), id = a.w();
        size_t n = g_sys.timers.size();
        g_sys.timers.erase(std::remove_if(g_sys.timers.begin(), g_sys.timers.end(), [&](const Timer& t) { return t.hwnd == h && t.id == id; }),
                           g_sys.timers.end());
        e.retw(n != g_sys.timers.size());
    });
    U(13, "GetTickCount", 0, [](Emu& e, Args&) { e.retl(nowMs()); });
    U(15, "GetCurrentTime", 0, [](Emu& e, Args&) { e.retl(nowMs()); });
    U(17, "GetCursorPos", 4, [](Emu& e, Args& a) {
        uint32_t p = a.l();
        e.ww(p, (uint16_t)g_sys.mouseX);
        e.ww(p + 2, (uint16_t)g_sys.mouseY);
        e.retw(1);
    });
    U(22, "SetFocus", 2, [](Emu& e, Args& a) { uint16_t h = a.w(); uint16_t old = g_sys.focus; setFocus(h); e.retw(old); });
    U(28, "ClientToScreen", 6, [](Emu& e, Args& a) {
        Wnd* w = wndGet(a.w());
        uint32_t p = a.l();
        if (w) { e.ww(p, (uint16_t)((int16_t)e.rw(p) + w->cr.l)); e.ww(p + 2, (uint16_t)((int16_t)e.rw(p + 2) + w->cr.t)); }
        e.retw(0);
    });
    U(32, "GetWindowRect", 6, [](Emu& e, Args& a) {
        Wnd* w = wndGet(a.w());
        uint32_t p = a.l();
        if (w) writeRect(e, p, w->wr);
        e.retw(0);
    });
    U(33, "GetClientRect", 6, [](Emu& e, Args& a) {
        Wnd* w = wndGet(a.w());
        uint32_t p = a.l();
        if (w) writeRect(e, p, Rect(0, 0, w->cr.w(), w->cr.h()));
        e.retw(0);
    });
    U(35, "IsWindowEnabled", 2, [](Emu& e, Args& a) { Wnd* w = wndGet(a.w()); e.retw(w && !(w->style & WS_DISABLED)); });
    U(37, "SetWindowText", 6, [](Emu& e, Args& a) {
        uint16_t h = a.w();
        uint32_t s = a.l();
        sendMessage(h, WM_SETTEXT, 0, s);
        if (Wnd* w = wndGet(h)) { w->ncDirty = true; if (w->style & WS_CHILD) invalidate(w, nullptr, true); }
        e.retw(0);
    });
    U(39, "BeginPaint", 6, [](Emu& e, Args& a) {
        uint16_t h = a.w();
        uint32_t ps = a.l();
        Wnd* w = wndGet(h);
        if (!w) { e.retw(0); return; }
        uint16_t hdc = dcCreateForWindow(h, true, true);
        DC* dc = dcGet(hdc);
        Region inv = w->invalid;
        if (inv.empty()) inv = Region();
        dc->hasPaintRgn = true;
        dc->paintRgn = inv.offset(w->cr.l, w->cr.t);
        bool erase = w->erase;
        w->invalid = Region();
        w->erase = false;
        g_sys.caretHide++;
        if (erase) erase = !sendMessage(h, WM_ERASEBKGND, hdc, 0);
        Rect b = inv.bounds();
        e.ww(ps, hdc);
        e.ww(ps + 2, erase);
        writeRect(e, ps + 4, b);
        e.retw(hdc);
    });
    U(40, "EndPaint", 6, [](Emu& e, Args& a) {
        a.w();
        uint32_t ps = a.l();
        dcRelease(e.rw(ps));
        if (g_sys.caretHide > 0) g_sys.caretHide--;
        e.retw(1);
    });
    U(41, "CreateWindow", 30, [](Emu& e, Args& a) {
        uint32_t cls = a.l(), name = a.l(), style = a.l();
        int x = a.sw(), y = a.sw(), cx = a.sw(), cy = a.sw();
        uint16_t parent = a.w(), menu = a.w(), inst = a.w();
        uint32_t param = a.l();
        std::string cn = strOrAtom(e, cls);
        std::string title = name ? e.str(name) : "";
        uint16_t h = createWindow(0, cn, title, style, x, y, cx, cy, parent, menu, inst, param);
        if (g_trace) logf("CreateWindow(%s,'%s',%08X,%d,%d,%d,%d,parent %04X,id %04X) -> %04X", cn.c_str(), title.c_str(), style, x, y, cx, cy, parent, menu, h);
        e.retw(h);
    });
    U(42, "ShowWindow", 4, [](Emu& e, Args& a) {
        Wnd* w = wndGet(a.w());
        int cmd = a.sw();
        if (!w) { e.retw(0); return; }
        bool was = (w->style & WS_VISIBLE) != 0;
        showWindow(w, cmd);
        e.retw(was);
    });
    U(46, "GetParent", 2, [](Emu& e, Args& a) {
        Wnd* w = wndGet(a.w());
        e.retw(w ? ((w->style & WS_CHILD) ? w->parent : w->owner) : 0);
    });
    U(53, "DestroyWindow", 2, [](Emu& e, Args& a) { destroyWindow(a.w()); e.retw(1); });
    U(54, "EnumWindows", 8, [](Emu& e, Args& a) {
        uint32_t proc = a.l(), lp = a.l();
        Wnd* desk = wndGet(g_sys.desktop);
        std::vector<uint16_t> list = desk ? desk->children : std::vector<uint16_t>();
        for (uint16_t h : list) {
            if (!wndGet(h)) continue;
            if (!(e.call16(proc, {Emu::W(h), Emu::L(lp)}) & 0xffff)) break;
        }
        e.retw(1);
    });
    U(56, "MoveWindow", 12, [](Emu& e, Args& a) {
        Wnd* w = wndGet(a.w());
        int x = a.sw(), y = a.sw(), cx = a.sw(), cy = a.sw();
        bool rp = a.w();
        if (w) moveWindow(w, x, y, cx, cy, rp);
        e.retw(1);
    });
    U(57, "RegisterClass", 4, [](Emu& e, Args& a) {
        uint32_t p = a.l();
        auto c = std::make_unique<WndClass>();
        c->style = e.rw(p);
        c->wndProc = e.rd(p + 2);
        c->clsExtra = (int16_t)e.rw(p + 6);
        c->wndExtra = (int16_t)e.rw(p + 8);
        c->hInstance = e.rw(p + 10);
        c->hIcon = e.rw(p + 12);
        c->hCursor = e.rw(p + 14);
        c->hbrBackground = e.rw(p + 16);
        c->menuName = strOrAtom(e, e.rd(p + 18));
        c->name = strOrAtom(e, e.rd(p + 22));
        c->extra.assign(std::max(0, c->clsExtra), 0);
        std::string key = upper(c->name);
        if (g_trace) logf("RegisterClass %s proc %08X", c->name.c_str(), c->wndProc);
        g_sys.classes[key] = std::move(c);
        e.retw(0xc000 + (uint16_t)g_sys.classes.size());
    });
    U(403, "UnregisterClass", 6, [](Emu& e, Args& a) {
        std::string n = upper(strOrAtom(e, a.l()));
        a.w();
        auto it = g_sys.classes.find(n);
        if (it != g_sys.classes.end() && !it->second->builtin) {
            bool used = false;
            for (auto& kv : g_sys.wnds) if (kv.second->cls == it->second.get()) used = true;
            if (!used) g_sys.classes.erase(it);
        }
        e.retw(1);
    });
    U(404, "GetClassInfo", 10, [](Emu& e, Args& a) {
        a.w();
        std::string n = strOrAtom(e, a.l());
        uint32_t p = a.l();
        WndClass* c = findClass(n);
        if (!c) { e.retw(0); return; }
        e.ww(p, c->style);
        e.wd(p + 2, c->wndProc);
        e.ww(p + 6, (uint16_t)c->clsExtra);
        e.ww(p + 8, (uint16_t)c->wndExtra);
        e.ww(p + 10, c->hInstance);
        e.ww(p + 12, c->hIcon);
        e.ww(p + 14, c->hCursor);
        e.ww(p + 16, c->hbrBackground);
        e.retw(1);
    });
    U(59, "SetActiveWindow", 2, [](Emu& e, Args& a) { uint16_t h = a.w(); uint16_t old = g_sys.active; if (wndGet(h)) setActive(h); e.retw(old); });
    U(61, "ScrollWindow", 14, [](Emu& e, Args& a) {
        Wnd* w = wndGet(a.w());
        int dx = a.sw(), dy = a.sw();
        uint32_t prc = a.l(), pclip = a.l();
        if (!w) { e.retw(0); return; }
        Rect cl(0, 0, w->cr.w(), w->cr.h());
        Rect sr = prc ? readRect(e, prc) : cl;
        Rect clip = pclip ? readRect(e, pclip) : cl;
        uint16_t hdc = dcCreateForWindow(w->h, true, false);
        scrollDC(dcGet(hdc), dx, dy, sr, clip);
        dcRelease(hdc);
        // invalidate exposed area
        Region exposed = Region(sr.inter(clip)).subtract(sr.offset(dx, dy));
        for (auto& r : exposed.rects) invalidate(w, &r, true);
        e.retw(0);
    });
    U(62, "SetScrollPos", 8, [](Emu& e, Args& a) {
        Wnd* w = wndGet(a.w());
        int bar = a.w();
        int pos = a.sw();
        bool redraw = a.w();
        if (!w) { e.retw(0); return; }
        if (w->ctl) { e.retw((uint16_t)sendMessage(w->h, 0x7fe0, (uint16_t)bar, (uint32_t)(uint16_t)pos)); return; }
        ScrollInfo& si = bar == 1 ? w->vscroll : w->hscroll;
        int old = si.pos;
        si.pos = std::max(si.min, std::min(si.max, pos));
        if (redraw) w->ncDirty = true;
        e.retw((uint16_t)old);
    });
    U(64, "SetScrollRange", 10, [](Emu& e, Args& a) {
        Wnd* w = wndGet(a.w());
        int bar = a.w();
        int mn = a.sw(), mx = a.sw();
        bool redraw = a.w();
        if (!w) { e.retw(0); return; }
        ScrollInfo& si = bar == 1 ? w->vscroll : w->hscroll;
        si.min = mn;
        si.max = mx;
        si.pos = std::max(si.min, std::min(si.max, si.pos));
        if (redraw) w->ncDirty = true;
        e.retw(1);
    });
    U(66, "GetDC", 2, [](Emu& e, Args& a) { uint16_t h = a.w(); e.retw(dcCreateForWindow(h, true, false)); });
    U(68, "ReleaseDC", 4, [](Emu& e, Args& a) { a.w(); dcRelease(a.w()); e.retw(1); });
    U(69, "SetCursor", 2, [](Emu& e, Args& a) { uint16_t old = g_sys.cursor; g_sys.cursor = a.w(); e.retw(old); });
    U(75, "IsRectEmpty", 4, [](Emu& e, Args& a) { e.retw(readRect(e, a.l()).empty()); });
    U(81, "FillRect", 8, [](Emu& e, Args& a) {
        DC* dc = dcGet(a.w());
        Rect r = readRect(e, a.l());
        uint16_t br = a.w();
        if (dc) fillRectDC(dc, r, br);
        e.retw(1);
    });
    U(82, "InvertRect", 6, [](Emu& e, Args& a) {
        DC* dc = dcGet(a.w());
        Rect r = readRect(e, a.l());
        if (dc) invertRectDC(dc, r);
        e.retw(0);
    });
    U(85, "DrawText", 14, [](Emu& e, Args& a) {
        DC* dc = dcGet(a.w());
        uint32_t sp = a.l();
        int n = a.sw();
        uint32_t prc = a.l();
        uint16_t fmt = a.w();
        if (!dc) { e.retw(0); return; }
        std::string s = n < 0 ? e.str(sp) : std::string();
        if (n >= 0) for (int i = 0; i < n; i++) s.push_back((char)e.rb(sp + i));
        Rect rc = readRect(e, prc);
        int h = drawTextDC(dc, s, rc, fmt);
        if (fmt & 0x400) {
            FontInst* f = dcFont(dc);
            int maxw = 0;
            if (fmt & 0x10) maxw = rc.w();
            else {
                std::string cur;
                for (char c : s) { if (c == '\n' || c == '\r') { maxw = std::max(maxw, f->textWidth(cur)); cur.clear(); } else cur.push_back(c); }
                maxw = std::max(maxw, f->textWidth(cur));
            }
            rc.r = rc.l + maxw;
            rc.b = rc.t + h;
            writeRect(e, prc, rc);
        }
        e.retw((uint16_t)h);
    });
    U(104, "MessageBeep", 2, [](Emu& e, Args& a) { a.w(); e.retw(1); });
    U(107, "DefWindowProc", 10, [](Emu& e, Args& a) {
        uint16_t h = a.w(), msg = a.w(), wp = a.w();
        uint32_t lp = a.l();
        Wnd* w = wndGet(h);
        e.retl(w ? defWindowProc(w, msg, wp, lp) : 0);
    });
    U(108, "GetMessage", 10, [](Emu& e, Args& a) {
        uint32_t p = a.l();
        uint16_t h = a.w();
        uint16_t mn = a.w(), mx = a.w();
        Msg m;
        getMessage(m, true, true, h, mn, mx);
        writeMsg(e, p, m);
        e.retw(m.message != WM_QUIT);
    });
    U(109, "PeekMessage", 12, [](Emu& e, Args& a) {
        uint32_t p = a.l();
        uint16_t h = a.w();
        uint16_t mn = a.w(), mx = a.w();
        uint16_t flags = a.w();
        Msg m;
        bool got = getMessage(m, flags & 1, false, h, mn, mx);
        if (got) writeMsg(e, p, m);
        e.retw(got);
    });
    U(111, "SendMessage", 10, [](Emu& e, Args& a) {
        uint16_t h = a.w(), msg = a.w(), wp = a.w();
        uint32_t lp = a.l();
        e.retl(sendMessage(h, msg, wp, lp));
    });
    U(113, "TranslateMessage", 4, [](Emu& e, Args& a) { Msg m = readMsg(e, a.l()); translateMessage(m); e.retw(1); });
    U(114, "DispatchMessage", 4, [](Emu& e, Args& a) { Msg m = readMsg(e, a.l()); e.retl(dispatchMessage(m)); });
    U(124, "UpdateWindow", 2, [](Emu& e, Args& a) {
        uint16_t h = a.w();
        Wnd* w = wndGet(h);
        if (w && isVisible(w)) {
            if (w->ncDirty) sendMessage(h, WM_NCPAINT, 0, 0);
            w = wndGet(h);
            if (w && !w->invalid.empty()) sendMessage(h, WM_PAINT, 0, 0);
            w = wndGet(h);
            if (w && !w->invalid.empty()) { w->invalid = Region(); w->erase = false; }
            // update children too
            w = wndGet(h);
            if (w) {
                std::vector<uint16_t> kids = w->children;
                for (int i = (int)kids.size() - 1; i >= 0; i--) {
                    Wnd* c = wndGet(kids[i]);
                    if (c && isVisible(c) && !c->invalid.empty()) {
                        if (c->ncDirty) sendMessage(c->h, WM_NCPAINT, 0, 0);
                        sendMessage(c->h, WM_PAINT, 0, 0);
                        c = wndGet(kids[i]);
                        if (c) { c->invalid = Region(); c->erase = false; }
                    }
                }
            }
        }
        e.retw(1);
    });
    U(125, "InvalidateRect", 8, [](Emu& e, Args& a) {
        uint16_t h = a.w();
        uint32_t prc = a.l();
        bool erase = a.w();
        Wnd* w = wndGet(h);
        if (!h) { redrawAll(); e.retw(1); return; }
        if (!w) { e.retw(0); return; }
        Rect r;
        if (prc) r = readRect(e, prc);
        invalidate(w, prc ? &r : nullptr, erase);
        // children overlapping get invalidated too (no WS_CLIPCHILDREN semantics needed for paint order)
        Rect scr = prc ? r.offset(w->cr.l, w->cr.t) : w->cr;
        for (uint16_t c : w->children) invalidateTree(wndGet(c), scr);
        e.retw(1);
    });
    U(130, "SetClassWord", 6, [](Emu& e, Args& a) {
        Wnd* w = wndGet(a.w());
        int idx = a.sw();
        uint16_t v = a.w();
        if (!w || !w->cls) { e.retw(0); return; }
        WndClass* c = w->cls;
        uint16_t old = 0;
        switch (idx) {
            case -10: old = c->hbrBackground; c->hbrBackground = v; break;
            case -12: old = c->hCursor; c->hCursor = v; break;
            case -14: old = c->hIcon; c->hIcon = v; break;
            case -26: old = c->style; c->style = v; break;
            default:
                if (idx >= 0 && idx + 2 <= (int)c->extra.size()) { old = c->extra[idx] | (c->extra[idx + 1] << 8); c->extra[idx] = (uint8_t)v; c->extra[idx + 1] = (uint8_t)(v >> 8); }
        }
        e.retw(old);
    });
    U(133, "GetWindowWord", 4, [](Emu& e, Args& a) {
        Wnd* w = wndGet(a.w());
        int idx = a.sw();
        if (!w) { e.retw(0); return; }
        if (idx >= 0 && idx + 2 <= (int)w->extra.size()) { e.retw((uint16_t)(w->extra[idx] | (w->extra[idx + 1] << 8))); return; }
        switch (idx) {
            case -6: e.retw(w->hInstance); return;
            case -8: e.retw((w->style & WS_CHILD) ? w->parent : w->owner); return;
            case -12: e.retw(w->id); return;
        }
        e.retw(0);
    });
    U(135, "GetWindowLong", 4, [](Emu& e, Args& a) {
        Wnd* w = wndGet(a.w());
        int idx = a.sw();
        if (!w) { e.retl(0); return; }
        if (idx >= 0 && idx + 4 <= (int)w->extra.size()) {
            e.retl(w->extra[idx] | (w->extra[idx + 1] << 8) | (w->extra[idx + 2] << 16) | ((uint32_t)w->extra[idx + 3] << 24));
            return;
        }
        switch (idx) {
            case -4: e.retl(w->wndProc); return;
            case -16: e.retl(w->style); return;
            case -20: e.retl(w->exStyle); return;
        }
        e.retl(0);
    });
    U(136, "SetWindowLong", 8, [](Emu& e, Args& a) {
        Wnd* w = wndGet(a.w());
        int idx = a.sw();
        uint32_t v = a.l();
        if (!w) { e.retl(0); return; }
        uint32_t old = 0;
        if (idx >= 0 && idx + 4 <= (int)w->extra.size()) {
            old = w->extra[idx] | (w->extra[idx + 1] << 8) | (w->extra[idx + 2] << 16) | ((uint32_t)w->extra[idx + 3] << 24);
            for (int i = 0; i < 4; i++) w->extra[idx + i] = (uint8_t)(v >> (8 * i));
        } else if (idx == -4) { old = w->wndProc; w->wndProc = v; }
        else if (idx == -16) { old = w->style; w->style = v; w->ncDirty = true; recalcClient(w); }
        else if (idx == -20) { old = w->exStyle; w->exStyle = v; }
        e.retl(old);
    });
    U(154, "CheckMenuItem", 6, [](Emu& e, Args& a) {
        Menu* m = menuGet(a.w());
        uint16_t id = a.w(), flags = a.w();
        uint16_t old = 0xffff;
        if (m) {
            auto apply = [&](MenuItem& it) { old = it.flags & 8; it.flags = (uint16_t)((it.flags & ~8) | (flags & 8)); };
            if (flags & 0x400) { if (id < m->items.size()) apply(m->items[id]); }
            else {
                std::function<bool(Menu*)> find = [&](Menu* mm) -> bool {
                    for (auto& it : mm->items) {
                        if (!(it.flags & 0x10) && it.id == id) { apply(it); return true; }
                        if ((it.flags & 0x10) && menuGet(it.popup) && find(menuGet(it.popup))) return true;
                    }
                    return false;
                };
                find(m);
            }
        }
        e.retw(old);
    });
    U(155, "EnableMenuItem", 6, [](Emu& e, Args& a) {
        Menu* m = menuGet(a.w());
        uint16_t id = a.w(), flags = a.w();
        uint16_t old = 0xffff;
        if (m) {
            auto apply = [&](MenuItem& it) { old = it.flags & 3; it.flags = (uint16_t)((it.flags & ~3) | (flags & 3)); };
            if (flags & 0x400) { if (id < m->items.size()) apply(m->items[id]); }
            else {
                std::function<bool(Menu*)> find = [&](Menu* mm) -> bool {
                    for (auto& it : mm->items) {
                        if (!(it.flags & 0x10) && it.id == id) { apply(it); return true; }
                        if ((it.flags & 0x10) && menuGet(it.popup) && find(menuGet(it.popup))) return true;
                    }
                    return false;
                };
                find(m);
            }
        }
        e.retw(old);
    });
    U(157, "GetMenu", 2, [](Emu& e, Args& a) { Wnd* w = wndGet(a.w()); e.retw(w ? w->hmenu : 0); });
    U(160, "DrawMenuBar", 2, [](Emu& e, Args& a) { Wnd* w = wndGet(a.w()); if (w) w->ncDirty = true; e.retw(0); });
    U(163, "CreateCaret", 8, [](Emu& e, Args& a) {
        g_sys.caretWnd = a.w();
        a.w();
        int w = a.sw(), h = a.sw();
        g_sys.caretW = w ? w : 1;
        g_sys.caretH = h ? h : 16;
        g_sys.caretHide = 1;
        e.retw(0);
    });
    U(164, "DestroyCaret", 0, [](Emu& e, Args&) { g_sys.caretWnd = 0; g_sys.caretHide = 1; e.retw(0); });
    U(165, "SetCaretPos", 4, [](Emu& e, Args& a) { g_sys.caretX = a.sw(); g_sys.caretY = a.sw(); e.retw(0); });
    U(166, "HideCaret", 2, [](Emu& e, Args& a) { a.w(); g_sys.caretHide++; e.retw(0); });
    U(167, "ShowCaret", 2, [](Emu& e, Args& a) { a.w(); if (g_sys.caretHide > 0) g_sys.caretHide--; e.retw(0); });
    U(171, "WinHelp", 12, [](Emu& e, Args& a) {
        a.w();
        std::string f = e.str(a.l());
        uint16_t cmd = a.w();
        uint32_t data = a.l();
        winHelp(f, cmd, data);
        e.retw(1);
    });
    U(173, "LoadCursor", 6, [](Emu& e, Args& a) {
        uint16_t inst = a.w();
        uint32_t name = a.l();
        if (!inst) { e.retw((name & 0xffff) == 32512 ? 0 : (uint16_t)(0x3000 + (name & 0xffff))); return; }
        if ((name >> 16) == 0) { e.retw(loadCursorResource((uint16_t)name)); return; }
        e.retw(0);
    });
    U(174, "LoadIcon", 6, [](Emu& e, Args& a) { a.w(); a.l(); e.retw(0x3100); });
    U(175, "LoadBitmap", 6, [](Emu& e, Args& a) {
        a.w();
        uint32_t name = a.l();
        std::string n = (name >> 16) ? upper(e.str(name)) : "#" + std::to_string(name & 0xffff);
        int ri = findResource(e, n, "#2");
        if (ri < 0) { e.retw(0); return; }
        auto d = resourceData(e, ri);
        if (d.size() < 40) { e.retw(0); return; }
        int w = d[4] | (d[5] << 8), h = d[8] | (d[9] << 8);
        int bpp = d[14] | (d[15] << 8);
        uint32_t used = d[32] | (d[33] << 8) | (d[34] << 16) | ((uint32_t)d[35] << 24);
        int nc = bpp <= 8 ? (used ? (int)used : (1 << bpp)) : 0;
        auto o = std::make_unique<GdiObj>();
        o->type = GdiType::Bitmap;
        o->bw = w; o->bh = h; o->bpp = 8;
        o->bits.assign((size_t)w * h, 0);
        int stride = ((w * bpp + 31) / 32) * 4;
        const uint8_t* ct = &d[40];
        const uint8_t* px = ct + nc * 4;
        std::vector<uint8_t> map(256, 0);
        for (int i = 0; i < nc; i++) map[i] = nearestSysColor(ct[4 * i + 2], ct[4 * i + 1], ct[4 * i]);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const uint8_t* row = px + (size_t)(h - 1 - y) * stride;
                if (row + stride > d.data() + d.size()) continue;
                int v = 0;
                if (bpp == 8) v = row[x];
                else if (bpp == 4) v = (x & 1) ? (row[x / 2] & 15) : (row[x / 2] >> 4);
                else if (bpp == 1) v = (row[x / 8] >> (7 - (x & 7))) & 1;
                o->bits[y * w + x] = map[v];
            }
        e.retw(gdiAdd(std::move(o)));
    });
    U(177, "LoadAccelerators", 6, [](Emu& e, Args& a) {
        a.w();
        uint32_t name = a.l();
        std::string n = (name >> 16) ? upper(e.str(name)) : "#" + std::to_string(name & 0xffff);
        int ri = findResource(e, n, "#9");
        if (ri < 0) { e.retw(0); return; }
        auto d = resourceData(e, ri);
        std::vector<Accel> v;
        for (size_t i = 0; i + 5 <= d.size(); i += 5) {
            Accel ac{d[i], (uint16_t)(d[i + 1] | (d[i + 2] << 8)), (uint16_t)(d[i + 3] | (d[i + 4] << 8))};
            v.push_back(ac);
            if (ac.flags & 0x80) break;
        }
        uint16_t h = (uint16_t)(0x3800 + g_accels.size());
        g_accels[h] = v;
        e.retw(h);
    });
    U(178, "TranslateAccelerator", 8, [](Emu& e, Args& a) {
        uint16_t hwnd = a.w(), hacc = a.w();
        Msg m = readMsg(e, a.l());
        auto it = g_accels.find(hacc);
        if (it == g_accels.end()) { e.retw(0); return; }
        bool shift = g_sys.keyState[0x10], ctrl = g_sys.keyState[0x11];
        for (auto& ac : it->second) {
            bool virt = ac.flags & 1;
            bool hit = false;
            if (virt && (m.message == WM_KEYDOWN || m.message == WM_SYSKEYDOWN)) {
                bool alt = m.message == WM_SYSKEYDOWN;
                hit = m.wParam == ac.key && ((ac.flags & 4) != 0) == shift && ((ac.flags & 8) != 0) == ctrl &&
                      ((ac.flags & 0x10) != 0) == alt;
            } else if (!virt && (m.message == WM_CHAR || m.message == WM_SYSCHAR)) {
                hit = m.wParam == ac.key;
            }
            if (hit) {
                Wnd* w = wndGet(hwnd);
                if (w && w->hmenu) sendMessage(hwnd, WM_INITMENU, w->hmenu, 0);
                sendMessage(hwnd, WM_COMMAND, ac.id, 0x10000);
                e.retw(1);
                return;
            }
        }
        e.retw(0);
    });
    U(179, "GetSystemMetrics", 2, [](Emu& e, Args& a) {
        int i = a.sw();
        int v = 0;
        switch (i) {
            case 0: v = Sys::W; break;
            case 1: v = Sys::H; break;
            case 2: v = 17; break;
            case 3: v = 17; break;
            case 4: v = 20; break;
            case 5: v = 1; break;
            case 6: v = 1; break;
            case 7: v = 4; break;
            case 8: v = 4; break;
            case 9: v = 17; break;
            case 10: v = 17; break;
            case 11: v = 32; break;
            case 12: v = 32; break;
            case 13: v = 32; break;
            case 14: v = 32; break;
            case 15: v = 18; break;
            case 16: v = Sys::W; break;
            case 17: v = Sys::H - 20; break;
            case 20: v = 17; break;
            case 21: v = 17; break;
            case 28: v = 102; break;
            case 29: v = 26; break;
            case 30: v = 18; break;
            case 31: v = 18; break;
            case 32: v = 4; break;
            case 33: v = 4; break;
            case 34: v = 102; break;
            case 35: v = 26; break;
            case 43: v = 2; break;
        }
        e.retw((uint16_t)v);
    });
    U(190, "GetUpdateRect", 8, [](Emu& e, Args& a) {
        Wnd* w = wndGet(a.w());
        uint32_t p = a.l();
        a.w();
        if (!w) { e.retw(0); return; }
        Rect b = w->invalid.bounds();
        if (p) writeRect(e, p, b);
        e.retw(!b.empty());
    });
    U(221, "ScrollDC", 20, [](Emu& e, Args& a) {
        DC* dc = dcGet(a.w());
        int dx = a.sw(), dy = a.sw();
        uint32_t prc = a.l(), pclip = a.l();
        uint16_t hrgn = a.w();
        uint32_t pupd = a.l();
        if (!dc) { e.retw(0); return; }
        Rect sr = prc ? readRect(e, prc) : Rect(0, 0, Sys::W, Sys::H);
        Rect clip = pclip ? readRect(e, pclip) : sr;
        scrollDC(dc, dx, dy, sr, clip);
        Region exposed = Region(sr.inter(clip)).subtract(sr.offset(dx, dy));
        if (pupd) writeRect(e, pupd, exposed.bounds());
        if (GdiObj* r = gdiGet(hrgn, GdiType::Region)) r->rgn = exposed;
        e.retw(1);
    });
    U(232, "SetWindowPos", 14, [](Emu& e, Args& a) {
        Wnd* w = wndGet(a.w());
        uint16_t after = a.w();
        int x = a.sw(), y = a.sw(), cx = a.sw(), cy = a.sw();
        uint16_t flags = a.w();
        if (!w) { e.retw(0); return; }
        Wnd* p = (w->style & WS_CHILD) ? wndGet(w->parent) : nullptr;
        int ox = p ? p->cr.l : 0, oy = p ? p->cr.t : 0;
        if (flags & 2) { x = w->wr.l - ox; y = w->wr.t - oy; }   // SWP_NOMOVE
        if (flags & 1) { cx = w->wr.w(); cy = w->wr.h(); }       // SWP_NOSIZE
        moveWindow(w, x, y, cx, cy, true);
        if (!(flags & 4) && after == 0) bringToTop(w);           // SWP_NOZORDER
        if (flags & 0x40) showWindow(w, 5);
        if (flags & 0x80) showWindow(w, 0);
        e.retw(1);
    });
    U(243, "GetDialogBaseUnits", 0, [](Emu& e, Args&) { e.retl((16u << 16) | 8); });
    U(286, "GetDesktopWindow", 0, [](Emu& e, Args&) { e.retw(g_sys.desktop); });
    U(287, "GetLastActivePopup", 2, [](Emu& e, Args& a) { uint16_t h = a.w(); e.retw(h); });
    U(413, "DeleteMenu", 6, [](Emu& e, Args& a) {
        Menu* m = menuGet(a.w());
        uint16_t id = a.w(), flags = a.w();
        if (!m) { e.retw(0); return; }
        if (flags & 0x400) { if (id < m->items.size()) m->items.erase(m->items.begin() + id); }
        else {
            std::function<bool(Menu*)> del = [&](Menu* mm) -> bool {
                for (size_t i = 0; i < mm->items.size(); i++) {
                    if (!(mm->items[i].flags & 0x10) && mm->items[i].id == id) { mm->items.erase(mm->items.begin() + i); return true; }
                    if ((mm->items[i].flags & 0x10) && menuGet(mm->items[i].popup) && del(menuGet(mm->items[i].popup))) return true;
                }
                return false;
            };
            del(m);
        }
        e.retw(1);
    });
    U(414, "ModifyMenu", 12, [](Emu& e, Args& a) {
        Menu* m = menuGet(a.w());
        uint16_t pos = a.w(), flags = a.w(), newId = a.w();
        uint32_t data = a.l();
        if (!m) { e.retw(0); return; }
        auto apply = [&](MenuItem& it) {
            it.flags = (uint16_t)(flags & ~0x400);
            if (flags & 0x10) it.popup = newId; else it.id = newId;
            if (!(flags & 0x800) && !(flags & 0x4) && !(flags & 0x100)) it.text = e.str(data);
        };
        if (flags & 0x400) { if (pos < m->items.size()) apply(m->items[pos]); }
        else {
            std::function<bool(Menu*)> find = [&](Menu* mm) -> bool {
                for (auto& it : mm->items) {
                    if (!(it.flags & 0x10) && it.id == pos) { apply(it); return true; }
                    if ((it.flags & 0x10) && menuGet(it.popup) && find(menuGet(it.popup))) return true;
                }
                return false;
            };
            find(m);
        }
        e.retw(1);
    });
    U(420, "_wsprintf", -2, [](Emu& e, Args&) {
        // cdecl: (LPSTR buf, LPCSTR fmt, ...)
        CPU& c = *e.cpu;
        uint32_t sp = c.s[cpu::SS].base + c.sp() + 4;
        uint32_t buf = e.mem->rd(sp), fmtp = e.mem->rd(sp + 4);
        uint32_t ap = sp + 8;
        std::string fmt = e.str(fmtp), out;
        for (size_t i = 0; i < fmt.size(); i++) {
            char ch = fmt[i];
            if (ch != '%') { out.push_back(ch); continue; }
            i++;
            if (i >= fmt.size()) break;
            if (fmt[i] == '%') { out.push_back('%'); continue; }
            std::string spec = "%";
            while (i < fmt.size() && strchr("-+ #0", fmt[i])) spec.push_back(fmt[i++]);
            while (i < fmt.size() && isdigit((unsigned char)fmt[i])) spec.push_back(fmt[i++]);
            if (i < fmt.size() && fmt[i] == '.') { spec.push_back(fmt[i++]); while (i < fmt.size() && isdigit((unsigned char)fmt[i])) spec.push_back(fmt[i++]); }
            bool isLong = false;
            if (i < fmt.size() && (fmt[i] == 'l' || fmt[i] == 'L')) { isLong = true; i++; }
            char conv = i < fmt.size() ? fmt[i] : 'd';
            char tmp[512];
            switch (conv) {
                case 'd': case 'i': {
                    long v = isLong ? (long)(int32_t)e.mem->rd(ap) : (long)(int16_t)e.mem->rw(ap);
                    ap += isLong ? 4 : 2;
                    snprintf(tmp, sizeof tmp, (spec + "ld").c_str(), v);
                    out += tmp;
                    break;
                }
                case 'u': case 'x': case 'X': {
                    unsigned long v = isLong ? (unsigned long)e.mem->rd(ap) : (unsigned long)e.mem->rw(ap);
                    ap += isLong ? 4 : 2;
                    snprintf(tmp, sizeof tmp, (spec + "l" + conv).c_str(), v);
                    out += tmp;
                    break;
                }
                case 'c': { out.push_back((char)e.mem->rw(ap)); ap += 2; break; }
                case 's': {
                    std::string s = e.str(e.mem->rd(ap));
                    ap += 4;
                    snprintf(tmp, sizeof tmp, (spec + "s").c_str(), s.c_str());
                    out += tmp;
                    break;
                }
                default: out.push_back(conv); break;
            }
        }
        e.wstr(buf, out, 1024);
        e.retw((uint16_t)out.size());
    });
    U(430, "lstrcmp", 8, [](Emu& e, Args& a) {
        std::string x = e.str(a.l()), y = e.str(a.l());
        int r = strcmp(x.c_str(), y.c_str());
        e.retw((uint16_t)(int16_t)(r < 0 ? -1 : r > 0 ? 1 : 0));
    });
    U(458, "DestroyCursor", 2, [](Emu& e, Args& a) { a.w(); e.retw(1); });
}

// Creates the desktop window and system classes.
void userInit() {
    g_sys.startMs = host::ticks();
    auto desk = std::make_unique<WndClass>();
    desk->name = "#32769";
    desk->builtin = true;
    WndClass* dc = desk.get();
    g_sys.classes["#32769"] = std::move(desk);
    auto w = std::make_unique<Wnd>();
    w->h = 0x0010;
    w->cls = dc;
    w->style = WS_VISIBLE;
    w->wr = w->cr = Rect(0, 0, Sys::W, Sys::H);
    g_sys.desktop = w->h;
    g_sys.wnds[w->h] = std::move(w);
    registerBuiltinClasses();
    fillRectScreen(Rect(0, 0, Sys::W, Sys::H), C_BLACK);
}

}  // namespace w16
