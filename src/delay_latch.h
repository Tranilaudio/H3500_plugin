#pragma once
#include <cstdint>

namespace h3500 {

// Delay-memory read latch (contributed by Mart, upstream contribution C01, "M5").
// The DSP reads pairs of neighbouring delay words to interpolate fractional delays. A newly selected
// address must not become visible before the previous read has completed, or a pair mixes words from
// two different places in the delay memory (heard as distortion on swept combs such as 534 Watery Flange).
// Instruction-start cycles. A fetch at c becomes readable at c+2.
// OUT7 selects immediately. Hold the count during overlap. Store words, not addresses:
// a later page change or write must not alter an already sampled value.
struct DelayLatch {
    int64_t selected = -3;
    void select(int64_t cycle, uint16_t word) {
        selected = cycle;
        prefetch(cycle, word);
    }
    int64_t fetched = -3, read_cycle = -1;
    uint16_t newest = 0, previous = 0, older = 0, shared = 0;

    void prefetch(int64_t cycle, uint16_t word) {
        if (cycle != fetched) {
            older = cycle == fetched + 1 ? previous : newest;
            previous = newest;
            fetched = cycle;
        }
        newest = word;
    }

    uint16_t read(int64_t cycle, uint16_t& address, const uint16_t* page) {
        if (cycle == read_cycle) return shared;
        read_cycle = cycle;
        shared = cycle == fetched ? older : cycle == fetched + 1 ? previous : newest;
        if (cycle - selected >= 2) address = static_cast<uint16_t>(address + 1); // wrap within selected page
        prefetch(cycle, page[address]);
        return shared;
    }

    // A held sample period settles any pending fetch. Preserve memory and counter.
    void settle() {
        previous = older = newest;
        selected = fetched = -3;
        read_cycle = -1;
    }
};
} // namespace h3500
