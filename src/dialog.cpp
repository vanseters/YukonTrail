// Dialog boxes, message boxes and the dialog-related USER API.
#include <algorithm>
#include <cstring>

#include "emu.h"
#include "vfs.h"
#include "win16.h"

namespace w16 {

int findResource(Emu& e, const std::string& name, const std::string& type);
std::vector<uint8_t> resourceData(Emu& e, int idx);
void setNativeDlg(Wnd* w, std::function<uint32_t(Wnd*, uint16_t, uint16_t, uint32_t)> fn);
int buttonCheck(Wnd* w);
void buttonSetCheck(Wnd* w, int v);

static Wnd* dlgItem(Wnd* dlg, uint16_t id) {
    if (!dlg) return nullptr;
    for (uint16_t h : dlg->children) {
        Wnd* c = wndGet(h);
        if (c && c->id == id) return c;
    }
    return nullptr;
}

void endDialog(Wnd* w, int result) {
    if (!w) return;
    w->dlgEnded = true;
    w->dlgResult = result;
}

static std::vector<uint16_t> tabOrder(Wnd* dlg) {
    // children are stored topmost-first, which for child windows is creation order
    return dlg->children;
}

static void dlgSetFocus(Wnd* dlg, uint16_t h) {
    Wnd* c = wndGet(h);
    if (!c) return;
    setFocus(h);
    dlg->dlgFocusSave = h;
    // single-line edits select all on focus (done in WM_SETFOCUS)
}

static uint16_t nextTab(Wnd* dlg, uint16_t from, bool back) {
    auto v = tabOrder(dlg);
    if (v.empty()) return 0;
    int n = (int)v.size();
    int i = (int)(std::find(v.begin(), v.end(), from) - v.begin());
    if (i >= n) i = back ? 0 : n - 1;
    for (int k = 1; k <= n; k++) {
        int j = back ? (i - k + n * 2) % n : (i + k) % n;
        Wnd* c = wndGet(v[j]);
        if (c && isVisible(c) && !(c->style & WS_DISABLED) && (c->style & WS_TABSTOP)) return v[j];
    }
    return from;
}

static uint16_t defaultButton(Wnd* dlg) {
    for (uint16_t h : dlg->children) {
        Wnd* c = wndGet(h);
        if (c && c->cls && upper(c->cls->name) == "BUTTON" && (c->style & 0x0f) == 1) return c->id;
    }
    return 1;
}

bool isDialogMessage(Wnd* dlg, Msg& m) {
    if (!dlg) return false;
    Wnd* target = wndGet(m.hwnd);
    if (!target) return false;
    if (target != dlg && !(target->style & WS_CHILD && target->parent == dlg->h)) return false;
    if (m.message == WM_KEYDOWN) {
        uint32_t code = sendMessage(m.hwnd, WM_GETDLGCODE, 0, 0);
        switch (m.wParam) {
            case 0x09:
                if (code & 0x0002) break;  // DLGC_WANTTAB
                dlgSetFocus(dlg, nextTab(dlg, g_sys.focus, g_sys.keyState[0x10]));
                return true;
            case 0x0d:
                if (code & 0x0004) break;  // DLGC_WANTALLKEYS
                {
                    uint16_t id = defaultButton(dlg);
                    Wnd* fw = wndGet(g_sys.focus);
                    if (fw && fw->cls && upper(fw->cls->name) == "BUTTON" && ((fw->style & 0x0f) <= 1)) id = fw->id;
                    Wnd* b = dlgItem(dlg, id);
                    if (b && (b->style & WS_DISABLED)) return true;
                    sendMessage(dlg->h, WM_COMMAND, id, b ? b->h : 0);
                }
                return true;
            case 0x1b:
                sendMessage(dlg->h, WM_COMMAND, 2, 0);
                return true;
            case 0x25: case 0x26: case 0x27: case 0x28:
                if (code & 0x0001) break;  // DLGC_WANTARROWS
                if (code & 0x0040) {       // radio buttons: move within group
                    uint16_t nx = nextTab(dlg, m.hwnd, m.wParam == 0x25 || m.wParam == 0x26);
                    (void)nx;
                    auto v = tabOrder(dlg);
                    int n = (int)v.size();
                    int i = (int)(std::find(v.begin(), v.end(), m.hwnd) - v.begin());
                    bool back = m.wParam == 0x25 || m.wParam == 0x26;
                    for (int k = 1; k < n; k++) {
                        int j = back ? (i - k + n) % n : (i + k) % n;
                        Wnd* c = wndGet(v[j]);
                        if (c && c->cls && upper(c->cls->name) == "BUTTON" && ((c->style & 0x0f) == 4 || (c->style & 0x0f) == 9) && !(c->style & WS_DISABLED)) {
                            dlgSetFocus(dlg, v[j]);
                            if ((c->style & 0x0f) == 9) {
                                for (uint16_t h : v) { Wnd* o = wndGet(h); if (o && o->cls && upper(o->cls->name) == "BUTTON" && (o->style & 0x0f) == 9) buttonSetCheck(o, 0); }
                                buttonSetCheck(c, 1);
                            }
                            sendMessage(dlg->h, WM_COMMAND, c->id, c->h);
                            break;
                        }
                    }
                    return true;
                }
                break;
        }
    }
    translateMessage(m);
    dispatchMessage(m);
    return true;
}

static std::string readSz(const std::vector<uint8_t>& d, size_t& p) {
    std::string s;
    while (p < d.size() && d[p]) s.push_back((char)d[p++]);
    p++;
    return s;
}

static uint16_t createDialog(uint16_t hInst, const std::vector<uint8_t>& t, uint16_t owner, uint32_t dlgProc, uint32_t param,
                             std::function<uint32_t(Wnd*, uint16_t, uint16_t, uint32_t)> nativeDlg, uint16_t* focusOut) {
    if (t.size() < 13) return 0;
    uint32_t style = t[0] | (t[1] << 8) | (t[2] << 16) | ((uint32_t)t[3] << 24);
    int count = t[4];
    int x = (int16_t)(t[5] | (t[6] << 8)), y = (int16_t)(t[7] | (t[8] << 8));
    int cx = (int16_t)(t[9] | (t[10] << 8)), cy = (int16_t)(t[11] | (t[12] << 8));
    size_t p = 13;
    std::string menu, cls;
    if (t[p] == 0xff) { menu = "#" + std::to_string(t[p + 1] | (t[p + 2] << 8)); p += 3; }
    else menu = readSz(t, p);
    cls = readSz(t, p);
    std::string caption = readSz(t, p);
    uint16_t hfont = 0;
    int bux = 4 * 6, buy = 8 * 13;  // base units * 4 / *8 : MS Sans Serif 8 (6 x 13)
    int baseX = 6, baseY = 13;
    if (style & 0x40) {  // DS_SETFONT
        int pt = t[p] | (t[p + 1] << 8);
        p += 2;
        std::string face = readSz(t, p);
        uint8_t lf[50] = {};
        int h = -(pt * 96 + 36) / 72;
        lf[0] = (uint8_t)h; lf[1] = (uint8_t)(h >> 8);
        lf[8] = 0x90; lf[9] = 1;  // 400
        strncpy((char*)&lf[18], face.c_str(), 31);
        auto o = std::make_unique<GdiObj>();
        o->type = GdiType::Font;
        o->logfont.assign(lf, lf + 50);
        o->font = fontCreate(lf);
        baseY = o->font->height;
        hfont = gdiAdd(std::move(o));
    } else {
        FontInst* sf = sysFont();
        baseX = sf->avgWidth;
        baseY = sf->height;
    }
    (void)bux; (void)buy;
    auto dx = [&](int v) { return (v * baseX + 2) / 4; };
    auto dy = [&](int v) { return (v * baseY + 4) / 8; };
    Wnd* ow = wndGet(owner);
    // client size -> window size
    uint32_t wstyle = style & ~0x40u & ~WS_VISIBLE;
    if (!(wstyle & WS_CHILD)) wstyle |= WS_POPUP;
    int border = ((style & 0x80) || (style & WS_DLGFRAME)) ? 4 : ((style & WS_BORDER) ? 1 : 0);
    int caph = ((style & WS_CAPTION) == WS_CAPTION) ? 19 : 0;
    int wcx = dx(cx) + 2 * border, wcy = dy(cy) + 2 * border + caph;
    int wx = dx(x), wy = dy(y);
    if (ow && !(style & 0x01)) { Wnd* top = ow; wx += top->cr.l; wy += top->cr.t; }  // DS_ABSALIGN = 1
    std::string clsName = cls.empty() ? "#32770" : cls;
    // dialog windows use the dialog class; app-registered classes are honoured if they exist
    uint16_t h = createWindow(0, "#32770", caption, wstyle, wx, wy, wcx, wcy, owner, 0, hInst, 0);
    Wnd* dlg = wndGet(h);
    if (!dlg) return 0;
    dlg->isDialog = true;
    dlg->dlgProc = dlgProc;
    if (nativeDlg) setNativeDlg(dlg, nativeDlg);
    recalcClient(dlg);
    // re-fit client exactly
    {
        Rect wr = dlg->wr;
        int ncx = wr.w() - dlg->cr.w(), ncy = wr.h() - dlg->cr.h();
        moveWindow(dlg, wr.l, wr.t, dx(cx) + ncx, dy(cy) + ncy, false);
    }
    dlg->font = hfont;
    // controls
    uint16_t firstTab = 0;
    for (int i = 0; i < count; i++) {
        if (p + 14 > t.size()) break;
        int ix = (int16_t)(t[p] | (t[p + 1] << 8)), iy = (int16_t)(t[p + 2] | (t[p + 3] << 8));
        int icx = (int16_t)(t[p + 4] | (t[p + 5] << 8)), icy = (int16_t)(t[p + 6] | (t[p + 7] << 8));
        uint16_t id = t[p + 8] | (t[p + 9] << 8);
        uint32_t cst = t[p + 10] | (t[p + 11] << 8) | (t[p + 12] << 16) | ((uint32_t)t[p + 13] << 24);
        p += 14;
        std::string ccls;
        if (t[p] & 0x80) {
            static const char* names[] = {"BUTTON", "EDIT", "STATIC", "LISTBOX", "SCROLLBAR", "COMBOBOX"};
            int k = t[p] - 0x80;
            ccls = k < 6 ? names[k] : "STATIC";
            p++;
        } else ccls = readSz(t, p);
        std::string text;
        if (t[p] == 0xff) { text = "#" + std::to_string(t[p + 1] | (t[p + 2] << 8)); p += 3; }
        else text = readSz(t, p);
        int extra = t[p++];
        p += extra;
        uint16_t ch = createWindow(0, ccls, text, cst | WS_CHILD, dx(ix), dy(iy), dx(icx), dy(icy), h, id, hInst, 0);
        Wnd* cw = wndGet(ch);
        if (cw && hfont) sendMessage(ch, WM_SETFONT, hfont, 0);
        if (cw && !firstTab && (cst & WS_TABSTOP) && !(cst & WS_DISABLED)) firstTab = ch;
    }
    if (focusOut) *focusOut = firstTab;
    uint32_t r = sendMessage(h, WM_INITDIALOG, firstTab, param);
    dlg = wndGet(h);
    if (!dlg) return 0;
    if (r && firstTab && wndGet(firstTab)) dlgSetFocus(dlg, firstTab);
    else if (!g_sys.focus || !wndGet(g_sys.focus)) dlg->dlgFocusSave = firstTab;
    if (g_sys.focus) dlg->dlgFocusSave = g_sys.focus;
    return h;
}

int runDialog(uint16_t h, uint16_t owner) {
    Wnd* dlg = wndGet(h);
    if (!dlg) return -1;
    Wnd* ow = wndGet(owner);
    // disable owner
    if (ow) ow->style |= WS_DISABLED;
    uint16_t focusSave = dlg->dlgFocusSave;
    showWindow(dlg, 5);
    dlg = wndGet(h);
    if (dlg && focusSave && wndGet(focusSave)) setFocus(focusSave);
    int result = 0;
    for (;;) {
        dlg = wndGet(h);
        if (!dlg) break;
        if (dlg->dlgEnded) { result = dlg->dlgResult; break; }
        Msg m;
        getMessage(m, true, true, 0);
        if (m.message == WM_QUIT) {
            g_sys.quitPosted = true;
            g_sys.quitCode = m.wParam;
            break;
        }
        dlg = wndGet(h);
        if (!dlg) break;
        if (!isDialogMessage(dlg, m)) { translateMessage(m); dispatchMessage(m); }
        if (!g_emu->cpu->fault.empty() || g_emu->quit) break;
    }
    ow = wndGet(owner);
    if (ow) ow->style &= ~WS_DISABLED;
    destroyWindow(h);
    if (ow) {
        extern void bringToTop(Wnd*);
        // re-activate owner
        Wnd* top = ow;
        while (top && (top->style & WS_CHILD)) top = wndGet(top->parent);
        if (top) {
            bringToTop(top);
            sendMessage(top->h, WM_NCACTIVATE, 1, 0);
            sendMessage(top->h, WM_ACTIVATE, 1, 0);
            g_sys.active = top->h;
            top->ncDirty = true;
        }
    }
    return result;
}

int dialogBox(uint16_t hInst, const std::vector<uint8_t>& tmpl, uint16_t owner, uint32_t dlgProc, uint32_t param) {
    uint16_t focus = 0;
    uint16_t h = createDialog(hInst, tmpl, owner, dlgProc, param, nullptr, &focus);
    if (!h) return -1;
    return runDialog(h, owner);
}

int dialogBoxNative(const std::vector<uint8_t>& tmpl, uint16_t owner,
                    std::function<uint32_t(Wnd*, uint16_t, uint16_t, uint32_t)> fn) {
    uint16_t focus = 0;
    uint16_t h = createDialog(0, tmpl, owner, 0, 0, fn, &focus);
    if (!h) return -1;
    return runDialog(h, owner);
}

// Builds an in-memory dialog template.
struct TmplBuilder {
    std::vector<uint8_t> d;
    int countPos = 4;
    void w16(int v) { d.push_back((uint8_t)v); d.push_back((uint8_t)(v >> 8)); }
    void w32(uint32_t v) { w16((int)(v & 0xffff)); w16((int)(v >> 16)); }
    void sz(const std::string& s) { d.insert(d.end(), s.begin(), s.end()); d.push_back(0); }
    void begin(uint32_t style, int x, int y, int cx, int cy, const std::string& caption) {
        w32(style | 0x40);
        d.push_back(0);
        w16(x); w16(y); w16(cx); w16(cy);
        sz(""); sz(""); sz(caption);
        w16(8);
        sz("MS Sans Serif");
    }
    void item(int x, int y, int cx, int cy, int id, uint32_t style, uint8_t cls, const std::string& text) {
        w16(x); w16(y); w16(cx); w16(cy); w16(id); w32(style);
        d.push_back(cls);
        sz(text);
        d.push_back(0);
        d[countPos]++;
    }
};

std::vector<uint8_t> buildTemplate(TmplBuilder& b) { return b.d; }

int messageBox(uint16_t owner, const std::string& text, const std::string& caption, uint16_t type) {
    FontInst* f = dlgFont();
    // measure text in dialog units (base 6x13 approx)
    std::vector<std::string> lines;
    {
        std::string cur;
        for (char c : text) { if (c == '\n') { lines.push_back(cur); cur.clear(); } else if (c != '\r') cur.push_back(c); }
        lines.push_back(cur);
    }
    int maxw = 0;
    for (auto& l : lines) maxw = std::max(maxw, f->textWidth(l));
    int textW = std::min(std::max(maxw, 120), 380);
    // estimate wrapped height
    int nlines = 0;
    for (auto& l : lines) nlines += std::max(1, (f->textWidth(l) + textW - 1) / textW);
    int textH = nlines * f->height;
    int icon = (type & 0xf0) ? 1 : 0;
    int btnSet = type & 0x0f;
    struct B { const char* t; int id; };
    std::vector<B> btns;
    switch (btnSet) {
        case 1: btns = {{"OK", 1}, {"Cancel", 2}}; break;
        case 2: btns = {{"&Abort", 3}, {"&Retry", 4}, {"&Ignore", 5}}; break;
        case 3: btns = {{"&Yes", 6}, {"&No", 7}, {"Cancel", 2}}; break;
        case 4: btns = {{"&Yes", 6}, {"&No", 7}}; break;
        case 5: btns = {{"&Retry", 4}, {"Cancel", 2}}; break;
        default: btns = {{"OK", 1}}; break;
    }
    int defIdx = (type >> 8) & 3;
    // convert pixel sizes to DLUs (base 6 x 13 in our font)
    int bx = 6, by = f->height;
    auto ux = [&](int px) { return (px * 4 + bx - 1) / bx; };
    auto uy = [&](int px) { return (px * 8 + by - 1) / by; };
    int iconW = icon ? 32 + 12 : 0;
    int cw = ux(textW + iconW + 24);
    int bw = 40, bh = 14, gap = 6;
    int btnTotal = (int)btns.size() * bw + ((int)btns.size() - 1) * gap;
    cw = std::max(cw, btnTotal + 16);
    int ch = uy(std::max(textH, icon ? 32 : 0) + 20) + bh + 10;
    TmplBuilder b;
    b.begin(0x80000000u | 0x00c00000u | 0x80 | WS_SYSMENU, 0, 0, cw, ch, caption);
    int ty = 6;
    b.item(ux(iconW) + 6, ty, ux(textW + 4), uy(textH) + 2, -1, 0x50000000u | 0x80, 0x82, text);
    int bxs = (cw - btnTotal) / 2;
    for (size_t i = 0; i < btns.size(); i++) {
        uint32_t st = 0x50010000u | ((int)i == defIdx ? 1 : 0);
        b.item(bxs + (int)i * (bw + gap), ch - bh - 6, bw, bh, btns[i].id, st, 0x80, btns[i].t);
    }
    Wnd* ow = wndGet(owner);
    int iconType = (type >> 4) & 7;
    int res = dialogBoxNative(b.d, owner, [&](Wnd* w, uint16_t msg, uint16_t wp, uint32_t) -> uint32_t {
        if (msg == WM_INITDIALOG) {
            // center on screen
            int W = w->wr.w(), H = w->wr.h();
            moveWindow(w, (Sys::W - W) / 2, (Sys::H - H) / 2, W, H, false);
            return 1;
        }
        if (msg == WM_COMMAND) {
            for (auto& bt : btns) if (bt.id == wp) { endDialog(w, wp); return 1; }
            if (wp == 2) {
                bool hasCancel = false;
                for (auto& bt : btns) if (bt.id == 2) hasCancel = true;
                if (hasCancel || btns.size() == 1) endDialog(w, btns.size() == 1 ? btns[0].id : 2);
                return 1;
            }
        }
        if (msg == WM_PAINT && icon) {
            Rect r = Rect(w->cr.l + 12, w->cr.t + 10, w->cr.l + 44, w->cr.t + 42);
            Region vis = visibleRegion(w, true);
            if (vis.contains(r.l, r.t)) {
                uint8_t c = iconType == 1 ? C_RED : iconType == 2 ? C_BLUE : iconType == 3 ? C_YELLOW : C_BLUE;
                Region circ = Region::ellipse(r);
                for (auto& rr : circ.rects) fillRectScreen(rr, c);
                for (auto& rr : circ.rects) { (void)rr; }
                const char* glyph = iconType == 1 ? "X" : iconType == 2 ? "?" : iconType == 3 ? "!" : "i";
                FontInst* sf = sysFont();
                int gw = sf->textWidth(glyph);
                drawTextScreen(r.l + (r.w() - gw) / 2, r.t + (r.h() - sf->height) / 2, glyph, iconType == 3 ? C_BLACK : C_WHITE, sf, r);
            }
        }
        return 0;
    });
    (void)ow;
    return res;
}

// ---------------------------------------------------------------------------
void registerDialogApi(Emu& e) {
    auto U = [&](int ord, const char* name, int ab, std::function<void(Emu&, Args&)> fn) { e.registerApi("USER", ord, name, ab, fn); };
    U(87, "DialogBox", 12, [](Emu& e, Args& a) {
        uint16_t inst = a.w();
        uint32_t name = a.l();
        uint16_t owner = a.w();
        uint32_t proc = a.l();
        std::string n = (name >> 16) ? upper(e.str(name)) : "#" + std::to_string(name & 0xffff);
        int ri = findResource(e, n, "#5");
        if (ri < 0) { logf("DialogBox: template %s not found", n.c_str()); e.retw(0xffff); return; }
        e.retw((uint16_t)dialogBox(inst, resourceData(e, ri), owner, proc, 0));
    });
    U(88, "EndDialog", 4, [](Emu& e, Args& a) {
        Wnd* w = wndGet(a.w());
        int r = a.sw();
        endDialog(w, r);
        e.retw(0);
    });
    U(91, "GetDlgItem", 4, [](Emu& e, Args& a) {
        Wnd* d = wndGet(a.w());
        uint16_t id = a.w();
        Wnd* c = dlgItem(d, id);
        e.retw(c ? c->h : 0);
    });
    U(92, "SetDlgItemText", 8, [](Emu& e, Args& a) {
        Wnd* d = wndGet(a.w());
        uint16_t id = a.w();
        uint32_t s = a.l();
        Wnd* c = dlgItem(d, id);
        if (c) sendMessage(c->h, WM_SETTEXT, 0, s);
        e.retw(0);
    });
    U(93, "GetDlgItemText", 10, [](Emu& e, Args& a) {
        Wnd* d = wndGet(a.w());
        uint16_t id = a.w();
        uint32_t buf = a.l();
        uint16_t n = a.w();
        Wnd* c = dlgItem(d, id);
        e.retw(c ? (uint16_t)sendMessage(c->h, WM_GETTEXT, n, buf) : 0);
    });
    U(96, "CheckRadioButton", 8, [](Emu& e, Args& a) {
        Wnd* d = wndGet(a.w());
        uint16_t first = a.w(), last = a.w(), check = a.w();
        for (uint16_t id = first; id <= last && d; id++) {
            Wnd* c = dlgItem(d, id);
            if (c) sendMessage(c->h, 0x401, id == check, 0);
            if (id == 0xffff) break;
        }
        e.retw(0);
    });
    U(97, "CheckDlgButton", 6, [](Emu& e, Args& a) {
        Wnd* d = wndGet(a.w());
        uint16_t id = a.w(), v = a.w();
        Wnd* c = dlgItem(d, id);
        if (c) sendMessage(c->h, 0x401, v, 0);
        e.retw(0);
    });
    U(98, "IsDlgButtonChecked", 4, [](Emu& e, Args& a) {
        Wnd* d = wndGet(a.w());
        uint16_t id = a.w();
        Wnd* c = dlgItem(d, id);
        e.retw(c ? (uint16_t)sendMessage(c->h, 0x400, 0, 0) : 0);
    });
    U(101, "SendDlgItemMessage", 12, [](Emu& e, Args& a) {
        Wnd* d = wndGet(a.w());
        uint16_t id = a.w(), msg = a.w(), wp = a.w();
        uint32_t lp = a.l();
        Wnd* c = dlgItem(d, id);
        e.retl(c ? sendMessage(c->h, msg, wp, lp) : 0);
    });
}

}  // namespace w16

