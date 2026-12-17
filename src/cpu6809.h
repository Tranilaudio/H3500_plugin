// MC6809 CPU core. Port of re/cpu6809.py, matching it exactly (including its cycle accounting and
// the way it treats undefined encodings), so the C++ and Python emulators stay in lockstep.
// Bus must provide: uint8_t read(uint16_t), void write(uint16_t, uint8_t).
#pragma once
#include <cstdint>

namespace h3500 {

enum : uint8_t { CC_E = 0x80, CC_F = 0x40, CC_H = 0x20, CC_I = 0x10, CC_N = 0x08, CC_Z = 0x04, CC_V = 0x02, CC_C = 0x01 };

template <class Bus>
struct CPU6809 {
    Bus* bus;
    uint8_t a = 0, b = 0, dp = 0, cc = CC_I | CC_F;
    uint16_t x = 0, y = 0, u = 0, s = 0, pc = 0;
    int64_t cycles = 0;
    bool nmi_armed = false, nmi_pending = false, irq_line = false, firq_line = false, waiting = false;
    bool illegal = false;   // an undefined opcode was executed (Python raises; here it is flagged and skipped)

    explicit CPU6809(Bus* b_) : bus(b_) {}

    uint16_t d() const { return (uint16_t)((a << 8) | b); }
    void set_d(unsigned v) { a = (uint8_t)(v >> 8); b = (uint8_t)v; }

    uint8_t r8(unsigned ad) { return bus->read((uint16_t)ad); }
    uint16_t r16(unsigned ad) { uint8_t h = bus->read((uint16_t)ad); uint8_t l = bus->read((uint16_t)(ad + 1)); return (uint16_t)((h << 8) | l); }
    void w8(unsigned ad, unsigned v) { bus->write((uint16_t)ad, (uint8_t)v); }
    void w16(unsigned ad, unsigned v) { bus->write((uint16_t)ad, (uint8_t)(v >> 8)); bus->write((uint16_t)(ad + 1), (uint8_t)v); }
    uint8_t fetch() { uint8_t v = bus->read(pc); pc = (uint16_t)(pc + 1); return v; }
    uint16_t fetch16() { uint16_t v = r16(pc); pc = (uint16_t)(pc + 2); return v; }

    void push8(bool S, unsigned v) { if (S) { s = (uint16_t)(s - 1); w8(s, v); } else { u = (uint16_t)(u - 1); w8(u, v); } }
    void push16(bool S, unsigned v) { push8(S, v & 0xFF); push8(S, (v >> 8) & 0xFF); }
    uint8_t pull8(bool S) { uint8_t v; if (S) { v = r8(s); s = (uint16_t)(s + 1); } else { v = r8(u); u = (uint16_t)(u + 1); } return v; }
    uint16_t pull16(bool S) { uint16_t h = pull8(S); uint16_t l = pull8(S); return (uint16_t)((h << 8) | l); }

    void reset() { cc = CC_I | CC_F; dp = 0; pc = r16(0xFFFE); nmi_armed = false; }

    void setnz8(unsigned v) { cc &= ~(CC_N | CC_Z); if (v & 0x80) cc |= CC_N; if ((v & 0xFF) == 0) cc |= CC_Z; }
    void setnz16(unsigned v) { cc &= ~(CC_N | CC_Z); if (v & 0x8000) cc |= CC_N; if ((v & 0xFFFF) == 0) cc |= CC_Z; }

    unsigned getreg(unsigned n) {
        switch (n) { case 0: return d(); case 1: return x; case 2: return y; case 3: return u; case 4: return s; case 5: return pc;
                     case 8: return a; case 9: return b; case 10: return cc; case 11: return dp; default: return 0xFF; }
    }
    void setreg(unsigned n, unsigned v) {
        switch (n) {
        case 0: set_d(v & 0xFFFF); break; case 1: x = (uint16_t)v; break; case 2: y = (uint16_t)v; break; case 3: u = (uint16_t)v; break;
        case 4: s = (uint16_t)v; nmi_armed = true; break; case 5: pc = (uint16_t)v; break;
        case 8: a = (uint8_t)v; break; case 9: b = (uint8_t)v; break; case 10: cc = (uint8_t)v; break; case 11: dp = (uint8_t)v; break;
        default: break;
        }
    }
    uint16_t ireg(unsigned r) const { return r == 0 ? x : r == 1 ? y : r == 2 ? u : s; }
    void set_ireg(unsigned r, unsigned v) { v &= 0xFFFF; if (r == 0) x = (uint16_t)v; else if (r == 1) y = (uint16_t)v; else if (r == 2) u = (uint16_t)v; else s = (uint16_t)v; }

