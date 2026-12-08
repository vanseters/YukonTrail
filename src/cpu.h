// x86 interpreter for 16-bit protected-mode Windows 3.1 programs.
// Supports the 386 instruction set (32-bit operand/address prefixes) and an x87 FPU.
#pragma once
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace cpu {

enum { EAX, ECX, EDX, EBX, ESP, EBP, ESI, EDI };
enum { ES, CS, SS, DS, FS, GS };

enum : uint32_t {
    F_CF = 1u << 0, F_PF = 1u << 2, F_AF = 1u << 4, F_ZF = 1u << 6, F_SF = 1u << 7,
    F_TF = 1u << 8, F_IF = 1u << 9, F_DF = 1u << 10, F_OF = 1u << 11,
};

struct Desc {
    uint32_t base = 0;
    uint32_t limit = 0;
    bool present = false;
    bool code = false;
};

// Linear memory + local descriptor table.
struct Memory {
    std::vector<uint8_t> ram;
    std::vector<Desc> ldt;  // indexed by selector >> 3
    explicit Memory(size_t bytes) : ram(bytes, 0), ldt(8192) {}

    uint8_t* ptr(uint32_t lin) { return &ram[lin]; }
    uint8_t rb(uint32_t a) const { return a < ram.size() ? ram[a] : 0xff; }
    uint16_t rw(uint32_t a) const { return rb(a) | (rb(a + 1) << 8); }
    uint32_t rd(uint32_t a) const { return rw(a) | ((uint32_t)rw(a + 2) << 16); }
    void wb(uint32_t a, uint8_t v) { if (a < ram.size()) ram[a] = v; }
    void ww(uint32_t a, uint16_t v) { wb(a, (uint8_t)v); wb(a + 1, (uint8_t)(v >> 8)); }
    void wd(uint32_t a, uint32_t v) { ww(a, (uint16_t)v); ww(a + 2, (uint16_t)(v >> 16)); }

    const Desc* desc(uint16_t sel) const {
        if ((sel >> 3) == 0) return nullptr;
        const Desc& d = ldt[sel >> 3];
        return d.present ? &d : nullptr;
    }
    uint32_t lin(uint16_t sel, uint32_t off) const {
        const Desc* d = desc(sel);
        return d ? d->base + off : off;  // null selector -> treat as linear (debug)
    }
};

struct SegReg {
    uint16_t sel = 0;
    uint32_t base = 0;
    uint32_t limit = 0;
};

class CPU;
// Called when the CPU executes in a "trap" code segment (API thunks).
using TrapFn = std::function<void(CPU&, uint16_t sel, uint16_t ip)>;
using IntFn = std::function<bool(CPU&, uint8_t vec)>;

struct FPU {
    double st[8] = {};
    uint8_t tag[8] = {3, 3, 3, 3, 3, 3, 3, 3};  // 0 valid, 3 empty
    int top = 0;
    uint16_t cw = 0x037f, sw = 0;
    double& ST(int i) { return st[(top + i) & 7]; }
    void push(double v) { top = (top - 1) & 7; st[top] = v; tag[top] = 0; }
    double pop() { double v = st[top]; tag[top] = 3; top = (top + 1) & 7; return v; }
    uint16_t status() const { return (uint16_t)((sw & ~0x3800) | ((top & 7) << 11)); }
    uint16_t tagword() const {
        uint16_t t = 0;
        for (int i = 0; i < 8; i++) t |= (tag[i] & 3) << (2 * i);
        return t;
    }
    void reset() { cw = 0x037f; sw = 0; top = 0; for (auto& t : tag) t = 3; }
};

class CPU {
public:
    explicit CPU(Memory& m) : mem(m) {}

    Memory& mem;
    uint32_t r[8] = {};
    uint32_t eip = 0;
    uint32_t flags = 0x0202;
    SegReg s[6];
    FPU fpu;

    uint16_t trapSel = 0;      // code selector whose execution calls trap()
    uint16_t returnSel = 0;    // selector used as a sentinel return address for callbacks
    TrapFn trap;
    IntFn interrupt;
    bool halted = false;
    std::string fault;         // set on fatal emulation error
    uint64_t icount = 0;
    uint16_t dbgSel = 0, dbgLo = 0, dbgHi = 0;  // instruction trace range
    int dbgCount = 0;
    int depth = 0;

    // register helpers
    uint16_t ax() const { return (uint16_t)r[EAX]; }
    uint16_t bx() const { return (uint16_t)r[EBX]; }
    uint16_t cx() const { return (uint16_t)r[ECX]; }
    uint16_t dx() const { return (uint16_t)r[EDX]; }
    uint16_t si() const { return (uint16_t)r[ESI]; }
    uint16_t di() const { return (uint16_t)r[EDI]; }
    uint16_t sp() const { return (uint16_t)r[ESP]; }
    uint16_t bp() const { return (uint16_t)r[EBP]; }
    void setw(int reg, uint16_t v) { r[reg] = (r[reg] & 0xffff0000u) | v; }
    void setax(uint16_t v) { setw(EAX, v); }
    void setdx(uint16_t v) { setw(EDX, v); }

    bool loadSeg(int sr, uint16_t sel);
    uint32_t lin(int sr, uint32_t off) const { return s[sr].base + off; }

    // stack
    void push16(uint16_t v) { setw(ESP, sp() - 2); mem.ww(s[SS].base + sp(), v); }
    uint16_t pop16() { uint16_t v = mem.rw(s[SS].base + sp()); setw(ESP, sp() + 2); return v; }
    void push32(uint32_t v) { setw(ESP, sp() - 4); mem.wd(s[SS].base + sp(), v); }
    uint32_t pop32() { uint32_t v = mem.rd(s[SS].base + sp()); setw(ESP, sp() + 4); return v; }

    // Run until halted, faulted, or CS == returnSel at the current depth.
    void run();
    // Call a far 16-bit function; args already pushed by caller. Returns when it returns.
    void callFar(uint16_t sel, uint16_t off);

    std::string where() const;
    std::function<void(const std::string&)> log;
    std::function<void()> periodic;  // called every ~1M instructions
    void step();

private:
    // decode state
    int segov = -1;
    bool op32 = false, ad32 = false;
    int rep = 0;  // 0 none, 1 REPE/REP, 2 REPNE
    uint32_t startEip = 0;

    uint8_t fetch8() { uint8_t v = mem.rb(s[CS].base + (eip & 0xffff)); eip = (eip + 1) & 0xffff; return v; }
    uint16_t fetch16() { uint16_t v = fetch8(); v |= fetch8() << 8; return v; }
    uint32_t fetch32() { uint32_t v = fetch16(); v |= (uint32_t)fetch16() << 16; return v; }

    struct ModRM {
        int mod, reg, rm;
        bool isReg;
        int seg;
        uint32_t off;
    };
    ModRM decodeModRM();
    uint32_t ea(const ModRM& m) const { return s[m.seg].base + m.off; }

    uint8_t rm8(const ModRM& m);
    uint16_t rm16(const ModRM& m);
    uint32_t rm32(const ModRM& m);
    void wrm8(const ModRM& m, uint8_t v);
    void wrm16(const ModRM& m, uint16_t v);
    void wrm32(const ModRM& m, uint32_t v);
    uint32_t rmv(const ModRM& m) { return op32 ? rm32(m) : rm16(m); }
    void wrmv(const ModRM& m, uint32_t v) { if (op32) wrm32(m, v); else wrm16(m, (uint16_t)v); }

    uint8_t reg8(int i) const { return i < 4 ? (uint8_t)r[i] : (uint8_t)(r[i - 4] >> 8); }
    void setreg8(int i, uint8_t v) {
        if (i < 4) r[i] = (r[i] & 0xffffff00u) | v;
        else r[i - 4] = (r[i - 4] & 0xffff00ffu) | ((uint32_t)v << 8);
    }
    uint32_t regv(int i) const { return op32 ? r[i] : (r[i] & 0xffff); }
    void setregv(int i, uint32_t v) { if (op32) r[i] = v; else setw(i, (uint16_t)v); }

    void pushv(uint32_t v) { if (op32) push32(v); else push16((uint16_t)v); }
    uint32_t popv() { return op32 ? pop32() : pop16(); }

    // flags
    bool cond(int cc) const;
    void setSZP(uint32_t v, int bits);
    uint32_t alu(int op, uint32_t a, uint32_t b, int bits);
    uint32_t incdec(bool dec, uint32_t a, int bits);
    uint32_t shift(int op, uint32_t v, unsigned cnt, int bits);
    void grp3(const ModRM& m, int bits);
    void strop(uint8_t op);
    void doInt(uint8_t vec);
    void farJump(uint16_t sel, uint32_t off);
    void farCall(uint16_t sel, uint32_t off);
    void farRet(uint16_t extra);
    void op0F();
    void fpuOp(uint8_t op, int segOverride);
    void fault_(const char* msg);

    // FPU helpers
    double fpuReadMem(const ModRM& m, int kind);
    void fpuWriteMem(const ModRM& m, int kind, double v);
    void fpuCompare(double a, double b, bool setEflags);
    int64_t fpuRound(double v) const;
};

double ext80ToDouble(const uint8_t* p);
void doubleToExt80(double v, uint8_t* p);

}  // namespace cpu
