// Built-in window classes: BUTTON, STATIC, EDIT, LISTBOX, dialog (#32770).
#include <algorithm>
#include <cstring>

#include "emu.h"
#include "win16.h"

namespace w16 {

extern std::map<int, NativeWndProc> g_nativeWndProcs;
void drawScrollBar(const Rect& r, bool vert, const ScrollInfo& si, bool enabled);
void invertRectDC(DC* dc, const Rect& r);

enum CtlKind { K_BUTTON, K_STATIC, K_EDIT, K_LISTBOX, K_DIALOG, K_OTHER };

struct Control {
    CtlKind kind = K_OTHER;
    // button
    int check = 0;
    bool pressed = false, tracking = false, focused = false;
    // edit
    std::string text;
    int selStart = 0, selEnd = 0;
    int firstLine = 0, xoff = 0;
    bool modified = false, dragging = false;
    int limit = 30000;
    std::vector<std::pair<int, int>> lines;  // start, length
    // listbox
    std::vector<std::string> items;
    int cur = -1, top = 0;
    // dialog
    std::function<uint32_t(Wnd*, uint16_t, uint16_t, uint32_t)> nativeDlg;
};

void ControlDeleter::operator()(Control* c) const { delete c; }

static uint32_t notify(Wnd* w, uint16_t code) {
    if (!(w->style & WS_CHILD)) return 0;
    return sendMessage(w->parent, WM_COMMAND, w->id, ((uint32_t)code << 16) | w->h);
}

// Gets a DC for painting a control (BeginPaint semantics) and asks the parent for colours.
struct CtlPaint {
    uint16_t hdc = 0;
    DC* dc = nullptr;
    uint16_t brush = 0;
    CtlPaint(Wnd* w, int ctlType, bool paint) {
        hdc = dcCreateForWindow(w->h, true, paint);
        dc = dcGet(hdc);
        if (paint) {
            dc->hasPaintRgn = true;
            dc->paintRgn = (w->invalid.empty() ? Region(Rect(0, 0, w->cr.w(), w->cr.h())) : w->invalid).offset(w->cr.l, w->cr.t);
            w->invalid = Region();
            w->erase = false;
        }
        if (w->font) dc->font = w->font;
        else dc->font = stockObject(13);
        dc->textColor = 0;
        dc->bkColor = 0xffffff;
        Wnd* p = wndGet(w->parent);
        if (p && (w->style & WS_CHILD)) brush = (uint16_t)sendMessage(p->h, WM_CTLCOLOR, hdc, ((uint32_t)ctlType << 16) | w->h);
        dc = dcGet(hdc);
        if (!brush || !gdiGetAny(brush)) brush = stockObject(0);
    }
    ~CtlPaint() { dcRelease(hdc); }
};

// ---------------------------------------------------------------------------
// drawing primitives in client coordinates via a DC
static void fillC(DC* dc, const Rect& r, uint32_t color) {
    auto o = std::make_unique<GdiObj>();
    o->type = GdiType::Brush;
    o->color = color;
    uint16_t h = gdiAdd(std::move(o));
    fillRectDC(dc, r, h);
    g_sys.objs.erase(h);
}
static void frameC(DC* dc, const Rect& r, uint32_t c) {
    fillC(dc, Rect(r.l, r.t, r.r, r.t + 1), c);
    fillC(dc, Rect(r.l, r.b - 1, r.r, r.b), c);
    fillC(dc, Rect(r.l, r.t, r.l + 1, r.b), c);
    fillC(dc, Rect(r.r - 1, r.t, r.r, r.b), c);
}
static void focusRect(DC* dc, const Rect& r) {
    for (int x = r.l; x < r.r; x += 2) { invertRectDC(dc, Rect(x, r.t, x + 1, r.t + 1)); invertRectDC(dc, Rect(x, r.b - 1, x + 1, r.b)); }
    for (int y = r.t + 2; y < r.b - 1; y += 2) { invertRectDC(dc, Rect(r.l, y, r.l + 1, y + 1)); invertRectDC(dc, Rect(r.r - 1, y, r.r, y + 1)); }
}

// ---------------------------------------------------------------------------
// BUTTON
static void paintButton(Wnd* w) {
    Control& c = *w->ctl;
    int type = w->style & 0x0f;
    CtlPaint cp(w, type == 7 ? 6 : 6, true);
    DC* dc = cp.dc;
    Rect r(0, 0, w->cr.w(), w->cr.h());
    FontInst* f = dcFont(dc);
    bool disabled = !isEnabledDeep(w);
    dc->bkMode = 1;
    if (type == 0 || type == 1) {  // push buttons
        bool def = type == 1;
        fillRectDC(dc, r, cp.brush);
        Rect b = r;
        // rounded black border
        fillC(dc, Rect(b.l + 1, b.t, b.r - 1, b.t + 1), 0);
        fillC(dc, Rect(b.l + 1, b.b - 1, b.r - 1, b.b), 0);
        fillC(dc, Rect(b.l, b.t + 1, b.l + 1, b.b - 1), 0);
        fillC(dc, Rect(b.r - 1, b.t + 1, b.r, b.b - 1), 0);
        Rect in = b.inflate(-1);
        if (def) { frameC(dc, in, 0); in = in.inflate(-1); }
        fillC(dc, in, 0xc0c0c0);
        if (c.pressed) {
            fillC(dc, Rect(in.l, in.t, in.r, in.t + 1), 0x808080);
            fillC(dc, Rect(in.l, in.t, in.l + 1, in.b), 0x808080);
        } else {
            fillC(dc, Rect(in.l, in.t, in.r - 1, in.t + 1), 0xffffff);
            fillC(dc, Rect(in.l, in.t, in.l + 1, in.b - 1), 0xffffff);
            fillC(dc, Rect(in.l + 1, in.t + 1, in.r - 2, in.t + 2), 0xffffff);
            fillC(dc, Rect(in.l + 1, in.t + 1, in.l + 2, in.b - 2), 0xffffff);
            fillC(dc, Rect(in.l, in.b - 1, in.r, in.b), 0x808080);
            fillC(dc, Rect(in.r - 1, in.t, in.r, in.b), 0x808080);
            fillC(dc, Rect(in.l + 1, in.b - 2, in.r, in.b - 1), 0x808080);
            fillC(dc, Rect(in.r - 2, in.t + 1, in.r - 1, in.b), 0x808080);
        }
        dc->textColor = disabled ? 0x808080 : 0;
        Rect tr = in;
        if (c.pressed) tr = tr.offset(1, 1);
        drawTextDC(dc, w->text, tr, 0x25);
        if (c.focused) {
            int tw = f->textWidth(w->text);
            int cx = (tr.l + tr.r) / 2, cy = (tr.t + tr.b) / 2;
            focusRect(dc, Rect(cx - tw / 2 - 2, cy - f->height / 2 - 1, cx + tw / 2 + 2, cy + f->height / 2 + 1));
        }
        return;
    }
    if (type == 7) {  // group box: frame and caption only, the inside is left alone
        int th = f->height;
        frameC(dc, Rect(0, th / 2, r.r, r.b), 0);
        fillRectDC(dc, Rect(6, 0, 6 + f->textWidth(" " + w->text + " ") + 2, th), cp.brush);
        int tw = f->textWidth(w->text);
        dc->bkMode = 2;
        drawTextDC(dc, " " + w->text + " ", Rect(6, 0, 6 + tw + f->textWidth("  ") + 2, th), 0x20);
        return;
    }
    fillRectDC(dc, r, cp.brush);
    int box = 12;
    int by = (r.h() - box) / 2;
    bool radio = type == 4 || type == 9;
    if (radio) {
        static const char* circ[12] = {"    XXXX    ", "  XX....XX  ", " X........X ", " X........X ",
                                       "X..........X", "X..........X", "X..........X", "X..........X",
                                       " X........X ", " X........X ", "  XX....XX  ", "    XXXX    "};
        for (int y = 0; y < 12; y++)
            for (int x = 0; x < 12; x++) {
                if (circ[y][x] == 'X') fillC(dc, Rect(x, by + y, x + 1, by + y + 1), 0);
                else if (circ[y][x] == '.') fillC(dc, Rect(x, by + y, x + 1, by + y + 1), 0xffffff);
            }
        if (c.check) fillC(dc, Rect(4, by + 3, 8, by + 9), 0), fillC(dc, Rect(3, by + 4, 9, by + 8), 0);
    } else {
        fillC(dc, Rect(0, by, box, by + box), 0xffffff);
        frameC(dc, Rect(0, by, box, by + box), 0);
        if (c.pressed) frameC(dc, Rect(1, by + 1, box - 1, by + box - 1), 0);
        if (c.check == 1) {
            for (int i = 0; i < box - 2; i++) {
                fillC(dc, Rect(1 + i, by + 1 + i, 2 + i, by + 2 + i), 0);
                fillC(dc, Rect(box - 2 - i, by + 1 + i, box - 1 - i, by + 2 + i), 0);
            }
        } else if (c.check == 2) fillC(dc, Rect(2, by + 2, box - 2, by + box - 2), 0x808080);
    }
    dc->textColor = disabled ? 0x808080 : 0;
    Rect tr(box + 4, 0, r.r, r.h());
    drawTextDC(dc, w->text, tr, 0x24);
    if (c.focused) {
        int tw = f->textWidth(w->text);
        focusRect(dc, Rect(tr.l - 1, (r.h() - f->height) / 2 - 1, tr.l + tw + 1, (r.h() + f->height) / 2 + 1));
    }
}

static uint32_t buttonProc(Wnd* w, uint16_t msg, uint16_t wp, uint32_t lp) {
    Control& c = *w->ctl;
    int type = w->style & 0x0f;
    switch (msg) {
        case WM_PAINT: paintButton(w); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_GETDLGCODE:
            if (type == 1) return 0x10;           // DLGC_DEFPUSHBUTTON
            if (type == 0) return 0x20;           // DLGC_UNDEFPUSHBUTTON
            if (type == 4 || type == 9) return 0x40;  // DLGC_RADIOBUTTON
            if (type == 7) return 0x100;          // DLGC_STATIC
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
            if (type == 7) return 0;
            c.tracking = true;
            c.pressed = true;
            g_sys.capture = w->h;
            setFocus(w->h);
            invalidate(w, nullptr, false);
            return 0;
        case WM_MOUSEMOVE:
            if (c.tracking) {
                int x = (int16_t)lp, y = (int16_t)(lp >> 16);
                bool in = Rect(0, 0, w->cr.w(), w->cr.h()).contains(x, y);
                if (in != c.pressed) { c.pressed = in; invalidate(w, nullptr, false); }
            }
            return 0;
        case WM_LBUTTONUP: {
            if (!c.tracking) return 0;
            c.tracking = false;
            if (g_sys.capture == w->h) g_sys.capture = 0;
            bool click = c.pressed;
            c.pressed = false;
            invalidate(w, nullptr, false);
            if (click) {
                if (type == 3) c.check = !c.check;
                else if (type == 6) c.check = (c.check + 1) % 3;
                else if (type == 9) {
                    // uncheck the others in the group
                    Wnd* p = wndGet(w->parent);
                    if (p)
                        for (uint16_t h : p->children) {
                            Wnd* o = wndGet(h);
                            if (o && o != w && o->ctl && o->ctl->kind == K_BUTTON && (o->style & 0x0f) == 9 && o->ctl->check) {
                                o->ctl->check = 0;
                                invalidate(o, nullptr, false);
                            }
                        }
                    c.check = 1;
                }
                notify(w, 0);
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wp == ' ' && !c.pressed) { c.pressed = true; invalidate(w, nullptr, false); }
            return 0;
        case WM_KEYUP:
            if (wp == ' ' && c.pressed) {
                c.pressed = false;
                invalidate(w, nullptr, false);
                if (type == 3) c.check = !c.check;
                notify(w, 0);
            }
            return 0;
        case WM_SETFOCUS: c.focused = true; invalidate(w, nullptr, false); return 0;
        case WM_KILLFOCUS: c.focused = false; c.pressed = false; invalidate(w, nullptr, false); return 0;
        case WM_ENABLE: invalidate(w, nullptr, true); return 0;
        case WM_SETTEXT: defWindowProc(w, msg, wp, lp); invalidate(w, nullptr, true); return 1;
        case WM_SETFONT: w->font = wp; if (lp) invalidate(w, nullptr, true); return 0;
        case 0x400: return (uint32_t)c.check;                               // BM_GETCHECK
        case 0x401: if (c.check != wp) { c.check = wp; invalidate(w, nullptr, false); } return 0;  // BM_SETCHECK
        case 0x402: return (uint32_t)(c.check | (c.pressed ? 4 : 0) | (c.focused ? 8 : 0));       // BM_GETSTATE
        case 0x403: c.pressed = wp != 0; invalidate(w, nullptr, false); return 0;                  // BM_SETSTATE
        case 0x404: w->style = (w->style & ~0xffffu) | wp; invalidate(w, nullptr, true); return 0;  // BM_SETSTYLE
    }
    return defWindowProc(w, msg, wp, lp);
}

// ---------------------------------------------------------------------------
// STATIC
static uint32_t staticProc(Wnd* w, uint16_t msg, uint16_t wp, uint32_t lp) {
    switch (msg) {
        case WM_PAINT: {
            CtlPaint cp(w, 6, true);
            DC* dc = cp.dc;
            Rect r(0, 0, w->cr.w(), w->cr.h());
            int type = w->style & 0x0f;
            if (type >= 4 && type <= 9) {
                static const uint32_t cols[3] = {0x000000, 0x808080, 0xffffff};
                if (type <= 6) fillC(dc, r, cols[type - 4]);
                else { fillRectDC(dc, r, cp.brush); frameC(dc, r, cols[type - 7]); }
                return 0;
            }
            fillRectDC(dc, r, cp.brush);
            dc->bkMode = 1;
            uint16_t fmt = 0x10;
            if (type == 1) fmt = 0x11;
            else if (type == 2) fmt = 0x12;
            else if (type == 0xb) fmt = 0x20;  // SS_SIMPLE
            else if (type == 0xc) fmt = 0x20;  // SS_LEFTNOWORDWRAP
            if (w->style & 0x80) fmt |= 0x800;
            if (!isEnabledDeep(w)) dc->textColor = 0x808080;
            drawTextDC(dc, w->text, r, fmt);
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_SETTEXT: defWindowProc(w, msg, wp, lp); invalidate(w, nullptr, true); return 1;
        case WM_SETFONT: w->font = wp; if (lp) invalidate(w, nullptr, true); return 0;
        case WM_NCHITTEST: return (uint32_t)-1;
        case WM_GETDLGCODE: return 0x100;
    }
    return defWindowProc(w, msg, wp, lp);
}

// ---------------------------------------------------------------------------
// EDIT
static bool isMulti(Wnd* w) { return w->style & 4; }

static FontInst* ctlFont(Wnd* w) {
    GdiObj* f = gdiGet(w->font, GdiType::Font);
    if (!f) f = gdiGet(stockObject(13), GdiType::Font);
    if (!f->font) f->font = fontCreate(f->logfont.data());
    return f->font.get();
}

static Rect editRect(Wnd* w) {
    Rect r(0, 0, w->cr.w(), w->cr.h());
    if (isMulti(w)) return Rect(r.l + 1, r.t, r.r - 1, r.b);
    return Rect(r.l + 2, r.t + 1, r.r - 2, r.b - 1);
}

static std::string displayText(Wnd* w, const std::string& s) {
    if (w->style & 0x20) return std::string(s.size(), '*');
    return s;
}

static void wrapLines(Wnd* w) {
    Control& c = *w->ctl;
    c.lines.clear();
    FontInst* f = ctlFont(w);
    const std::string& t = c.text;
    if (!isMulti(w)) { c.lines.push_back({0, (int)t.size()}); return; }
    int width = editRect(w).w();
    bool wrap = !(w->style & 0x80);  // ES_AUTOHSCROLL disables wrapping
    int i = 0, n = (int)t.size();
    while (true) {
        int lineStart = i;
        int lineEnd = i;
        while (lineEnd < n && t[lineEnd] != '\r' && t[lineEnd] != '\n') lineEnd++;
        // wrap [lineStart, lineEnd)
        int s = lineStart;
        while (true) {
            if (!wrap || f->textWidth(t.substr(s, lineEnd - s)) <= width) {
                c.lines.push_back({s, lineEnd - s});
                break;
            }
            int brk = -1, w2 = 0;
            for (int k = s; k < lineEnd; k++) {
                w2 += f->glyph((uint8_t)t[k]).adv;
                if (w2 > width) break;
                if (t[k] == ' ') brk = k;
            }
            if (brk < 0) {
                // hard break inside word
                int k = s, ww = 0;
                while (k < lineEnd) { ww += f->glyph((uint8_t)t[k]).adv; if (ww > width && k > s) break; k++; }
                c.lines.push_back({s, k - s});
                s = k;
            } else {
                c.lines.push_back({s, brk + 1 - s});
                s = brk + 1;
            }
            if (s >= lineEnd) { break; }
        }
        if (lineEnd >= n) break;
        i = lineEnd;
        if (t[i] == '\r') i++;
        if (i < n && t[i] == '\n') i++;
        if (i >= n) { c.lines.push_back({n, 0}); break; }
    }
    if (c.lines.empty()) c.lines.push_back({0, 0});
}

static int lineOf(Control& c, int pos) {
    for (int i = (int)c.lines.size() - 1; i >= 0; i--)
        if (pos >= c.lines[i].first) return i;
    return 0;
}

static int visibleLines(Wnd* w) {
    FontInst* f = ctlFont(w);
    return std::max(1, editRect(w).h() / std::max(1, f->height));
}

static void updateScroll(Wnd* w) {
    Control& c = *w->ctl;
    if (!isMulti(w)) return;
    int vis = visibleLines(w);
    int maxFirst = std::max(0, (int)c.lines.size() - vis);
    w->vscroll.min = 0;
    w->vscroll.max = std::max(0, (int)c.lines.size() - 1);
    if (c.firstLine > maxFirst) c.firstLine = maxFirst;
    w->vscroll.pos = c.firstLine;
    if (w->style & WS_VSCROLL) w->ncDirty = true;
}

static void caretPos(Wnd* w) {
    Control& c = *w->ctl;
    if (g_sys.focus != w->h) return;
    FontInst* f = ctlFont(w);
    Rect er = editRect(w);
    int ln = lineOf(c, c.selEnd);
    auto& L = c.lines[ln];
    int x = er.l + f->textWidth(displayText(w, c.text.substr(L.first, std::max(0, c.selEnd - L.first)))) - c.xoff;
    int y = er.t + (ln - c.firstLine) * f->height;
    g_sys.caretX = x;
    g_sys.caretY = y;
    g_sys.caretW = 1;
    g_sys.caretH = f->height;
}

static void ensureVisible(Wnd* w) {
    Control& c = *w->ctl;
    FontInst* f = ctlFont(w);
    int ln = lineOf(c, c.selEnd);
    int vis = visibleLines(w);
    if (isMulti(w)) {
        if (ln < c.firstLine) c.firstLine = ln;
        else if (ln >= c.firstLine + vis) c.firstLine = ln - vis + 1;
    } else {
        Rect er = editRect(w);
        int x = f->textWidth(displayText(w, c.text.substr(0, c.selEnd)));
        if (x - c.xoff > er.w() - 2) c.xoff = x - er.w() + er.w() / 3;
        if (x < c.xoff) c.xoff = std::max(0, x - er.w() / 3);
    }
    updateScroll(w);
    caretPos(w);
}

static void paintEdit(Wnd* w) {
    Control& c = *w->ctl;
    CtlPaint cp(w, 1, true);
    DC* dc = cp.dc;
    Rect r(0, 0, w->cr.w(), w->cr.h());
    fillRectDC(dc, r, cp.brush);
    if ((w->style & WS_BORDER) && !(w->style & WS_CHILD) == false && false) frameC(dc, r, 0);
    FontInst* f = ctlFont(w);
    Rect er = editRect(w);
    int vis = visibleLines(w);
    int a = std::min(c.selStart, c.selEnd), b = std::max(c.selStart, c.selEnd);
    bool showSel = g_sys.focus == w->h || (w->style & 0x100);
    uint32_t tc = dc->textColor;
    Region save;
    dc->bkMode = 1;
    for (int i = 0; i <= vis && c.firstLine + i < (int)c.lines.size(); i++) {
        auto L = c.lines[c.firstLine + i];
        std::string s = displayText(w, c.text.substr(L.first, L.second));
        while (!s.empty() && (s.back() == '\r' || s.back() == '\n')) s.pop_back();
        int y = er.t + i * f->height;
        int x = er.l - c.xoff;
        Rect lr(er.l, y, er.r, y + f->height);
        DC tmp = *dc;
        dc->hasClip = true;
        dc->clip = Region(lr.inter(er));
        dc->textColor = isEnabledDeep(w) ? tc : 0x808080;
        textOutDC(dc, x, y, s);
        if (showSel && b > a) {
            int s0 = std::max(a, L.first), s1 = std::min(b, L.first + (int)s.size());
            if (s1 > s0) {
                int x0 = x + f->textWidth(s.substr(0, s0 - L.first));
                int x1 = x + f->textWidth(s.substr(0, s1 - L.first));
                fillC(dc, Rect(x0, y, x1, y + f->height), 0x800000);
                uint32_t saveTc = dc->textColor;
                dc->textColor = 0xffffff;
                textOutDC(dc, x0, y, s.substr(s0 - L.first, s1 - s0));
                dc->textColor = saveTc;
            }
        }
        dc->hasClip = tmp.hasClip;
        dc->clip = tmp.clip;
    }
    caretPos(w);
}

static void editChanged(Wnd* w) {
    Control& c = *w->ctl;
    c.modified = true;
    wrapLines(w);
    ensureVisible(w);
    invalidate(w, nullptr, true);
    notify(w, 0x400);  // EN_UPDATE
    notify(w, 0x300);  // EN_CHANGE
}

static void replaceSel(Wnd* w, const std::string& ins, bool notifyChange = true) {
    Control& c = *w->ctl;
    int a = std::min(c.selStart, c.selEnd), b = std::max(c.selStart, c.selEnd);
    std::string s = ins;
    if (w->style & 8) for (auto& ch : s) ch = (char)toupper((unsigned char)ch);
    if (w->style & 0x10) for (auto& ch : s) ch = (char)tolower((unsigned char)ch);
    if (!isMulti(w)) s.erase(std::remove_if(s.begin(), s.end(), [](char ch) { return ch == '\r' || ch == '\n'; }), s.end());
    int room = c.limit - ((int)c.text.size() - (b - a));
    if ((int)s.size() > room) {
        s = s.substr(0, std::max(0, room));
        notify(w, 0x501);  // EN_MAXTEXT
    }
    c.text.replace(a, b - a, s);
    c.selStart = c.selEnd = a + (int)s.size();
    if (notifyChange) editChanged(w);
    else { wrapLines(w); ensureVisible(w); invalidate(w, nullptr, true); }
}

static int posFromPoint(Wnd* w, int x, int y) {
    Control& c = *w->ctl;
    FontInst* f = ctlFont(w);
    Rect er = editRect(w);
    int ln = isMulti(w) ? c.firstLine + (y - er.t) / std::max(1, f->height) : 0;
    ln = std::max(0, std::min((int)c.lines.size() - 1, ln));
    auto L = c.lines[ln];
    std::string s = c.text.substr(L.first, L.second);
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n')) s.pop_back();
    int px = x - er.l + c.xoff;
    int acc = 0;
    for (int i = 0; i < (int)s.size(); i++) {
        int gw = f->glyph((uint8_t)displayText(w, s.substr(i, 1))[0]).adv;
        if (px < acc + gw / 2) return L.first + i;
        acc += gw;
    }
    return L.first + (int)s.size();
}

static uint32_t editProc(Wnd* w, uint16_t msg, uint16_t wp, uint32_t lp) {
    Emu& e = *g_emu;
    Control& c = *w->ctl;
    bool ro = w->style & 0x800;
    switch (msg) {
        case WM_CREATE:
            c.text = w->text;
            wrapLines(w);
            updateScroll(w);
            return 0;
        case WM_PAINT: paintEdit(w); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_NCPAINT: {
            defWindowProc(w, msg, wp, lp);
            return 0;
        }
        case WM_SIZE: wrapLines(w); updateScroll(w); return 0;
        case WM_SETFONT: w->font = wp; wrapLines(w); updateScroll(w); if (lp) invalidate(w, nullptr, true); return 0;
        case WM_GETDLGCODE: return isMulti(w) ? (0x0001 | 0x0002 | 0x0004 | 0x0080) : (0x0001 | 0x0080 | 0x0008);
        case WM_SETTEXT:
            c.text = e.str(lp);
            w->text = c.text;
            c.selStart = c.selEnd = 0;
            c.firstLine = 0;
            c.xoff = 0;
            c.modified = false;
            wrapLines(w);
            updateScroll(w);
            caretPos(w);
            invalidate(w, nullptr, true);
            notify(w, 0x300);
            return 1;
        case WM_GETTEXT: e.wstr(lp, c.text, wp); return (uint32_t)std::min<size_t>(c.text.size(), wp ? wp - 1 : 0);
        case WM_GETTEXTLENGTH: return (uint32_t)c.text.size();
        case WM_SETFOCUS:
            g_sys.caretWnd = w->h;
            g_sys.caretHide = 0;
            caretPos(w);
            if (!isMulti(w)) { c.selStart = 0; c.selEnd = (int)c.text.size(); }
            invalidate(w, nullptr, false);
            notify(w, 0x100);
            return 0;
        case WM_KILLFOCUS:
            if (g_sys.caretWnd == w->h) { g_sys.caretWnd = 0; g_sys.caretHide = 1; }
            invalidate(w, nullptr, false);
            notify(w, 0x200);
            return 0;
        case WM_LBUTTONDOWN: {
            setFocus(w->h);
            int p = posFromPoint(w, (int16_t)lp, (int16_t)(lp >> 16));
            if (!(wp & 4)) c.selStart = p;
            c.selEnd = p;
            c.dragging = true;
            g_sys.capture = w->h;
            caretPos(w);
            invalidate(w, nullptr, false);
            return 0;
        }
        case WM_MOUSEMOVE:
            if (c.dragging) {
                int p = posFromPoint(w, (int16_t)lp, (int16_t)(lp >> 16));
                if (p != c.selEnd) { c.selEnd = p; ensureVisible(w); invalidate(w, nullptr, false); }
            }
            return 0;
        case WM_LBUTTONUP:
            c.dragging = false;
            if (g_sys.capture == w->h) g_sys.capture = 0;
            return 0;
        case WM_LBUTTONDBLCLK: {
            int p = posFromPoint(w, (int16_t)lp, (int16_t)(lp >> 16));
            int a = p, b = p;
            while (a > 0 && c.text[a - 1] != ' ' && c.text[a - 1] != '\n') a--;
            while (b < (int)c.text.size() && c.text[b] != ' ' && c.text[b] != '\r') b++;
            c.selStart = a;
            c.selEnd = b;
            invalidate(w, nullptr, false);
            return 0;
        }
        case WM_CHAR: {
            if (ro) return 0;
            uint8_t ch = (uint8_t)wp;
            if (ch == 8) {
                if (c.selStart == c.selEnd && c.selEnd > 0) {
                    c.selStart = c.selEnd - 1;
                    if (c.selStart > 0 && c.text[c.selStart] == '\n' && c.text[c.selStart - 1] == '\r') c.selStart--;
                }
                replaceSel(w, "");
                return 0;
            }
            if (ch == 13) {
                if (isMulti(w)) replaceSel(w, "\r\n");
                return 0;
            }
            if (ch == 9 || ch == 27 || ch < 32) return 0;
            replaceSel(w, std::string(1, (char)ch));
            return 0;
        }
        case WM_KEYDOWN: {
            bool shift = g_sys.keyState[0x10];
            int p = c.selEnd;
            int ln = lineOf(c, p);
            switch (wp) {
                case 0x25: p = std::max(0, p - 1); if (p > 0 && c.text[p] == '\n' && c.text[p - 1] == '\r') p--; break;
                case 0x27: if (p < (int)c.text.size()) { p++; if (p < (int)c.text.size() && c.text[p - 1] == '\r' && c.text[p] == '\n') p++; } break;
                case 0x24: p = c.lines[ln].first; break;
                case 0x23: { auto L = c.lines[ln]; p = L.first + L.second; while (p > L.first && (c.text[p - 1] == '\n' || c.text[p - 1] == '\r')) p--; break; }
                case 0x26: case 0x28: case 0x21: case 0x22: {
                    if (!isMulti(w)) return 0;
                    int d = wp == 0x26 ? -1 : wp == 0x28 ? 1 : wp == 0x21 ? -visibleLines(w) : visibleLines(w);
                    int nl = std::max(0, std::min((int)c.lines.size() - 1, ln + d));
                    FontInst* f = ctlFont(w);
                    int x = f->textWidth(c.text.substr(c.lines[ln].first, p - c.lines[ln].first));
                    Rect er = editRect(w);
                    p = posFromPoint(w, er.l + x - c.xoff, er.t + (nl - c.firstLine) * f->height);
                    if (nl < c.firstLine || nl >= c.firstLine + visibleLines(w)) {
                        c.firstLine = std::max(0, nl - (d < 0 ? 0 : visibleLines(w) - 1));
                        p = posFromPoint(w, er.l + x - c.xoff, er.t + (nl - c.firstLine) * f->height);
                    }
                    break;
                }
                case 0x2e:  // delete
                    if (ro) return 0;
                    if (c.selStart == c.selEnd && c.selEnd < (int)c.text.size()) {
                        c.selEnd++;
                        if (c.selEnd < (int)c.text.size() && c.text[c.selEnd - 1] == '\r' && c.text[c.selEnd] == '\n') c.selEnd++;
                    }
                    replaceSel(w, "");
                    return 0;
                default: return 0;
            }
            c.selEnd = p;
            if (!shift) c.selStart = p;
            ensureVisible(w);
            invalidate(w, nullptr, false);
            return 0;
        }
        case WM_VSCROLL: {
            int vis = visibleLines(w);
            int old = c.firstLine;
            switch (wp) {
                case 0: c.firstLine--; break;
                case 1: c.firstLine++; break;
                case 2: c.firstLine -= vis; break;
                case 3: c.firstLine += vis; break;
                case 4: case 5: c.firstLine = (int16_t)lp; break;
                case 6: c.firstLine = 0; break;
                case 7: c.firstLine = (int)c.lines.size(); break;
            }
            c.firstLine = std::max(0, std::min(c.firstLine, std::max(0, (int)c.lines.size() - vis)));
            updateScroll(w);
            if (old != c.firstLine) { invalidate(w, nullptr, true); notify(w, 0x602); }
            caretPos(w);
            return 0;
        }
        case 0x7fe0: return 0;
        case 0x400: {  // EM_GETSEL
            int a = std::min(c.selStart, c.selEnd), b = std::max(c.selStart, c.selEnd);
            return ((uint32_t)b << 16) | (uint16_t)a;
        }
        case 0x401: {  // EM_SETSEL (Win16: lParam = MAKELONG(start, end))
            int a = (int16_t)lp, b = (int16_t)(lp >> 16);
            int n = (int)c.text.size();
            if (a == -1) { c.selStart = c.selEnd; return 1; }
            if (b == -1 || b > n) b = n;
            if (a > n) a = n;
            if (a < 0) a = 0;
            c.selStart = a;
            c.selEnd = b;
            if (!wp) ensureVisible(w);
            invalidate(w, nullptr, false);
            return 1;
        }
        case 0x402: {  // EM_GETRECT
            Rect er = editRect(w);
            e.ww(lp, (uint16_t)er.l); e.ww(lp + 2, (uint16_t)er.t); e.ww(lp + 4, (uint16_t)er.r); e.ww(lp + 6, (uint16_t)er.b);
            return 0;
        }
        case 0x405: {  // EM_SCROLL
            editProc(w, WM_VSCROLL, wp, 0);
            return 1;
        }
        case 0x406: {  // EM_LINESCROLL: lParam = MAKELONG(vert, horz)
            c.firstLine = std::max(0, std::min((int)c.lines.size() - 1, c.firstLine + (int16_t)lp));
            updateScroll(w);
            invalidate(w, nullptr, true);
            caretPos(w);
            return 1;
        }
        case 0x408: return c.modified;                       // EM_GETMODIFY
        case 0x409: c.modified = wp != 0; return 0;          // EM_SETMODIFY
        case 0x40a: return (uint32_t)c.lines.size();         // EM_GETLINECOUNT
        case 0x40b: {                                        // EM_LINEINDEX
            int ln = (int16_t)wp;
            if (ln == -1) ln = lineOf(c, c.selEnd);
            if (ln < 0 || ln >= (int)c.lines.size()) return (uint32_t)-1;
            return (uint32_t)c.lines[ln].first;
        }
        case 0x411: {  // EM_LINELENGTH
            int pos = (int16_t)wp;
            int ln = pos < 0 ? lineOf(c, c.selEnd) : lineOf(c, pos);
            auto L = c.lines[ln];
            int len = L.second;
            while (len > 0 && (c.text[L.first + len - 1] == '\n' || c.text[L.first + len - 1] == '\r')) len--;
            return (uint32_t)len;
        }
        case 0x412: {  // EM_REPLACESEL
            replaceSel(w, e.str(lp));
            return 0;
        }
        case 0x414: {  // EM_GETLINE
            int ln = wp;
            if (ln < 0 || ln >= (int)c.lines.size()) return 0;
            auto L = c.lines[ln];
            std::string s = c.text.substr(L.first, L.second);
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
            uint16_t max = e.rw(lp);
            s = s.substr(0, max);
            e.wrbuf(lp, s.data(), s.size());
            return (uint32_t)s.size();
        }
        case 0x415: c.limit = wp ? wp : 30000; return 0;     // EM_LIMITTEXT
        case 0x416: return 0;                                // EM_CANUNDO
        case 0x417: return 0;                                // EM_UNDO
        case 0x418: return 1;                                // EM_FMTLINES
        case 0x419: {                                        // EM_LINEFROMCHAR
            int pos = (int16_t)wp;
            if (pos < 0) pos = std::min(c.selStart, c.selEnd);
            return (uint32_t)lineOf(c, pos);
        }
        case 0x41e: return (uint32_t)c.firstLine;            // EM_GETFIRSTVISIBLELINE
        case 0x41f:                                          // EM_SETREADONLY
            if (wp) w->style |= 0x800; else w->style &= ~0x800u;
            return 1;
    }
    return defWindowProc(w, msg, wp, lp);
}

// ---------------------------------------------------------------------------
// LISTBOX (minimal: single selection, sorted optional)
static uint32_t listProc(Wnd* w, uint16_t msg, uint16_t wp, uint32_t lp) {
    Emu& e = *g_emu;
    Control& c = *w->ctl;
    FontInst* f = ctlFont(w);
    int ih = f->height;
    int vis = std::max(1, w->cr.h() / ih);
    auto scrollUpdate = [&]() {
        w->vscroll.min = 0;
        w->vscroll.max = std::max(0, (int)c.items.size() - vis);
        c.top = std::max(0, std::min(c.top, w->vscroll.max));
        w->vscroll.pos = c.top;
        w->ncDirty = true;
    };
    switch (msg) {
        case WM_PAINT: {
            CtlPaint cp(w, 0, true);
            DC* dc = cp.dc;
            Rect r(0, 0, w->cr.w(), w->cr.h());
            fillRectDC(dc, r, cp.brush);
            dc->bkMode = 1;
            for (int i = 0; i < vis + 1 && c.top + i < (int)c.items.size(); i++) {
                int idx = c.top + i;
                Rect ir(0, i * ih, r.r, (i + 1) * ih);
                if (idx == c.cur) { fillC(dc, ir, 0x800000); dc->textColor = 0xffffff; }
                else dc->textColor = 0;
                drawTextDC(dc, c.items[idx], Rect(ir.l + 2, ir.t, ir.r, ir.b), 0x820);
            }
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_GETDLGCODE: return 0x0001;
        case WM_SETFONT: w->font = wp; return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK: {
            setFocus(w->h);
            int idx = c.top + (int16_t)(lp >> 16) / ih;
            if (idx >= 0 && idx < (int)c.items.size()) {
                c.cur = idx;
                invalidate(w, nullptr, true);
                if (w->style & 1) notify(w, 1);
                if (msg == WM_LBUTTONDBLCLK && (w->style & 1)) notify(w, 2);
            }
            return 0;
        }
        case WM_KEYDOWN: {
            int n = (int)c.items.size();
            if (!n) return 0;
            int old = c.cur;
            if (wp == 0x26) c.cur = std::max(0, c.cur - 1);
            else if (wp == 0x28) c.cur = std::min(n - 1, c.cur + 1);
            else return 0;
            if (c.cur < c.top) c.top = c.cur;
            if (c.cur >= c.top + vis) c.top = c.cur - vis + 1;
            scrollUpdate();
            if (old != c.cur) { invalidate(w, nullptr, true); if (w->style & 1) notify(w, 1); }
            return 0;
        }
        case WM_VSCROLL: {
            switch (wp) {
                case 0: c.top--; break;
                case 1: c.top++; break;
                case 2: c.top -= vis; break;
                case 3: c.top += vis; break;
                case 4: case 5: c.top = (int16_t)lp; break;
            }
            scrollUpdate();
            invalidate(w, nullptr, true);
            return 0;
        }
        case 0x401: {  // LB_ADDSTRING
            std::string s = e.str(lp);
            int at = (int)c.items.size();
            if (w->style & 2) {
                at = 0;
                while (at < (int)c.items.size() && upper(c.items[at]) < upper(s)) at++;
            }
            c.items.insert(c.items.begin() + at, s);
            scrollUpdate();
            invalidate(w, nullptr, true);
            return (uint32_t)at;
        }
        case 0x405: c.items.clear(); c.cur = -1; c.top = 0; scrollUpdate(); invalidate(w, nullptr, true); return 0;  // LB_RESETCONTENT
        case 0x407: c.cur = (int16_t)wp; invalidate(w, nullptr, true); return (uint32_t)c.cur;  // LB_SETCURSEL
        case 0x409: return (uint32_t)(int16_t)c.cur;                                            // LB_GETCURSEL
        case 0x40a: {  // LB_GETTEXT
            if (wp >= c.items.size()) return (uint32_t)-1;
            e.wstr(lp, c.items[wp], c.items[wp].size() + 1);
            return (uint32_t)c.items[wp].size();
        }
        case 0x40b: return wp < c.items.size() ? (uint32_t)c.items[wp].size() : (uint32_t)-1;  // LB_GETTEXTLEN
        case 0x40c: return (uint32_t)c.items.size();                                           // LB_GETCOUNT
    }
    return defWindowProc(w, msg, wp, lp);
}

// ---------------------------------------------------------------------------
// dialog window procedure
uint32_t defDlgProc(Wnd* w, uint16_t msg, uint16_t wp, uint32_t lp) {
    Emu& e = *g_emu;
    uint32_t r = 0;
    if (w->ctl && w->ctl->nativeDlg) r = w->ctl->nativeDlg(w, msg, wp, lp);
    else if (w->dlgProc) r = e.call16(w->dlgProc, {Emu::W(w->h), Emu::W(msg), Emu::W(wp), Emu::L(lp)}) & 0xffff;
    w = wndGet(w->h);
    if (!w) return 0;
    if (r) {
        if (msg == WM_CTLCOLOR) return r;
        return r;
    }
    switch (msg) {
        case WM_ERASEBKGND: {
            DC* dc = dcGet(wp);
            if (dc) fillRectDC(dc, Rect(0, 0, w->cr.w(), w->cr.h()), stockObject(0));
            return 1;
        }
        case WM_CLOSE: postMessage(w->h, WM_COMMAND, 2, 0); return 0;
        case WM_CTLCOLOR: return defWindowProc(w, msg, wp, lp);
        case WM_INITDIALOG: return 1;
        case WM_SETFOCUS:
            if (w->dlgFocusSave && wndGet(w->dlgFocusSave)) setFocus(w->dlgFocusSave);
            return 0;
        case WM_PAINT: {
            extern void defaultPaint(Wnd*);
            defaultPaint(w);
            return 0;
        }
    }
    return defWindowProc(w, msg, wp, lp);
}

uint32_t nativeControlProc(Wnd* w, uint16_t msg, uint16_t wp, uint32_t lp) {
    if (msg == 0xffff) {
        // allocate state
        w->ctl.reset(new Control());
        std::string n = upper(w->cls->name);
        if (n == "BUTTON") w->ctl->kind = K_BUTTON;
        else if (n == "STATIC") w->ctl->kind = K_STATIC;
        else if (n == "EDIT") w->ctl->kind = K_EDIT;
        else if (n == "LISTBOX") w->ctl->kind = K_LISTBOX;
        else if (n == "#32770") w->ctl->kind = K_DIALOG;
        if (w->ctl->kind == K_BUTTON && (w->style & 0x0f) == 1) {}
        return 0;
    }
    if (!w->ctl) return defWindowProc(w, msg, wp, lp);
    switch (w->ctl->kind) {
        case K_BUTTON: return buttonProc(w, msg, wp, lp);
        case K_STATIC: return staticProc(w, msg, wp, lp);
        case K_EDIT: return editProc(w, msg, wp, lp);
        case K_LISTBOX: return listProc(w, msg, wp, lp);
        case K_DIALOG: return defDlgProc(w, msg, wp, lp);
        default: return defWindowProc(w, msg, wp, lp);
    }
}

void setNativeDlg(Wnd* w, std::function<uint32_t(Wnd*, uint16_t, uint16_t, uint32_t)> fn) {
    if (w->ctl) w->ctl->nativeDlg = std::move(fn);
}

int buttonCheck(Wnd* w) { return (w && w->ctl) ? w->ctl->check : 0; }
void buttonSetCheck(Wnd* w, int v) {
    if (w && w->ctl && w->ctl->check != v) { w->ctl->check = v; invalidate(w, nullptr, false); }
}

void registerBuiltinClasses() {
    Emu& e = *g_emu;
    for (const char* name : {"BUTTON", "STATIC", "EDIT", "LISTBOX", "#32770"}) {
        auto c = std::make_unique<WndClass>();
        c->name = name;
        c->builtin = true;
        c->style = 8;  // CS_DBLCLKS
        c->wndProc = e.makeNativeProc(10, [](Emu& e, Args& a) {
            uint16_t h = a.w(), msg = a.w(), wp = a.w();
            uint32_t lp = a.l();
            Wnd* w = wndGet(h);
            e.retl(w ? nativeControlProc(w, msg, wp, lp) : 0);
        });
        g_nativeWndProcs[e.nativeIndex(c->wndProc)] = nativeControlProc;
        if (std::string(name) == "#32770") c->wndExtra = 30;  // DLGWINDOWEXTRA
        g_sys.classes[name] = std::move(c);
    }
}

}  // namespace w16