    static int sx8(unsigned v) { return (int8_t)(uint8_t)v; }
    static int sx16(unsigned v) { return (int16_t)(uint16_t)v; }

    uint16_t ea_indexed() {
        unsigned pb = fetch(), r = (pb >> 5) & 3; int ea;
        if (!(pb & 0x80)) {
            int off = pb & 0x1F; if (off & 0x10) off -= 32;
            cycles += 1; return (uint16_t)(ireg(r) + off);
        }
        unsigned t = pb & 0x0F, ind = pb & 0x10;
        switch (t) {
        case 0: ea = ireg(r); set_ireg(r, ea + 1); cycles += 2; break;
        case 1: ea = ireg(r); set_ireg(r, ea + 2); cycles += 3; break;
        case 2: set_ireg(r, ireg(r) - 1); ea = ireg(r); cycles += 2; break;
        case 3: set_ireg(r, ireg(r) - 2); ea = ireg(r); cycles += 3; break;
        case 4: ea = ireg(r); break;
        case 5: ea = ireg(r) + sx8(b); cycles += 1; break;
        case 6: ea = ireg(r) + sx8(a); cycles += 1; break;
        case 8: { int o = sx8(fetch()); ea = ireg(r) + o; cycles += 1; break; }
        case 9: { int o = sx16(fetch16()); ea = ireg(r) + o; cycles += 4; break; }
        case 0xB: ea = ireg(r) + sx16(d()); cycles += 4; break;
        case 0xC: { int o = sx8(fetch()); ea = pc + o; cycles += 1; break; }
        case 0xD: { int o = sx16(fetch16()); ea = pc + o; cycles += 5; break; }
        case 0xF: ea = fetch16(); cycles += 5; break;
        default: ea = 0; break;
        }
        uint16_t e = (uint16_t)ea;
        if (ind) { e = r16(e); cycles += 3; }
        return e;
    }
    uint16_t ea(unsigned mode) {
        if (mode == 1) return (uint16_t)((dp << 8) | fetch());
        if (mode == 2) return ea_indexed();
        return fetch16();
    }

    uint8_t add8(unsigned A, unsigned B, unsigned c = 0) {
        unsigned r = A + B + c;
        cc &= ~(CC_H | CC_N | CC_Z | CC_V | CC_C);
        if ((A ^ B ^ r) & 0x10) cc |= CC_H;
        if (r & 0x100) cc |= CC_C;
        if ((~(A ^ B) & (A ^ r)) & 0x80) cc |= CC_V;
        r &= 0xFF; setnz8(r); return (uint8_t)r;
    }
    uint8_t sub8(unsigned A, unsigned B, unsigned c = 0) {
        unsigned r = A - B - c;
        cc &= ~(CC_N | CC_Z | CC_V | CC_C);
        if (r & 0x100) cc |= CC_C;
        if (((A ^ B) & (A ^ r)) & 0x80) cc |= CC_V;
        r &= 0xFF; setnz8(r); return (uint8_t)r;
    }
    uint16_t add16(unsigned A, unsigned B) {
        unsigned r = A + B;
        cc &= ~(CC_N | CC_Z | CC_V | CC_C);
        if (r & 0x10000) cc |= CC_C;
        if ((~(A ^ B) & (A ^ r)) & 0x8000) cc |= CC_V;
        r &= 0xFFFF; setnz16(r); return (uint16_t)r;
    }
    uint16_t sub16(unsigned A, unsigned B) {
        unsigned r = A - B;
        cc &= ~(CC_N | CC_Z | CC_V | CC_C);
        if (r & 0x10000) cc |= CC_C;
        if (((A ^ B) & (A ^ r)) & 0x8000) cc |= CC_V;
        r &= 0xFFFF; setnz16(r); return (uint16_t)r;
    }
    uint8_t logic8(unsigned r) { cc &= ~CC_V; setnz8(r); return (uint8_t)(r & 0xFF); }

