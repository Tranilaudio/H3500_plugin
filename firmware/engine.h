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
#include <algorithm>
#include <cmath>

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
        lv_k = 1.0f - expf(-1.0f / (0.005f * (float)sr));
    }
    // codec sample k on the t6 time line (48 kHz, the firmware: a multiply; other rates: exact, rounded down)
    int64_t t6_of(int64_t k) const { return rate == 48000 ? k * T6_CODEC : k * CLK6 / rate; }
    int latency_samples() const { return (int)((lag_in + lag_out) / t6c) + 1; }

    // Level controls (input, dry, wet per side), from the brain's MDAC writes (CoSim::fader). The defaults
    // the OS sets (-1 dB: E4 input, E3 wet and dry) count as unity, so a 100 % wet program sounds as before.
    // The dry path is the input after the input level control, as in the original's analog mixer.
    // dry_align: delay the dry signal by the engine's latency, so it lines up with the wet signal once the
    // host compensates the reported latency (the plugin). The firmware leaves it off (0 delay, as the original).
    bool dry_align = false;
    void update_levels() {
        static const uint8_t IN[2] = {0x02, 0x04}, DRY[2] = {0x06, 0x13}, WET[2] = {0x16, 0x03};
        for (int c = 0; c < 2; c++) {
            t_in[c]  = fader_set[IN[c]]  ? fader[IN[c]]  / 228.0f : 1.0f;
            t_dry[c] = fader_set[DRY[c]] ? fader[DRY[c]] / 227.0f : 0.0f;
            t_wet[c] = fader_set[WET[c]] ? fader[WET[c]] / 227.0f : 1.0f;
        }
        dry_len = dry_align ? std::min(latency_samples(), DRY_MAX - 1) : 0;
    }

    Engine(const uint16_t boot[3][32], uint16_t* delay_mem) : Device(boot, 64, delay_mem) { sp.sink = this; }

    const Kernel* K = nullptr;
    Stream<H3500_STREAM_CAP> in[2], out[2];
    int64_t codec_k = 0;                 // codec samples processed so far

    // one audio block: push the input, advance controls 1 ms, run the emulator, read the output
    void process(const float* inL, const float* inR, float* outL, float* outR, size_t n) {
        update_levels();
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
            for (int c = 0; c < 2; c++) {                 // follow the level controls without clicks
                g_in[c] += lv_k * (t_in[c] - g_in[c]); g_dry[c] += lv_k * (t_dry[c] - g_dry[c]); g_wet[c] += lv_k * (t_wet[c] - g_wet[c]);
            }
            float dl = dry_tap(0, inL[i]), dr = dry_tap(1, inR[i]);
            outL[i] = dc_block(0, out[0].read(T, t6c, *K)) * g_wet[0] + dl * g_in[0] * g_dry[0];
            outR[i] = dc_block(1, out[1].read(T, t6c, *K)) * g_wet[1] + dr * g_in[1] * g_dry[1];
        }
        codec_k += (int64_t)n;
    }

    // CoSim: input for the next emulated sample
    void fetch_input(uint16_t& l, uint16_t& r) override {
        int64_t te = sp.t * 48;                       // sp.t = PEL cycles; 1 cycle = 8 ticks = 48 t6
        l = to16(in[0].read(te, T6_ENGINE, *K) * g_in[0]);
        r = to16(in[1].read(te, T6_ENGINE, *K) * g_in[1]);
    }
    // FastSP: a DAC tick (t8 = CLK1 ticks)
    void tick(int ch, int64_t t8, uint16_t v) override {
        out[ch & 1].push(t8 * 6 + lag_in, (float)(int16_t)v * (1.0f / 32768.0f));
    }

private:
    float t_in[2] = {1, 1}, t_dry[2] = {0, 0}, t_wet[2] = {1, 1};
    float g_in[2] = {1, 1}, g_dry[2] = {0, 0}, g_wet[2] = {1, 1};
    float lv_k = 1.0f - 0.99584f;                    // 5 ms at 48 kHz
    static constexpr int DRY_MAX = 1024;
    float dry_buf[2][DRY_MAX] = {};
    int dry_pos[2] = {0, 0}, dry_len = 0;
    float dry_tap(int c, float x) {
        if (!dry_len) return x;
        float* b = dry_buf[c]; int p = dry_pos[c];
        b[p] = x; int q = p - dry_len; if (q < 0) q += DRY_MAX;
        dry_pos[c] = (p + 1) % DRY_MAX;
        return b[q];
    }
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
