// PEL boot PROM descrambling (H3000 schematic sheet 6): two 32x8 PROMs per PEL (U113/U114 for PEL 1,
// U123/U124, U133/U134) form 32 16-bit program words with permuted address and data lines.
#pragma once
#include <cstdint>
namespace h3500 {
inline void bootprom_words(const uint8_t* promA, const uint8_t* promB, uint16_t out[32]) {
    static const uint8_t ADDR[5] = {2, 1, 3, 0, 4};
    static const uint8_t DA[8] = {11, 12, 0, 9, 13, 10, 1, 8}, DB[8] = {6, 14, 2, 15, 3, 7, 4, 5};
    for (unsigned pa = 0; pa < 32; pa++) {
        unsigned pr = 0; for (int i = 0; i < 5; i++) pr |= ((pa >> ADDR[i]) & 1) << i;
        uint16_t w = 0;
        for (int i = 0; i < 8; i++) { w |= (uint16_t)(((promA[pr] >> i) & 1) << DA[i]); w |= (uint16_t)(((promB[pr] >> i) & 1) << DB[i]); }
        out[pa] = w;
    }
}
} // namespace h3500
