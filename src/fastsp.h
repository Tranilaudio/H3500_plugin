// Optimised signal processor: same behaviour as SignalProcessor (sigproc.h), bit for bit, but
//  - each PEL program word is pre-decoded once into a compact Op (re-decoded if TBLW changes it),
//  - dispatch uses computed goto with separate direct/indirect handlers,
//  - PELs run in a plain cycle loop (cycle, then PEL index: identical order to the reference scheduler),
//  - synthesizer clocks are exact integers in 1/8 PEL cycles.
#pragma once
#include "transfer.h"
#include "delay_latch.h"
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cstddef>

#ifdef H3500_STATS
#define H3500_STAT(x) (x)
#else
#define H3500_STAT(x) ((void)0)
#endif
namespace h3500 {

#ifndef H3500_PERIOD
constexpr int FPERIOD = 104;
#endif
constexpr uint16_t FSYNC_N = 0xCC0;
static const uint8_t FFLAG_TO_BIT[8] = {10, 0, 9, 8, 13, 11, 14, 12};

struct FastTickSink {   // DAC clock tick: channel, time in 1/8 PEL cycles, DAC word
    virtual void tick(int ch, int64_t t8, uint16_t v) = 0;
    virtual ~FastTickSink() {}
};

enum : uint8_t {
    // memory-reference ops come in pairs: even = direct, odd = indirect
    O_ADD, O_ADDi, O_SUB, O_SUBi, O_LAC, O_LACi, O_SAR, O_SARi, O_LAR, O_LARi,
    O_SACL, O_SACLi, O_SACH, O_SACHi, O_ADDH, O_ADDHi, O_ADDS, O_ADDSi, O_SUBH, O_SUBHi, O_SUBS, O_SUBSi,
    O_SUBC, O_SUBCi, O_ZALH, O_ZALHi, O_ZALS, O_ZALSi, O_TBLR, O_TBLRi, O_MAR, O_MARi, O_DMOV, O_DMOVi,
    O_LT, O_LTi, O_LTD, O_LTDi, O_LTA, O_LTAi, O_MPY, O_MPYi, O_LDP, O_LDPi, O_XOR, O_XORi, O_AND, O_ANDi,
    O_OR, O_ORi, O_LST, O_LSTi, O_SST, O_SSTi, O_TBLW, O_TBLWi,
    O_NOP, O_LDPK, O_LARK, O_LACK, O_MPYK, O_DINT, O_EINT, O_ABS, O_ZAC, O_ROVM, O_SOVM, O_CALA, O_RET,
    O_PAC, O_APAC, O_SPAC, O_POP, O_PUSH,
    O_BANZ, O_BV, O_CALL, O_B, O_BLZ, O_BLEZ, O_BGZ, O_BGEZ, O_BNZ, O_BZ,
    // shared-state ops (bus I/O, sample-clock test, undefined): their order between PELs matters
    // local-time ops: depend only on the PEL's own position in the period (host regs, ADC, BIO)
    O_LOCAL, O_INL = O_LOCAL, O_INLi, O_BIOZ,
    // shared-state ops (delay memory, mailboxes, DACs, status/flags, undefined): order between PELs matters
    O_SHARED, O_IN = O_SHARED, O_INi, O_OUT, O_OUTi, O_ILL,
    O_COUNT
};

struct Op { uint8_t code; uint8_t x; uint16_t arg; };  // x: shift / port / AR number; arg: low byte or branch target

struct FastPEL;
struct FastPEL {
    uint16_t prog[4096];
    struct TOp { const void* h; uint16_t arg; uint8_t x; uint8_t code; };
    TOp th[4098];               // direct-threaded code: handler + operands per address, 2 wrap sentinels
    static const void* const* jt_priv;   // filled by FastSP on first construction
    uint16_t ram[256];          // 144 real words; 144..255 read as 0 and ignore writes (see dwrite)
    uint32_t acc, p; uint16_t t; uint16_t ar[2]; uint8_t arp, dp, ov, ovm, intm;
    uint16_t stack[4]; uint16_t pc; int32_t rc; bool illegal;   // rc: cycle relative to the current period start

