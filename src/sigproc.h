// H3000/H3500 signal processor: three TMS32010 PELs on the global bus.
// Port of re/dspsys.py; see that file and the README for the hardware description.
#pragma once
#include "transfer.h"
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include "tms32010.h"

namespace h3500 {

constexpr int PERIOD = 104;                 // PEL cycles per input sample (CLK1/832 = 44,087 Hz)
constexpr uint16_t SYNC_N = 0xCC0;          // 4096-832: output rate == input rate
static const int FLAG_TO_BIT[8] = {10, 0, 9, 8, 13, 11, 14, 12};

// Receives every DAC clock tick: channel, time in PEL cycles, 16-bit DAC word.
struct TickSink {
    virtual void tick(int ch, double t, uint16_t v) = 0;
    virtual ~TickSink() {}
};

class SignalProcessor {
public:
    TMS32010 pel[3];
    uint16_t mail[4] = {0, 0, 0, 0};
    uint16_t* delay = nullptr;              // delay_pages * 65536 words
    unsigned delay_pages = 64, page_mask = 63;
    uint16_t daddr = 0, dpage = 0, dlatch = 0;
    int64_t last_dread_cycle = -1; uint16_t last_dread = 0;
    uint16_t brain_addr = 0, brain_data = 0;
    Transfer transfer;
    uint8_t flags[8] = {0};
    uint16_t adc[2] = {0, 0};
    uint16_t dac[2] = {0, 0};
    uint16_t N[2] = {SYNC_N, SYNC_N};
    int fsel_a = 0, fsel_b = 0;
    double next_tick[2] = {0.0, 0.0};
    uint8_t stat[2] = {0, 0};
    int64_t t = 0;                          // start of the current sample period (PEL cycles)
    int64_t cycle_in_period = 0;
    bool bio_held_low = false;              // co-sim: BIOZ ENABLE latch ($80A3)
    TickSink* sink = nullptr;

    explicit SignalProcessor(unsigned pages = 64, uint16_t* external_delay = nullptr) {
        delay_pages = pages; page_mask = pages - 1;
        delay = external_delay ? external_delay : (uint16_t*)calloc((size_t)pages * 65536, sizeof(uint16_t));
        for (int i = 0; i < 3; i++) {
            pel[i].reset(); pel[i].sp = this; pel[i].index = i;
            for (auto& w : pel[i].prog) w = 0x7F80;
            pel[i].pc = 0x800;
        }
    }

    void load_word(int pel_id, unsigned addr, uint16_t w) { pel[pel_id - 1].prog[addr & 0xFFF] = w; }

    // ---------------------------------------------------------------- bus
    inline uint16_t status(const TMS32010& p) const {
        unsigned v = 0;
        for (int i = 0; i < 8; i++) if (flags[i]) v |= 1u << FLAG_TO_BIT[i];
        if (p.cycles & 1) v |= 0x8000;
        if (stat[0]) v |= 1u << 3;
        if (stat[1]) v |= 1u << 2;
        return (uint16_t)v;
    }

    inline uint16_t dmem(unsigned a) const { return delay[((unsigned)dpage << 16) | a]; }

    inline uint16_t port_in(TMS32010& p, unsigned port) {
        switch (port) {
        case 0: return transfer.status() | status(p);
        case 1: case 2: case 3: return mail[port];
        case 4: {
            if (p.cycles == last_dread_cycle) return last_dread;
            uint16_t v = dlatch;
            daddr = (daddr + 1) & 0xFFFF;
            dlatch = dmem(daddr);
            last_dread_cycle = p.cycles; last_dread = v;
            return v;
        }
        case 5: transfer.address(); return brain_addr;
        case 6: transfer.data(); return brain_data;
        default: return cycle_in_period < PERIOD / 2 ? adc[1] : adc[0];
        }
    }

    inline void extended_write(uint16_t v) {
        unsigned sel = v >> 13;
        transfer.extended(v);
        if (sel == 0) dpage = v & page_mask;
        else if (sel == 1) { int ch = (v >> 12) & 1; N[ch] = v & 0xFFF; }
        else if (sel == 4) flags[(v >> 10) & 7] = v & 1;
    }

    inline void port_out(TMS32010&, unsigned port, uint16_t v) {
        switch (port) {
        case 0: extended_write(v); return;
        case 1: case 2: case 3: mail[port] = v; return;
        case 4: delay[((unsigned)dpage << 16) | daddr] = v; return;
        case 5: dac[0] = v; stat[0] = 0; return;
        case 6: dac[1] = v; stat[1] = 0; return;
        default: daddr = v; dlatch = dmem(daddr); return;
        }
    }

