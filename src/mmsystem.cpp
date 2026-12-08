// MMSYSTEM: wave output, timers, MCI.
#include <cstring>
#include <deque>
#include <map>

#include "emu.h"
#include "host.h"
#include "win16.h"

namespace w16 {

struct WaveOut {
    uint16_t h = 0;
    uint32_t callback = 0, instance = 0, flags = 0;
    int rate = 11025, bits = 8, channels = 1;
    std::deque<std::pair<uint32_t, uint32_t>> pending;  // host id, WAVEHDR segptr
    uint64_t bytesWritten = 0;
};

static std::map<uint16_t, WaveOut> g_waves;
static uint16_t g_nextWave = 0x0100;

static void waveNotify(WaveOut& wo, uint16_t msg, uint32_t p1) {
    uint32_t type = wo.flags & 0x70000;
    if (type == 0x10000) postMessage((uint16_t)wo.callback, msg, wo.h, p1);
    else if (type == 0x30000 && wo.callback)
        g_emu->call16(wo.callback, {Emu::W(wo.h), Emu::W((uint16_t)(msg - 0x3bb + 0x3bb)), Emu::L(wo.instance), Emu::L(p1), Emu::L(0)});
}

static void markDone(WaveOut& wo, uint32_t hdr) {
    Emu& e = *g_emu;
    uint32_t fl = e.rd(hdr + 16);
    fl = (fl & ~0x10u) | 1u;
    e.wd(hdr + 16, fl);
    waveNotify(wo, MM_WOM_DONE, hdr);
}

void mmPoll() {
    if (g_waves.empty()) return;
    auto done = host::audioDone();
    for (uint32_t id : done) {
        for (auto& kv : g_waves) {
            auto& q = kv.second.pending;
            for (auto it = q.begin(); it != q.end(); ++it) {
                if (it->first == id) {
                    uint32_t hdr = it->second;
                    q.erase(it);
                    markDone(kv.second, hdr);
                    goto next;
                }
            }
        }
    next:;
    }
}

void registerMmsystem(Emu& e) {
    auto M = [&](int ord, const char* name, int ab, std::function<void(Emu&, Args&)> fn) { e.registerApi("MMSYSTEM", ord, name, ab, fn); };
    M(404, "waveOutOpen", 22, [](Emu& e, Args& a) {
        uint32_t ph = a.l();
        a.w();
        uint32_t fmt = a.l(), cb = a.l(), inst = a.l(), flags = a.l();
        uint16_t tag = e.rw(fmt), ch = e.rw(fmt + 2);
        uint32_t rate = e.rd(fmt + 4);
        uint16_t bits = tag == 1 ? e.rw(fmt + 14) : 8;
        if (tag != 1 || (bits != 8 && bits != 16) || ch < 1 || ch > 2) { e.retw(32); return; }  // WAVERR_BADFORMAT
        if (flags & 1) { e.retw(0); return; }  // WAVE_FORMAT_QUERY
        if (!g_waves.empty()) { e.retw(4); return; }  // MMSYSERR_ALLOCATED
        logf("waveOutOpen: %u Hz, %d-bit, %d channel(s)", rate, bits, ch);
        if (!host::audioOpen((int)rate, bits, ch)) { e.retw(2); return; }  // MMSYSERR_BADDEVICEID
        WaveOut wo;
        wo.h = g_nextWave++;
        wo.callback = cb;
        wo.instance = inst;
        wo.flags = flags;
        wo.rate = (int)rate;
        wo.bits = bits;
        wo.channels = ch;
        g_waves[wo.h] = wo;
        if (ph) e.ww(ph, wo.h);
        waveNotify(g_waves[wo.h], MM_WOM_OPEN, 0);
        e.retw(0);
    });
    M(405, "waveOutClose", 2, [](Emu& e, Args& a) {
        uint16_t h = a.w();
        auto it = g_waves.find(h);
        if (it == g_waves.end()) { e.retw(5); return; }
        if (!it->second.pending.empty()) { e.retw(33); return; }  // WAVERR_STILLPLAYING
        WaveOut wo = it->second;
        g_waves.erase(it);
        host::audioClose();
        waveNotify(wo, MM_WOM_CLOSE, 0);
        e.retw(0);
    });
    M(406, "waveOutPrepareHeader", 8, [](Emu& e, Args& a) {
        a.w();
        uint32_t hdr = a.l();
        a.w();
        e.wd(hdr + 16, e.rd(hdr + 16) | 2);
        e.retw(0);
    });
    M(407, "waveOutUnprepareHeader", 8, [](Emu& e, Args& a) {
        a.w();
        uint32_t hdr = a.l();
        a.w();
        uint32_t fl = e.rd(hdr + 16);
        if (fl & 0x10) { e.retw(33); return; }
        e.wd(hdr + 16, fl & ~2u);
        e.retw(0);
    });
    M(408, "waveOutWrite", 8, [](Emu& e, Args& a) {
        uint16_t h = a.w();
        uint32_t hdr = a.l();
        a.w();
        auto it = g_waves.find(h);
        if (it == g_waves.end()) { e.retw(5); return; }
        uint32_t data = e.rd(hdr), len = e.rd(hdr + 4);
        uint32_t lin = e.lin(data);
        if (lin + len > e.mem->ram.size()) len = 0;
        uint32_t id = host::audioQueue(len ? e.mem->ptr(lin) : nullptr, len);
        e.wd(hdr + 16, (e.rd(hdr + 16) & ~1u) | 0x10);
        it->second.pending.push_back({id, hdr});
        it->second.bytesWritten += len;
        e.retw(0);
    });
    M(411, "waveOutReset", 2, [](Emu& e, Args& a) {
        uint16_t h = a.w();
        auto it = g_waves.find(h);
        if (it == g_waves.end()) { e.retw(5); return; }
        host::audioReset();
        auto q = it->second.pending;
        it->second.pending.clear();
        for (auto& p : q) markDone(it->second, p.second);
        e.retw(0);
    });
    M(412, "waveOutGetPosition", 8, [](Emu& e, Args& a) {
        uint16_t h = a.w();
        uint32_t mmt = a.l();
        a.w();
        auto it = g_waves.find(h);
        if (it == g_waves.end()) { e.retw(5); return; }
        uint64_t bytes = host::audioPlayedBytes();
        int bpf = it->second.bits / 8 * it->second.channels;
        uint16_t type = e.rw(mmt);
        if (type == 1) e.wd(mmt + 2, (uint32_t)(bytes * 1000 / ((uint64_t)it->second.rate * bpf)));
        else if (type == 2) e.wd(mmt + 2, (uint32_t)(bytes / bpf));
        else { e.ww(mmt, 4); e.wd(mmt + 2, (uint32_t)bytes); }
        e.retw(0);
    });
    M(416, "waveOutSetVolume", 6, [](Emu& e, Args& a) {
        a.w();
        uint32_t v = a.l();
        host::audioSetVolume((v & 0xffff) / 65535.0f, (v >> 16) / 65535.0f);
        e.retw(0);
    });
    M(607, "timeGetTime", 0, [](Emu& e, Args&) { e.retl(nowMs()); });
    M(701, "mciSendCommand", 12, [](Emu& e, Args& a) {
        uint16_t dev = a.w(), msg = a.w();
        uint32_t flags = a.l(), parms = a.l();
        logf("mciSendCommand(dev %d, msg %04X, flags %08X, parms %08X)", dev, msg, flags, parms);
        if (msg == 0x803 && parms) {
            // MCI_OPEN: report that no MCI device is available
            e.retl(0x10a);  // MCIERR_CANNOT_LOAD_DRIVER
            return;
        }
        e.retl(0x101);  // MCIERR_INVALID_DEVICE_ID
    });
}

}  // namespace w16