    void reset() {   // requires jt_priv (published by the first FastSP constructed)
        memset(ram, 0, sizeof ram); acc = p = 0; t = 0; ar[0] = ar[1] = 0; arp = dp = ov = ovm = 0; intm = 1;
        memset(stack, 0, sizeof stack); pc = 0x800; rc = 0; illegal = false;
        for (int i = 0; i < 4096; i++) prog[i] = 0x7F80;
        for (int i = 0; i < 4096; i++) decode(i);
        th[4096] = th[4097] = TOp{jt_priv[O_COUNT], 0, 0, O_NOP};
    }

    void decode(unsigned a) {
        a &= 0xFFF; uint16_t w = prog[a]; unsigned hi = w >> 8, lo = w & 0xFF; Op o{O_ILL, 0, (uint16_t)lo};
        unsigned ind = (lo & 0x80) ? 1 : 0, top = w >> 12;
        auto M = [&](uint8_t base) { o.code = base + ind; };
        if (top <= 2) { M(top == 0 ? O_ADD : top == 1 ? O_SUB : O_LAC); o.x = (w >> 8) & 0xF; }
        else if (hi == 0x30 || hi == 0x31) { M(O_SAR); o.x = hi & 1; }
        else if (hi == 0x38 || hi == 0x39) { M(O_LAR); o.x = hi & 1; }
        else if (hi >= 0x40 && hi <= 0x47) { M((hi & 7) >= 5 ? O_INL : O_IN); o.x = hi & 7; }
        else if (hi >= 0x48 && hi <= 0x4F) { M(O_OUT); o.x = hi & 7; }
        else if (hi == 0x50) M(O_SACL);
        else if (hi >= 0x58 && hi <= 0x5F) { M(O_SACH); o.x = hi & 7; }
        else if (hi == 0x60) M(O_ADDH); else if (hi == 0x61) M(O_ADDS);
        else if (hi == 0x62) M(O_SUBH); else if (hi == 0x63) M(O_SUBS);
        else if (hi == 0x64) M(O_SUBC); else if (hi == 0x65) M(O_ZALH); else if (hi == 0x66) M(O_ZALS);
        else if (hi == 0x67) M(O_TBLR); else if (hi == 0x68) M(O_MAR); else if (hi == 0x69) M(O_DMOV);
        else if (hi == 0x6A) M(O_LT); else if (hi == 0x6B) M(O_LTD); else if (hi == 0x6C) M(O_LTA);
        else if (hi == 0x6D) M(O_MPY); else if (hi == 0x6E) { o.code = O_LDPK; }
        else if (hi == 0x6F) M(O_LDP);
        else if (hi == 0x70 || hi == 0x71) { o.code = O_LARK; o.x = hi & 1; }
        else if (hi == 0x78) M(O_XOR); else if (hi == 0x79) M(O_AND); else if (hi == 0x7A) M(O_OR);
        else if (hi == 0x7B) M(O_LST); else if (hi == 0x7C) M(O_SST); else if (hi == 0x7D) M(O_TBLW);
        else if (hi == 0x7E) o.code = O_LACK;
        else if (hi == 0x7F) {
            switch (lo) {
            case 0x80: o.code = O_NOP; break; case 0x81: o.code = O_DINT; break; case 0x82: o.code = O_EINT; break;
            case 0x88: o.code = O_ABS; break; case 0x89: o.code = O_ZAC; break; case 0x8A: o.code = O_ROVM; break;
            case 0x8B: o.code = O_SOVM; break; case 0x8C: o.code = O_CALA; break; case 0x8D: o.code = O_RET; break;
            case 0x8E: o.code = O_PAC; break; case 0x8F: o.code = O_APAC; break; case 0x90: o.code = O_SPAC; break;
            case 0x9C: o.code = O_POP; break; case 0x9D: o.code = O_PUSH; break; default: o.code = O_ILL;
            }
        } else if (hi >= 0x80 && hi <= 0x9F) {
            int k = w & 0x1FFF; if (k & 0x1000) k -= 0x2000; o.code = O_MPYK; o.arg = (uint16_t)(int16_t)k;
        } else if (hi >= 0xF4) {
            static const uint8_t br[12] = {O_BANZ, O_BV, O_BIOZ, O_ILL, O_CALL, O_B, O_BLZ, O_BLEZ, O_BGZ, O_BGEZ, O_BNZ, O_BZ};
            o.code = br[hi - 0xF4]; o.arg = prog[(a + 1) & 0xFFF] & 0xFFF;
            if (o.code == O_ILL) o.arg = lo;   // illegal two-word form still fetches its second word
            if (hi == 0xF7) { o.code = O_ILL; o.x = 1; }
        }
        th[a] = TOp{jt_priv[o.code], o.arg, o.x, o.code};
    }
    void write_prog(unsigned a, uint16_t w) { a &= 0xFFF; prog[a] = w; decode(a); decode((a - 1) & 0xFFF); }
};

inline const void* const* FastPEL::jt_priv = nullptr;

class FastSP {
public:
    FastPEL pel[3];
    uint16_t mail[4] = {0, 0, 0, 0};
    uint16_t* delay = nullptr; unsigned page_mask = 63;
    uint16_t daddr = 0, dpage = 0;
    DelayLatch delay_latch;
    uint16_t brain_addr = 0, brain_data = 0; Transfer transfer;
    uint8_t flags[8] = {0}; uint16_t flag_bits = 0;
    uint16_t adc[2] = {0, 0}, dac[2] = {0, 0}, N[2] = {FSYNC_N, FSYNC_N};
    int fsel_a = 0, fsel_b = 0;
    int32_t n8[2] = {0, 0};      // next DAC tick, 1/8 PEL cycles, relative to the period start
    int32_t n8min = 0;
    uint8_t stat[2] = {0, 0};
    int64_t t = 0; int32_t cip = 0; bool bio_held_low = false;
    FastTickSink* sink = nullptr;
    uint64_t n_ops = 0, n_shared = 0, n_calls = 0;   // statistics (H3500_STATS builds)
    uint64_t op_hist[O_COUNT] = {0};

