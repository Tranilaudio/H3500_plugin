// The emulated H3500 (brain + three PELs + device controls) running in step with the codec.
//
// Time line (t6 units, see resample.h): codec sample k is at k * 4585. The emulator's own clock starts
// at 0 together with the codec. An emulated sample at engine time E (t6) reads the codec input at E
// (the engine runs LAG_IN behind the newest input, so the interpolator has its look-ahead), and a DAC
// tick at E is played at E + LAG_IN + LAG_OUT. Total added latency: about 0.9 ms.
#pragma once
#include "../src/device.h"
#include "../src/cosim.h"
#include "resample.h"

namespace h3500fw {

class Engine : public h3500::Device<h3500::CoSim>, public h3500::FastTickSink {
public:
    static constexpr int64_t LAG_IN = (Kernel::HALF * 11 / 10 + 2) * T6_CODEC;
    static constexpr int64_t LAG_OUT = (Kernel::HALF * 11 / 10 + 2) * T6_ENGINE;
#ifndef H3500_STREAM_CAP
#define H3500_STREAM_CAP 256
#endif
    // Host sample rate (the plugin). The firmware keeps the codec's 48 kHz, for which every value below is
    // exactly the constant above. Other rates: codec sample k sits at k * CLK6 / rate (t6, rounded down),
    // and the look-ahead grows when one side is much denser than the other (the kernel widens).
    static constexpr int64_t CLK6 = 220080000;      // 36.68 MHz * 6
    int64_t rate = 48000, t6c = T6_CODEC, lag_in = LAG_IN, lag_out = LAG_OUT; float dc_r = 1.0f - 6.2831853f * 3.0f / 48000.0f;
    void set_rate(int sr) {
        rate = sr; t6c = CLK6 / sr;
        double rin = (double)T6_ENGINE / (double)t6c, rout = (double)t6c / (double)T6_ENGINE;   // > 1: that side is denser
        lag_in = rin <= 1.1 ? (Kernel::HALF * 11 / 10 + 2) * t6c : (int64_t)((Kernel::HALF * rin + 3) * t6c);
        lag_out = rout <= 1.1 ? (Kernel::HALF * 11 / 10 + 2) * T6_ENGINE : (int64_t)((Kernel::HALF * rout + 3) * T6_ENGINE);
        dc_r = 1.0f - 6.2831853f * 3.0f / (float)sr;
    }
    // codec sample k on the t6 time line (48 kHz, the firmware: a multiply; other rates: exact, rounded down)
    int64_t t6_of(int64_t k) const { return rate == 48000 ? k * T6_CODEC : k * CLK6 / rate; }
    int latency_samples() const { return (int)((lag_in + lag_out) / t6c) + 1; }

    Engine(const uint16_t boot[3][32], uint16_t* delay_mem) : Device(boot, 64, delay_mem) { sp.sink = this; }

    const Kernel* K = nullptr;
    Stream<H3500_STREAM_CAP> in[2], out[2];
    int64_t codec_k = 0;                 // codec samples processed so far

    // one audio block: push the input, advance controls 1 ms, run the emulator, read the output
    void process(const float* inL, const float* inR, float* outL, float* outR, size_t n) {
        for (size_t i = 0; i < n; i++) {
            int64_t tc = t6_of(codec_k + (int64_t)i);
            in[0].push(tc, inL[i]); in[1].push(tc, inR[i]);
        }
        int64_t newest = t6_of(codec_k + (int64_t)n - 1);
        tick_ms();
        // run until the next sample to compute would need input we do not have yet
        while (sp.t * 48 + lag_in <= newest) step_one();
        for (size_t i = 0; i < n; i++) {
            int64_t T = t6_of(codec_k + (int64_t)i) - lag_out;
            outL[i] = dc_block(0, out[0].read(T, t6c, *K));
            outR[i] = dc_block(1, out[1].read(T, t6c, *K));
        }
        codec_k += (int64_t)n;
    }

    // CoSim: input for the next emulated sample
    void fetch_input(uint16_t& l, uint16_t& r) override {
        int64_t te = sp.t * 48;                       // sp.t = PEL cycles; 1 cycle = 8 ticks = 48 t6
        l = to16(in[0].read(te, T6_ENGINE, *K));
        r = to16(in[1].read(te, T6_ENGINE, *K));
    }
    // FastSP: a DAC tick (t8 = CLK1 ticks)
    void tick(int ch, int64_t t8, uint16_t v) override {
        out[ch & 1].push(t8 * 6 + lag_in, (float)(int16_t)v * (1.0f / 32768.0f));
    }

private:
    // The original's outputs are AC-coupled; some algorithms leave a DC offset on the DACs. A 3 Hz
    // high-pass does what the coupling capacitors did, so no offset reaches the line drivers.
    float dc_x[2] = {0, 0}, dc_y[2] = {0, 0};
    float dc_block(int ch, float x) {
        float y = x - dc_x[ch] + dc_r * dc_y[ch]; dc_x[ch] = x; dc_y[ch] = y; return y;
    }
    static uint16_t to16(float x) {
        if (x > 0.99997f) x = 0.99997f;
        if (x < -1.f) x = -1.f;
        return (uint16_t)(int16_t)(x * 32768.0f);
    }
};

} // namespace h3500fw
