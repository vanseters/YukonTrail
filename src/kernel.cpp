// KERNEL, WIN87EM and DOS (INT 21h) services.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>
#include <filesystem>

#include "emu.h"
#include "vfs.h"
#include "win16.h"

namespace fs = std::filesystem;

namespace w16 {

using namespace cpu;

std::string profilePath(const std::string& file) {
    std::string f = file;
    if (f.find('\\') == std::string::npos && f.find(':') == std::string::npos) f = "C:\\WINDOWS\\" + f;
    return g_vfs.toHost(f, true);
}

// Finds a file along the Windows search order; returns absolute DOS path or "".
std::string searchFile(const std::string& name) {
    if (name.find('\\') != std::string::npos || name.find(':') != std::string::npos)
        return g_vfs.exists(name) ? g_vfs.absolute(name) : "";
    const char* dirs[] = {nullptr, "C:\\WINDOWS", "C:\\WINDOWS\\SYSTEM", "C:\\MECC\\YUKON", "D:\\"};
    for (auto d : dirs) {
        std::string p = d ? std::string(d) + "\\" + name : name;
        if (g_vfs.exists(p) && !g_vfs.isDir(p)) return g_vfs.absolute(p);
    }
    return "";
}

static std::string resName(Emu& e, uint32_t sp) {
    if ((sp >> 16) == 0) return "#" + std::to_string(sp & 0xffff);
    return upper(e.str(sp));
}

int findResource(Emu& e, const std::string& name, const std::string& type) {
    for (size_t i = 0; i < e.resources.size(); i++) {
        const Resource& r = e.resources[i];
        std::string rt = r.typeId ? "#" + std::to_string(r.typeId) : upper(r.typeName);
        std::string rn = r.id ? "#" + std::to_string(r.id) : upper(r.name);
        if (rt == type && rn == name) return (int)i;
    }
    return -1;
}

std::vector<uint8_t> resourceData(Emu& e, int idx) {
    const Resource& r = e.resources[idx];
    std::vector<uint8_t> v;
    if (r.fileOff + r.size <= e.exe.size()) v.assign(e.exe.begin() + r.fileOff, e.exe.begin() + r.fileOff + r.size);
    return v;
}

uint16_t loadResourceHandle(Emu& e, int idx) {
    Resource& r = e.resources[idx];
    if (r.handle && e.global(r.handle)) return r.handle;
    auto data = resourceData(e, idx);
    uint16_t h = e.globalAlloc(0x40, (uint32_t)data.size());
    e.wrbuf(segptr(h, 0), data.data(), data.size());
    r.handle = h;
    return h;
}

// ---------------------------------------------------------------------------
// DOS INT 21h
struct FindState {
    std::vector<std::string> names;
    size_t idx = 0;
    std::string dir;
    uint8_t attr = 0;
};
static std::map<uint32_t, FindState> g_finds;
static uint32_t g_dta = 0;

static bool wildMatch(const std::string& pat, const std::string& name) {
    // DOS 8.3 matching: split name and extension
    auto split = [](const std::string& s, std::string& b, std::string& x) {
        size_t d = s.rfind('.');
        if (d == std::string::npos) { b = s; x = ""; } else { b = s.substr(0, d); x = s.substr(d + 1); }
    };
    std::string pb, px, nb, nx;
    split(upper(pat), pb, px);
    split(upper(name), nb, nx);
    auto m = [](const std::string& p, const std::string& n) {
        size_t i = 0;
        for (; i < p.size(); i++) {
            if (p[i] == '*') return true;
            if (p[i] == '?') continue;
            if (i >= n.size() || p[i] != n[i]) return false;
        }
        return i >= n.size();
    };
    if (pat.find('.') == std::string::npos && pb == "*") return true;
    return m(pb, nb) && m(px, nx);
}

static void fillDta(Emu& e, uint32_t dta, const std::string& dir, const std::string& name) {
    std::string host = g_vfs.toHost(dir + "\\" + name);
    std::error_code ec;
    bool isdir = fs::is_directory(host, ec);
    uint32_t size = isdir ? 0 : (uint32_t)fs::file_size(host, ec);
    e.wb(dta + 0x15, isdir ? 0x10 : 0x20);
    e.ww(dta + 0x16, 0x6000);
    e.ww(dta + 0x18, (uint16_t)(((1994 - 1980) << 9) | (10 << 5) | 1));
    e.wd(dta + 0x1a, size);
    e.wstr(dta + 0x1e, upper(name).substr(0, 12), 13);
}

static bool findNext(Emu& e, uint32_t dta) {
    auto it = g_finds.find(dta);
    if (it == g_finds.end()) return false;
    FindState& st = it->second;
    while (st.idx < st.names.size()) {
        const std::string& n = st.names[st.idx++];
        std::string host = g_vfs.toHost(st.dir + "\\" + n);
        std::error_code ec;
        bool isdir = fs::is_directory(host, ec);
        if (isdir && !(st.attr & 0x10)) continue;
        fillDta(e, dta, st.dir, n);
        return true;
    }
    return false;
}

bool dosInt21(Emu& e) {
    CPU& c = *e.cpu;
    uint8_t ah = (uint8_t)(c.ax() >> 8), al = (uint8_t)c.ax();
    if (g_trace) logf("   INT21 AX=%04X BX=%04X CX=%04X DX=%04X DS=%04X '%s'", c.ax(), c.bx(), c.cx(), c.dx(), c.s[DS].sel,
                      (ah == 0x3d || ah == 0x3c || ah == 0x4e || ah == 0x43 || ah == 0x39 || ah == 0x3b) ? e.str(segptr(c.s[DS].sel, c.dx())).c_str() : "");
    auto ok = [&]() { c.flags &= ~F_CF; };
    auto err = [&](uint16_t code) { c.flags |= F_CF; c.setax(code); };
    auto dsdx = [&]() { return segptr(c.s[DS].sel, c.dx()); };
    switch (ah) {
        case 0x02: case 0x06: case 0x09: ok(); return true;
        case 0x0d: ok(); return true;
        case 0x0e: {
            g_vfs.curDrive = (char)('A' + c.dx() % 26);
            c.setax((uint16_t)((c.ax() & 0xff00) | 26));
            return true;
        }
        case 0x19: c.setax((uint16_t)((c.ax() & 0xff00) | (g_vfs.curDrive - 'A'))); return true;
        case 0x1a: g_dta = segptr(c.s[DS].sel, c.dx()); return true;
        case 0x2f: c.loadSeg(ES, (uint16_t)(g_dta >> 16)); c.setw(EBX, (uint16_t)g_dta); return true;
        case 0x25: return true;
        case 0x35: c.loadSeg(ES, 0); c.setw(EBX, 0); return true;
        case 0x2a: {
            time_t t = time(nullptr);
            struct tm lt = *localtime(&t);
            c.setw(ECX, (uint16_t)(lt.tm_year + 1900));
            c.setw(EDX, (uint16_t)(((lt.tm_mon + 1) << 8) | lt.tm_mday));
            c.setax((uint16_t)((c.ax() & 0xff00) | lt.tm_wday));
            return true;
        }
        case 0x2c: {
            auto now = std::chrono::system_clock::now();
            time_t t = std::chrono::system_clock::to_time_t(now);
            struct tm lt = *localtime(&t);
            int cs = (int)(std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000) / 10;
            c.setw(ECX, (uint16_t)((lt.tm_hour << 8) | lt.tm_min));
            c.setw(EDX, (uint16_t)((lt.tm_sec << 8) | cs));
            return true;
        }
        case 0x30: c.setax(0x0006); c.setw(EBX, 0); c.setw(ECX, 0); return true;
        case 0x33: c.setw(EDX, c.dx() & 0xff00); return true;
        case 0x36: {  // disk free
            c.setax(64);       // sectors per cluster
            c.setw(EBX, 20000);  // free clusters
            c.setw(ECX, 512);
            c.setw(EDX, 65000);
            return true;
        }
        case 0x39: {
            std::string h = g_vfs.toHost(e.str(dsdx()), true);
            std::error_code ec;
            if (h.empty() || !fs::create_directory(h, ec)) { err(5); return true; }
            ok();
            return true;
        }
        case 0x3a: err(5); return true;
        case 0x3b: {
            std::string p = g_vfs.absolute(e.str(dsdx()));
            if (!g_vfs.isDir(p)) { err(3); return true; }
            g_vfs.curDir[p[0]] = p.substr(2);
            ok();
            return true;
        }
        case 0x3c: case 0x5b: {
            std::string p = e.str(dsdx());
            if (ah == 0x5b && g_vfs.exists(p)) { err(80); return true; }
            int h = g_vfs.open(p, 2, true, true);
            if (h < 0) { err(5); return true; }
            c.setax((uint16_t)h);
            ok();
            return true;
        }
        case 0x3d: {
            std::string p = e.str(dsdx());
            int h = g_vfs.open(p, al & 3, false, false);
            if (h < 0) { err(2); return true; }
            c.setax((uint16_t)h);
            ok();
            return true;
        }
        case 0x3e: if (c.bx() < 5) { ok(); return true; } if (!g_vfs.close(c.bx())) err(6); else ok(); return true;
        case 0x3f: {
            Vfs::File* f = g_vfs.get(c.bx());
            if (!f) { if (c.bx() < 5) { c.setax(0); ok(); } else err(6); return true; }
            std::vector<uint8_t> buf(c.cx());
            size_t n = fread(buf.data(), 1, buf.size(), f->f);
            e.wrbuf(dsdx(), buf.data(), n);
            c.setax((uint16_t)n);
            ok();
            return true;
        }
        case 0x40: {
            Vfs::File* f = g_vfs.get(c.bx());
            if (!f) {
                if (c.bx() < 5) { c.setax(c.cx()); ok(); } else err(6);
                return true;
            }
            if (c.cx() == 0) {
                long pos = ftell(f->f);
                fflush(f->f);
                fs::resize_file(g_vfs.toHost(f->dosPath), (uintmax_t)pos);
                c.setax(0);
                ok();
                return true;
            }
            std::vector<uint8_t> buf(c.cx());
            e.rdbuf(dsdx(), buf.data(), buf.size());
            size_t n = fwrite(buf.data(), 1, buf.size(), f->f);
            c.setax((uint16_t)n);
            ok();
            return true;
        }
        case 0x41: {
            std::string h = g_vfs.toHost(e.str(dsdx()));
            std::error_code ec;
            if (h.empty() || !fs::remove(h, ec)) { err(2); return true; }
            ok();
            return true;
        }
        case 0x42: {
            Vfs::File* f = g_vfs.get(c.bx());
            if (!f) { err(6); return true; }
            int32_t off = (int32_t)(((uint32_t)c.cx() << 16) | c.dx());
            fseek(f->f, off, al == 0 ? SEEK_SET : al == 1 ? SEEK_CUR : SEEK_END);
            long pos = ftell(f->f);
            c.setax((uint16_t)pos);
            c.setdx((uint16_t)(pos >> 16));
            ok();
            return true;
        }
        case 0x43: {
            std::string p = e.str(dsdx());
            if (!g_vfs.exists(p)) { err(2); return true; }
            if (al == 0) c.setw(ECX, g_vfs.isDir(p) ? 0x10 : 0x20);
            ok();
            return true;
        }
        case 0x44: {
            if (al == 0) {
                uint16_t h = c.bx();
                c.setw(EDX, h < 5 ? 0x80d3 : 0x0002);
                ok();
            } else if (al == 8) { c.setax(1); ok(); }
            else if (al == 9) { c.setw(EDX, 0); ok(); }
            else { c.setax(0); ok(); }
            return true;
        }
        case 0x45: c.setax(c.bx()); ok(); return true;
        case 0x47: {
            std::string d = g_vfs.cwd();
            char drv = c.dx() ? (char)('A' + c.dx() - 1) : g_vfs.curDrive;
            auto it = g_vfs.curDir.find(drv);
            d = it == g_vfs.curDir.end() ? "" : it->second;
            if (!d.empty() && d[0] == '\\') d = d.substr(1);
            e.wstr(segptr(c.s[DS].sel, c.si()), d, 64);
            ok();
            return true;
        }
        case 0x4c: e.quit = true; e.exitCode = al; c.halted = true; return true;
        case 0x4e: {
            std::string spec = g_vfs.absolute(e.str(dsdx()));
            size_t bs = spec.rfind('\\');
            std::string dir = spec.substr(0, bs), pat = spec.substr(bs + 1);
            if (dir.size() == 2) dir += "\\";
            FindState st;
            st.dir = dir.back() == '\\' ? dir.substr(0, dir.size() - 1) : dir;
            st.attr = (uint8_t)c.cx();
            for (auto& n : g_vfs.list(dir)) if (wildMatch(pat, n)) st.names.push_back(n);
            g_finds[g_dta] = st;
            if (findNext(e, g_dta)) ok(); else err(18);
            return true;
        }
        case 0x4f: if (findNext(e, g_dta)) ok(); else err(18); return true;
        case 0x56: {
            std::string a = g_vfs.toHost(e.str(dsdx()));
            std::string b = g_vfs.toHost(e.str(segptr(c.s[ES].sel, c.di())), true);
            std::error_code ec;
            if (a.empty() || b.empty()) { err(2); return true; }
            fs::rename(a, b, ec);
            if (ec) err(5); else ok();
            return true;
        }
        case 0x57: {
            if (al == 0) { c.setw(ECX, 0x6000); c.setw(EDX, (uint16_t)(((1994 - 1980) << 9) | (10 << 5) | 1)); }
            ok();
            return true;
        }
        case 0x58: c.setax(0); ok(); return true;
        case 0x59: c.setax(0); return true;
        case 0x62: c.setw(EBX, e.pspSel); return true;
        case 0x67: ok(); return true;
    }
    logf("INT 21h AH=%02X AL=%02X not implemented (at %s)", ah, al, c.where().c_str());
    err(1);
    return true;
}

// ---------------------------------------------------------------------------
// WIN87EM _fpMath
static void fpMath(Emu& e) {
    CPU& c = *e.cpu;
    switch (c.bx()) {
        case 0: c.fpu.reset(); c.setax(0); break;
        case 1: c.fpu.reset(); break;
        case 2: c.fpu.reset(); break;
        case 3: break;
        case 4: c.fpu.cw = c.ax(); break;
        case 5: c.setax(c.fpu.cw); break;
        case 6: {
            uint16_t save = c.fpu.cw;
            c.fpu.cw = (uint16_t)((c.fpu.cw & ~0x0c00) | (c.ax() & 0x0c00));
            double v = c.fpu.ST(0);
            switch ((c.fpu.cw >> 10) & 3) {
                case 0: v = nearbyint(v); break;
                case 1: v = floor(v); break;
                case 2: v = ceil(v); break;
                default: v = trunc(v); break;
            }
            c.fpu.ST(0) = v;
            c.fpu.cw = save;
            c.setax(save);
            break;
        }
        case 7: {
            double v = c.fpu.pop();
            double r;
            switch ((c.ax() >> 10) & 3) {
                case 0: r = nearbyint(v); break;
                case 1: r = floor(v); break;
                case 2: r = ceil(v); break;
                default: r = trunc(v); break;
            }
            int32_t iv = (r > 2147483647.0 || r < -2147483648.0 || std::isnan(r)) ? (int32_t)0x80000000 : (int32_t)r;
            c.setax((uint16_t)iv);
            c.setdx((uint16_t)((uint32_t)iv >> 16));
            break;
        }
        case 8: c.setax(c.fpu.sw & 0x3f); c.fpu.sw &= ~0x3f; break;
        case 9: c.setax(0); c.fpu.sw &= ~0x3f; break;
        case 10: c.setax(0); break;
        case 11: c.setax(1); c.setdx(0); break;
        case 12: break;
        default: logf("_fpMath: unhandled function %d", c.bx()); break;
    }
}

// ---------------------------------------------------------------------------
void registerKernel(Emu& e) {
    auto K = [&](int ord, const char* name, int ab, std::function<void(Emu&, Args&)> fn) { e.registerApi("KERNEL", ord, name, ab, fn); };

    K(1, "FatalExit", 2, [](Emu& e, Args& a) { logf("FatalExit(%d)", a.w()); e.quit = true; e.cpu->halted = true; });
    K(3, "GetVersion", 0, [](Emu& e, Args&) { e.retw(0x0a03); e.cpu->setdx(0x0600); });
    K(15, "GlobalAlloc", 6, [](Emu& e, Args& a) {
        uint16_t f = a.w();
        uint32_t sz = a.l();
        uint16_t h = e.globalAlloc(f, sz);
        if (g_trace) logf("   GlobalAlloc(%04X, %u) -> %04X", f, sz, h);
        e.retw(h);
    });
    K(16, "GlobalReAlloc", 8, [](Emu& e, Args& a) {
        uint16_t h = a.w();
        uint32_t sz = a.l();
        uint16_t f = a.w();
        e.retw(e.globalReAlloc(h, sz, f));
    });
    K(17, "GlobalFree", 2, [](Emu& e, Args& a) { uint16_t h = a.w(); e.retw(e.globalFree(h) ? 0 : h); });
    K(18, "GlobalLock", 2, [](Emu& e, Args& a) {
        uint16_t h = a.w();
        GlobalBlock* b = e.global(h);
        if (!b) { e.retl(0); return; }
        b->lockCount++;
        e.retl(segptr(b->sel, 0));
    });
    K(19, "GlobalUnlock", 2, [](Emu& e, Args& a) {
        GlobalBlock* b = e.global(a.w());
        if (b && b->lockCount) b->lockCount--;
        e.retw(b ? (b->lockCount != 0) : 0);
    });
    K(20, "GlobalSize", 2, [](Emu& e, Args& a) { e.retl(e.globalSize(a.w())); });
    K(22, "GlobalFlags", 2, [](Emu& e, Args& a) { GlobalBlock* b = e.global(a.w()); e.retw(b ? (uint16_t)(b->lockCount & 0xff) : 0); });
    K(23, "LockSegment", 2, [](Emu& e, Args& a) { uint16_t s = a.w(); e.retw(s == 0xffff ? e.cpu->s[DS].sel : s); });
    K(25, "GlobalCompact", 4, [](Emu& e, Args& a) { a.l(); e.retl(32u << 20); });
    K(30, "WaitEvent", 2, [](Emu& e, Args& a) { a.w(); e.retw(0); });
    K(49, "GetModuleFileName", 8, [](Emu& e, Args& a) {
        a.w();
        uint32_t buf = a.l();
        int16_t n = a.sw();
        e.wstr(buf, e.exePath, (size_t)std::max<int16_t>(n, 0));
        e.retw((uint16_t)std::min<size_t>(e.exePath.size(), (size_t)std::max<int16_t>(n - 1, 0)));
    });
    K(51, "MakeProcInstance", 6, [](Emu& e, Args& a) { uint32_t p = a.l(); a.w(); e.retl(p); });
    K(52, "FreeProcInstance", 4, [](Emu& e, Args& a) { a.l(); e.retw(1); });
    K(54, "GetInstanceData", 6, [](Emu& e, Args& a) { a.w(); a.w(); uint16_t n = a.w(); e.retw(n); });
    K(60, "FindResource", 10, [](Emu& e, Args& a) {
        a.w();
        std::string name = resName(e, a.l());
        std::string type = resName(e, a.l());
        int i = findResource(e, name, type);
        e.retw(i < 0 ? 0 : (uint16_t)(i + 1));
    });
    K(61, "LoadResource", 4, [](Emu& e, Args& a) {
        a.w();
        uint16_t h = a.w();
        if (!h || h > e.resources.size()) { e.retw(0); return; }
        e.retw(loadResourceHandle(e, h - 1));
    });
    K(62, "LockResource", 2, [](Emu& e, Args& a) { uint16_t h = a.w(); e.retl(e.global(h) ? segptr(h, 0) : 0); });
    K(63, "FreeResource", 2, [](Emu& e, Args& a) { a.w(); e.retw(0); });
    K(74, "OpenFile", 10, [](Emu& e, Args& a) {
        std::string name = e.str(a.l());
        uint32_t ofs = a.l();
        uint16_t style = a.w();
        std::string path;
        bool create = style & 0x1000;
        if (create) path = g_vfs.absolute(name);
        else path = searchFile(name);
        if (path.empty()) path = g_vfs.absolute(name);
        if (ofs) {
            e.wb(ofs, 136);
            e.wb(ofs + 1, 1);
            e.ww(ofs + 2, 0);
            e.wstr(ofs + 8, path, 128);
        }
        if (style & 0x100) { e.retw(0); return; }  // OF_PARSE
        if (style & 0x200) {                         // OF_DELETE
            std::string h = g_vfs.toHost(path);
            std::error_code ec;
            e.retw(!h.empty() && fs::remove(h, ec) ? 1 : 0xffff);
            return;
        }
        bool exists = g_vfs.exists(path);
        if (!create && !exists) { if (ofs) e.ww(ofs + 2, 2); e.retw(0xffff); return; }
        int h = g_vfs.open(path, style & 3, create, create);
        if (h < 0) { if (ofs) e.ww(ofs + 2, 5); e.retw(0xffff); return; }
        if (style & 0x4000) { g_vfs.close(h); e.retw(1); return; }  // OF_EXIST
        e.retw((uint16_t)h);
    });
    K(81, "_lclose", 2, [](Emu& e, Args& a) { e.retw(g_vfs.close(a.w()) ? 0 : 0xffff); });
    auto doRead = [](Emu& e, uint16_t h, uint32_t buf, uint32_t n) -> uint32_t {
        Vfs::File* f = g_vfs.get(h);
        if (!f) return 0xffffffffu;
        uint32_t lin = e.lin(buf);
        if (lin + n > e.mem->ram.size()) n = (uint32_t)(e.mem->ram.size() - lin);
        return (uint32_t)fread(e.mem->ptr(lin), 1, n, f->f);
    };
    K(82, "_lread", 8, [doRead](Emu& e, Args& a) {
        uint16_t h = a.w();
        uint32_t buf = a.l();
        uint16_t n = a.w();
        uint32_t r = doRead(e, h, buf, n);
        e.retw((uint16_t)r);
    });
    K(349, "_hread", 10, [doRead](Emu& e, Args& a) {
        uint16_t h = a.w();
        uint32_t buf = a.l();
        uint32_t n = a.l();
        e.retl(doRead(e, h, buf, n));
    });
    K(84, "_llseek", 8, [](Emu& e, Args& a) {
        uint16_t h = a.w();
        int32_t off = a.sl();
        uint16_t org = a.w();
        Vfs::File* f = g_vfs.get(h);
        if (!f) { e.retl(0xffffffffu); return; }
        fseek(f->f, off, org == 0 ? SEEK_SET : org == 1 ? SEEK_CUR : SEEK_END);
        e.retl((uint32_t)ftell(f->f));
    });
    K(85, "_lopen", 6, [](Emu& e, Args& a) {
        std::string name = e.str(a.l());
        uint16_t mode = a.w();
        int h = g_vfs.open(name, mode & 3, false, false);
        if (g_trace) logf("   _lopen(%s, %d) -> %d", name.c_str(), mode, h);
        e.retw(h < 0 ? 0xffff : (uint16_t)h);
    });
    K(86, "_lwrite", 8, [](Emu& e, Args& a) {
        uint16_t h = a.w();
        uint32_t buf = a.l();
        uint16_t n = a.w();
        Vfs::File* f = g_vfs.get(h);
        if (!f) { e.retw(0xffff); return; }
        if (n == 0) {
            long pos = ftell(f->f);
            fflush(f->f);
            std::error_code ec;
            fs::resize_file(g_vfs.toHost(f->dosPath), (uintmax_t)pos, ec);
            e.retw(0);
            return;
        }
        std::vector<uint8_t> v(n);
        e.rdbuf(buf, v.data(), n);
        e.retw((uint16_t)fwrite(v.data(), 1, n, f->f));
    });
    K(89, "lstrcat", 8, [](Emu& e, Args& a) {
        uint32_t d = a.l(), s = a.l();
        std::string r = e.str(d) + e.str(s);
        e.wstr(d, r, r.size() + 1);
        e.retl(d);
    });
    K(90, "lstrlen", 4, [](Emu& e, Args& a) { e.retw((uint16_t)e.str(a.l()).size()); });
    K(91, "InitTask", -1, [](Emu& e, Args&) {
        CPU& c = *e.cpu;
        uint16_t sp = c.sp();
        uint16_t stackmin = (uint16_t)(sp + 4);
        uint16_t stacktop = (uint16_t)((stackmin > c.bx() ? stackmin - c.bx() : 0) + 150);
        e.ww(segptr(e.dgroup, 0x0a), stacktop);
        e.ww(segptr(e.dgroup, 0x0c), stackmin);
        e.ww(segptr(e.dgroup, 0x0e), stackmin);
        uint16_t retIp = c.mem.rw(c.s[SS].base + sp), retCs = c.mem.rw(c.s[SS].base + (uint16_t)(sp + 2));
        c.setw(ESP, (uint16_t)(sp + 4));
        c.push16(0);
        c.setax(1);
        c.setw(EBX, 0x81);
        c.setw(ECX, stacktop);
        c.setw(EDX, 1);
        c.setw(ESI, 0);
        c.setw(EDI, e.dgroup);
        c.loadSeg(ES, e.pspSel);
        c.loadSeg(CS, retCs);
        c.eip = retIp;
        e.skipReturn = true;
    });
    K(102, "DOS3Call", -1, [](Emu& e, Args&) { dosInt21(e); });
    K(127, "GetPrivateProfileInt", 14, [](Emu& e, Args& a) {
        std::string app = e.str(a.l()), key = e.str(a.l());
        int16_t def = a.sw();
        std::string file = e.str(a.l());
        bool found;
        std::string v = iniGet(profilePath(file), app, key, found);
        if (!found) { e.retw((uint16_t)def); return; }
        e.retw((uint16_t)atoi(v.c_str()));
    });
    K(128, "GetPrivateProfileString", 22, [](Emu& e, Args& a) {
        uint32_t pApp = a.l(), pKey = a.l(), pDef = a.l(), buf = a.l();
        uint16_t size = a.w();
        std::string file = e.str(a.l());
        std::string app = e.str(pApp);
        std::string path = profilePath(file);
        if (!pKey) {
            auto keys = iniKeys(path, app);
            std::string out;
            for (auto& k : keys) { if (out.size() + k.size() + 2 > size) break; out += k; out.push_back('\0'); }
            out.push_back('\0');
            e.wrbuf(buf, out.data(), std::min<size_t>(out.size(), size));
            e.retw((uint16_t)(out.size() >= 2 ? out.size() - 2 : 0));
            return;
        }
        bool found;
        std::string v = iniGet(path, app, e.str(pKey), found);
        if (!found) v = e.str(pDef);
        e.wstr(buf, v, size);
        e.retw((uint16_t)std::min<size_t>(v.size(), size ? size - 1 : 0));
    });
    K(129, "WritePrivateProfileString", 16, [](Emu& e, Args& a) {
        uint32_t pApp = a.l(), pKey = a.l(), pStr = a.l();
        std::string file = e.str(a.l());
        std::string val = e.str(pStr);
        iniSet(profilePath(file), e.str(pApp), pKey ? e.str(pKey) : "", pStr ? val.c_str() : nullptr);
        e.retw(1);
    });
    K(131, "GetDOSEnvironment", 0, [](Emu& e, Args&) { e.retl(segptr(e.envSel, 0)); });
    K(137, "FatalAppExit", 6, [](Emu& e, Args& a) {
        a.w();
        logf("FatalAppExit: %s", e.str(a.l()).c_str());
        e.quit = true;
        e.cpu->halted = true;
    });
    e.registerApi("WIN87EM", 1, "_fpMath", -1, [](Emu& e, Args&) { fpMath(e); });

    e.cpu->interrupt = [&e](CPU& c, uint8_t v) -> bool {
        if (v == 0x21) return dosInt21(e);
        if (v == 0x2f) {
            if (c.ax() == 0x1600) { c.setax(0x0a03); return true; }
            c.setax(0);
            return true;
        }
        if (v == 0x00) { logf("divide error at %s", c.where().c_str()); c.fault = "divide by zero"; return true; }
        if (v == 0x02 || v == 0x75) return true;
        return false;
    };
}

}  // namespace w16