    explicit FastSP(unsigned pages = 64, uint16_t* ext = nullptr) {
        page_mask = pages - 1;
        delay = ext ? ext : (uint16_t*)calloc((size_t)pages * 65536, 2);
        if (!FastPEL::jt_priv) run_pel(pel[0], 0, true);   // publish handler tables
        for (auto& p : pel) p.reset();
    }
    void load_word(int pel_id, unsigned a, uint16_t w) { pel[pel_id - 1].write_prog(a, w); }

    inline uint16_t clock_n(int ch) const {
        if (!fsel_a && !fsel_b) return FSYNC_N;
        if (!fsel_a && fsel_b) return N[1];
        return N[ch];
    }
    inline void synth8(int32_t upto8) {     // emit ticks with (relative) time <= upto8, in 1/8 cycles
        for (int ch = 0; ch < 2; ch++)
            while (n8[ch] <= upto8) {
                if (sink) sink->tick(ch, (t << 3) + n8[ch], dac[ch]);
                stat[ch] = 1; n8[ch] += 4096 - clock_n(ch);
            }
        n8min = n8[0] < n8[1] ? n8[0] : n8[1];
    }
    inline void extended_write(uint16_t v) {
        transfer.extended(v);
        unsigned sel = v >> 13;
        if (sel == 0) dpage = v & page_mask;
        else if (sel == 1) N[(v >> 12) & 1] = v & 0xFFF;
        else if (sel == 4) {
            unsigned i = (v >> 10) & 7; flags[i] = v & 1;
            if (v & 1) flag_bits |= 1u << FFLAG_TO_BIT[i]; else flag_bits &= ~(1u << FFLAG_TO_BIT[i]);
        }
    }
    void brain_global_write(unsigned port, uint16_t w) { if (port == 0) extended_write(w); else if (port <= 3) mail[port] = w; }
    void brain_host_write(unsigned pel_id, unsigned a, uint16_t w) { brain_addr = (uint16_t)(((pel_id & 0xF) << 12) | (a & 0xFFF)); brain_data = w; transfer.write(); }

