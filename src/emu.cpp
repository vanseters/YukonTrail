#include "emu.h"

#include <cstdarg>
#include <cstring>
#include <set>

namespace w16 {

Emu* g_emu = nullptr;
bool g_trace = false;
std::set<std::string> g_traceApis;
static FILE* g_logFile = nullptr;

void setLogFile(FILE* f) { g_logFile = f; }

void logf(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char buf[2048];
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    FILE* f = g_logFile ? g_logFile : stderr;
    fputs(buf, f);
    fputc('\n', f);
    fflush(f);
}

static constexpr size_t RAM_SIZE = 128u << 20;

Emu::Emu() {
    g_emu = this;
    mem = std::make_unique<Memory>(RAM_SIZE);
    cpu = std::make_unique<CPU>(*mem);
    cpu->log = [](const std::string& s) { logf("CPU: %s", s.c_str()); };

    thunkSel = allocSelectors(1);
    setSelector(thunkSel, linAlloc(0x10000), 0xffff, true);
    retSel = allocSelectors(1);
    setSelector(retSel, linAlloc(0x10), 0xffff, true);
    cpu->trapSel = thunkSel;
    cpu->returnSel = retSel;
    cpu->trap = [this](CPU& c, uint16_t, uint16_t ip) { onTrap(c, ip); };
    scratchSel = globalAlloc(0x40, 0x10000);
    scratchTop = 0x10000;
}

Emu::~Emu() {}

// ---------------------------------------------------------------------------
uint32_t Emu::linAlloc(uint32_t size) {
    size = (size + 15) & ~15u;
    if (size == 0) size = 16;
    for (auto it = linFreeList.begin(); it != linFreeList.end(); ++it) {
        if (it->second >= size) {
            uint32_t base = it->first, avail = it->second;
            linFreeList.erase(it);
            if (avail > size) linFreeList[base + size] = avail - size;
            linUsed[base] = size;
            memset(mem->ptr(base), 0, size);
            return base;
        }
    }
    if (linTop + size > mem->ram.size()) {
        logf("out of emulated memory (request %u)", size);
        return 0;
    }
    uint32_t base = linTop;
    linTop += size;
    linUsed[base] = size;
    memset(mem->ptr(base), 0, size);
    return base;
}

void Emu::linFree(uint32_t base) {
    auto it = linUsed.find(base);
    if (it == linUsed.end()) return;
    uint32_t size = it->second;
    linUsed.erase(it);
    // merge with neighbours
    auto nx = linFreeList.lower_bound(base);
    if (nx != linFreeList.end() && nx->first == base + size) {
        size += nx->second;
        linFreeList.erase(nx);
    }
    auto pv = linFreeList.lower_bound(base);
    if (pv != linFreeList.begin()) {
        --pv;
        if (pv->first + pv->second == base) {
            pv->second += size;
            return;
        }
    }
    linFreeList[base] = size;
}

// ---------------------------------------------------------------------------
uint16_t Emu::allocSelectors(int count) {
    auto& ldt = mem->ldt;
    for (size_t i = 32; i + count < ldt.size(); i++) {
        bool ok = true;
        for (int k = 0; k < count; k++)
            if (ldt[i + k].present) { ok = false; break; }
        if (ok) {
            for (int k = 0; k < count; k++) { ldt[i + k].present = true; ldt[i + k].base = 0; ldt[i + k].limit = 0; }
            return (uint16_t)((i << 3) | 7);
        }
    }
    logf("out of selectors");
    return 0;
}

void Emu::setSelector(uint16_t sel, uint32_t base, uint32_t limit, bool code) {
    auto& d = mem->ldt[sel >> 3];
    d.present = true;
    d.base = base;
    d.limit = limit;
    d.code = code;
}

void Emu::freeSelector(uint16_t sel) { mem->ldt[sel >> 3] = cpu::Desc(); }

// ---------------------------------------------------------------------------
uint16_t Emu::globalAlloc(uint16_t flags, uint32_t size, bool code) {
    uint32_t alloc = size ? size : 16;
    int nsel = (int)((alloc + 0xffff) >> 16);
    uint32_t base = linAlloc(alloc);
    if (!base && alloc) return 0;
    uint16_t sel = allocSelectors(nsel);
    if (!sel) { linFree(base); return 0; }
    for (int i = 0; i < nsel; i++) {
        uint32_t remain = alloc - (uint32_t)i * 0x10000;
        uint32_t lim = i == 0 ? alloc - 1 : (remain > 0x10000 ? 0xffff : remain - 1);
        setSelector((uint16_t)(sel + 8 * i), base + (uint32_t)i * 0x10000, lim, code);
    }
    GlobalBlock b;
    b.base = base;
    b.size = size;
    b.sel = sel;
    b.nsel = nsel;
    b.flags = flags;
    globals[sel] = b;
    return sel;
}

GlobalBlock* Emu::global(uint16_t h) {
    auto it = globals.find(h | 7);
    if (it == globals.end()) it = globals.find(h);
    return it == globals.end() ? nullptr : &it->second;
}

uint32_t Emu::globalSize(uint16_t h) {
    GlobalBlock* b = global(h);
    return b ? b->size : 0;
}

bool Emu::globalFree(uint16_t h) {
    GlobalBlock* b = global(h);
    if (!b) return false;
    for (int i = 0; i < b->nsel; i++) freeSelector((uint16_t)(b->sel + 8 * i));
    linFree(b->base);
    globals.erase(b->sel);
    return true;
}

uint16_t Emu::globalReAlloc(uint16_t h, uint32_t size, uint16_t flags) {
    GlobalBlock* b = global(h);
    if (!b) return 0;
    if (flags & 0x80) {  // GMEM_MODIFY
        b->flags = (b->flags & ~0x2) | (flags & 0x2);
        return b->sel;
    }
    uint32_t alloc = size ? size : 16;
    int nsel = (int)((alloc + 0xffff) >> 16);
    uint32_t nb = linAlloc(alloc);
    if (!nb) return 0;
    memcpy(mem->ptr(nb), mem->ptr(b->base), std::min(alloc, b->size ? b->size : 16u));
    if ((flags & 0x40) && size > b->size) memset(mem->ptr(nb + b->size), 0, size - b->size);
    linFree(b->base);
    uint16_t sel = b->sel;
    if (nsel > b->nsel) {
        // try to extend the selector run in place
        bool ok = true;
        for (int i = b->nsel; i < nsel; i++)
            if (mem->ldt[(sel >> 3) + i].present) { ok = false; break; }
        if (!ok) {
            uint16_t ns = allocSelectors(nsel);
            for (int i = 0; i < b->nsel; i++) freeSelector((uint16_t)(sel + 8 * i));
            GlobalBlock nbk = *b;
            globals.erase(sel);
            sel = ns;
            nbk.sel = sel;
            globals[sel] = nbk;
            b = &globals[sel];
        } else {
            for (int i = b->nsel; i < nsel; i++) mem->ldt[(sel >> 3) + i].present = true;
        }
    } else {
        for (int i = nsel; i < b->nsel; i++) freeSelector((uint16_t)(sel + 8 * i));
    }
    for (int i = 0; i < nsel; i++) {
        uint32_t remain = alloc - (uint32_t)i * 0x10000;
        uint32_t lim = i == 0 ? alloc - 1 : (remain > 0x10000 ? 0xffff : remain - 1);
        setSelector((uint16_t)(sel + 8 * i), nb + (uint32_t)i * 0x10000, lim, false);
    }
    b->base = nb;
    b->size = size;
    b->nsel = nsel;
    // refresh cached segment registers that point at this block
    for (int s = 0; s < 6; s++) {
        uint16_t cs = cpu->s[s].sel;
        if ((cs >> 3) >= (uint16_t)(sel >> 3) && (cs >> 3) < (uint16_t)((sel >> 3) + nsel)) cpu->loadSeg(s, cs);
    }
    return sel;
}

// ---------------------------------------------------------------------------
std::string Emu::str(uint32_t sp, size_t max) const {
    std::string s;
    if (!sp) return s;
    uint32_t a = lin(sp);
    for (size_t i = 0; i < max; i++) {
        uint8_t c = mem->rb(a + (uint32_t)i);
        if (!c) break;
        s.push_back((char)c);
    }
    return s;
}

void Emu::wstr(uint32_t sp, const std::string& s, size_t bufsize) {
    if (!sp || !bufsize) return;
    size_t n = std::min(s.size(), bufsize - 1);
    uint32_t a = lin(sp);
    for (size_t i = 0; i < n; i++) mem->wb(a + (uint32_t)i, (uint8_t)s[i]);
    mem->wb(a + (uint32_t)n, 0);
}

void Emu::rdbuf(uint32_t sp, void* dst, size_t n) const {
    uint32_t a = lin(sp);
    uint8_t* d = (uint8_t*)dst;
    for (size_t i = 0; i < n; i++) d[i] = mem->rb(a + (uint32_t)i);
}

void Emu::wrbuf(uint32_t sp, const void* src, size_t n) {
    uint32_t a = lin(sp);
    const uint8_t* s = (const uint8_t*)src;
    if (a + n <= mem->ram.size()) memcpy(mem->ptr(a), s, n);
}

uint32_t Emu::scratchAlloc(uint32_t n) {
    n = (n + 3) & ~3u;
    if (scratchTop < n + 0x100) { logf("scratch exhausted"); scratchTop = 0x10000; }
    scratchTop -= n;
    memset(mem->ptr(lin(segptr(scratchSel, (uint16_t)scratchTop))), 0, n);
    return segptr(scratchSel, (uint16_t)scratchTop);
}

// ---------------------------------------------------------------------------
uint16_t Args::w() {
    pos += 2;
    return e.mem->rw(base + total - pos);
}
uint32_t Args::l() {
    pos += 4;
    return e.mem->rd(base + total - pos);
}

void Emu::registerApi(const char* mod, int ord, const char* name, int argBytes, std::function<void(Emu&, Args&)> fn) {
    apiIndex[{mod, ord}] = (int)apis.size();
    apis.push_back({mod, ord, name, argBytes, std::move(fn)});
}

uint16_t Emu::thunkFor(const std::string& mod, int ord) {
    auto key = std::make_pair(mod, ord);
    auto it = thunkOf.find(key);
    if (it != thunkOf.end()) return it->second;
    uint16_t ip = (uint16_t)thunkApi.size();
    auto ai = apiIndex.find(key);
    thunkApi.push_back(ai == apiIndex.end() ? -1 : ai->second);
    thunkName.push_back(mod + "." + std::to_string(ord));
    thunkOf[key] = ip;
    return ip;
}

uint32_t Emu::makeNativeProc(int argBytes, std::function<void(Emu&, Args&)> fn) {
    nativeProcs.push_back(std::move(fn));
    nativeArgBytes.push_back(argBytes);
    return segptr(thunkSel, (uint16_t)(0x8000 + nativeProcs.size() - 1));
}

void Emu::onTrap(CPU& c, uint16_t ip) {
    uint32_t ssb = c.s[cpu::SS].base;
    uint16_t sp = c.sp();
    uint16_t retIp = c.mem.rw(ssb + sp), retCs = c.mem.rw(ssb + (uint16_t)(sp + 2));
    int argBytes;
    std::function<void(Emu&, Args&)>* fn = nullptr;
    const char* name = "?";
    if (ip >= 0x8000) {
        int idx = ip - 0x8000;
        if (idx >= (int)nativeProcs.size()) { c.fault = "bad native proc"; return; }
        argBytes = nativeArgBytes[idx];
        fn = &nativeProcs[idx];
        name = "native";
    } else {
        if (ip >= thunkApi.size()) { c.fault = "bad thunk"; return; }
        int ai = thunkApi[ip];
        if (ai < 0) {
            // Unknown import: we can't know its argument size, so stopping is the only safe option.
            logf("UNIMPLEMENTED API %s called from %04X:%04X", thunkName[ip].c_str(), retCs, retIp);
            c.fault = "unimplemented Windows function " + thunkName[ip];
            return;
        }
        ApiDef& d = apis[ai];
        argBytes = d.argBytes;
        fn = &d.fn;
        name = d.name;
    }
    uint32_t total = argBytes > 0 ? (uint32_t)argBytes : 0;
    Args a(*this, ssb + (uint16_t)(sp + 4), total);
    if (g_trace) logf("-> %s (from %04X:%04X)", name, retCs, retIp);
    else if (!g_traceApis.empty() && g_traceApis.count(name)) {
        // log the raw argument words
        char buf[256];
        int n = snprintf(buf, sizeof buf, "-> %s (from %04X:%04X) args:", name, retCs, retIp);
        for (uint32_t i = 0; i < total && n < 240; i += 2) n += snprintf(buf + n, sizeof buf - n, " %04X", c.mem.rw(ssb + (uint16_t)(sp + 4 + total - 2 - i)));
        logf("%s", buf);
    }
    skipReturn = false;
    (*fn)(*this, a);
    if (skipReturn || !c.fault.empty()) return;
    // perform far return, popping arguments for pascal functions
    uint16_t sp2 = c.sp();
    (void)sp2;
    c.setw(cpu::ESP, (uint16_t)(sp + 4 + total));
    c.loadSeg(cpu::CS, retCs);
    c.eip = retIp;
}

uint32_t Emu::call16(uint32_t fp, std::initializer_list<Arg> args) {
    CPU& c = *cpu;
    if (isNativeProc(fp)) {
        // direct native call: marshal args onto the stack so Args can read them
        uint32_t saveEsp = c.r[cpu::ESP];
        int total = 0;
        for (auto& a : args) {
            if (a.isLong) { c.push32(a.v); total += 4; } else { c.push16((uint16_t)a.v); total += 2; }
        }
        c.push16(0); c.push16(0);  // fake return address
        Args ar(*this, c.s[cpu::SS].base + (uint16_t)(c.sp() + 4), (uint32_t)total);
        uint32_t saveEax = c.r[cpu::EAX], saveEdx = c.r[cpu::EDX];
        nativeProcs[nativeIndex(fp)](*this, ar);
        uint32_t res = ((uint32_t)c.dx() << 16) | c.ax();
        c.r[cpu::ESP] = saveEsp;
        c.r[cpu::EAX] = saveEax;
        c.r[cpu::EDX] = saveEdx;
        return res;
    }
    uint32_t save[8];
    memcpy(save, c.r, sizeof save);
    cpu::SegReg segs[6];
    memcpy(segs, c.s, sizeof segs);
    uint32_t saveEip = c.eip, saveFlags = c.flags;
    for (auto& a : args) {
        if (a.isLong) { c.push16((uint16_t)(a.v >> 16)); c.push16((uint16_t)a.v); }
        else c.push16((uint16_t)a.v);
    }
    c.loadSeg(cpu::DS, dgroup);
    c.setax(dgroup);
    c.callFar((uint16_t)(fp >> 16), (uint16_t)fp);
    uint32_t res = ((uint32_t)c.dx() << 16) | c.ax();
    memcpy(c.r, save, sizeof save);
    for (int i = 0; i < 6; i++) {
        if (mem->desc(segs[i].sel) || (segs[i].sel >> 3) == 0) c.loadSeg(i, segs[i].sel);
        else c.s[i] = cpu::SegReg{};
    }
    c.eip = saveEip;
    c.flags = saveFlags;
    return res;
}

}  // namespace w16
