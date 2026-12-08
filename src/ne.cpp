// NE (Windows 3.x "New Executable") loader.
#include <cstring>

#include "emu.h"

namespace w16 {

static uint16_t rw16(const std::vector<uint8_t>& d, size_t o) { return o + 1 < d.size() ? (uint16_t)(d[o] | (d[o + 1] << 8)) : 0; }
static uint32_t rd32(const std::vector<uint8_t>& d, size_t o) { return rw16(d, o) | ((uint32_t)rw16(d, o + 2) << 16); }

// Constants exported by KERNEL.
static bool kernelConstant(int ord, uint16_t& value) {
    switch (ord) {
        case 113: value = 3; return true;        // __AHSHIFT
        case 114: value = 8; return true;        // __AHINCR
        case 178: value = 0x0425; return true;   // __WINFLAGS: PMODE|CPU386|ENHANCED|80x87
        case 173: value = 0xf000; return true;   // __ROMBIOS
        case 174: value = 0xa000; return true;   // __A000H
        case 181: value = 0xb000; return true;
        case 182: value = 0xb800; return true;
        case 183: value = 0x0000; return true;   // __0000H
        case 193: value = 0x0040; return true;   // __0040H
        case 194: value = 0xf000; return true;
        case 195: value = 0xc000; return true;
    }
    return false;
}

uint32_t Emu::entryPoint(int ordinal) const {
    if (ordinal < 1 || ordinal > (int)entries.size()) return 0;
    auto e = entries[ordinal - 1];
    if (!e.first) return 0;
    return segptr(segSel[e.first], e.second);
}

bool Emu::loadNE(const std::vector<uint8_t>& image, const std::string& dosPath) {
    exe = image;
    exePath = dosPath;
    const auto& d = exe;
    if (d.size() < 0x40 || d[0] != 'M' || d[1] != 'Z') return false;
    uint32_t ne = rd32(d, 0x3c);
    if (d[ne] != 'N' || d[ne + 1] != 'E') return false;
    auto H = [&](int o) { return rw16(d, ne + o); };
    int nseg = H(0x1c), nmod = H(0x1e);
    uint32_t segtab = ne + H(0x22), restab = ne + H(0x24), modtab = ne + H(0x28), impn = ne + H(0x2a);
    uint32_t enttab = ne + H(0x04);
    int shift = H(0x32);
    int autodata = H(0x0e);
    uint16_t heapSize = H(0x10), stackSize = H(0x12);

    std::vector<std::string> mods;
    for (int i = 0; i < nmod; i++) {
        uint32_t o = impn + rw16(d, modtab + 2 * i);
        mods.push_back(std::string((const char*)&d[o + 1], d[o]));
    }

    // allocate segments
    segSel.assign(nseg + 1, 0);
    struct SegInfo { uint32_t off, len; uint16_t flags; uint32_t minalloc; };
    std::vector<SegInfo> segs(nseg + 1);
    for (int i = 1; i <= nseg; i++) {
        uint32_t o = segtab + 8 * (i - 1);
        SegInfo s;
        s.off = (uint32_t)rw16(d, o) << shift;
        s.len = rw16(d, o + 2);
        s.flags = rw16(d, o + 4);
        s.minalloc = rw16(d, o + 6);
        if (s.len == 0 && s.off != 0) s.len = 0x10000;
        if (s.minalloc == 0) s.minalloc = 0x10000;
        segs[i] = s;
        bool code = !(s.flags & 1);
        uint32_t size = s.minalloc;
        if (i == autodata) size = 0x10000;  // DGROUP gets a full 64K (local heap + stack)
        uint16_t sel = globalAlloc(0x40, size, code);
        segSel[i] = sel;
        if (s.off && s.len) memcpy(mem->ptr(global(sel)->base), &d[s.off], std::min<uint32_t>(s.len, size));
    }
    dgroup = segSel[autodata];
    hModule = dgroup;

    // entry table
    {
        uint32_t p = enttab;
        while (p < d.size()) {
            int cnt = d[p];
            if (!cnt) break;
            int ind = d[p + 1];
            p += 2;
            for (int i = 0; i < cnt; i++) {
                if (ind == 0) entries.push_back({0, 0});
                else if (ind == 0xff) { entries.push_back({d[p + 3], rw16(d, p + 4)}); p += 6; }
                else { entries.push_back({(uint8_t)ind, rw16(d, p + 1)}); p += 3; }
            }
            if (ind == 0) continue;
        }
    }

    // relocations
    for (int i = 1; i <= nseg; i++) {
        SegInfo& s = segs[i];
        if (!(s.flags & 0x100) || !s.off) continue;
        uint32_t r = s.off + s.len;
        int n = rw16(d, r);
        uint32_t segBase = global(segSel[i])->base;
        for (int j = 0; j < n; j++) {
            uint32_t rp = r + 2 + 8 * j;
            uint8_t stype = d[rp], flags = d[rp + 1];
            uint16_t off = rw16(d, rp + 2), t1 = rw16(d, rp + 4), t2 = rw16(d, rp + 6);
            bool additive = flags & 4;
            int ttype = flags & 3;
            if (ttype == 3) continue;  // OSFIXUP (FP emulator) - interpreted natively
            uint16_t tsel = 0, toff = 0;
            bool isConst = false;
            if (ttype == 0) {
                if ((t1 & 0xff) == 0xff) {
                    uint32_t ep = entryPoint(t2);
                    tsel = (uint16_t)(ep >> 16);
                    toff = (uint16_t)ep;
                } else {
                    tsel = segSel[t1 & 0xff];
                    toff = t2;
                }
            } else {
                std::string mod = mods[t1 - 1];
                int ord;
                if (ttype == 1) ord = t2;
                else {
                    uint32_t no = impn + t2;
                    std::string nm((const char*)&d[no + 1], d[no]);
                    logf("import by name %s.%s not supported", mod.c_str(), nm.c_str());
                    ord = 0;
                }
                uint16_t cv;
                if (mod == "KERNEL" && kernelConstant(ord, cv)) {
                    isConst = true;
                    tsel = cv;
                    toff = cv;
                } else {
                    tsel = thunkSel;
                    toff = thunkFor(mod, ord);
                }
            }
            auto apply = [&](uint32_t at, uint16_t cur) {
                uint8_t* p = mem->ptr(segBase + at);
                auto put16 = [&](uint32_t o, uint16_t v) { p[o] = (uint8_t)v; p[o + 1] = (uint8_t)(v >> 8); };
                switch (stype & 0x7f) {
                    case 0: p[0] = (uint8_t)(additive ? p[0] + toff : toff); break;
                    case 2: put16(0, additive ? (uint16_t)(cur + tsel) : tsel); break;
                    case 3:
                        if (isConst) { put16(0, toff); break; }
                        put16(0, additive ? (uint16_t)(cur + toff) : toff);
                        put16(2, tsel);
                        break;
                    case 5: put16(0, additive ? (uint16_t)(cur + toff) : toff); break;
                    default: logf("unsupported reloc source type %d", stype); break;
                }
            };
            if (additive) {
                uint16_t cur = (uint16_t)(mem->ptr(segBase + off)[0] | (mem->ptr(segBase + off)[1] << 8));
                apply(off, cur);
            } else {
                uint32_t at = off;
                int guard = 0;
                while (at < 0x10000 && guard++ < 0x10000) {
                    uint8_t* p = mem->ptr(segBase + at);
                    uint16_t next = (uint16_t)(p[0] | (p[1] << 8));
                    apply(at, 0);
                    if (next == 0xffff) break;
                    at = next;
                }
            }
        }
    }

    // resources
    {
        uint32_t p = restab;
        int rshift = rw16(d, p);
        p += 2;
        while (true) {
            uint16_t t = rw16(d, p);
            if (!t) break;
            int cnt = rw16(d, p + 2);
            p += 8;
            for (int k = 0; k < cnt; k++) {
                Resource r;
                if (t & 0x8000) r.typeId = t & 0x7fff;
                else r.typeName = std::string((const char*)&d[restab + t + 1], d[restab + t]);
                r.fileOff = (uint32_t)rw16(d, p) << rshift;
                r.size = (uint32_t)rw16(d, p + 2) << rshift;
                uint16_t id = rw16(d, p + 6);
                if (id & 0x8000) r.id = id & 0x7fff;
                else r.name = std::string((const char*)&d[restab + id + 1], d[restab + id]);
                resources.push_back(r);
                p += 12;
            }
        }
    }

    // PSP and environment
    envSel = globalAlloc(0x40, 0x100);
    {
        const char env[] = "PATH=C:\\WINDOWS;C:\\MECC\\YUKON\0COMSPEC=C:\\COMMAND.COM\0TEMP=C:\\WINDOWS\\TEMP\0\0\x01\0C:\\MECC\\YUKON\\YUKON.EXE\0";
        wrbuf(segptr(envSel, 0), env, sizeof env);
    }
    pspSel = globalAlloc(0x40, 0x100);
    {
        uint8_t psp[0x100] = {0xcd, 0x20};
        psp[0x2c] = (uint8_t)envSel;
        psp[0x2d] = (uint8_t)(envSel >> 8);
        psp[0x80] = 0;
        psp[0x81] = 0x0d;
        wrbuf(segptr(pspSel, 0), psp, sizeof psp);
    }

    // registers for entry
    uint16_t csSeg = H(0x16), ip = H(0x14);
    uint16_t sp = H(0x18);
    if (!sp) sp = (uint16_t)(segs[autodata].minalloc + stackSize);
    sp &= ~1;
    CPU& c = *cpu;
    c.loadSeg(cpu::CS, segSel[csSeg]);
    c.eip = ip;
    c.loadSeg(cpu::SS, dgroup);
    c.setw(cpu::ESP, sp);
    c.loadSeg(cpu::DS, dgroup);
    c.loadSeg(cpu::ES, pspSel);
    c.r[cpu::EAX] = 0;
    c.r[cpu::EBX] = stackSize;
    c.r[cpu::ECX] = heapSize;
    c.r[cpu::EDI] = dgroup;
    c.r[cpu::ESI] = 0;
    c.r[cpu::EBP] = 0;
    logf("loaded NE: %d segments, DGROUP %04X, entry %04X:%04X, SS:SP %04X:%04X, %zu resources, %zu thunks",
         nseg, dgroup, segSel[csSeg], ip, dgroup, sp, resources.size(), thunkApi.size());
    return true;
}

}  // namespace w16