    void run_sample(uint16_t l, uint16_t r);

    // ---- brain side (co-simulation)
    uint16_t brain_bus_read(unsigned port) {
        // The brain runs at a period boundary. cip belongs to the previous PEL op.
        if (port == 4) return delay_latch.read(t, daddr, delay + (unsigned(dpage) << 16));
        return port_in(pel[0], port);
    }
    void hold_period() {            // one sample period with the PELs held in reset: they do not run, the
        delay_latch.settle();
        t += FPERIOD;               // DAC clocks are caught up when they next run (as in the Python reference)
        n8[0] -= FPERIOD * 8; n8[1] -= FPERIOD * 8; n8min -= FPERIOD * 8;
        for (auto& P : pel) P.rc = 0;
    }
    void load_boot(const uint16_t words[3][32]) {   // boot PROM mirrored over 0..7FF, PCs to 0
        for (int i = 0; i < 3; i++) { for (unsigned a = 0; a < 0x800; a++) pel[i].write_prog(a, words[i][a & 31]); pel[i].pc = 0; }
    }

private:
    inline uint16_t port_in(FastPEL& P, unsigned port);
    inline void port_out(unsigned port, uint16_t v);
    inline void run_pel(FastPEL& P, int32_t lim, bool init = false);
    static inline const void* const* jt_real_ptr = nullptr;
};

inline uint16_t FastSP::port_in(FastPEL& P, unsigned port) {
    switch (port) {
    case 0: return (uint16_t)(transfer.status() | flag_bits | ((P.rc & 1) << 15) | (stat[0] << 3) | (stat[1] << 2));
    case 1: case 2: case 3: return mail[port];
    case 4: return delay_latch.read(t + cip, daddr, delay + (unsigned(dpage) << 16));
    case 5: transfer.address(); return brain_addr;
    case 6: transfer.data(); return brain_data;
    default: return cip < FPERIOD / 2 ? adc[1] : adc[0];
    }
}
inline void FastSP::port_out(unsigned port, uint16_t v) {
    switch (port) {
    case 0: extended_write(v); return;
    case 1: case 2: case 3: mail[port] = v; return;
    case 4: delay[((unsigned)dpage << 16) | daddr] = v; return;
    case 5: dac[0] = v; stat[0] = 0; return;
    case 6: dac[1] = v; stat[1] = 0; return;
    default:
        daddr = v;
        delay_latch.select(t + cip, delay[(unsigned(dpage) << 16) | daddr]);
        return;
    }
}

// ---------------------------------------------------------------------------------------------
// Direct-threaded interpreter. Each program address holds its handler address (hnd[]) and operands
// (dec[]). Private ops dispatch straight to their handler; shared ops (bus I/O, BIOZ) dispatch to a
// stub that runs them in place only while they are provably next in global (cycle, PEL) order
// (cycle < lim), and otherwise parks the PEL. Private ops run on past the end of the period.
// Cycles are kept 32-bit, relative to the start of the current period.
inline void FastSP::run_pel(FastPEL& P, int32_t lim, bool init) {
#define JT_ENTRIES(LC_INL, LC_INLi, LC_BIOZ, SH_IN, SH_INi, SH_OUT, SH_OUTi, SH_ILL) { \
        &&L_ADD, &&L_ADDi, &&L_SUB, &&L_SUBi, &&L_LAC, &&L_LACi, &&L_SAR, &&L_SARi, &&L_LAR, &&L_LARi, \
        &&L_SACL, &&L_SACLi, &&L_SACH, &&L_SACHi, &&L_ADDH, &&L_ADDHi, &&L_ADDS, &&L_ADDSi, &&L_SUBH, &&L_SUBHi, &&L_SUBS, &&L_SUBSi, \
        &&L_SUBC, &&L_SUBCi, &&L_ZALH, &&L_ZALHi, &&L_ZALS, &&L_ZALSi, &&L_TBLR, &&L_TBLRi, &&L_MAR, &&L_MARi, &&L_DMOV, &&L_DMOVi, \
        &&L_LT, &&L_LTi, &&L_LTD, &&L_LTDi, &&L_LTA, &&L_LTAi, &&L_MPY, &&L_MPYi, &&L_LDP, &&L_LDPi, &&L_XOR, &&L_XORi, &&L_AND, &&L_ANDi, \
        &&L_OR, &&L_ORi, &&L_LST, &&L_LSTi, &&L_SST, &&L_SSTi, &&L_TBLW, &&L_TBLWi, \
        &&L_NOP, &&L_LDPK, &&L_LARK, &&L_LACK, &&L_MPYK, &&L_DINT, &&L_EINT, &&L_ABS, &&L_ZAC, &&L_ROVM, &&L_SOVM, &&L_CALA, &&L_RET, \
        &&L_PAC, &&L_APAC, &&L_SPAC, &&L_POP, &&L_PUSH, \
        &&L_BANZ, &&L_BV, &&L_CALL, &&L_B, &&L_BLZ, &&L_BLEZ, &&L_BGZ, &&L_BGEZ, &&L_BNZ, &&L_BZ, \
        LC_INL, LC_INLi, LC_BIOZ, SH_IN, SH_INi, SH_OUT, SH_OUTi, SH_ILL, &&L_WRAP }
    static const void* const jt_priv[O_COUNT + 1] = JT_ENTRIES(&&S_LOCAL, &&S_LOCAL, &&S_LOCAL, &&S_SHARED, &&S_SHARED, &&S_SHARED, &&S_SHARED, &&S_SHARED);
    static const void* const jt_real[O_COUNT + 1] = JT_ENTRIES(&&L_INL, &&L_INLi, &&L_BIOZ, &&L_IN, &&L_INi, &&L_OUT, &&L_OUTi, &&L_ILL);
#undef JT_ENTRIES
    if (init) { FastPEL::jt_priv = jt_priv; jt_real_ptr = jt_real; return; }