    // returns -1 for TST (no write-back)
    int rmw(unsigned op, unsigned v) {
        unsigned c = cc & CC_C, r;
        switch (op) {
        case 0x0: return sub8(0, v);
        case 0x3: r = (~v) & 0xFF; cc = (uint8_t)((cc & ~CC_V) | CC_C); setnz8(r); return (int)r;
        case 0x4: cc = (uint8_t)((cc & ~CC_C) | (v & 1)); r = v >> 1; setnz8(r); return (int)r;
        case 0x6: cc = (uint8_t)((cc & ~CC_C) | (v & 1)); r = (v >> 1) | (c ? 0x80 : 0); setnz8(r); return (int)r;
        case 0x7: cc = (uint8_t)((cc & ~CC_C) | (v & 1)); r = (v >> 1) | (v & 0x80); setnz8(r); return (int)r;
        case 0x8: r = (v << 1) & 0x1FF; cc &= ~(CC_C | CC_V); if (r & 0x100) cc |= CC_C; if ((v ^ (v << 1)) & 0x80) cc |= CC_V;
                  r &= 0xFF; setnz8(r); return (int)r;
        case 0x9: r = ((v << 1) | c) & 0x1FF; cc &= ~(CC_C | CC_V); if (r & 0x100) cc |= CC_C; if ((v ^ (v << 1)) & 0x80) cc |= CC_V;
                  r &= 0xFF; setnz8(r); return (int)r;
        case 0xA: r = (v - 1) & 0xFF; cc &= ~CC_V; if (v == 0x80) cc |= CC_V; setnz8(r); return (int)r;
        case 0xC: r = (v + 1) & 0xFF; cc &= ~CC_V; if (v == 0x7F) cc |= CC_V; setnz8(r); return (int)r;
        case 0xD: cc &= ~CC_V; setnz8(v); return -1;
        case 0xF: cc = (uint8_t)((cc & ~(CC_N | CC_V | CC_C)) | CC_Z); return 0;
        default: illegal = true; return -1;
        }
    }

    bool cond(unsigned n) const {
        unsigned C = cc & 1, V = (cc >> 1) & 1, Z = (cc >> 2) & 1, N = (cc >> 3) & 1;
        switch (n) {
        case 0: return true; case 1: return false; case 2: return !(C || Z); case 3: return C || Z;
        case 4: return !C; case 5: return C; case 6: return !Z; case 7: return Z;
        case 8: return !V; case 9: return V; case 10: return !N; case 11: return N;
        case 12: return N == V; case 13: return N != V; case 14: return !Z && N == V; default: return Z || N != V;
        }
    }

    void push_all() {
        push16(true, pc); push16(true, u); push16(true, y); push16(true, x);
        push8(true, dp); push8(true, b); push8(true, a); push8(true, cc);
    }
    void nmi() { nmi_pending = true; }

    bool service_interrupts() {
        if (nmi_pending && nmi_armed) {
            nmi_pending = false;
            if (!waiting) { cc |= CC_E; push_all(); }
            waiting = false; cc |= CC_I | CC_F; pc = r16(0xFFFC); cycles += 19; return true;
        }
        if (firq_line && !(cc & CC_F)) {
            if (!waiting) { cc &= ~CC_E; push16(true, pc); push8(true, cc); }
            waiting = false; cc |= CC_I | CC_F; pc = r16(0xFFF6); cycles += 10; return true;
        }
        if (irq_line && !(cc & CC_I)) {
            if (!waiting) { cc |= CC_E; push_all(); }
            waiting = false; cc |= CC_I; pc = r16(0xFFF8); cycles += 19; return true;
        }
        return false;
    }

    void step() {
        if (service_interrupts()) return;
        if (waiting) { cycles += 4; return; }
        unsigned op = fetch();
        if (op == 0x10) { page2(fetch()); return; }
        if (op == 0x11) { page3(fetch()); return; }
        unsigned hi = op >> 4, lo = op & 0xF;
        cycles += 2;
        if (hi == 0x0 || hi == 0x6 || hi == 0x7) {
            unsigned mode = hi == 0x0 ? 1 : hi == 0x6 ? 2 : 3;
            if (lo == 0xE) { pc = ea(mode); return; }                 // JMP
            uint16_t e = ea(mode); cycles += 4;
            int r = rmw(lo, lo != 0xF ? r8(e) : 0);
            if (r >= 0) w8(e, (unsigned)r);
            return;
        }
        if (hi == 0x4) { int r = rmw(lo, a); if (r >= 0) a = (uint8_t)r; return; }
        if (hi == 0x5) { int r = rmw(lo, b); if (r >= 0) b = (uint8_t)r; return; }
        if (hi == 0x2) { int o = sx8(fetch()); if (cond(lo)) pc = (uint16_t)(pc + o); cycles += 1; return; }
        if (hi == 0x3) { op3x(lo); return; }
        if (hi == 0x1) { op1x(lo); return; }
        if (hi >= 0x8) { acc_ops(op); return; }
        illegal = true;
    }

