// TMS32010 core - reference interpreter.
// Semantics match re/tms32010.py exactly (verified bit-exact against the Python emulator).
#pragma once
#include <cstdint>

namespace h3500 {

class SignalProcessor;

static inline int32_t s16(uint32_t v) { return (int16_t)(uint16_t)v; }
static inline int64_t s32(uint32_t v) { return (int32_t)v; }

struct TMS32010 {
    uint16_t prog[4096];
    uint16_t ram[144];
    uint32_t acc = 0, p = 0;
    uint16_t t = 0;
    uint16_t ar[2] = {0, 0};
    uint8_t arp = 0, dp = 0, ov = 0, ovm = 0, intm = 1;
    uint16_t stack[4] = {0, 0, 0, 0};
    uint16_t pc = 0;
    int64_t cycles = 0;
    bool illegal = false;          // set if an undefined opcode was executed (treated as NOP)

    SignalProcessor* sp = nullptr; // bus owner
    int index = 0;                 // 0..2

    void reset() {
        pc = 0; acc = 0; p = 0; t = 0; ar[0] = ar[1] = 0; arp = 0; dp = 0;
        ov = 0; ovm = 0; intm = 1;
        for (auto& s : stack) s = 0;
        for (auto& r : ram) r = 0;
        cycles = 0;
    }

    inline uint16_t dread(unsigned a) const { a &= 0xFF; return a < 144 ? ram[a] : 0; }
    inline void dwrite(unsigned a, uint32_t v) { a &= 0xFF; if (a < 144) ram[a] = (uint16_t)v; }

    inline unsigned ea(unsigned w) {
        if (!(w & 0x80)) return ((unsigned)dp << 7) | (w & 0x7F);
        unsigned a = ar[arp] & 0xFF;
        if (w & 0x20) ar[arp] = (ar[arp] & 0xFE00) | ((ar[arp] + 1) & 0x1FF);
        else if (w & 0x10) ar[arp] = (ar[arp] & 0xFE00) | ((ar[arp] - 1) & 0x1FF);
        if (!(w & 0x08)) arp = w & 1;
        return a;
    }

    inline void set_acc(int64_t v) {
        if (v > 0x7FFFFFFFLL || v < -0x80000000LL) {
            ov = 1;
            if (ovm) v = v > 0 ? 0x7FFFFFFFLL : -0x80000000LL;
        }
        acc = (uint32_t)v;
    }
    inline int64_t sacc() const { return (int32_t)acc; }

    inline void push(uint32_t v) { stack[3] = stack[2]; stack[2] = stack[1]; stack[1] = stack[0]; stack[0] = v & 0xFFF; }
    inline uint16_t pop() { uint16_t v = stack[0]; stack[0] = stack[1]; stack[1] = stack[2]; stack[2] = stack[3]; return v; }
    inline uint16_t fetch() { uint16_t w = prog[pc & 0xFFF]; pc = (pc + 1) & 0xFFF; return w; }

    // implemented in sigproc.h (needs the bus)
    inline uint16_t port_in(unsigned port);
    inline void port_out(unsigned port, uint16_t v);
    inline bool bio();

    inline void step();
};

} // namespace h3500