    uint32_t acc = P.acc, p = P.p; uint32_t tr = P.t;
    unsigned dpb = (unsigned)P.dp << 7;
    FastPEL::TOp* const base = P.th;
    FastPEL::TOp* ip = base + P.pc;
    int32_t cyc = P.rc;
    constexpr int32_t runaway = 5 * FPERIOD, pend = FPERIOD;
    uint16_t* const ram = P.ram;
    unsigned a;

#define CUR (ip[-1])
#define LO (CUR.arg & 0xFF)
#define SAVE() do { P.acc = acc; P.p = p; P.t = (uint16_t)tr; P.dp = dpb >> 7; P.pc = (uint16_t)((ip - base) & 0xFFF); P.rc = cyc; } while (0)
#define RD(x) (ram[x])                      /* words 144..255 are never written, so they read as 0 */
#define WR(x, v) do { unsigned _a = (x) & 0xFF; if (_a < 144) ram[_a] = (uint16_t)(v); } while (0)
#define EAD (a = dpb | (CUR.arg & 0x7F))
#define EAI do { unsigned _lo = LO; uint16_t& _r = P.ar[P.arp]; a = _r & 0xFF; \
        if (_lo & 0x20) _r = (_r & 0xFE00) | ((_r + 1) & 0x1FF); else if (_lo & 0x10) _r = (_r & 0xFE00) | ((_r - 1) & 0x1FF); \
        if (!(_lo & 0x08)) P.arp = _lo & 1; } while (0)
