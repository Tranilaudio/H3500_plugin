// Brain + DSP co-simulation: the 68A09 board (board.h) drives the three PELs (fastsp.h) exactly as the
// hardware does. Port of re/cosim.py.
//  - $80A2 (PEL RESET): 0 holds the PELs; releasing it restarts them at address 0 (boot PROM).
//  - $80A3 (BIOZ ENABLE): 1 holds BIO low while the OS loads program words through the host port.
//  - $8000+2n write: global-bus write of port n; read of the even address: global-bus read into the
//    read latch ($8050/51).  $8053 bits 6/0 drop after a host write until a PEL has polled it (IN 5).
//  - one sample period (104 PEL cycles) per E_CLOCK*832/CLK1 = 25.99 brain E cycles.
#pragma once
#include "board.h"
#include "fastsp.h"

namespace h3500 {

class CoSim : public Board {
public:
    static constexpr double BRAIN_CYC_PER_SAMPLE = 1146000.0 * 832 / 36680000.0;
    FastSP sp;
    uint16_t read_latch = 0;
    double sample_acc = 0;
    // audio input, interleaved L/R words (null = silence); consumed one frame per sample period
    const uint16_t* input = nullptr; size_t in_frames = 0, in_pos = 0;
    uint64_t samples_run = 0;
    // Analog level controls. The original sets input level, output level and the wet/dry mix with MDACs
    // outside the DSPs: the brain writes a value to $8020+n, then pulses $80A6 to latch it into channel n.
    // Channels: 02/04 input L/R, 06/13 dry L/R, 16/03 wet L/R. The values are kept here; the engine applies them.
    uint8_t fader[32] = {};
    uint8_t fader_ch = 0, fader_val = 0;
    bool fader_set[32] = {};

    CoSim(const uint16_t boot[3][32], unsigned delay_pages = 64, uint16_t* delay_mem = nullptr) : sp(delay_pages, delay_mem) {
        sp.load_boot(boot);
    }

    void on_host_write(int64_t, uint8_t, unsigned pel, unsigned addr, uint16_t word) override {
        sp.brain_host_write(pel, addr, word);
    }
    void on_gbus_write(int64_t, unsigned port, uint16_t word) override { sp.brain_global_write(port, word); }

    bool io_write_ext(uint16_t a, uint8_t v) override {
        if (a == 0x8055) sp.transfer.acknowledge();
        if (a == 0x80A2 && !(v & 1)) sp.transfer.acknowledge();   // DSPs held in reset: drop a stale request
        if (a == 0x80A2 && (v & 1) && !latch[2]) for (auto& P : sp.pel) P.pc = 0;
        else if (a == 0x80A3) sp.bio_held_low = v & 1;
        else if (a == 0x80A4) sp.fsel_a = v & 1;
        else if (a == 0x80A5) sp.fsel_b = v & 1;
        else if (a >= 0x8020 && a <= 0x803F) { fader_ch = (uint8_t)(a - 0x8020); fader_val = v; }
        else if (a == 0x80A6 && (v & 1) && !(latch[6] & 1)) { fader[fader_ch] = fader_val; fader_set[fader_ch] = true; }
        return false;                       // the board still updates its latch
    }
    uint8_t io_read_ext(uint16_t a, bool& handled) override {
        handled = true;
        if (a >= 0x8000 && a <= 0x800F) {
            if (!(a & 1)) { read_latch = sp.brain_bus_read((a & 0xF) >> 1); return read_latch >> 8; }
            return read_latch & 0xFF;
        }
        if (a == 0x8053) return latch[2] ? sp.transfer.quick() : 0x41;
        if (a == 0x8050) return read_latch >> 8;
        if (a == 0x8051) return read_latch & 0xFF;
        handled = false; return 0;
    }

    // audio input for the next sample period (16-bit two's complement); default: the `input` array, else silence
    virtual void fetch_input(uint16_t& l, uint16_t& r) {
        if (input && in_pos < in_frames) { l = input[2 * in_pos]; r = input[2 * in_pos + 1]; in_pos++; }
    }

    void step_one() override {
        int64_t last = cpu.cycles;
        cpu.irq_line = uart_rx_pending() && (uart_ctrl & 0x80);
        cpu.firq_line = sp.transfer.pending;
        cpu.step();
        sample_acc += (double)(cpu.cycles - last);
        while (sample_acc >= BRAIN_CYC_PER_SAMPLE) {
            sample_acc -= BRAIN_CYC_PER_SAMPLE;
            if (latch[2]) {
                uint16_t l = 0, r = 0;
                fetch_input(l, r);
                sp.run_sample(l, r);
            } else sp.hold_period();
            samples_run++;
        }
        if (cpu.cycles >= next_nmi) {
            next_nmi += E_CLOCK / NMI_HZ;
            if (latch[7] && !nmi_ff) { nmi_ff = true; cpu.nmi(); }
        }
    }
};

} // namespace h3500