// ---------------------------------------------------------------------------
// COMMDLG: GetOpenFileName / GetSaveFileName (single-folder Windows 3.1 style dialog)
namespace w16 {

bool g_lastFileDialogSave = false;

static bool wildMatchName(const std::string& pat, const std::string& name) {
    std::string p = upper(pat), n = upper(name);
    if (p == "*.*" || p == "*") return true;
    if (p.size() > 1 && p[0] == '*' && p[1] == '.') {
        std::string ext = p.substr(1);
        return n.size() >= ext.size() && n.compare(n.size() - ext.size(), ext.size(), ext) == 0;
    }
    return p == n;
}

static int fileDialog(Emu& e, uint32_t ofn, bool save) {
    uint16_t owner = e.rw(ofn + 4);
    uint32_t pFilter = e.rd(ofn + 8);
    uint32_t filterIndex = e.rd(ofn + 20);
    uint32_t pFile = e.rd(ofn + 24), nMaxFile = e.rd(ofn + 28);
    uint32_t pTitleOut = e.rd(ofn + 32), nMaxTitle = e.rd(ofn + 36);
    uint32_t pInitDir = e.rd(ofn + 40), pTitle = e.rd(ofn + 44);
    uint32_t flags = e.rd(ofn + 48);
    uint32_t pDefExt = e.rd(ofn + 56);
    // filters: pairs of strings
    std::vector<std::pair<std::string, std::string>> filters;
    if (pFilter) {
        uint32_t p = pFilter;
        for (int guard = 0; guard < 16; guard++) {
            std::string d = e.str(p);
            if (d.empty()) break;
            p += (uint32_t)d.size() + 1;
            std::string pat = e.str(p);
            p += (uint32_t)pat.size() + 1;
            filters.push_back({d, pat});
        }
    }
    std::string pattern = "*.*";
    if (!filters.empty()) {
        size_t fi = filterIndex ? filterIndex - 1 : 0;
        if (fi >= filters.size()) fi = 0;
        pattern = filters[fi].second;
        size_t sc = pattern.find(';');
        if (sc != std::string::npos) pattern = pattern.substr(0, sc);
    }
    std::string dir = pInitDir ? e.str(pInitDir) : "";
    if (dir.empty()) dir = "C:\\MECC\\YUKON";
    dir = g_vfs.absolute(dir);
    std::string initial = pFile ? e.str(pFile) : "";
    {
        size_t bs = initial.find_last_of("\\:");
        if (bs != std::string::npos) {
            std::string d = initial.substr(0, initial.find_last_of('\\') == std::string::npos ? bs + 1 : initial.find_last_of('\\'));
            if (g_vfs.isDir(d)) dir = g_vfs.absolute(d);
            initial = initial.substr(bs + 1);
        }
    }
    if (initial.empty() || initial.find('*') != std::string::npos) initial = save ? "" : "";
    std::string title = pTitle ? e.str(pTitle) : (save ? "Save As" : "Open");

    TmplBuilder b;
    b.begin(0x80000000u | 0x00c00000u | 0x80 | WS_SYSMENU, 0, 0, 220, 136, title);
    b.item(6, 6, 120, 9, -1, 0x50000000u, 0x82, "File &Name:");
    b.item(6, 16, 120, 12, 100, 0x50810080u, 0x81, initial);
    b.item(6, 32, 120, 82, 101, 0x50a10001u | 0x2, 0x83, "");
    b.item(6, 117, 160, 9, 102, 0x50000000u, 0x82, "Folder: " + dir);
    b.item(140, 16, 70, 14, 1, 0x50010001u, 0x80, "OK");
    b.item(140, 34, 70, 14, 2, 0x50010000u, 0x80, "Cancel");
    std::string chosen;
    int r = dialogBoxNative(b.d, owner, [&](Wnd* w, uint16_t msg, uint16_t wp, uint32_t lp) -> uint32_t {
        if (msg == WM_INITDIALOG) {
            int W = w->wr.w(), H = w->wr.h();
            moveWindow(w, (Sys::W - W) / 2, (Sys::H - H) / 2, W, H, false);
            Wnd* lb = dlgItem(w, 101);
            if (lb) {
                for (auto& n : g_vfs.list(dir)) {
                    if (g_vfs.isDir(dir + "\\" + n)) continue;
                    if (!wildMatchName(pattern, n)) continue;
                    std::string lower = n;
                    for (auto& c : lower) c = (char)tolower((unsigned char)c);
                    uint32_t mark = e.scratchTop;
                    uint32_t s = e.scratchAlloc((uint32_t)lower.size() + 1);
                    e.wstr(s, lower, lower.size() + 1);
                    sendMessage(lb->h, 0x401, 0, s);
                    e.scratchRelease(mark);
                }
            }
            Wnd* ed = dlgItem(w, 100);
            if (ed) { setFocus(ed->h); }
            return 0;
        }
        if (msg == WM_COMMAND) {
            if (wp == 101) {
                uint16_t code = (uint16_t)(lp >> 16);
                Wnd* lb = dlgItem(w, 101);
                if (lb && (code == 1 || code == 2)) {
                    int sel = (int16_t)sendMessage(lb->h, 0x409, 0, 0);
                    if (sel >= 0) {
                        uint32_t mark = e.scratchTop;
                        uint32_t s = e.scratchAlloc(260);
                        sendMessage(lb->h, 0x40a, (uint16_t)sel, s);
                        Wnd* ed = dlgItem(w, 100);
                        if (ed) sendMessage(ed->h, WM_SETTEXT, 0, s);
                        e.scratchRelease(mark);
                        if (code == 2) postMessage(w->h, WM_COMMAND, 1, 0);
                    }
                }
                return 1;
            }
            if (wp == 1) {
                Wnd* ed = dlgItem(w, 100);
                std::string name = ed && ed->ctl ? ed->text : "";
                if (ed) {
                    uint32_t mark = e.scratchTop;
                    uint32_t s = e.scratchAlloc(260);
                    sendMessage(ed->h, WM_GETTEXT, 260, s);
                    name = e.str(s);
                    e.scratchRelease(mark);
                }
                while (!name.empty() && name.back() == ' ') name.pop_back();
                while (!name.empty() && name.front() == ' ') name.erase(0, 1);
                if (name.empty()) return 1;
                if (name.find('\\') != std::string::npos || name.find(':') != std::string::npos) {
                    size_t bs = name.find_last_of("\\:");
                    name = name.substr(bs + 1);
                }
                if (name.find('.') == std::string::npos && pDefExt) name += "." + e.str(pDefExt);
                // 8.3 names only
                std::string base = name.substr(0, name.find('.')), ext = name.find('.') != std::string::npos ? name.substr(name.find('.') + 1) : "";
                if (base.size() > 8 || ext.size() > 3) {
                    messageBox(w->h, "File names can have at most 8 characters, plus an extension of up to 3 characters.", title, 0x30);
                    return 1;
                }
                std::string full = dir + (dir.back() == '\\' ? "" : "\\") + upper(name);
                bool exists = g_vfs.exists(full);
                if (!save && (flags & 0x1000) && !exists) {
                    messageBox(w->h, upper(name) + "\nFile not found.\nPlease verify the correct filename was given.", title, 0x30);
                    return 1;
                }
                if (save && exists && (flags & 2)) {
                    if (messageBox(w->h, upper(name) + " already exists.\nDo you want to replace it?", title, 0x34) != 6) return 1;
                }
                chosen = full;
                endDialog(w, 1);
                return 1;
            }
            if (wp == 2) { endDialog(w, 0); return 1; }
        }
        return 0;
    });
    if (r != 1 || chosen.empty()) return 0;
    if (pFile) e.wstr(pFile, chosen, nMaxFile);
    size_t off = chosen.rfind('\\') + 1;
    std::string t = chosen.substr(off);
    if (pTitleOut) e.wstr(pTitleOut, t, nMaxTitle);
    e.ww(ofn + 52, (uint16_t)off);
    size_t dot = chosen.rfind('.');
    e.ww(ofn + 54, (uint16_t)(dot != std::string::npos && dot > off ? dot + 1 : chosen.size()));
    return 1;
}

void registerCommdlg(Emu& e) {
    e.registerApi("COMMDLG", 1, "GetOpenFileName", 4, [](Emu& e, Args& a) { e.retw((uint16_t)fileDialog(e, a.l(), false)); });
    e.registerApi("COMMDLG", 2, "GetSaveFileName", 4, [](Emu& e, Args& a) { e.retw((uint16_t)fileDialog(e, a.l(), true)); });
}

}  // namespace w16