#define ADD32(B) do { int32_t _b = (int32_t)(B), _r; \
        if (__builtin_add_overflow((int32_t)acc, _b, &_r)) { P.ov = 1; acc = P.ovm ? (_b > 0 ? 0x7FFFFFFFu : 0x80000000u) : (uint32_t)_r; } else acc = (uint32_t)_r; } while (0)
#define SUB32(B) do { int32_t _b = (int32_t)(B), _r; \
        if (__builtin_sub_overflow((int32_t)acc, _b, &_r)) { P.ov = 1; acc = P.ovm ? (_b < 0 ? 0x7FFFFFFFu : 0x80000000u) : (uint32_t)_r; } else acc = (uint32_t)_r; } while (0)
#define NEXT do { const void* _h = ip->h; ip++; cyc++; goto *_h; } while (0)
#define PAIR(NAME, BODY) L_##NAME: EAD; BODY; NEXT; L_##NAME##i: EAI; BODY; NEXT;
#define JUMP(COND) do { if (COND) { FastPEL::TOp* _t = base + CUR.arg; ip++; if (_t < ip && cyc >= runaway) { ip = _t; SAVE(); return; } ip = _t; } else ip++; } while (0)
#define BR(NAME, COND) L_##NAME: cyc++; JUMP(COND); NEXT;
#define PRE_SHARED() do { int32_t _c8 = (cyc - 1) << 3; if (_c8 >= n8min) synth8(_c8); cip = cyc - 1; } while (0)

    // entry: the first op is next in global order; run it whatever it is
    { const FastPEL::TOp* o = ip++; cyc++;
      if (o->code >= O_SHARED) PRE_SHARED(); else if (o->code >= O_LOCAL) cip = cyc - 1;
      goto *jt_real[o->code]; }

S_LOCAL:                                    // host regs / ADC / BIO: in place while inside this period
    if (cyc - 1 >= pend) { ip--; cyc--; SAVE(); return; }
    cip = cyc - 1;
    goto *jt_real[CUR.code];

S_SHARED:                                   // reached through th[].h for a shared op
    if (cyc - 1 >= lim) { ip--; cyc--; SAVE(); return; }
    PRE_SHARED();
    goto *jt_real[CUR.code];
L_WRAP: ip = base; cyc--;                   // fell off the end of program memory (straight-line code wraps:
    if (cyc >= runaway) { SAVE(); return; }   // yield like a backward jump, or a program without branches never returns)
    NEXT;

    PAIR(ADD, ADD32((int32_t)(int16_t)RD(a) * (1 << CUR.x)))
    PAIR(SUB, SUB32((int32_t)(int16_t)RD(a) * (1 << CUR.x)))
    PAIR(LAC, acc = (uint32_t)((int32_t)(int16_t)RD(a) * (1 << CUR.x)))
    PAIR(SAR, WR(a, P.ar[CUR.x]))
    PAIR(LAR, P.ar[CUR.x] = RD(a))
L_INL:  EAD; goto do_in;
L_INLi: EAI; goto do_in;
L_IN:  EAD; goto do_in;
L_INi: EAI;
do_in: { P.rc = cyc; uint16_t v = port_in(P, CUR.x); WR(a, v); cyc += 1; NEXT; }
L_OUT:  EAD; goto do_out;
L_OUTi: EAI;
do_out: { port_out(CUR.x, RD(a)); cyc += 1; NEXT; }
    PAIR(SACL, WR(a, acc))
    PAIR(SACH, WR(a, acc >> (16 - CUR.x)))
    PAIR(ADDH, ADD32((int32_t)(int16_t)RD(a) * 65536))
    PAIR(ADDS, ADD32((int32_t)RD(a)))
    PAIR(SUBH, SUB32((int32_t)(int16_t)RD(a) * 65536))
    PAIR(SUBS, SUB32((int32_t)RD(a)))
    PAIR(SUBC, { int64_t d = (int64_t)(int32_t)acc - ((int64_t)RD(a) << 15);
                 acc = d >= 0 ? (uint32_t)((d << 1) + 1) : (acc << 1); })
    PAIR(ZALH, acc = (uint32_t)RD(a) << 16)
    PAIR(ZALS, acc = RD(a))
    PAIR(TBLR, { WR(a, P.prog[acc & 0xFFF]); cyc += 2; })
