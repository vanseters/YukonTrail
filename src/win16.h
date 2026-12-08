// Shared declarations for the USER / GDI / MMSYSTEM layers.
#pragma once
#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "emu.h"
#include "vfs.h"

namespace w16 {

// ---------------------------------------------------------------------------
// geometry
struct Rect {
    int l = 0, t = 0, r = 0, b = 0;
    Rect() = default;
    Rect(int l_, int t_, int r_, int b_) : l(l_), t(t_), r(r_), b(b_) {}
    int w() const { return r - l; }
    int h() const { return b - t; }
    bool empty() const { return r <= l || b <= t; }
    bool contains(int x, int y) const { return x >= l && x < r && y >= t && y < b; }
    Rect offset(int dx, int dy) const { return Rect(l + dx, t + dy, r + dx, b + dy); }
    Rect inter(const Rect& o) const {
        Rect x(std::max(l, o.l), std::max(t, o.t), std::min(r, o.r), std::min(b, o.b));
        if (x.empty()) return Rect();
        return x;
    }
    Rect unite(const Rect& o) const {
        if (empty()) return o;
        if (o.empty()) return *this;
        return Rect(std::min(l, o.l), std::min(t, o.t), std::max(r, o.r), std::max(b, o.b));
    }
    Rect inflate(int d) const { return Rect(l - d, t - d, r + d, b + d); }
};

// Region as a list of disjoint rectangles.
struct Region {
    std::vector<Rect> rects;
    Region() = default;
    explicit Region(const Rect& r) { if (!r.empty()) rects.push_back(r); }
    bool empty() const { return rects.empty(); }
    Rect bounds() const;
    Region intersect(const Rect& r) const;
    Region intersect(const Region& o) const;
    Region subtract(const Rect& r) const;
    Region subtract(const Region& o) const;
    Region unite(const Region& o) const;
    Region offset(int dx, int dy) const;
    bool contains(int x, int y) const;
    void addRect(const Rect& r) { *this = unite(Region(r)); }
    static Region ellipse(const Rect& r);
    static Region roundRect(const Rect& r, int ew, int eh);
    static Region polygon(const std::vector<std::pair<int, int>>& pts, bool winding);
};

// ---------------------------------------------------------------------------
// GDI
enum class GdiType { Pen, Brush, Font, Bitmap, Palette, Region };

struct FontInst;

struct GdiObj {
    GdiType type;
    bool stock = false;
    // pen
    int penStyle = 0, penWidth = 1;
    uint32_t color = 0;
    // brush
    int brushStyle = 0;  // 0 solid, 1 hollow, 2 hatched, 3 pattern
    int hatch = 0;
    uint16_t patternBitmap = 0;
    // font
    std::vector<uint8_t> logfont;  // raw LOGFONT (50 bytes)
    std::shared_ptr<FontInst> font;
    // bitmap
    int bw = 0, bh = 0, bpp = 8;
    std::vector<uint8_t> bits;  // 8-bit indices (mono: 0/1)
    uint16_t selectedIn = 0;
    // palette
    std::vector<std::array<uint8_t, 4>> pal;  // r,g,b,flags
    std::vector<uint8_t> palMap;             // logical index -> system index
    // region
    Region rgn;
};

struct DC {
    uint16_t h = 0;
    uint16_t hwnd = 0;     // window DC
    bool memory = false;   // memory DC
    bool paint = false;    // created by BeginPaint
    bool clientArea = true;
    uint16_t pen = 0, brush = 0, font = 0, bitmap = 0, palette = 0;
    uint32_t textColor = 0, bkColor = 0xffffff;
    int bkMode = 2;  // OPAQUE
    int rop2 = 13;   // R2_COPYPEN
    uint16_t textAlign = 0;
    int curX = 0, curY = 0;
    bool hasClip = false;
    Region clip;          // app clip region (DC coords)
    Region paintRgn;      // update region during paint (screen coords)
    bool hasPaintRgn = false;
};

// ---------------------------------------------------------------------------
// fonts
struct Glyph {
    int w = 0, h = 0, left = 0, top = 0, adv = 0;
    std::vector<uint8_t> px;  // w*h, 0/1
};

struct FontInst {
    int height = 0, ascent = 0, descent = 0, intLeading = 0, extLeading = 0;
    int avgWidth = 0, maxWidth = 0;
    int weight = 400;
    bool italic = false, underline = false, strike = false;
    int pitchFamily = 0;
    std::string face;
    void* ftFace = nullptr;
    int pixelSize = 0;
    bool synthBold = false;
    std::map<int, Glyph> cache;
    const Glyph& glyph(uint8_t ch);
    int textWidth(const std::string& s);
};
std::shared_ptr<FontInst> fontCreate(const uint8_t* logfont);
bool fontInit(const std::string& yukonTtfPath);

// ---------------------------------------------------------------------------
// USER
struct Menu;
struct Wnd;

using NativeWndProc = std::function<uint32_t(Wnd*, uint16_t msg, uint16_t wp, uint32_t lp)>;

struct WndClass {
    std::string name;
    uint16_t style = 0;
    uint32_t wndProc = 0;  // 16-bit far pointer (or native thunk)
    int clsExtra = 0, wndExtra = 0;
    uint16_t hInstance = 0, hIcon = 0, hCursor = 0, hbrBackground = 0;
    std::string menuName;
    std::vector<uint8_t> extra;
    bool builtin = false;
};

struct Control;  // native control state
struct ControlDeleter { void operator()(Control* c) const; };

struct ScrollInfo {
    int min = 0, max = 100, pos = 0;
    bool visible = false;
};

struct Wnd {
    uint16_t h = 0;
    WndClass* cls = nullptr;
    uint32_t style = 0, exStyle = 0;
    Rect wr;  // window rect, screen coords
    Rect cr;  // client rect, screen coords
    uint16_t parent = 0, owner = 0;
    uint16_t id = 0;       // control id
    uint16_t hmenu = 0;    // menu bar
    uint16_t hInstance = 0;
    std::vector<uint16_t> children;  // z-order, topmost first
    std::vector<uint8_t> extra;
    std::string text;
    uint32_t wndProc = 0;
    Region invalid;  // client coords
    bool erase = false;
    bool ncDirty = true;
    bool destroyed = false;
    uint16_t font = 0;  // WM_SETFONT
    ScrollInfo vscroll, hscroll;
    std::unique_ptr<Control, ControlDeleter> ctl;
    // dialog
    bool isDialog = false;
    uint32_t dlgProc = 0;
    bool dlgEnded = false;
    int dlgResult = 0;
    uint16_t dlgFocusSave = 0;
    uint16_t defId = 1;
    std::map<std::string, uint16_t> props;
};

struct MenuItem {
    uint16_t flags = 0;
    uint16_t id = 0;
    std::string text;
    uint16_t popup = 0;  // submenu handle
    Rect rc;             // layout (menu-relative)
};

struct Menu {
    uint16_t h = 0;
    bool isPopup = false;
    std::vector<MenuItem> items;
};

struct Msg {
    uint16_t hwnd = 0, message = 0, wParam = 0;
    uint32_t lParam = 0;
    uint32_t time = 0;
    int16_t x = 0, y = 0;
};

struct Timer {
    uint16_t hwnd, id;
    uint32_t interval;
    uint32_t proc;
    uint64_t next;
};

// System-wide state.
struct Sys {
    // screen
    static constexpr int W = 640, H = 480;
    std::vector<uint8_t> screen = std::vector<uint8_t>(W * H, 0);
    std::array<std::array<uint8_t, 3>, 256> syspal{};
    bool palChanged = true;
    uint16_t realizedPalette = 0;

