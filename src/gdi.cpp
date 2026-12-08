// GDI: device contexts, drawing, bitmaps, palettes, regions, text output.
#include <algorithm>
#include <cmath>
#include <cstring>

#include "emu.h"
#include "win16.h"

namespace w16 {

Sys g_sys;

// ---------------------------------------------------------------------------
// Region
Rect Region::bounds() const {
    Rect b;
    for (auto& r : rects) b = b.unite(r);
    return b;
}
Region Region::intersect(const Rect& r) const {
    Region o;
    for (auto& x : rects) { Rect i = x.inter(r); if (!i.empty()) o.rects.push_back(i); }
    return o;
}
Region Region::intersect(const Region& b) const {
    Region o;
    for (auto& x : rects)
        for (auto& y : b.rects) { Rect i = x.inter(y); if (!i.empty()) o.rects.push_back(i); }
    return o;
}
Region Region::subtract(const Rect& c) const {
    Region o;
    for (auto& x : rects) {
        Rect i = x.inter(c);
        if (i.empty()) { o.rects.push_back(x); continue; }
        if (x.t < i.t) o.rects.push_back(Rect(x.l, x.t, x.r, i.t));
        if (i.b < x.b) o.rects.push_back(Rect(x.l, i.b, x.r, x.b));
        if (x.l < i.l) o.rects.push_back(Rect(x.l, i.t, i.l, i.b));
        if (i.r < x.r) o.rects.push_back(Rect(i.r, i.t, x.r, i.b));
    }
    return o;
}
Region Region::subtract(const Region& b) const {
    Region o = *this;
    for (auto& y : b.rects) o = o.subtract(y);
    return o;
}
Region Region::unite(const Region& b) const {
    Region o = *this;
    Region add = b.subtract(*this);
    o.rects.insert(o.rects.end(), add.rects.begin(), add.rects.end());
    return o;
}
Region Region::offset(int dx, int dy) const {
    Region o;
    for (auto& r : rects) o.rects.push_back(r.offset(dx, dy));
    return o;
}
bool Region::contains(int x, int y) const {
    for (auto& r : rects) if (r.contains(x, y)) return true;
    return false;
}
static void addSpan(Region& o, int y, int x0, int x1) {
    if (x1 <= x0) return;
    // merge with rect above if same span
    for (auto& r : o.rects)
        if (r.b == y && r.l == x0 && r.r == x1) { r.b = y + 1; return; }
    o.rects.push_back(Rect(x0, y, x1, y + 1));
}
Region Region::ellipse(const Rect& rc) {
    Region o;
    double cx = (rc.l + rc.r) / 2.0, cy = (rc.t + rc.b) / 2.0;
    double ax = rc.w() / 2.0, ay = rc.h() / 2.0;
    if (ax <= 0 || ay <= 0) return o;
    for (int y = rc.t; y < rc.b; y++) {
        double dy = (y + 0.5 - cy) / ay;
        if (fabs(dy) > 1) continue;
        double dx = ax * sqrt(1 - dy * dy);
        int x0 = (int)lround(cx - dx), x1 = (int)lround(cx + dx);
        addSpan(o, y, std::max(x0, rc.l), std::min(x1, rc.r));
    }
    return o;
}
Region Region::roundRect(const Rect& rc, int ew, int eh) {
    Region o;
    ew = std::min(ew, rc.w());
    eh = std::min(eh, rc.h());
    double rx = ew / 2.0, ry = eh / 2.0;
    for (int y = rc.t; y < rc.b; y++) {
        double inset = 0;
        double yy = y + 0.5;
        if (ry > 0) {
            double d = 0;
            if (yy < rc.t + ry) d = (rc.t + ry - yy) / ry;
            else if (yy > rc.b - ry) d = (yy - (rc.b - ry)) / ry;
            if (d > 1) continue;
            inset = rx - rx * sqrt(1 - d * d);
        }
        addSpan(o, y, rc.l + (int)lround(inset), rc.r - (int)lround(inset));
    }
    return o;
}
Region Region::polygon(const std::vector<std::pair<int, int>>& pts, bool winding) {
    Region o;
    if (pts.size() < 3) return o;
    int miny = 1 << 30, maxy = -(1 << 30);
    for (auto& p : pts) { miny = std::min(miny, p.second); maxy = std::max(maxy, p.second); }
    size_t n = pts.size();
    for (int y = miny; y < maxy; y++) {
        double sy = y + 0.5;
        std::vector<std::pair<double, int>> xs;
        for (size_t i = 0; i < n; i++) {
            auto a = pts[i], b = pts[(i + 1) % n];
            if (a.second == b.second) continue;
            int dir = a.second < b.second ? 1 : -1;
            double y0 = std::min(a.second, b.second), y1 = std::max(a.second, b.second);
            if (sy < y0 || sy >= y1) continue;
            double x = a.first + (sy - a.second) * (double)(b.first - a.first) / (b.second - a.second);
            xs.push_back({x, dir});
        }
        std::sort(xs.begin(), xs.end());
        if (!winding) {
            for (size_t i = 0; i + 1 < xs.size(); i += 2) addSpan(o, y, (int)lround(xs[i].first), (int)lround(xs[i + 1].first));
        } else {
            int wn = 0;
            for (size_t i = 0; i + 1 < xs.size(); i++) {
                wn += xs[i].second;
                if (wn) addSpan(o, y, (int)lround(xs[i].first), (int)lround(xs[i + 1].first));
            }
        }
    }
    return o;
}

// ---------------------------------------------------------------------------
// objects
uint16_t gdiAdd(std::unique_ptr<GdiObj> o) {
    uint16_t h;
    do { h = g_sys.nextGdi; g_sys.nextGdi += 4; if (g_sys.nextGdi < 0x2000) g_sys.nextGdi = 0x2000; } while (g_sys.objs.count(h) || g_sys.dcs.count(h));
    g_sys.objs[h] = std::move(o);
    return h;
}
GdiObj* gdiGetAny(uint16_t h) {
    auto it = g_sys.objs.find(h);
    return it == g_sys.objs.end() ? nullptr : it->second.get();
}
GdiObj* gdiGet(uint16_t h, GdiType t) {
    GdiObj* o = gdiGetAny(h);
    return o && o->type == t ? o : nullptr;
}
DC* dcGet(uint16_t h) {
    auto it = g_sys.dcs.find(h);
    return it == g_sys.dcs.end() ? nullptr : it->second.get();
}
uint16_t stockObject(int i) { return (i >= 0 && i < 20) ? g_sys.stock[i] : 0; }

static const uint8_t kStatic[20][3] = {
    {0, 0, 0}, {128, 0, 0}, {0, 128, 0}, {128, 128, 0}, {0, 0, 128}, {128, 0, 128}, {0, 128, 128},
    {192, 192, 192}, {192, 220, 192}, {166, 202, 240}, {255, 251, 240}, {160, 160, 164}, {128, 128, 128},
    {255, 0, 0}, {0, 255, 0}, {255, 255, 0}, {0, 0, 255}, {255, 0, 255}, {0, 255, 255}, {255, 255, 255}};

void setStaticColors() {
    for (int i = 0; i < 10; i++) g_sys.syspal[i] = {kStatic[i][0], kStatic[i][1], kStatic[i][2]};
    for (int i = 0; i < 10; i++) g_sys.syspal[246 + i] = {kStatic[10 + i][0], kStatic[10 + i][1], kStatic[10 + i][2]};
    g_sys.palChanged = true;
}

void gdiInitStock() {
    setStaticColors();
    for (int i = 10; i < 246; i++) g_sys.syspal[i] = {0, 0, 0};
    auto brush = [](uint32_t c, int style) {
        auto o = std::make_unique<GdiObj>();
        o->type = GdiType::Brush; o->stock = true; o->color = c; o->brushStyle = style;
        return gdiAdd(std::move(o));
    };
    auto pen = [](uint32_t c, int style) {
        auto o = std::make_unique<GdiObj>();
        o->type = GdiType::Pen; o->stock = true; o->color = c; o->penStyle = style;
        return gdiAdd(std::move(o));
    };
    auto font = [](int height, int weight, const char* face, int pitch) {
        auto o = std::make_unique<GdiObj>();
        o->type = GdiType::Font; o->stock = true;
        o->logfont.assign(50, 0);
        o->logfont[0] = (uint8_t)height; o->logfont[1] = (uint8_t)((unsigned)height >> 8);
        o->logfont[8] = (uint8_t)weight; o->logfont[9] = (uint8_t)(weight >> 8);
        o->logfont[17] = (uint8_t)pitch;
        strncpy((char*)&o->logfont[18], face, 31);
        o->font = fontCreate(o->logfont.data());
        return gdiAdd(std::move(o));
    };
    g_sys.stock[0] = brush(0xffffff, 0);
    g_sys.stock[1] = brush(0xc0c0c0, 0);
    g_sys.stock[2] = brush(0x808080, 0);
    g_sys.stock[3] = brush(0x404040, 0);
    g_sys.stock[4] = brush(0x000000, 0);
    g_sys.stock[5] = brush(0, 1);
    g_sys.stock[6] = pen(0xffffff, 0);
    g_sys.stock[7] = pen(0x000000, 0);
    g_sys.stock[8] = pen(0, 5);
    g_sys.stock[10] = font(12, 400, "Courier New", 0x31);
    g_sys.stock[11] = font(12, 400, "Courier New", 0x31);
    g_sys.stock[12] = font(13, 400, "MS Sans Serif", 0x22);
    g_sys.stock[13] = font(-12, 700, "System", 0x22);  // Windows 3.1 System font: bold, ~16px cell
    g_sys.stock[14] = g_sys.stock[13];
    g_sys.stock[16] = font(16, 400, "Courier New", 0x31);
    {
        auto o = std::make_unique<GdiObj>();
        o->type = GdiType::Palette; o->stock = true;
        for (int i = 0; i < 20; i++) o->pal.push_back({kStatic[i][0], kStatic[i][1], kStatic[i][2], 0});
        o->palMap.resize(20);
        for (int i = 0; i < 20; i++) o->palMap[i] = (uint8_t)(i < 10 ? i : 236 + i);
        g_sys.stock[15] = gdiAdd(std::move(o));
    }
}

FontInst* sysFont() { return gdiGet(g_sys.stock[13], GdiType::Font)->font.get(); }
FontInst* dlgFont() { return gdiGet(g_sys.stock[12], GdiType::Font)->font.get(); }

// ---------------------------------------------------------------------------
// colours
uint8_t nearestSysColor(int r, int g, int b) {
    int best = 0, bd = 1 << 30;
    for (int i = 0; i < 256; i++) {
        auto& c = g_sys.syspal[i];
        int dr = c[0] - r, dg = c[1] - g, db = c[2] - b;
        int d = dr * dr * 3 + dg * dg * 4 + db * db * 2;
        if (d < bd) { bd = d; best = i; if (!d) break; }
    }
    return (uint8_t)best;
}

static GdiObj* dcPalette(DC* dc) {
    GdiObj* p = dc ? gdiGet(dc->palette, GdiType::Palette) : nullptr;
    return p ? p : gdiGet(g_sys.stock[15], GdiType::Palette);
}

uint8_t colorToIndex(DC* dc, uint32_t c) {
    uint8_t type = (uint8_t)(c >> 24);
    if (type == 1) {
        GdiObj* p = dcPalette(dc);
        uint16_t i = (uint16_t)c;
        if (i < p->palMap.size()) return p->palMap[i];
        return 0;
    }
    int r = c & 0xff, g = (c >> 8) & 0xff, b = (c >> 16) & 0xff;
    if (type == 2) {
        GdiObj* p = dcPalette(dc);
        int best = 0, bd = 1 << 30;
        for (size_t i = 0; i < p->pal.size(); i++) {
            int dr = p->pal[i][0] - r, dg = p->pal[i][1] - g, db = p->pal[i][2] - b;
            int d = dr * dr + dg * dg + db * db;
            if (d < bd) { bd = d; best = (int)i; }
        }
        return best < (int)p->palMap.size() ? p->palMap[best] : 0;
    }
    if (dc && dc->memory) {
        GdiObj* bm = gdiGet(dc->bitmap, GdiType::Bitmap);
        if (bm && bm->bpp == 1) return (r + g + b) >= 384 ? 1 : 0;
    }
    return nearestSysColor(r, g, b);
}

// ---------------------------------------------------------------------------
// drawing surfaces
struct Surf {
    uint8_t* px = nullptr;
    int w = 0, h = 0;
    bool mono = false;
    int ox = 0, oy = 0;  // DC origin in surface coords
    Region clip;         // surface coords
    bool ok() const { return px != nullptr; }
};

static Surf surfOf(DC* dc) {
    Surf s;
    if (!dc) return s;
    if (dc->memory) {
        GdiObj* bm = gdiGet(dc->bitmap, GdiType::Bitmap);
        if (!bm || bm->bits.empty()) return s;
        s.px = bm->bits.data();
        s.w = bm->bw;
        s.h = bm->bh;
        s.mono = bm->bpp == 1;
        s.clip = Region(Rect(0, 0, s.w, s.h));
        if (dc->hasClip) s.clip = s.clip.intersect(dc->clip);
        return s;
    }
    Wnd* w = wndGet(dc->hwnd);
    s.px = g_sys.screen.data();
    s.w = Sys::W;
    s.h = Sys::H;
    if (!w) {  // screen DC
        s.clip = Region(Rect(0, 0, s.w, s.h));
        if (dc->hasClip) s.clip = s.clip.intersect(dc->clip);
        return s;
    }
    Rect base = dc->clientArea ? w->cr : w->wr;
    s.ox = base.l;
    s.oy = base.t;
    s.clip = visibleRegion(w, dc->clientArea);
    if (dc->hasPaintRgn) s.clip = s.clip.intersect(dc->paintRgn);
    if (dc->hasClip) s.clip = s.clip.intersect(dc->clip.offset(s.ox, s.oy));
    return s;
}

static inline uint8_t rop2(int rop, uint8_t p, uint8_t d, bool mono) {
    uint8_t m = mono ? 1 : 0xff;
    switch (rop) {
        case 1: return 0;
        case 2: return (uint8_t)(~(p | d) & m);
        case 3: return (uint8_t)(d & ~p & m);
        case 4: return (uint8_t)(~p & m);
        case 5: return (uint8_t)(p & ~d & m);
        case 6: return (uint8_t)(~d & m);
        case 7: return (uint8_t)((p ^ d) & m);
        case 8: return (uint8_t)(~(p & d) & m);
        case 9: return (uint8_t)(p & d);
        case 10: return (uint8_t)(~(p ^ d) & m);
        case 11: return d;
        case 12: return (uint8_t)((d | ~p) & m);
        case 14: return (uint8_t)((p | ~d) & m);
        case 15: return (uint8_t)(p | d);
        case 16: return m;
        default: return p;
    }
}

static void fillSurf(Surf& s, const Rect& r0, uint8_t color, int rop = 13) {
    for (auto& cr : s.clip.rects) {
        Rect r = r0.inter(cr).inter(Rect(0, 0, s.w, s.h));
        if (r.empty()) continue;
        for (int y = r.t; y < r.b; y++) {
            uint8_t* row = s.px + y * s.w;
            if (rop == 13) memset(row + r.l, color, r.w());
            else for (int x = r.l; x < r.r; x++) row[x] = rop2(rop, color, row[x], s.mono);
        }
    }
}

static inline void plot(Surf& s, int x, int y, uint8_t c, int rop) {
    if (x < 0 || y < 0 || x >= s.w || y >= s.h) return;
    if (!s.clip.contains(x, y)) return;
    uint8_t& d = s.px[y * s.w + x];
    d = rop == 13 ? c : rop2(rop, c, d, s.mono);
}

void fillRectScreen(const Rect& r, uint8_t color) {
    Surf s;
    s.px = g_sys.screen.data(); s.w = Sys::W; s.h = Sys::H;
    s.clip = Region(Rect(0, 0, s.w, s.h));
    fillSurf(s, r, color);
}

void frameRectScreen(const Rect& r, uint8_t c) {
    fillRectScreen(Rect(r.l, r.t, r.r, r.t + 1), c);
    fillRectScreen(Rect(r.l, r.b - 1, r.r, r.b), c);
    fillRectScreen(Rect(r.l, r.t, r.l + 1, r.b), c);
    fillRectScreen(Rect(r.r - 1, r.t, r.r, r.b), c);
}

static uint8_t brushIndex(DC* dc, GdiObj* br) { return colorToIndex(dc, br->color); }

void fillRectDC(DC* dc, const Rect& r, uint16_t hbr) {
    GdiObj* br = gdiGet(hbr, GdiType::Brush);
    if (!br && hbr > 0 && hbr <= 21) {
        // COLOR_xxx + 1 system colour brush
        static const uint32_t sysc[21] = {0xc0c0c0, 0x808000, 0x800000, 0x808080, 0xffffff, 0xffffff, 0x000000, 0x000000,
                                          0x000000, 0xffffff, 0xc0c0c0, 0xc0c0c0, 0xffffff, 0x800000, 0xffffff, 0xc0c0c0,
                                          0x808080, 0x808080, 0x000000, 0xc0c0c0, 0xffffff};
        Surf s = surfOf(dc);
        if (!s.ok()) return;
        fillSurf(s, r.offset(s.ox, s.oy), colorToIndex(dc, sysc[hbr - 1]));
        return;
    }
    if (!br || br->brushStyle == 1) return;
    Surf s = surfOf(dc);
    if (!s.ok()) return;
    fillSurf(s, r.offset(s.ox, s.oy), brushIndex(dc, br));
}

// ---------------------------------------------------------------------------
// lines and shapes
static void lineSurf(Surf& s, int x0, int y0, int x1, int y1, uint8_t c, int rop, int width, int style) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    int step = 0;
    for (;;) {
        if (x0 == x1 && y0 == y1) break;  // last point excluded (Windows semantics)
        bool on = true;
        if (style == 1) on = (step % 24) < 18;       // dash
        else if (style == 2) on = (step % 6) < 3;    // dot
        else if (style == 3) on = (step % 30) < 18 || ((step % 30) >= 24 && (step % 30) < 27);
        if (on) {
            if (width <= 1) plot(s, x0, y0, c, rop);
            else {
                int h = width / 2;
                for (int yy = -h; yy < width - h; yy++)
                    for (int xx = -h; xx < width - h; xx++) plot(s, x0 + xx, y0 + yy, c, rop);
            }
        }
        step++;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static void penLine(DC* dc, Surf& s, int x0, int y0, int x1, int y1) {
    GdiObj* pen = gdiGet(dc->pen, GdiType::Pen);
    if (!pen || pen->penStyle == 5) return;
    lineSurf(s, x0 + s.ox, y0 + s.oy, x1 + s.ox, y1 + s.oy, colorToIndex(dc, pen->color), dc->rop2, pen->penWidth,
             pen->penStyle);
}

static void fillRegionSurf(DC* dc, Surf& s, const Region& rgn, uint16_t hbr) {
    GdiObj* br = gdiGet(hbr, GdiType::Brush);
    if (!br || br->brushStyle == 1) return;
    uint8_t c = brushIndex(dc, br);
    for (auto& r : rgn.rects) fillSurf(s, r.offset(s.ox, s.oy), c, dc->rop2);
}

static void outlineRegion(DC* dc, Surf& s, const Region& rgn) {
    GdiObj* pen = gdiGet(dc->pen, GdiType::Pen);
    if (!pen || pen->penStyle == 5) return;
    uint8_t c = colorToIndex(dc, pen->color);
    Rect b = rgn.bounds();
    for (int y = b.t; y < b.b; y++)
        for (int x = b.l; x < b.r; x++) {
            if (!rgn.contains(x, y)) continue;
            bool edge = !rgn.contains(x - 1, y) || !rgn.contains(x + 1, y) || !rgn.contains(x, y - 1) || !rgn.contains(x, y + 1);
            if (edge) plot(s, x + s.ox, y + s.oy, c, dc->rop2);
        }
}

// ---------------------------------------------------------------------------
// text
FontInst* dcFont(DC* dc) {
    GdiObj* f = dc ? gdiGet(dc->font, GdiType::Font) : nullptr;
    if (!f) f = gdiGet(g_sys.stock[13], GdiType::Font);
    if (!f->font) f->font = fontCreate(f->logfont.data());
    return f->font.get();
}

static void drawGlyphs(Surf& s, int x, int y, const std::string& str, FontInst* f, uint8_t color, bool mono) {
    int pen = x;
    for (unsigned char ch : str) {
        const Glyph& g = f->glyph(ch);
        int gx = pen + g.left, gy = y + f->ascent - g.top;
        for (int j = 0; j < g.h; j++)
            for (int i = 0; i < g.w; i++)
                if (g.px[j * g.w + i]) plot(s, gx + i, gy + j, mono ? (color ? 1 : 0) : color, 13);
        pen += g.adv;
    }
    if (f->underline || f->strike) {
        int w = pen - x;
        int uy = f->underline ? y + f->ascent + 1 : y + f->ascent - f->ascent / 3;
        for (int i = 0; i < w; i++) plot(s, x + i, uy, color, 13);
    }
}

void drawTextScreen(int x, int y, const std::string& str, uint8_t color, FontInst* f, const Rect& clip) {
    Surf s;
    s.px = g_sys.screen.data(); s.w = Sys::W; s.h = Sys::H;
    s.clip = Region(clip);
    drawGlyphs(s, x, y, str, f, color, false);
}

void textOutDC(DC* dc, int x, int y, const std::string& str) {
    Surf s = surfOf(dc);
    if (!s.ok()) return;
    FontInst* f = dcFont(dc);
    int w = f->textWidth(str);
    if (dc->textAlign & 1) { x = dc->curX; y = dc->curY; }
    int ha = dc->textAlign & 6, va = dc->textAlign & 24;
    if (ha == 2) x -= w;
    else if (ha == 6) x -= w / 2;
    if (va == 8) y -= f->height;
    else if (va == 24) y -= f->ascent;
    if (dc->textAlign & 1) dc->curX = (ha == 2) ? x : x + w;
    if (dc->bkMode == 2) fillSurf(s, Rect(x, y, x + w, y + f->height).offset(s.ox, s.oy), colorToIndex(dc, dc->bkColor));
    drawGlyphs(s, x + s.ox, y + s.oy, str, f, colorToIndex(dc, dc->textColor), s.mono);
}

// Draws text with DrawText semantics. Returns height.
int drawTextDC(DC* dc, const std::string& text, Rect rc, uint16_t fmt) {
    FontInst* f = dcFont(dc);
    bool prefix = !(fmt & 0x800);
    int lh = f->height + ((fmt & 0x200) ? f->extLeading : 0);
    struct Line { std::string s; int underlineIdx = -1; };
    std::vector<Line> lines;
    auto stripPrefix = [&](const std::string& in, int& ul) {
        std::string o;
        ul = -1;
        for (size_t i = 0; i < in.size(); i++) {
            if (prefix && in[i] == '&') {
                if (i + 1 < in.size() && in[i + 1] == '&') { o.push_back('&'); i++; continue; }
                ul = (int)o.size();
                continue;
            }
            o.push_back(in[i] == '\t' ? ' ' : in[i]);
        }
        return o;
    };
    std::vector<std::string> paras;
    if (fmt & 0x20) paras.push_back(text);
    else {
        std::string cur;
        for (size_t i = 0; i < text.size(); i++) {
            if (text[i] == '\r') { if (i + 1 < text.size() && text[i + 1] == '\n') i++; paras.push_back(cur); cur.clear(); }
            else if (text[i] == '\n') { paras.push_back(cur); cur.clear(); }
            else cur.push_back(text[i]);
        }
        paras.push_back(cur);
    }
    int maxw = 0;
    for (auto& p : paras) {
        int ul;
        std::string s = stripPrefix(p, ul);
        if ((fmt & 0x10) && !(fmt & 0x20)) {
            // word wrap
            size_t start = 0;
            while (start <= s.size()) {
                size_t end = s.size();
                if (f->textWidth(s.substr(start)) > rc.w()) {
                    size_t lastBreak = std::string::npos;
                    for (size_t i = start; i < s.size(); i++) {
                        if (s[i] == ' ') {
                            if (f->textWidth(s.substr(start, i - start)) > rc.w()) break;
                            lastBreak = i;
                        }
                    }
                    if (lastBreak == std::string::npos) {
                        // no break fits: break at a space after anyway (word longer than line)
                        size_t sp = s.find(' ', start);
                        end = sp == std::string::npos ? s.size() : sp;
                    } else end = lastBreak;
                }
                Line l;
                l.s = s.substr(start, end - start);
                if (ul >= (int)start && ul < (int)end) l.underlineIdx = ul - (int)start;
                lines.push_back(l);
                maxw = std::max(maxw, f->textWidth(l.s));
                if (end >= s.size()) break;
                start = end + 1;
                while (start < s.size() && s[start] == ' ') start++;
            }
        } else {
            Line l;
            l.s = s;
            l.underlineIdx = ul;
            lines.push_back(l);
            maxw = std::max(maxw, f->textWidth(s));
        }
    }
    int total = (int)lines.size() * lh;
    if (fmt & 0x400) return total;  // DT_CALCRECT handled by caller
    Surf s = surfOf(dc);
    if (!s.ok()) return total;
    int y = rc.t;
    if (fmt & 0x20) {
        if (fmt & 4) y = rc.t + (rc.h() - f->height) / 2;
        else if (fmt & 8) y = rc.b - f->height;
    }
    Region saveClip = s.clip;
    if (!(fmt & 0x100)) s.clip = s.clip.intersect(rc.offset(s.ox, s.oy));
    uint8_t tc = colorToIndex(dc, dc->textColor);
    for (auto& l : lines) {
        int w = f->textWidth(l.s);
        int x = rc.l;
        if (fmt & 1) x = rc.l + (rc.w() - w) / 2;
        else if (fmt & 2) x = rc.r - w;
        if (dc->bkMode == 2) fillSurf(s, Rect(x, y, x + w, y + f->height).offset(s.ox, s.oy), colorToIndex(dc, dc->bkColor));
        drawGlyphs(s, x + s.ox, y + s.oy, l.s, f, tc, s.mono);
        if (l.underlineIdx >= 0 && l.underlineIdx < (int)l.s.size()) {
            int ux = x + f->textWidth(l.s.substr(0, l.underlineIdx));
            int uw = f->textWidth(l.s.substr(l.underlineIdx, 1));
            for (int i = 0; i < uw; i++) plot(s, ux + i + s.ox, y + f->ascent + 1 + s.oy, tc, 13);
        }
        y += lh;
    }
    s.clip = saveClip;
    return total;
}

// ---------------------------------------------------------------------------
// DC management
uint16_t dcCreateForWindow(uint16_t hwnd, bool client, bool paint) {
    auto dc = std::make_unique<DC>();
    dc->hwnd = hwnd;
    dc->clientArea = client;
    dc->paint = paint;
    dc->pen = g_sys.stock[7];
    dc->brush = g_sys.stock[0];
    dc->font = g_sys.stock[13];
    dc->palette = g_sys.stock[15];
    uint16_t h;
    do { h = g_sys.nextGdi; g_sys.nextGdi += 4; } while (g_sys.objs.count(h) || g_sys.dcs.count(h));
    dc->h = h;
    g_sys.dcs[h] = std::move(dc);
    return h;
}

void dcRelease(uint16_t hdc) {
    DC* dc = dcGet(hdc);
    if (!dc) return;
    if (dc->memory) {
        GdiObj* bm = gdiGet(dc->bitmap, GdiType::Bitmap);
        if (bm) bm->selectedIn = 0;
    }
    g_sys.dcs.erase(hdc);
}

// ---------------------------------------------------------------------------
// palettes
static void realize(DC* dc, GdiObj* pal) {
    if (!pal || pal->stock) return;
    pal->palMap.assign(pal->pal.size(), 0);
    // Foreground realization: static colours collapse unless PC_NOCOLLAPSE/PC_RESERVED; other entries are
    // assigned to free system slots 10..245 in order.
    int next = 10;
    bool changed = false;
    for (size_t i = 0; i < pal->pal.size(); i++) {
        auto& e = pal->pal[i];
        uint8_t flags = e[3];
        if (flags & 0x02) {  // PC_EXPLICIT
            pal->palMap[i] = (uint8_t)(e[0] | (e[1] << 8));
            continue;
        }
        if (!(flags & 0x05)) {
            // try exact static colour match
            int found = -1;
            for (int k : {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 246, 247, 248, 249, 250, 251, 252, 253, 254, 255}) {
                auto& c = g_sys.syspal[k];
                if (c[0] == e[0] && c[1] == e[1] && c[2] == e[2]) { found = k; break; }
            }
            if (found >= 0) { pal->palMap[i] = (uint8_t)found; continue; }
            // reuse an entry already allocated for this palette with the same colour
            bool reused = false;
            for (size_t j = 0; j < i; j++) {
                auto& o = pal->pal[j];
                if (!(o[3] & 0x07) && o[0] == e[0] && o[1] == e[1] && o[2] == e[2] && pal->palMap[j] >= 10 && pal->palMap[j] < 246) {
                    pal->palMap[i] = pal->palMap[j];
                    reused = true;
                    break;
                }
            }
            if (reused) continue;
        }
        if (next < 246) {
            auto& c = g_sys.syspal[next];
            if (c[0] != e[0] || c[1] != e[1] || c[2] != e[2]) changed = true;
            c = {e[0], e[1], e[2]};
            pal->palMap[i] = (uint8_t)next++;
        } else {
            pal->palMap[i] = nearestSysColor(e[0], e[1], e[2]);
        }
    }
    if (changed) g_sys.palChanged = true;
    g_sys.realizedPalette = 0;
    (void)dc;
}

// ---------------------------------------------------------------------------
// raster ops
static inline uint8_t rop3(uint8_t code, uint8_t p, uint8_t s, uint8_t d) {
    uint8_t r = 0;
    for (int bit = 0; bit < 8; bit++) {
        int pb = (p >> bit) & 1, sb = (s >> bit) & 1, db = (d >> bit) & 1;
        int idx = (pb << 2) | (sb << 1) | db;
        r |= (uint8_t)(((code >> idx) & 1) << bit);
    }
    return r;
}

static bool usesSource(uint8_t code) { return ((code >> 2) & 0x33) != (code & 0x33); }
static bool usesPattern(uint8_t code) { return ((code >> 4) & 0x0f) != (code & 0x0f); }

// Generic blit of a source pixel fetcher into a DC.
template <typename Fetch>
static void blitInto(DC* dst, int dx, int dy, int dw, int dh, uint32_t rop, Fetch fetch, int sw, int sh, int sx0, int sy0,
                     bool hasSrc) {
    Surf s = surfOf(dst);
    if (!s.ok()) return;
    uint8_t code = (uint8_t)(rop >> 16);
    uint8_t pat = 0;
    if (usesPattern(code)) {
        GdiObj* br = gdiGet(dst->brush, GdiType::Brush);
        pat = br && br->brushStyle != 1 ? colorToIndex(dst, br->color) : 0;
    }
    if (dw == 0 || dh == 0) return;
    int adw = abs(dw), adh = abs(dh);
    int ox = dw < 0 ? dx + dw : dx, oy = dh < 0 ? dy + dh : dy;
    Rect dr = Rect(ox, oy, ox + adw, oy + adh).offset(s.ox, s.oy);
    for (auto& cr : s.clip.rects) {
        Rect r = dr.inter(cr).inter(Rect(0, 0, s.w, s.h));
        if (r.empty()) continue;
        for (int y = r.t; y < r.b; y++) {
            int ry = y - dr.t;
            if (dh < 0) ry = adh - 1 - ry;
            int syy = hasSrc ? sy0 + (int)((int64_t)ry * sh / adh) : 0;
            uint8_t* row = s.px + y * s.w;
            for (int x = r.l; x < r.r; x++) {
                int rx = x - dr.l;
                if (dw < 0) rx = adw - 1 - rx;
                uint8_t sv = 0;
                bool valid = true;
                if (hasSrc) sv = fetch(sx0 + (int)((int64_t)rx * sw / adw), syy, valid);
                if (!valid) continue;
                uint8_t& d = row[x];
                switch (code) {
                    case 0xcc: d = sv; break;
                    case 0xf0: d = pat; break;
                    case 0x00: d = 0; break;
                    case 0xff: d = s.mono ? 1 : 0xff; break;
                    case 0x55: d = (uint8_t)(~d & (s.mono ? 1 : 0xff)); break;
                    case 0x88: d = sv & d; break;
                    case 0xee: d = sv | d; break;
                    case 0x66: d = sv ^ d; break;
                    default: d = rop3(code, pat, sv, d); if (s.mono) d &= 1; break;
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------
// DIBs
struct DibInfo {
    int w = 0, h = 0, bpp = 0;
    bool topDown = false;
    uint32_t compression = 0;
    int stride = 0;
    std::vector<uint8_t> colorMap;  // per colour-table entry -> destination index
    uint32_t bitsLin = 0;
};

static bool parseDib(Emu& e, DC* dc, uint32_t bmi, uint32_t bits, uint16_t usage, DibInfo& di) {
    uint32_t hsz = e.rd(bmi);
    if (hsz == 12) {
        di.w = e.rw(bmi + 4);
        di.h = (int16_t)e.rw(bmi + 6);
        di.bpp = e.rw(bmi + 10);
    } else {
        di.w = (int32_t)e.rd(bmi + 4);
        di.h = (int32_t)e.rd(bmi + 8);
        di.bpp = e.rw(bmi + 14);
        di.compression = e.rd(bmi + 16);
    }
    di.topDown = di.h < 0;
    di.h = abs(di.h);
    if (di.bpp != 1 && di.bpp != 4 && di.bpp != 8 && di.bpp != 24) return false;
    di.stride = ((di.w * di.bpp + 31) / 32) * 4;
    int ncolors = 0;
    if (di.bpp <= 8) {
        uint32_t used = hsz >= 36 ? e.rd(bmi + 32) : 0;
        ncolors = used ? (int)used : (1 << di.bpp);
    }
    uint32_t ct = bmi + hsz;
    bool mono = false;
    if (dc && dc->memory) {
        GdiObj* bm = gdiGet(dc->bitmap, GdiType::Bitmap);
        mono = bm && bm->bpp == 1;
    }
    di.colorMap.resize(256);
    for (int i = 0; i < ncolors && i < 256; i++) {
        if (usage == 1) {
            uint16_t idx = e.rw(ct + 2 * i);
            di.colorMap[i] = colorToIndex(dc, 0x01000000u | idx);
        } else {
            uint8_t b = e.rb(ct + (hsz == 12 ? 3 : 4) * i), g = e.rb(ct + (hsz == 12 ? 3 : 4) * i + 1),
                    r = e.rb(ct + (hsz == 12 ? 3 : 4) * i + 2);
            di.colorMap[i] = mono ? ((r + g + b) >= 384 ? 1 : 0) : nearestSysColor(r, g, b);
        }
    }
    di.bitsLin = e.lin(bits);
    return true;
}

static uint8_t dibPixel(Emu& e, const DibInfo& di, int x, int y, bool& valid) {
    if (x < 0 || y < 0 || x >= di.w || y >= di.h) { valid = false; return 0; }
    int row = di.topDown ? y : di.h - 1 - y;
    uint32_t a = di.bitsLin + (uint32_t)row * di.stride;
    switch (di.bpp) {
        case 8: return di.colorMap[e.mem->rb(a + x)];
        case 4: { uint8_t b = e.mem->rb(a + x / 2); return di.colorMap[(x & 1) ? (b & 15) : (b >> 4)]; }
        case 1: { uint8_t b = e.mem->rb(a + x / 8); return di.colorMap[(b >> (7 - (x & 7))) & 1]; }
        case 24: { uint32_t p = a + x * 3; return nearestSysColor(e.mem->rb(p + 2), e.mem->rb(p + 1), e.mem->rb(p)); }
    }
    return 0;
}

// ---------------------------------------------------------------------------
// window visibility
Region visibleRegion(Wnd* w, bool client) {
    Region r(client ? w->cr : w->wr);
    if (!isVisible(w)) return Region();
    // clip to ancestors' client areas
    Wnd* cur = w;
    while (cur->parent && (cur->style & WS_CHILD)) {
        Wnd* p = wndGet(cur->parent);
        if (!p) break;
        r = r.intersect(p->cr);
        // siblings above cur (only clipped with WS_CLIPSIBLINGS, as in Windows)
        if (cur->style & WS_CLIPSIBLINGS) {
            for (uint16_t sh : p->children) {
                if (sh == cur->h) break;
                Wnd* sw = wndGet(sh);
                if (sw && isVisible(sw)) r = r.subtract(sw->wr);
            }
        }
        cur = p;
    }
    // top-level windows above cur
    Wnd* desk = wndGet(g_sys.desktop);
    if (desk) {
        for (uint16_t sh : desk->children) {
            if (sh == cur->h) break;
            Wnd* sw = wndGet(sh);
            if (sw && isVisible(sw)) r = r.subtract(sw->wr);
        }
    }
    // own children
    if (client || (w->style & WS_CLIPCHILDREN)) {
        for (uint16_t ch : w->children) {
            Wnd* cw = wndGet(ch);
            if (cw && isVisible(cw) && (w->style & WS_CLIPCHILDREN)) r = r.subtract(cw->wr);
        }
    }
    return r.intersect(Rect(0, 0, Sys::W, Sys::H));
}

// ---------------------------------------------------------------------------
// API
static Rect readRect(Emu& e, uint32_t p) {
    return Rect((int16_t)e.rw(p), (int16_t)e.rw(p + 2), (int16_t)e.rw(p + 4), (int16_t)e.rw(p + 6));
}

static uint16_t selectObject(DC* dc, uint16_t h) {
    GdiObj* o = gdiGetAny(h);
    if (!dc || !o) return 0;
    uint16_t old = 0;
    switch (o->type) {
        case GdiType::Pen: old = dc->pen; dc->pen = h; break;
        case GdiType::Brush: old = dc->brush; dc->brush = h; break;
        case GdiType::Font: old = dc->font; dc->font = h; break;
        case GdiType::Bitmap: {
            if (!dc->memory) return 0;
            GdiObj* ob = gdiGet(dc->bitmap, GdiType::Bitmap);
            if (ob) ob->selectedIn = 0;
            old = dc->bitmap;
            dc->bitmap = h;
            o->selectedIn = dc->h;
            break;
        }
        case GdiType::Region: {
            dc->hasClip = true;
            dc->clip = o->rgn;
            return 2;  // SIMPLEREGION
        }
        default: return 0;
    }
    return old;
}

static void writeTextMetrics(Emu& e, uint32_t p, FontInst* f) {
    uint8_t tm[31] = {};
    auto put = [&](int o, int v) { tm[o] = (uint8_t)v; tm[o + 1] = (uint8_t)(v >> 8); };
    put(0, f->height);
    put(2, f->ascent);
    put(4, f->descent);
    put(6, f->intLeading);
    put(8, f->extLeading);
    put(10, f->avgWidth);
    put(12, f->maxWidth);
    put(14, f->weight);
    tm[16] = f->italic;
    tm[17] = f->underline;
    tm[18] = f->strike;
    tm[19] = 32;
    tm[20] = 255;
    tm[21] = 31;
    tm[22] = 32;
    tm[23] = (uint8_t)(f->pitchFamily | 0x06);  // variable pitch, vector, TrueType bits
    tm[24] = 0;
    put(25, 0);
    put(27, 96);
    put(29, 96);
    e.wrbuf(p, tm, 31);
}

void registerGdi(Emu& e) {
    auto G = [&](int ord, const char* name, int ab, std::function<void(Emu&, Args&)> fn) { e.registerApi("GDI", ord, name, ab, fn); };

    G(1, "SetBkColor", 6, [](Emu& e, Args& a) { DC* dc = dcGet(a.w()); uint32_t c = a.l(); if (!dc) { e.retl(0x80000000u); return; } e.retl(dc->bkColor); dc->bkColor = c; });
    G(2, "SetBkMode", 4, [](Emu& e, Args& a) { DC* dc = dcGet(a.w()); uint16_t m = a.w(); if (!dc) { e.retw(0); return; } e.retw((uint16_t)dc->bkMode); dc->bkMode = m; });
    G(4, "SetROP2", 4, [](Emu& e, Args& a) { DC* dc = dcGet(a.w()); uint16_t m = a.w(); if (!dc) { e.retw(0); return; } e.retw((uint16_t)dc->rop2); dc->rop2 = m; });
    G(9, "SetTextColor", 6, [](Emu& e, Args& a) { DC* dc = dcGet(a.w()); uint32_t c = a.l(); if (!dc) { e.retl(0x80000000u); return; } e.retl(dc->textColor); dc->textColor = c; });
    G(19, "LineTo", 6, [](Emu& e, Args& a) {
        DC* dc = dcGet(a.w());
        int x = a.sw(), y = a.sw();
        if (!dc) { e.retw(0); return; }
        Surf s = surfOf(dc);
        if (s.ok()) penLine(dc, s, dc->curX, dc->curY, x, y);
        dc->curX = x; dc->curY = y;
        e.retw(1);
    });
    G(20, "MoveTo", 6, [](Emu& e, Args& a) {
        DC* dc = dcGet(a.w());
        int x = a.sw(), y = a.sw();
        if (!dc) { e.retl(0); return; }
        uint32_t old = ((uint32_t)(uint16_t)dc->curY << 16) | (uint16_t)dc->curX;
        dc->curX = x; dc->curY = y;
        e.retl(old);
    });
    G(483, "MoveToEx", 10, [](Emu& e, Args& a) {
        DC* dc = dcGet(a.w());
        int x = a.sw(), y = a.sw();
        uint32_t pt = a.l();
        if (!dc) { e.retw(0); return; }
        if (pt) { e.ww(pt, (uint16_t)dc->curX); e.ww(pt + 2, (uint16_t)dc->curY); }
        dc->curX = x; dc->curY = y;
        e.retw(1);
    });
    G(470, "GetCurrentPositionEx", 6, [](Emu& e, Args& a) {
        DC* dc = dcGet(a.w());
        uint32_t pt = a.l();
        if (!dc) { e.retw(0); return; }
        e.ww(pt, (uint16_t)dc->curX); e.ww(pt + 2, (uint16_t)dc->curY);
        e.retw(1);
    });
    auto shape = [](int kind) {
        return [kind](Emu& e, Args& a) {
            DC* dc = dcGet(a.w());
            int l = a.sw(), t = a.sw(), r = a.sw(), b = a.sw();
            int ew = 0, eh = 0;
            if (kind == 2) { ew = a.sw(); eh = a.sw(); }
            if (!dc) { e.retw(0); return; }
            if (r < l) std::swap(l, r);
            if (b < t) std::swap(t, b);
            Surf s = surfOf(dc);
            if (!s.ok()) { e.retw(1); return; }
            Rect rc(l, t, r, b);
            GdiObj* pen = gdiGet(dc->pen, GdiType::Pen);
            bool hasPen = pen && pen->penStyle != 5;
            if (kind == 0) {
                Rect inner = hasPen ? rc.inflate(-1) : rc;
                fillRegionSurf(dc, s, Region(inner), dc->brush);
                if (hasPen) {
                    penLine(dc, s, l, t, r - 1, t);
                    penLine(dc, s, r - 1, t, r - 1, b - 1);
                    penLine(dc, s, r - 1, b - 1, l, b - 1);
                    penLine(dc, s, l, b - 1, l, t);
                }
            } else {
                Region rg = kind == 1 ? Region::ellipse(rc) : Region::roundRect(rc, ew, eh);
                fillRegionSurf(dc, s, rg, dc->brush);
                if (hasPen) outlineRegion(dc, s, rg);
            }
            e.retw(1);
        };
    };
    G(27, "Rectangle", 10, shape(0));
    G(24, "Ellipse", 10, shape(1));
    G(28, "RoundRect", 14, shape(2));
    G(33, "TextOut", 12, [](Emu& e, Args& a) {
        DC* dc = dcGet(a.w());
        int x = a.sw(), y = a.sw();
        uint32_t sp = a.l();
        int16_t n = a.sw();
        if (!dc) { e.retw(0); return; }
        std::string s;
        for (int i = 0; i < n; i++) s.push_back((char)e.rb(sp + i));
        textOutDC(dc, x, y, s);
        e.retw(1);
    });
    G(34, "BitBlt", 20, [](Emu& e, Args& a) {
        DC* dst = dcGet(a.w());
        int dx = a.sw(), dy = a.sw(), w = a.sw(), h = a.sw();
        DC* src = dcGet(a.w());
        int sx = a.sw(), sy = a.sw();
        uint32_t rop = a.l();
        if (!dst) { e.retw(0); return; }
        uint8_t code = (uint8_t)(rop >> 16);
        if (!usesSource(code) || !src) {
            blitInto(dst, dx, dy, w, h, rop, [](int, int, bool&) -> uint8_t { return 0; }, 0, 0, 0, 0, false);
            e.retw(1);
            return;
        }
        Surf ss = surfOf(src);
        Surf ds = surfOf(dst);
        if (!ss.ok()) { e.retw(0); return; }
        // copy the source first (source and destination may overlap)
        std::vector<uint8_t> tmp((size_t)std::max(1, w * h));
        std::vector<uint8_t> ok((size_t)std::max(1, w * h));
        uint8_t fg = colorToIndex(dst, dst->textColor), bg = colorToIndex(dst, dst->bkColor);
        uint8_t srcBk = colorToIndex(src, src->bkColor);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                int px = sx + x + ss.ox, py = sy + y + ss.oy;
                bool v = px >= 0 && py >= 0 && px < ss.w && py < ss.h;
                uint8_t c = v ? ss.px[py * ss.w + px] : 0;
                if (ss.mono && !ds.mono) c = c ? bg : fg;
                else if (!ss.mono && ds.mono) c = (c == srcBk) ? 1 : 0;
                tmp[y * w + x] = c;
                ok[y * w + x] = v;
            }
        blitInto(dst, dx, dy, w, h, rop, [&](int x, int y, bool& valid) -> uint8_t {
            if (x < 0 || y < 0 || x >= w || y >= h) { valid = false; return 0; }
            valid = ok[y * w + x];
            return tmp[y * w + x];
        }, w, h, 0, 0, true);
        e.retw(1);
    });
    G(439, "StretchDIBits", 32, [](Emu& e, Args& a) {
        DC* dc = dcGet(a.w());
        int xd = a.sw(), yd = a.sw(), wd = a.sw(), hd = a.sw();
        int xs = a.sw(), ys = a.sw(), ws = a.sw(), hs = a.sw();
        uint32_t bits = a.l(), bmi = a.l();
        uint16_t usage = a.w();
        uint32_t rop = a.l();
        DibInfo di;
        if (!dc || !parseDib(e, dc, bmi, bits, usage, di)) { e.retw(0); return; }
        int srcTop = di.topDown ? ys : di.h - ys - hs;
        blitInto(dc, xd, yd, wd, hd, rop, [&](int x, int y, bool& valid) { return dibPixel(e, di, x, y, valid); }, ws, hs, xs,
                 srcTop, true);
        e.retw((uint16_t)hs);
    });
    G(40, "FillRgn", 6, [](Emu& e, Args& a) {
        DC* dc = dcGet(a.w());
        GdiObj* r = gdiGet(a.w(), GdiType::Region);
        uint16_t br = a.w();
        if (!dc || !r) { e.retw(0); return; }
        Surf s = surfOf(dc);
        if (s.ok()) fillRegionSurf(dc, s, r->rgn, br);
        e.retw(1);
    });
    G(42, "InvertRgn", 4, [](Emu& e, Args& a) {
        DC* dc = dcGet(a.w());
        GdiObj* r = gdiGet(a.w(), GdiType::Region);
        if (!dc || !r) { e.retw(0); return; }
        Surf s = surfOf(dc);
        if (s.ok()) for (auto& rc : r->rgn.rects) fillSurf(s, rc.offset(s.ox, s.oy), 0, 6);
        e.retw(1);
    });
    G(44, "SelectClipRgn", 4, [](Emu& e, Args& a) {
        DC* dc = dcGet(a.w());
        uint16_t h = a.w();
        if (!dc) { e.retw(0); return; }
        GdiObj* r = gdiGet(h, GdiType::Region);
        if (!r) { dc->hasClip = false; dc->clip = Region(); e.retw(1); return; }
        dc->hasClip = true;
        dc->clip = r->rgn;
        e.retw(r->rgn.rects.size() <= 1 ? 2 : 3);
    });
    G(45, "SelectObject", 4, [](Emu& e, Args& a) { DC* dc = dcGet(a.w()); uint16_t h = a.w(); e.retw(selectObject(dc, h)); });
    G(48, "CreateBitmap", 12, [](Emu& e, Args& a) {
        int w = a.sw(), h = a.sw();
        int planes = a.w(), bpp = a.w();
        uint32_t bits = a.l();
        auto o = std::make_unique<GdiObj>();
        o->type = GdiType::Bitmap;
        o->bw = std::max(w, 1);
        o->bh = std::max(h, 1);
        o->bpp = (planes * bpp == 1) ? 1 : 8;
        o->bits.assign((size_t)o->bw * o->bh, 0);
        if (bits) {
            if (o->bpp == 1) {
                int stride = ((o->bw + 15) / 16) * 2;
                for (int y = 0; y < o->bh; y++)
                    for (int x = 0; x < o->bw; x++) o->bits[y * o->bw + x] = (e.rb(bits + y * stride + x / 8) >> (7 - (x & 7))) & 1;
            } else {
                int stride = (o->bw + 1) & ~1;
                for (int y = 0; y < o->bh; y++)
                    for (int x = 0; x < o->bw; x++) o->bits[y * o->bw + x] = e.rb(bits + y * stride + x);
            }
        }
        e.retw(gdiAdd(std::move(o)));
    });
    G(51, "CreateCompatibleBitmap", 6, [](Emu& e, Args& a) {
        DC* dc = dcGet(a.w());
        int w = a.sw(), h = a.sw();
        auto o = std::make_unique<GdiObj>();
        o->type = GdiType::Bitmap;
        o->bw = std::max(w, 1);
        o->bh = std::max(h, 1);
        o->bpp = 8;
        if (dc && dc->memory) { GdiObj* bm = gdiGet(dc->bitmap, GdiType::Bitmap); if (bm && bm->bpp == 1) o->bpp = 1; }
        o->bits.assign((size_t)o->bw * o->bh, 0);
        e.retw(gdiAdd(std::move(o)));
    });
    G(52, "CreateCompatibleDC", 2, [](Emu& e, Args& a) {
        a.w();
        uint16_t h = dcCreateForWindow(0, true, false);
        DC* dc = dcGet(h);
        dc->memory = true;
        auto o = std::make_unique<GdiObj>();
        o->type = GdiType::Bitmap;
        o->bw = o->bh = 1;
        o->bpp = 1;
        o->bits.assign(1, 0);
        o->stock = true;
        dc->bitmap = gdiAdd(std::move(o));
        e.retw(h);
    });
    G(54, "CreateEllipticRgn", 8, [](Emu& e, Args& a) {
        int l = a.sw(), t = a.sw(), r = a.sw(), b = a.sw();
        auto o = std::make_unique<GdiObj>();
        o->type = GdiType::Region;
        o->rgn = Region::ellipse(Rect(l, t, r, b));
        e.retw(gdiAdd(std::move(o)));
    });
    G(444, "CreateRoundRectRgn", 12, [](Emu& e, Args& a) {
        int l = a.sw(), t = a.sw(), r = a.sw(), b = a.sw(), ew = a.sw(), eh = a.sw();
        auto o = std::make_unique<GdiObj>();
        o->type = GdiType::Region;
        o->rgn = Region::roundRect(Rect(l, t, r, b), ew, eh);
        e.retw(gdiAdd(std::move(o)));
    });
    G(63, "CreatePolygonRgn", 8, [](Emu& e, Args& a) {
        uint32_t pts = a.l();
        int n = a.sw();
        int mode = a.sw();
        std::vector<std::pair<int, int>> v;
        for (int i = 0; i < n; i++) v.push_back({(int16_t)e.rw(pts + 4 * i), (int16_t)e.rw(pts + 4 * i + 2)});
        auto o = std::make_unique<GdiObj>();
        o->type = GdiType::Region;
        o->rgn = Region::polygon(v, mode == 2);
        e.retw(gdiAdd(std::move(o)));
    });
    G(65, "CreateRectRgnIndirect", 4, [](Emu& e, Args& a) {
        Rect r = readRect(e, a.l());
        auto o = std::make_unique<GdiObj>();
        o->type = GdiType::Region;
        o->rgn = Region(r);
        e.retw(gdiAdd(std::move(o)));
    });
    G(57, "CreateFontIndirect", 4, [](Emu& e, Args& a) {
        uint32_t p = a.l();
        auto o = std::make_unique<GdiObj>();
        o->type = GdiType::Font;
        o->logfont.resize(50);
        e.rdbuf(p, o->logfont.data(), 50);
        o->font = fontCreate(o->logfont.data());
        e.retw(gdiAdd(std::move(o)));
    });
    G(61, "CreatePen", 8, [](Emu& e, Args& a) {
        int style = a.sw(), width = a.sw();
        uint32_t c = a.l();
        auto o = std::make_unique<GdiObj>();
        o->type = GdiType::Pen;
        o->penStyle = style;
        o->penWidth = std::max(width, 1);
        o->color = c;
        e.retw(gdiAdd(std::move(o)));
    });
    G(62, "CreatePenIndirect", 4, [](Emu& e, Args& a) {
        uint32_t p = a.l();
        auto o = std::make_unique<GdiObj>();
        o->type = GdiType::Pen;
        o->penStyle = e.rw(p);
        o->penWidth = std::max<int>((int16_t)e.rw(p + 2), 1);
        o->color = e.rd(p + 6);
        e.retw(gdiAdd(std::move(o)));
    });
    G(66, "CreateSolidBrush", 4, [](Emu& e, Args& a) {
        auto o = std::make_unique<GdiObj>();
        o->type = GdiType::Brush;
        o->color = a.l();
        e.retw(gdiAdd(std::move(o)));
    });
    G(68, "DeleteDC", 2, [](Emu& e, Args& a) { dcRelease(a.w()); e.retw(1); });
    G(69, "DeleteObject", 2, [](Emu& e, Args& a) {
        uint16_t h = a.w();
        GdiObj* o = gdiGetAny(h);
        if (!o || o->stock) { e.retw(o ? 1 : 0); return; }
        if (o->type == GdiType::Bitmap && o->selectedIn) { e.retw(0); return; }
        g_sys.objs.erase(h);
        e.retw(1);
    });
    G(74, "GetBitmapBits", 10, [](Emu& e, Args& a) {
        GdiObj* bm = gdiGet(a.w(), GdiType::Bitmap);
        uint32_t n = a.l(), p = a.l();
        if (!bm) { e.retl(0); return; }
        std::vector<uint8_t> out;
        if (bm->bpp == 1) {
            int stride = ((bm->bw + 15) / 16) * 2;
            out.assign((size_t)stride * bm->bh, 0);
            for (int y = 0; y < bm->bh; y++)
                for (int x = 0; x < bm->bw; x++)
                    if (bm->bits[y * bm->bw + x]) out[y * stride + x / 8] |= (uint8_t)(0x80 >> (x & 7));
        } else {
            int stride = (bm->bw + 1) & ~1;
            out.assign((size_t)stride * bm->bh, 0);
            for (int y = 0; y < bm->bh; y++) memcpy(&out[y * stride], &bm->bits[y * bm->bw], bm->bw);
        }
        n = std::min<uint32_t>(n, (uint32_t)out.size());
        e.wrbuf(p, out.data(), n);
        e.retl(n);
    });
    G(79, "GetDCOrg", 2, [](Emu& e, Args& a) {
        DC* dc = dcGet(a.w());
        Wnd* w = dc ? wndGet(dc->hwnd) : nullptr;
        if (!w) { e.retl(0); return; }
        Rect b = dc->clientArea ? w->cr : w->wr;
        e.retl(((uint32_t)(uint16_t)b.t << 16) | (uint16_t)b.l);
    });
    G(80, "GetDeviceCaps", 4, [](Emu& e, Args& a) {
        a.w();
        int i = a.sw();
        int v = 0;
        switch (i) {
            case 0: v = 0x300; break;
            case 2: v = 1; break;
            case 4: v = 208; break;
            case 6: v = 156; break;
            case 8: v = Sys::W; break;
            case 10: v = Sys::H; break;
            case 12: v = 8; break;
            case 14: v = 1; break;
            case 16: v = 1; break;
            case 18: v = 5; break;
            case 20: v = 0; break;
            case 22: v = 0; break;
            case 24: v = 20; break;
            case 26: v = 0x30; break;
            case 28: v = 0x7fff; break;
            case 30: v = 0x7fff; break;
            case 32: v = 0x7fff; break;
            case 34: v = 0x7fff; break;
            case 36: v = 0x7fff; break;
            case 38: v = 0x0001 | 0x0008 | 0x0080 | 0x0100 | 0x0200 | 0x0800 | 0x2000; break;  // RASTERCAPS
            case 40: v = 36; break;
            case 42: v = 36; break;
            case 44: v = 51; break;
            case 88: v = 96; break;
            case 90: v = 96; break;
            case 104: v = 256; break;
            case 106: v = 20; break;
            case 108: v = 18; break;
        }
        e.retw((uint16_t)v);
    });
    G(87, "GetStockObject", 2, [](Emu& e, Args& a) { e.retw(stockObject(a.sw())); });
    G(91, "GetTextExtent", 8, [](Emu& e, Args& a) {
        DC* dc = dcGet(a.w());
        uint32_t sp = a.l();
        int n = a.sw();
        std::string s;
        for (int i = 0; i < n; i++) s.push_back((char)e.rb(sp + i));
        FontInst* f = dcFont(dc);
        e.retl(((uint32_t)f->height << 16) | (uint16_t)f->textWidth(s));
    });
    G(471, "GetTextExtentPoint", 12, [](Emu& e, Args& a) {
        DC* dc = dcGet(a.w());
        uint32_t sp = a.l();
        int n = a.sw();
        uint32_t sz = a.l();
        std::string s;
        for (int i = 0; i < n; i++) s.push_back((char)e.rb(sp + i));
        FontInst* f = dcFont(dc);
        e.ww(sz, (uint16_t)f->textWidth(s));
        e.ww(sz + 2, (uint16_t)f->height);
        e.retw(1);
    });
    G(93, "GetTextMetrics", 6, [](Emu& e, Args& a) {
        DC* dc = dcGet(a.w());
        uint32_t p = a.l();
        writeTextMetrics(e, p, dcFont(dc));
        e.retw(1);
    });
    G(128, "MulDiv", 6, [](Emu& e, Args& a) {
        int x = a.sw(), y = a.sw(), z = a.sw();
        if (!z) { e.retw(0x8000); return; }
        int64_t r = (int64_t)x * y;
        r = (r >= 0) ? (r + z / 2) / z : (r - z / 2) / z;
        if (r > 32767 || r < -32768) { e.retw(0x8000); return; }
        e.retw((uint16_t)(int16_t)r);
    });
    G(150, "UnrealizeObject", 2, [](Emu& e, Args& a) { a.w(); e.retw(1); });
    G(154, "GetNearestColor", 6, [](Emu& e, Args& a) {
        DC* dc = dcGet(a.w());
        uint32_t c = a.l();
        uint8_t i = colorToIndex(dc, c);
        auto& p = g_sys.syspal[i];
        e.retl(p[0] | (p[1] << 8) | (p[2] << 16));
    });
    G(330, "EnumFontFamilies", 14, [](Emu& e, Args& a) {
        a.w();
        uint32_t fam = a.l(), proc = a.l(), lp = a.l();
        std::vector<std::string> fams = {"Arial", "Courier New", "MS Sans Serif", "System", "Times New Roman", "Yukon Font"};
        std::string want = fam ? e.str(fam) : "";
        uint32_t ret = 1;
        for (auto& f : fams) {
            if (!want.empty() && upper(want) != upper(f)) continue;
            uint32_t mark = e.scratchTop;
            uint32_t lf = e.scratchAlloc(50), tm = e.scratchAlloc(64);
            uint8_t lfb[50] = {};
            int h = 16;
            lfb[0] = (uint8_t)h;
            lfb[8] = 0x90; lfb[9] = 1;
            lfb[17] = 0x22;
            strncpy((char*)&lfb[18], f.c_str(), 31);
            e.wrbuf(lf, lfb, 50);
            auto fi = fontCreate(lfb);
            writeTextMetrics(e, tm, fi.get());
            int type = (f == "MS Sans Serif" || f == "System") ? 1 : 4;  // RASTER or TRUETYPE
            ret = e.call16(proc, {Emu::L(lf), Emu::L(tm), Emu::W((uint16_t)type), Emu::L(lp)});
            e.scratchRelease(mark);
            if (!(ret & 0xffff)) break;
        }
        e.retw((uint16_t)ret);
    });
    G(346, "SetTextAlign", 4, [](Emu& e, Args& a) { DC* dc = dcGet(a.w()); uint16_t m = a.w(); if (!dc) { e.retw(0); return; } e.retw(dc->textAlign); dc->textAlign = m; });
    G(360, "CreatePalette", 4, [](Emu& e, Args& a) {
        uint32_t p = a.l();
        int n = e.rw(p + 2);
        auto o = std::make_unique<GdiObj>();
        o->type = GdiType::Palette;
        for (int i = 0; i < n; i++) o->pal.push_back({e.rb(p + 4 + 4 * i), e.rb(p + 5 + 4 * i), e.rb(p + 6 + 4 * i), e.rb(p + 7 + 4 * i)});
        o->palMap.assign(n, 0);
        for (int i = 0; i < n; i++) o->palMap[i] = nearestSysColor(o->pal[i][0], o->pal[i][1], o->pal[i][2]);
        e.retw(gdiAdd(std::move(o)));
    });
    G(363, "GetPaletteEntries", 10, [](Emu& e, Args& a) {
        GdiObj* p = gdiGet(a.w(), GdiType::Palette);
        int start = a.w(), n = a.w();
        uint32_t out = a.l();
        if (!p) { e.retw(0); return; }
        if (!out) { e.retw((uint16_t)p->pal.size()); return; }
        int k = 0;
        for (int i = start; i < start + n && i < (int)p->pal.size(); i++, k++) e.wrbuf(out + 4 * k, p->pal[i].data(), 4);
        e.retw((uint16_t)k);
    });
    G(367, "AnimatePalette", 10, [](Emu& e, Args& a) {
        GdiObj* p = gdiGet(a.w(), GdiType::Palette);
        int start = a.w(), n = a.w();
        uint32_t src = a.l();
        if (!p) { e.retw(0); return; }
        for (int i = 0; i < n && start + i < (int)p->pal.size(); i++) {
            auto& ent = p->pal[start + i];
            if (!(ent[3] & 1)) continue;  // only PC_RESERVED entries animate
            ent = {e.rb(src + 4 * i), e.rb(src + 4 * i + 1), e.rb(src + 4 * i + 2), ent[3]};
            uint8_t si = p->palMap[start + i];
            if (si >= 10 && si < 246) { g_sys.syspal[si] = {ent[0], ent[1], ent[2]}; g_sys.palChanged = true; }
        }
        e.retw(1);
    });
    G(370, "GetNearestPaletteIndex", 6, [](Emu& e, Args& a) {
        GdiObj* p = gdiGet(a.w(), GdiType::Palette);
        uint32_t c = a.l();
        if (!p) { e.retw(0); return; }
        int r = c & 0xff, g = (c >> 8) & 0xff, b = (c >> 16) & 0xff;
        int best = 0, bd = 1 << 30;
        for (size_t i = 0; i < p->pal.size(); i++) {
            int dr = p->pal[i][0] - r, dg = p->pal[i][1] - g, db = p->pal[i][2] - b;
            int d = dr * dr + dg * dg + db * db;
            if (d < bd) { bd = d; best = (int)i; }
        }
        e.retw((uint16_t)best);
    });
    G(375, "GetSystemPaletteEntries", 10, [](Emu& e, Args& a) {
        a.w();
        int start = a.w(), n = a.w();
        uint32_t out = a.l();
        if (!out) { e.retw(256); return; }
        for (int i = 0; i < n && start + i < 256; i++) {
            auto& c = g_sys.syspal[start + i];
            uint8_t b4[4] = {c[0], c[1], c[2], 0};
            e.wrbuf(out + 4 * i, b4, 4);
        }
        e.retw((uint16_t)n);
    });

    e.registerApi("USER", 282, "SelectPalette", 6, [](Emu& e, Args& a) {
        DC* dc = dcGet(a.w());
        uint16_t p = a.w();
        a.w();
        if (!dc || !gdiGet(p, GdiType::Palette)) { e.retw(0); return; }
        uint16_t old = dc->palette;
        dc->palette = p;
        e.retw(old);
    });
    e.registerApi("USER", 283, "RealizePalette", 2, [](Emu& e, Args& a) {
        DC* dc = dcGet(a.w());
        if (!dc) { e.retw(0); return; }
        GdiObj* p = gdiGet(dc->palette, GdiType::Palette);
        realize(dc, p);
        e.retw(p ? (uint16_t)p->pal.size() : 0);
    });
}

// Exposed for USER (InvertRect, ScrollDC, FillRect)
void invertRectDC(DC* dc, const Rect& r) {
    Surf s = surfOf(dc);
    if (s.ok()) fillSurf(s, r.offset(s.ox, s.oy), 0, 6);
}

void scrollDC(DC* dc, int dx, int dy, const Rect& scroll, const Rect& clip) {
    Surf s = surfOf(dc);
    if (!s.ok()) return;
    Rect src = scroll.offset(s.ox, s.oy);
    Rect cl = clip.offset(s.ox, s.oy);
    Rect dst = src.offset(dx, dy).inter(cl);
    std::vector<uint8_t> copy = std::vector<uint8_t>(s.px, s.px + s.w * s.h);
    for (int y = dst.t; y < dst.b; y++)
        for (int x = dst.l; x < dst.r; x++) {
            int sx = x - dx, sy = y - dy;
            if (!src.contains(sx, sy) || sx < 0 || sy < 0 || sx >= s.w || sy >= s.h || x < 0 || y < 0 || x >= s.w || y >= s.h) continue;
            if (!s.clip.contains(x, y)) continue;
            s.px[y * s.w + x] = copy[sy * s.w + sx];
        }
}

}  // namespace w16
