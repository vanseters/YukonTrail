// Core of the Windows 3.1 runtime: memory, selectors, module loading, API thunks.
#pragma once
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "cpu.h"

namespace w16 {

using cpu::CPU;
using cpu::Memory;

void logf(const char* fmt, ...);
extern bool g_trace;  // trace every API call
extern std::set<std::string> g_traceApis;

inline uint32_t segptr(uint16_t sel, uint16_t off) { return ((uint32_t)sel << 16) | off; }

struct Emu;

// Reads pascal-convention arguments (pushed left to right) in declaration order.
struct Args {
    Emu& e;
    uint32_t base;   // linear address of first byte after return address
    uint32_t total;  // total bytes of arguments
    uint32_t pos;    // bytes consumed so far (from the high end)
    Args(Emu& emu, uint32_t b, uint32_t t) : e(emu), base(b), total(t), pos(0) {}
    uint16_t w();
    int16_t sw() { return (int16_t)w(); }
    uint32_t l();
    int32_t sl() { return (int32_t)l(); }
};

struct ApiDef {
    const char* module;
    int ordinal;
    const char* name;
    int argBytes;      // pascal argument bytes; -1 = register-based (no stack args); -2 = cdecl
    std::function<void(Emu&, Args&)> fn;
};

struct GlobalBlock {
    uint32_t base = 0;
    uint32_t size = 0;
    uint16_t sel = 0;
    int nsel = 0;
    uint16_t flags = 0;
    int lockCount = 0;
};

struct Resource {
    uint16_t typeId = 0;  // 0 if named
    std::string typeName;
    uint16_t id = 0;      // 0 if named
    std::string name;
    uint32_t fileOff = 0, size = 0;
    uint16_t handle = 0;  // loaded global handle
};

struct Callback16 {
    uint16_t sel, off;
};

struct Emu {
    Emu();
    ~Emu();

    std::unique_ptr<Memory> mem;
    std::unique_ptr<CPU> cpu;

    // ---- linear memory allocator
    uint32_t linAlloc(uint32_t size);
    void linFree(uint32_t base);
    std::map<uint32_t, uint32_t> linUsed;  // base -> size
    std::map<uint32_t, uint32_t> linFreeList;
    uint32_t linTop = 0x10000;

    // ---- selectors
    uint16_t allocSelectors(int count);
    void setSelector(uint16_t sel, uint32_t base, uint32_t limit, bool code);
    void freeSelector(uint16_t sel);

    // ---- global heap (handle == first selector)
    std::map<uint16_t, GlobalBlock> globals;
    uint16_t globalAlloc(uint16_t flags, uint32_t size, bool code = false);
    uint16_t globalReAlloc(uint16_t h, uint32_t size, uint16_t flags);
    bool globalFree(uint16_t h);
    GlobalBlock* global(uint16_t h);
    uint32_t globalSize(uint16_t h);

    // ---- memory helpers (segment:offset)
    uint32_t lin(uint32_t sp) const { return mem->lin((uint16_t)(sp >> 16), sp & 0xffff); }
    uint8_t* ptr(uint32_t sp) { return mem->ptr(lin(sp)); }
    uint8_t rb(uint32_t sp) const { return mem->rb(lin(sp)); }
    uint16_t rw(uint32_t sp) const { return mem->rw(lin(sp)); }
    uint32_t rd(uint32_t sp) const { return mem->rd(lin(sp)); }
    void wb(uint32_t sp, uint8_t v) { mem->wb(lin(sp), v); }
    void ww(uint32_t sp, uint16_t v) { mem->ww(lin(sp), v); }
    void wd(uint32_t sp, uint32_t v) { mem->wd(lin(sp), v); }
    std::string str(uint32_t sp, size_t max = 4096) const;
    void wstr(uint32_t sp, const std::string& s, size_t bufsize);  // writes with terminator, truncating
    void rdbuf(uint32_t sp, void* dst, size_t n) const;
    void wrbuf(uint32_t sp, const void* src, size_t n);

    // ---- module
    std::vector<uint8_t> exe;
    std::vector<uint16_t> segSel;  // 1-based segment number -> selector
    uint16_t dgroup = 0;           // hInstance
    uint16_t hModule = 0;
    uint16_t pspSel = 0, envSel = 0;
    std::vector<std::pair<uint8_t, uint16_t>> entries;  // ordinal-1 -> (seg, off)
    std::vector<Resource> resources;
    std::string exePath;  // DOS path of the executable
    bool loadNE(const std::vector<uint8_t>& image, const std::string& dosPath);
    void start();  // set up registers for the entry point
    uint32_t entryPoint(int ordinal) const;

    // ---- API thunks
    uint16_t thunkSel = 0, retSel = 0;
    std::vector<ApiDef> apis;
    std::map<std::pair<std::string, int>, int> apiIndex;
    std::vector<int> thunkApi;  // thunk ip -> api index (-1 unknown)
    std::vector<std::string> thunkName;
    std::map<std::pair<std::string, int>, uint16_t> thunkOf;
    uint16_t thunkFor(const std::string& mod, int ord);
    void registerApi(const char* mod, int ord, const char* name, int argBytes, std::function<void(Emu&, Args&)> fn);
    void onTrap(CPU& c, uint16_t ip);
    // native procedures callable from 16-bit code (e.g. built-in window procedures)
    std::vector<std::function<void(Emu&, Args&)>> nativeProcs;
    std::vector<int> nativeArgBytes;
    uint32_t makeNativeProc(int argBytes, std::function<void(Emu&, Args&)> fn);
    bool isNativeProc(uint32_t fp) const { return (fp >> 16) == thunkSel && (fp & 0xffff) >= 0x8000; }
    int nativeIndex(uint32_t fp) const { return (int)(fp & 0xffff) - 0x8000; }

    // return-value helpers used inside API handlers
    void retw(uint16_t v) { cpu->setax(v); }
    void retl(uint32_t v) { cpu->setax((uint16_t)v); cpu->setdx((uint16_t)(v >> 16)); }
    bool skipReturn = false;  // handler performed its own control transfer

    // ---- calling into 16-bit code
    // Calls a far pascal function with the given word/long arguments; returns DX:AX.
    struct Arg { uint32_t v; bool isLong; };
    uint32_t call16(uint32_t fp, std::initializer_list<Arg> args);
    static Arg W(uint16_t v) { return {v, false}; }
    static Arg L(uint32_t v) { return {v, true}; }

    // scratch memory for passing structures to callbacks
    uint16_t scratchSel = 0;
    uint32_t scratchTop = 0;
    uint32_t scratchAlloc(uint32_t n);  // returns segptr; freed by scratchRelease
    void scratchRelease(uint32_t mark) { scratchTop = mark; }

    bool quit = false;
    int exitCode = 0;
    std::function<void()> idleHook;
};

extern Emu* g_emu;

}  // namespace w16
