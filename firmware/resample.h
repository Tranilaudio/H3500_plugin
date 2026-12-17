// Sample-rate conversion between the codec (48 kHz) and the emulated H3500 converters.
//
// Common time base: ticks of the H3500 master clock CLK1 = 36.68 MHz, in units of 1/6 tick ("t6") so
// that both grids are integers: codec sample k sits at k * 4585 t6 (36.68 MHz / 48 kHz = 764 1/6 ticks),
// an emulated sample period is 832 ticks = 4992 t6.
//
// The DACs of the H3500 are clocked by programmable synthesizers, so output samples arrive with
// timestamps and their rate can change (pitch-shift algorithms move it). Both directions therefore use a
// band-limited interpolator over a stream of (time, value) points that are assumed locally uniform:
// windowed sinc in the sample-index domain, its cutoff scaled down when the source rate is above the
// destination rate (anti-aliasing), from one precomputed kernel table.
#pragma once
#include <cstdint>
#include <cmath>

namespace h3500fw {

constexpr int64_t T6_CODEC = 4585;     // codec sample spacing (48 kHz)
constexpr int64_t T6_ENGINE = 4992;    // H3500 sample period (44.087 kHz)

// kernel: k(x) = c0 * sinc(c0 x) * blackman(x / HALF), |x| <= HALF, tabulated every 1/RES
struct Kernel {
    static constexpr int HALF = 16, RES = 256, N = HALF * RES + 2;
    static constexpr float C0 = 0.90f;            // passband: 90 % of the lower Nyquist frequency
    float k[N];
    void init() {
        for (int i = 0; i < N; i++) {
            double x = (double)i / RES, s = x == 0 ? 1.0 : std::sin(M_PI * C0 * x) / (M_PI * C0 * x);
            double w = x >= HALF ? 0 : 0.42 + 0.5 * std::cos(M_PI * x / HALF) + 0.08 * std::cos(2 * M_PI * x / HALF);
            k[i] = (float)(C0 * s * w);
        }
    }
    float operator()(float x) const {             // linear interpolation in the table
        x = x < 0 ? -x : x;
        float p = x * RES; int i = (int)p;
        if (i >= N - 1) return 0;
        float f = p - i; return k[i] + (k[i + 1] - k[i]) * f;
    }
};

// A stream of (t6, value) points, kept in a ring; read() interpolates at any time inside it.
template <int CAP = 256>
struct Stream {
    int64_t t[CAP]; float v[CAP];
    uint32_t head = 0;           // number of points written
    uint32_t cursor = 0;         // search start (reads move forward in time)
    void clear() { head = cursor = 0; }
    void push(int64_t time, float value) { t[head % CAP] = time; v[head % CAP] = value; head++; }
    int64_t last_time() const { return head ? t[(head - 1) % CAP] : INT64_MIN; }
    // value at time T; dst_spacing = spacing of the reading grid (t6). Returns 0 before the first point.
    float read(int64_t T, int64_t dst_spacing, const Kernel& K) {
        if (head < 2) return 0;
        uint32_t lo = head > CAP ? head - CAP : 0;
        if (cursor < lo) cursor = lo;
        while (cursor + 2 < head && t[(cursor + 1) % CAP] <= T) cursor++;
        uint32_t i = cursor;
        if (T < t[i % CAP]) return 0;
        int64_t ti = t[i % CAP], tn = t[(i + 1) % CAP];
        int64_t sp = tn - ti; if (sp <= 0) sp = 1;
        float frac = (float)(T - ti) / (float)sp;
        // source faster than destination: lower the cutoff (scale the kernel), taps widen
        float r = (float)dst_spacing / (float)sp;           // >1 when the source is denser
        float scale = r > 1.f ? 1.f / r : 1.f;
        int half = (int)(Kernel::HALF / scale) + 1; if (half > 64) half = 64;
        float acc = 0;
        for (int j = -half + 1; j <= half; j++) {
            int64_t idx = (int64_t)i + j;
            if (idx < (int64_t)lo || idx >= (int64_t)head) continue;
            float x = ((float)j - frac) * scale;
            acc += v[idx % CAP] * K(x) * scale;
        }
        return acc;                               // the kernel carries the passband gain c0 (DC gain about 1)
    }
};

} // namespace h3500fw