    void op1x(unsigned lo) {
        switch (lo) {
        case 0x2: return;
        case 0x3: waiting = true; return;
        case 0x6: { uint16_t o = fetch16(); pc = (uint16_t)(pc + o); cycles += 3; return; }
        case 0x7: { uint16_t o = fetch16(); push16(true, pc); pc = (uint16_t)(pc + o); cycles += 7; return; }
        case 0x9: {
            unsigned A = a, c = cc & CC_C, cf = 0;
            if ((cc & CC_H) || (A & 0xF) > 9) cf |= 0x06;
            if (c || (A >> 4) > 9 || ((A >> 4) > 8 && (A & 0xF) > 9)) cf |= 0x60;
            unsigned r = A + cf; cc &= ~CC_V; if (r & 0x100) cc |= CC_C;
            a = (uint8_t)r; setnz8(a); return;
        }
        case 0xA: cc |= fetch(); return;
        case 0xC: cc &= fetch(); return;
        case 0xD: a = (b & 0x80) ? 0xFF : 0; setnz16(d()); return;
        case 0xE: { unsigned pb = fetch(), r1 = pb >> 4, r2 = pb & 0xF; unsigned v1 = getreg(r1), v2 = getreg(r2);
                    setreg(r1, v2); setreg(r2, v1); cycles += 6; return; }
        case 0xF: {
            unsigned pb = fetch(), r1 = pb >> 4, r2 = pb & 0xF; unsigned v = getreg(r1);
            if (r1 >= 8 && r2 < 8) v |= 0xFF00;
            setreg(r2, v); cycles += 4; return;
        }
        default: illegal = true; return;
        }
    }

    void op3x(unsigned lo) {
        if (lo <= 3) {
            uint16_t e = ea_indexed(); cycles += 2;
            if (lo == 0) { x = e; cc = (uint8_t)((cc & ~CC_Z) | (e == 0 ? CC_Z : 0)); }
            else if (lo == 1) { y = e; cc = (uint8_t)((cc & ~CC_Z) | (e == 0 ? CC_Z : 0)); }
            else if (lo == 2) { s = e; nmi_armed = true; }
            else u = e;
            return;
        }
        if (lo == 4 || lo == 6) {
            bool S = lo == 4; unsigned m = fetch(); cycles += 3;
            unsigned other = S ? u : s;
            if (m & 0x80) { push16(S, pc); cycles += 2; }
            if (m & 0x40) { push16(S, other); cycles += 2; }
            if (m & 0x20) { push16(S, y); cycles += 2; }
            if (m & 0x10) { push16(S, x); cycles += 2; }
            if (m & 0x08) { push8(S, dp); cycles += 1; }
            if (m & 0x04) { push8(S, b); cycles += 1; }
            if (m & 0x02) { push8(S, a); cycles += 1; }
            if (m & 0x01) { push8(S, cc); cycles += 1; }
            return;
        }
        if (lo == 5 || lo == 7) {
            bool S = lo == 5; unsigned m = fetch(); cycles += 3;
            if (m & 0x01) cc = pull8(S);
            if (m & 0x02) a = pull8(S);
            if (m & 0x04) b = pull8(S);
            if (m & 0x08) dp = pull8(S);
            if (m & 0x10) x = pull16(S);
            if (m & 0x20) y = pull16(S);
            if (m & 0x40) { uint16_t v = pull16(S); if (S) u = v; else s = v; }
            if (m & 0x80) pc = pull16(S);
            cycles += __builtin_popcount(m) * 2;
            return;
        }
        switch (lo) {
        case 0x9: pc = pull16(true); cycles += 3; return;
        case 0xA: x = (uint16_t)(x + b); cycles += 1; return;
        case 0xB:
            cc = pull8(true);
            if (cc & CC_E) { a = pull8(true); b = pull8(true); dp = pull8(true); x = pull16(true); y = pull16(true); u = pull16(true); cycles += 9; }
            pc = pull16(true); cycles += 4; return;
        case 0xC: cc &= fetch(); cc |= CC_E; push_all(); waiting = true; return;
        case 0xD: { unsigned r = (unsigned)a * b; set_d(r); cc &= ~(CC_Z | CC_C); if (r == 0) cc |= CC_Z; if (r & 0x80) cc |= CC_C; cycles += 9; return; }
        case 0xF: cc |= CC_E; push_all(); cc |= CC_I | CC_F; pc = r16(0xFFFA); cycles += 17; return;
        default: illegal = true; return;
        }
    }