L_MAR: NEXT;
L_MARi: EAI; NEXT;
    PAIR(DMOV, WR(a + 1, RD(a)))
    PAIR(LT, tr = RD(a))
    PAIR(LTD, { tr = RD(a); WR(a + 1, tr); ADD32(p); })
    PAIR(LTA, { tr = RD(a); ADD32(p); })
    PAIR(MPY, p = (uint32_t)((int32_t)(int16_t)tr * (int32_t)(int16_t)RD(a)))
    PAIR(LDP, dpb = (RD(a) & 1) << 7)
    PAIR(XOR, acc = (acc & 0xFFFF0000u) | ((acc ^ RD(a)) & 0xFFFF))
    PAIR(AND, acc = acc & RD(a))
    PAIR(OR, acc = acc | RD(a))
    PAIR(LST, { uint16_t v = RD(a); P.ov = v >> 15 & 1; P.ovm = v >> 14 & 1; P.intm = v >> 13 & 1; P.arp = v >> 8 & 1; dpb = (v & 1) << 7; })
L_SST: a = 0x80 | (CUR.arg & 0x7F); goto sst_do;
L_SSTi: EAI;
sst_do: WR(a, (P.ov << 15) | (P.ovm << 14) | (P.intm << 13) | 0x1E00 | (P.arp << 8) | 0xFE | (dpb >> 7)); NEXT;
L_TBLW:  EAD; goto tblw_do;
L_TBLWi: EAI;
tblw_do: { unsigned at = acc & 0xFFF; std::ptrdiff_t off = ip - base;
           /* 000-7FF is the boot PROM (read-only): a write there does nothing. Program 100's third DSP writes
              address 001, which would break the loader for every later algorithm change. */
           if (at >= 0x800) P.write_prog(at, a < 144 ? ram[a] : 0);   /* may re-thread the current op: re-derive ip */
           ip = base + off; cyc += 2; NEXT; }
L_NOP: NEXT;
L_LDPK: dpb = (CUR.arg & 1) << 7; NEXT;
L_LARK: P.ar[CUR.x] = LO; NEXT;
L_LACK: acc = LO; NEXT;
L_MPYK: p = (uint32_t)((int32_t)(int16_t)tr * (int32_t)(int16_t)CUR.arg); NEXT;
L_DINT: P.intm = 1; NEXT;
L_EINT: P.intm = 0; NEXT;
L_ABS: { int64_t v = (int32_t)acc; v = v < 0 ? -v : v;
         if (v > 0x7FFFFFFFLL) { P.ov = 1; acc = P.ovm ? 0x7FFFFFFFu : (uint32_t)v; } else acc = (uint32_t)v; NEXT; }
L_ZAC: acc = 0; NEXT;
L_ROVM: P.ovm = 0; NEXT;
L_SOVM: P.ovm = 1; NEXT;
L_CALA: P.stack[3] = P.stack[2]; P.stack[2] = P.stack[1]; P.stack[1] = P.stack[0]; P.stack[0] = (ip - base) & 0xFFF; ip = base + (acc & 0xFFF); cyc += 1;
        if (cyc >= runaway) { SAVE(); return; } NEXT;