    inline bool bio() const {
        if (bio_held_low) return true;
        return cycle_in_period >= PERIOD / 2;
    }

    // brain side
    void brain_global_write(unsigned port, uint16_t w) {
        if (port == 0) extended_write(w);
        else if (port <= 3) mail[port] = w;
    }
    void brain_host_write(unsigned pel_id, unsigned addr, uint16_t w) {
        brain_addr = (uint16_t)(((pel_id & 0xF) << 12) | (addr & 0xFFF)); brain_data = w; transfer.write();
    }

    // ---------------------------------------------------------------- clocks
    inline uint16_t clock_n(int ch) const {
        if (fsel_a == 0 && fsel_b == 0) return SYNC_N;
        if (fsel_a == 0 && fsel_b == 1) return N[1];
        return N[ch];
    }
    inline void synth(double upto) {
        for (int ch = 0; ch < 2; ch++) {
            while (next_tick[ch] <= upto) {
                if (sink) sink->tick(ch, next_tick[ch], dac[ch]);
                stat[ch] = 1;
                next_tick[ch] += (4096 - clock_n(ch)) / 8.0;
            }
        }
    }

    // ---------------------------------------------------------------- run one input sample period
    void run_sample(uint16_t left_in, uint16_t right_in) {
        adc[0] = left_in; adc[1] = right_in;
        int64_t start = t, end = start + PERIOD;
        for (;;) {
            TMS32010* p = &pel[0];
            if (pel[1].cycles < p->cycles) p = &pel[1];
            if (pel[2].cycles < p->cycles) p = &pel[2];
            int64_t c = p->cycles;
            if (c >= end) break;
            synth((double)c);
            cycle_in_period = c - start;
            p->step();
        }
        synth((double)end - 1e-9);
        t = end;
    }
};

// ------------------------------------------------------------------ TMS32010 bus hooks and step
inline uint16_t TMS32010::port_in(unsigned port) { return sp->port_in(*this, port); }
inline void TMS32010::port_out(unsigned port, uint16_t v) { sp->port_out(*this, port, v); }
inline bool TMS32010::bio() { return sp->bio(); }

inline void TMS32010::step() {
    uint16_t w = fetch(); unsigned hi = w >> 8, lo = w & 0xFF; cycles += 1;
    unsigned top = w >> 12;
    if (top <= 2) {
        unsigned sh = (w >> 8) & 0xF;
        int64_t m = (int64_t)s16(dread(ea(lo))) * (1LL << sh);
        if (top == 0) set_acc(sacc() + m);
        else if (top == 1) set_acc(sacc() - m);
        else acc = (uint32_t)m;
        return;
    }
    switch (hi) {
    case 0x30: case 0x31: dwrite(ea(lo), ar[hi & 1]); return;                       // SAR
    case 0x38: case 0x39: ar[hi & 1] = dread(ea(lo)); return;                       // LAR
    case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47: { // IN
        unsigned a = ea(lo); dwrite(a, port_in(hi & 7)); cycles += 1; return; }
    case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F: { // OUT
        unsigned a = ea(lo); port_out(hi & 7, dread(a)); cycles += 1; return; }
    case 0x50: dwrite(ea(lo), acc); return;                                         // SACL
    case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F: {
        unsigned sh = hi & 7; dwrite(ea(lo), (uint32_t)(((uint64_t)acc << sh) >> 16)); return; } // SACH
    case 0x60: set_acc(sacc() + (int64_t)s16(dread(ea(lo))) * 65536); return;       // ADDH
    case 0x61: set_acc(sacc() + dread(ea(lo))); return;                             // ADDS
    case 0x62: set_acc(sacc() - (int64_t)s16(dread(ea(lo))) * 65536); return;       // SUBH
    case 0x63: set_acc(sacc() - dread(ea(lo))); return;                             // SUBS
    case 0x64: {                                                                    // SUBC
        int64_t m = (int64_t)dread(ea(lo)) << 15;
        int64_t d = sacc() - m;
        acc = d >= 0 ? (uint32_t)((d << 1) + 1) : (uint32_t)((uint64_t)acc << 1);
        return; }
    case 0x65: acc = (uint32_t)dread(ea(lo)) << 16; return;                          // ZALH
    case 0x66: acc = dread(ea(lo)); return;                                          // ZALS
    case 0x67: { unsigned a = ea(lo); dwrite(a, prog[acc & 0xFFF]); cycles += 2; return; } // TBLR
    case 0x68: if (lo & 0x80) ea(lo); return;                                        // LARP / MAR
    case 0x69: { unsigned a = ea(lo); dwrite(a + 1, dread(a)); return; }             // DMOV
    case 0x6A: t = dread(ea(lo)); return;                                            // LT
    case 0x6B: { unsigned a = ea(lo); t = dread(a); dwrite(a + 1, t); set_acc(sacc() + s32(p)); return; } // LTD
    case 0x6C: t = dread(ea(lo)); set_acc(sacc() + s32(p)); return;                  // LTA
    case 0x6D: p = (uint32_t)((int64_t)s16(t) * s16(dread(ea(lo)))); return;         // MPY
    case 0x6E: dp = lo & 1; return;                                                  // LDPK
    case 0x6F: dp = dread(ea(lo)) & 1; return;                                       // LDP
    case 0x70: case 0x71: ar[hi & 1] = lo; return;                                   // LARK
    case 0x78: acc = (acc & 0xFFFF0000u) | ((acc ^ dread(ea(lo))) & 0xFFFF); return; // XOR
    case 0x79: acc = acc & dread(ea(lo)); return;                                    // AND
    case 0x7A: acc = acc | dread(ea(lo)); return;                                    // OR
    case 0x7B: { uint16_t v = dread(ea(lo)); ov = v >> 15 & 1; ovm = v >> 14 & 1;    // LST
                 intm = v >> 13 & 1; arp = v >> 8 & 1; dp = v & 1; return; }
    case 0x7C: { unsigned a = !(lo & 0x80) ? (0x80 | (lo & 0x7F)) : ea(lo);          // SST
                 dwrite(a, (ov << 15) | (ovm << 14) | (intm << 13) | 0x1E00 | (arp << 8) | 0xFE | dp); return; }
    case 0x7D: { unsigned a = ea(lo); prog[acc & 0xFFF] = dread(a); cycles += 2; return; } // TBLW
    case 0x7E: acc = lo; return;                                                     // LACK
    case 0x7F:
        switch (lo) {
        case 0x80: return;
        case 0x81: intm = 1; return;
        case 0x82: intm = 0; return;
        case 0x88: { int64_t a = sacc(); set_acc(a < 0 ? -a : a); return; }
        case 0x89: acc = 0; return;
        case 0x8A: ovm = 0; return;
        case 0x8B: ovm = 1; return;
        case 0x8C: push(pc); pc = acc & 0xFFF; cycles += 1; return;                  // CALA
        case 0x8D: pc = pop(); cycles += 1; return;                                  // RET
        case 0x8E: acc = p; return;                                                  // PAC
        case 0x8F: set_acc(sacc() + s32(p)); return;                                 // APAC
        case 0x90: set_acc(sacc() - s32(p)); return;                                 // SPAC
        case 0x9C: acc = pop(); cycles += 1; return;                                 // POP
        case 0x9D: push(acc); cycles += 1; return;                                   // PUSH
        default: illegal = true; return;
        }
    default: break;
    }
    if (hi >= 0x80 && hi <= 0x9F) {                                                  // MPYK
        int k = w & 0x1FFF; if (k & 0x1000) k -= 0x2000;
        p = (uint32_t)((int64_t)s16(t) * k); return;
    }
    if (hi >= 0xF4) {
        uint16_t tgt = fetch() & 0xFFF; cycles += 1; int64_t a = sacc(); bool take = false;
        switch (hi) {
        case 0xF4: take = (ar[arp] & 0x1FF) != 0; ar[arp] = (ar[arp] & 0xFE00) | ((ar[arp] - 1) & 0x1FF); break;
        case 0xF5: take = ov; ov = 0; break;
        case 0xF6: take = bio(); break;
        case 0xF8: push(pc); take = true; break;
        case 0xF9: take = true; break;
        case 0xFA: take = a < 0; break;
        case 0xFB: take = a <= 0; break;
        case 0xFC: take = a > 0; break;
        case 0xFD: take = a >= 0; break;
        case 0xFE: take = a != 0; break;
        case 0xFF: take = a == 0; break;
        default: illegal = true; break;
        }
        if (take) pc = tgt;
        return;
    }
    illegal = true;
}

} // namespace h3500