    // GDI
    std::map<uint16_t, std::unique_ptr<GdiObj>> objs;
    std::map<uint16_t, std::unique_ptr<DC>> dcs;
    uint16_t nextGdi = 0x2000;
    uint16_t stock[20] = {};

    // USER
    std::map<std::string, std::unique_ptr<WndClass>> classes;
    std::map<uint16_t, std::unique_ptr<Wnd>> wnds;
    std::map<uint16_t, std::unique_ptr<Menu>> menus;
    uint16_t nextWnd = 0x1000;
    uint16_t nextMenu = 0x0800;
    uint16_t desktop = 0;
    uint16_t focus = 0, active = 0, capture = 0;
    std::deque<Msg> queue;
    std::vector<Timer> timers;
    bool quitPosted = false;
    int quitCode = 0;
    int mouseX = 320, mouseY = 240;
    uint16_t mouseButtons = 0;
    bool keyState[256] = {};
    uint16_t cursor = 0;  // current cursor resource handle
    int cursorShow = 0;
    // caret
    uint16_t caretWnd = 0;
    int caretX = 0, caretY = 0, caretW = 0, caretH = 0, caretHide = 1;
    // menu tracking
    uint16_t menuWnd = 0;
    int menuOpen = -1;  // index of open menu bar item
    int menuHot = -1;   // highlighted item in popup
    Rect menuPopupRect;
    // pending char from keyboard
    std::deque<std::pair<uint16_t, uint8_t>> pendingChars;
    uint64_t startMs = 0;
};

extern Sys g_sys;

// helpers implemented across modules
uint32_t nowMs();
uint16_t gdiAdd(std::unique_ptr<GdiObj> o);
GdiObj* gdiGet(uint16_t h, GdiType t);
GdiObj* gdiGetAny(uint16_t h);
DC* dcGet(uint16_t h);
uint16_t dcCreateForWindow(uint16_t hwnd, bool client, bool paint);
void dcRelease(uint16_t hdc);
uint8_t colorToIndex(DC* dc, uint32_t colorref);
uint8_t nearestSysColor(int r, int g, int b);
void fillRectDC(DC* dc, const Rect& r, uint16_t brush);
void fillRectScreen(const Rect& r, uint8_t color);
void frameRectScreen(const Rect& r, uint8_t color);
void drawTextScreen(int x, int y, const std::string& s, uint8_t color, FontInst* f, const Rect& clip);
int drawTextDC(DC* dc, const std::string& text, Rect rc, uint16_t format);
void textOutDC(DC* dc, int x, int y, const std::string& s);
FontInst* dcFont(DC* dc);
FontInst* sysFont();     // System (bold) font
FontInst* dlgFont();     // MS Sans Serif 8
uint16_t stockObject(int i);
void gdiInitStock();
void setStaticColors();
Region visibleRegion(Wnd* w, bool client);

Wnd* wndGet(uint16_t h);
uint32_t sendMessage(uint16_t hwnd, uint16_t msg, uint16_t wp, uint32_t lp);
void postMessage(uint16_t hwnd, uint16_t msg, uint16_t wp, uint32_t lp);
uint32_t defWindowProc(Wnd* w, uint16_t msg, uint16_t wp, uint32_t lp);
void invalidate(Wnd* w, const Rect* rc, bool erase);
void invalidateScreenRect(const Rect& r);  // invalidates everything overlapping (screen coords)
uint16_t createWindow(uint32_t exStyle, const std::string& cls, const std::string& title, uint32_t style, int x, int y,
                      int cx, int cy, uint16_t parent, uint16_t menuOrId, uint16_t hInst, uint32_t param);
void destroyWindow(uint16_t h);
bool isVisible(Wnd* w);
bool isEnabledDeep(Wnd* w);
void setFocus(uint16_t h);
void showWindow(Wnd* w, int cmd);
void moveWindow(Wnd* w, int x, int y, int cx, int cy, bool repaint);
void recalcClient(Wnd* w);
void bringToTop(Wnd* w);
uint16_t windowFromPoint(int x, int y, int* hit);
void registerBuiltinClasses();
void paintNC(Wnd* w);
void redrawAll();

// dialogs / message boxes
int dialogBox(uint16_t hInst, const std::vector<uint8_t>& tmpl, uint16_t owner, uint32_t dlgProc, uint32_t param);
int messageBox(uint16_t owner, const std::string& text, const std::string& caption, uint16_t type);
void endDialog(Wnd* w, int result);
bool isDialogMessage(Wnd* dlg, Msg& m);

// message pump
bool getMessage(Msg& m, bool remove, bool wait, uint16_t hwndFilter = 0, uint16_t minMsg = 0, uint16_t maxMsg = 0);
uint32_t dispatchMessage(const Msg& m);
void translateMessage(const Msg& m);
void pumpHost(int waitMs);
void present();

// menus
uint16_t menuLoad(const std::vector<uint8_t>& res);
Menu* menuGet(uint16_t h);
int menuBarHeight(Wnd* w);
void menuDrawBar(Wnd* w);
bool menuMouse(int type, int x, int y);  // returns true if consumed
bool menuKey(uint16_t vk, bool alt);

// modules
void registerKernel(Emu& e);
void registerUser(Emu& e);
void registerGdi(Emu& e);
void registerMmsystem(Emu& e);
void registerCommdlg(Emu& e);
void mmPoll();

// standard colors (system palette indices for the 20 static colors)
enum : uint8_t {
    C_BLACK = 0, C_DKRED = 1, C_DKGREEN = 2, C_DKYELLOW = 3, C_DKBLUE = 4, C_DKMAGENTA = 5, C_DKCYAN = 6,
    C_LTGRAY = 7, C_MONEYGREEN = 8, C_SKYBLUE = 9, C_CREAM = 246, C_MEDGRAY = 247, C_DKGRAY = 248, C_RED = 249,
    C_GREEN = 250, C_YELLOW = 251, C_BLUE = 252, C_MAGENTA = 253, C_CYAN = 254, C_WHITE = 255
};

// message constants
enum : uint16_t {
    WM_NULL = 0, WM_CREATE = 1, WM_DESTROY = 2, WM_MOVE = 3, WM_SIZE = 5, WM_ACTIVATE = 6, WM_SETFOCUS = 7,
    WM_KILLFOCUS = 8, WM_ENABLE = 0x0a, WM_SETREDRAW = 0x0b, WM_SETTEXT = 0x0c, WM_GETTEXT = 0x0d,
    WM_GETTEXTLENGTH = 0x0e, WM_PAINT = 0x0f, WM_CLOSE = 0x10, WM_QUERYENDSESSION = 0x11, WM_QUIT = 0x12,
    WM_ERASEBKGND = 0x14, WM_SYSCOLORCHANGE = 0x15, WM_SHOWWINDOW = 0x18, WM_CTLCOLOR = 0x19, WM_ACTIVATEAPP = 0x1c,
    WM_SETCURSOR = 0x20, WM_MOUSEACTIVATE = 0x21, WM_GETMINMAXINFO = 0x24, WM_DRAWITEM = 0x2b, WM_SETFONT = 0x30,
    WM_GETFONT = 0x31, WM_WINDOWPOSCHANGING = 0x46, WM_WINDOWPOSCHANGED = 0x47, WM_NCCREATE = 0x81,
    WM_NCDESTROY = 0x82, WM_NCCALCSIZE = 0x83, WM_NCHITTEST = 0x84, WM_NCPAINT = 0x85, WM_NCACTIVATE = 0x86,
    WM_GETDLGCODE = 0x87, WM_NCMOUSEMOVE = 0xa0, WM_NCLBUTTONDOWN = 0xa1, WM_NCLBUTTONUP = 0xa2,
    WM_NCLBUTTONDBLCLK = 0xa3, WM_KEYDOWN = 0x100, WM_KEYUP = 0x101, WM_CHAR = 0x102, WM_SYSKEYDOWN = 0x104,
    WM_SYSKEYUP = 0x105, WM_SYSCHAR = 0x106, WM_INITDIALOG = 0x110, WM_COMMAND = 0x111, WM_SYSCOMMAND = 0x112,
    WM_TIMER = 0x113, WM_HSCROLL = 0x114, WM_VSCROLL = 0x115, WM_INITMENU = 0x116, WM_INITMENUPOPUP = 0x117,
    WM_MENUSELECT = 0x11f, WM_ENTERIDLE = 0x121, WM_MOUSEMOVE = 0x200, WM_LBUTTONDOWN = 0x201,
    WM_LBUTTONUP = 0x202, WM_LBUTTONDBLCLK = 0x203, WM_RBUTTONDOWN = 0x204, WM_RBUTTONUP = 0x205,
    WM_RBUTTONDBLCLK = 0x206, WM_PARENTNOTIFY = 0x210, WM_MDIACTIVATE = 0x222, WM_QUERYNEWPALETTE = 0x30f,
    WM_PALETTEISCHANGING = 0x310, WM_PALETTECHANGED = 0x311, WM_USER = 0x400, MM_WOM_OPEN = 0x3bb,
    MM_WOM_CLOSE = 0x3bc, MM_WOM_DONE = 0x3bd, MM_MCINOTIFY = 0x3b9
};

enum : uint32_t {
    WS_OVERLAPPED = 0, WS_POPUP = 0x80000000u, WS_CHILD = 0x40000000u, WS_MINIMIZE = 0x20000000u,
    WS_VISIBLE = 0x10000000u, WS_DISABLED = 0x08000000u, WS_CLIPSIBLINGS = 0x04000000u,
    WS_CLIPCHILDREN = 0x02000000u, WS_MAXIMIZE = 0x01000000u, WS_CAPTION = 0x00c00000u, WS_BORDER = 0x00800000u,
    WS_DLGFRAME = 0x00400000u, WS_VSCROLL = 0x00200000u, WS_HSCROLL = 0x00100000u, WS_SYSMENU = 0x00080000u,
    WS_THICKFRAME = 0x00040000u, WS_GROUP = 0x00020000u, WS_TABSTOP = 0x00010000u, WS_MINIMIZEBOX = 0x00020000u,
    WS_MAXIMIZEBOX = 0x00010000u
};

}  // namespace w16
