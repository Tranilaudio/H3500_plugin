// Program names, read from the effect ROMs at start-up (nothing from the ROMs is compiled in).
// Record format: id16, len16, 4 bytes, body; name (16 chars) at +10 for algorithm descriptors (id hi = 100..149,
// lo = 0), named presets (hi $96-$C7: program 150 + hi-$96) and factory presets (hi $C8-$CB: 200 + 200*(hi-$C8) + lo).
#pragma once
#include <cstdint>
#include <cstring>
namespace h3500 {
struct ProgramNames {
    char name[1000][17];
    uint8_t alg[1000];                     // algorithm id of each program (100..123)
    void clear() { memset(name, 0, sizeof name); memset(alg, 0, sizeof alg); }
    const char* get(int p) const { return (p >= 0 && p < 1000 && name[p][0]) ? name[p] : nullptr; }
    static int program_of(uint16_t id) {
        int hi = id >> 8, lo = id & 0xFF;
        if (hi >= 0xC8 && hi <= 0xCB) return 200 + 200 * (hi - 0xC8) + lo;
        if (hi >= 0x96 && hi <= 0xC7) return 150 + (hi - 0x96);
        if (lo == 0 && hi >= 100 && hi < 150) return hi;
        return -1;
    }
    void scan(const uint8_t* d, uint32_t size) {
        for (uint32_t base = 0; base + 0x4000 <= size; base += 0x4000) {
            uint32_t off = 0;
            while (off + 26 <= 0x4000) {
                uint16_t id = (uint16_t)((d[base + off] << 8) | d[base + off + 1]);
                uint16_t len = (uint16_t)((d[base + off + 2] << 8) | d[base + off + 3]);
                if (id == 0xFFFF || len < 8) break;
                int p = program_of(id);
                if (p >= 0 && !name[p][0] && id != 0xAA55) {
                    int n = 16; memcpy(name[p], d + base + off + 10, 16);
                    alg[p] = d[base + off + 8];
                    for (int i = 0; i < 16; i++) if ((uint8_t)name[p][i] < 32 || (uint8_t)name[p][i] > 126) name[p][i] = ' ';
                    while (n && name[p][n - 1] == ' ') n--;
                    name[p][n] = 0;
                    if (!n) name[p][0] = 0;
                }
                off += len;
            }
        }
    }
};
} // namespace h3500