L_RET: ip = base + P.stack[0]; P.stack[0] = P.stack[1]; P.stack[1] = P.stack[2]; P.stack[2] = P.stack[3]; cyc += 1;
        if (cyc >= runaway) { SAVE(); return; } NEXT;
L_PAC: acc = p; NEXT;
L_APAC: ADD32(p); NEXT;
L_SPAC: SUB32(p); NEXT;
L_POP: acc = P.stack[0]; P.stack[0] = P.stack[1]; P.stack[1] = P.stack[2]; P.stack[2] = P.stack[3]; cyc += 1; NEXT;
L_PUSH: P.stack[3] = P.stack[2]; P.stack[2] = P.stack[1]; P.stack[1] = P.stack[0]; P.stack[0] = acc & 0xFFF; cyc += 1; NEXT;
L_BANZ: { cyc++; uint16_t& r = P.ar[P.arp]; bool tk = (r & 0x1FF) != 0;
          r = (r & 0xFE00) | ((r - 1) & 0x1FF); JUMP(tk); NEXT; }
L_BV: { cyc++; bool tk = P.ov; P.ov = 0; JUMP(tk); NEXT; }
    BR(BIOZ, bio_held_low || cip >= FPERIOD / 2)
L_CALL: { cyc++; P.stack[3] = P.stack[2]; P.stack[2] = P.stack[1]; P.stack[1] = P.stack[0]; P.stack[0] = (ip + 1 - base) & 0xFFF; JUMP(true); NEXT; }
    BR(B, true)
    BR(BLZ, (int32_t)acc < 0)
    BR(BLEZ, (int32_t)acc <= 0)
    BR(BGZ, (int32_t)acc > 0)
    BR(BGEZ, (int32_t)acc >= 0)
    BR(BNZ, acc != 0)
    BR(BZ, acc == 0)
L_ILL: P.illegal = true; if (CUR.x == 1) { ip++; cyc++; } NEXT;
#undef CUR
#undef LO
#undef SAVE
#undef PAIR
#undef BR
#undef JUMP
#undef RD
#undef WR
#undef EAD
#undef EAI
#undef ADD32
#undef SUB32
#undef NEXT
#undef PRE_SHARED
}

inline void FastSP::run_sample(uint16_t l, uint16_t r) {
    adc[0] = l; adc[1] = r;
    FastPEL* const p0 = &pel[0]; FastPEL* const p1 = &pel[1]; FastPEL* const p2 = &pel[2];
    for (;;) {
        // next PEL in (cycle, index) order whose parked op falls in this period, and the bound up to
        // which it may run shared ops in place: every other PEL's cycle (+1 for higher indices)
        int32_t c0 = p0->rc, c1 = p1->rc, c2 = p2->rc;
        if (c0 <= c1 && c0 <= c2) {
            if (c0 >= FPERIOD) break;
            int32_t lim = c1 + 1 < c2 + 1 ? c1 + 1 : c2 + 1; if (lim > FPERIOD) lim = FPERIOD;
            H3500_STAT(n_calls++); run_pel(*p0, lim);
        } else if (c1 <= c2) {
            if (c1 >= FPERIOD) break;
            int32_t lim = c0 < c2 + 1 ? c0 : c2 + 1; if (lim > FPERIOD) lim = FPERIOD;
            H3500_STAT(n_calls++); run_pel(*p1, lim);
        } else {
            if (c2 >= FPERIOD) break;
            int32_t lim = c0 < c1 ? c0 : c1; if (lim > FPERIOD) lim = FPERIOD;
            H3500_STAT(n_calls++); run_pel(*p2, lim);
        }
    }
    synth8(FPERIOD * 8 - 1);
    t += FPERIOD;
    n8[0] -= FPERIOD * 8; n8[1] -= FPERIOD * 8; n8min -= FPERIOD * 8;
    p0->rc -= FPERIOD; p1->rc -= FPERIOD; p2->rc -= FPERIOD;
}

} // namespace h3500