    void acc_ops(unsigned op) {
        unsigned hi = op >> 4, lo = op & 0xF; bool isB = hi >= 0xC; unsigned mode = hi & 3;
        if (lo == 0xD && !isB) {
            if (mode == 0) { int o = sx8(fetch()); push16(true, pc); pc = (uint16_t)(pc + o); cycles += 5; return; }
            uint16_t e = ea(mode); push16(true, pc); pc = e; cycles += 5; return;
        }
        if (lo == 0x3 || lo == 0xC || lo == 0xE || (lo == 0xD && isB) || lo == 0xF) { op16(isB, lo, mode); return; }
        unsigned m;
        if (mode == 0) { if (lo == 0x7) { illegal = true; return; } m = fetch(); }
        else {
            uint16_t e = ea(mode); cycles += 2;
            if (lo == 0x7) { unsigned v = isB ? b : a; w8(e, v); logic8(v); return; }
            m = r8(e);
        }
        unsigned acc = isB ? b : a, c = cc & CC_C; uint8_t r;
        switch (lo) {
        case 0x0: r = sub8(acc, m); break;
        case 0x1: sub8(acc, m); return;
        case 0x2: r = sub8(acc, m, c); break;
        case 0x4: r = logic8(acc & m); break;
        case 0x5: logic8(acc & m); return;
        case 0x6: r = logic8(m); break;
        case 0x8: r = logic8(acc ^ m); break;
        case 0x9: r = add8(acc, m, c); break;
        case 0xA: r = logic8(acc | m); break;
        case 0xB: r = add8(acc, m); break;
        default: illegal = true; return;
        }
        if (isB) b = r; else a = r;
    }

    void op16(bool isB, unsigned lo, unsigned mode) {
        if (lo == 0xD || lo == 0xF) {
            uint16_t e = ea(mode); cycles += 3;
            unsigned v = lo == 0xD ? d() : (isB ? u : x);
            w16(e, v); cc &= ~CC_V; setnz16(v); return;
        }
        unsigned m;
        if (mode == 0) { m = fetch16(); cycles += 1; }
        else { uint16_t e = ea(mode); m = r16(e); cycles += 3; }
        if (lo == 0x3) { if (isB) set_d(add16(d(), m)); else set_d(sub16(d(), m)); }
        else if (lo == 0xC) { if (isB) { set_d(m); cc &= ~CC_V; setnz16(m); } else sub16(x, m); }
        else if (lo == 0xE) { if (isB) u = (uint16_t)m; else x = (uint16_t)m; cc &= ~CC_V; setnz16(m); }
    }

    void page2(unsigned op) {
        unsigned hi = op >> 4, lo = op & 0xF; cycles += 3;
        if (hi == 0x2) { uint16_t o = fetch16(); if (cond(lo)) { pc = (uint16_t)(pc + o); cycles += 1; } return; }
        if (op == 0x3F) { cc |= CC_E; push_all(); pc = r16(0xFFF4); cycles += 17; return; }
        if (hi >= 0x8) {
            bool isS = hi >= 0xC; unsigned mode = hi & 3;
            if (lo == 0x3 && !isS) { unsigned m = mode == 0 ? fetch16() : r16(ea(mode)); sub16(d(), m); return; }
            if (lo == 0xC && !isS) { unsigned m = mode == 0 ? fetch16() : r16(ea(mode)); sub16(y, m); return; }
            if (lo == 0xE) { unsigned m = mode == 0 ? fetch16() : r16(ea(mode));
                             if (isS) { s = (uint16_t)m; nmi_armed = true; } else y = (uint16_t)m;
                             cc &= ~CC_V; setnz16(m); return; }
            if (lo == 0xF && mode) { unsigned v = isS ? s : y; w16(ea(mode), v); cc &= ~CC_V; setnz16(v); return; }
        }
        illegal = true;
    }

    void page3(unsigned op) {
        unsigned hi = op >> 4, lo = op & 0xF; cycles += 3;
        if (op == 0x3F) { cc |= CC_E; push_all(); pc = r16(0xFFF2); cycles += 17; return; }
        if (hi >= 0x8 && hi < 0xC) {
            unsigned mode = hi & 3;
            unsigned m = mode == 0 ? fetch16() : r16(ea(mode));
            if (lo == 0x3) { sub16(u, m); return; }
            if (lo == 0xC) { sub16(s, m); return; }
        }
        illegal = true;
    }
};

} // namespace h3500
