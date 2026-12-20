#pragma once
#include <cstdint>
namespace h3500 {
// PEL -> brain transfer request (contributed by Mart, upstream contribution C01).
// A PEL writing an extended-port word with selector 6 (top bits 110, 0xC000) asks the brain for service:
// that raises the 6809's FIRQ until the brain acknowledges with a write to $8055. $8053 then reports
// whether the PELs have read the host address (IN 5, bit 0) and data (IN 6, bit 6) since the last host
// write, and a PEL sees the pending request as bit 1 of IN 0.
struct Transfer {
    bool pending = false, addressSeen = true, dataSeen = true;
    void extended(uint16_t v) {
        if ((v >> 13) == 6) pending = true;
    }
    void write() { addressSeen = dataSeen = false; }
    void address() { addressSeen = true; }
    void data() { dataSeen = true; }
    void acknowledge() { pending = false; }
    unsigned status() const { return pending ? 2 : 0; }
    uint8_t quick() const {
        return (addressSeen ? 1 : 0) | (dataSeen ? 64 : 0);
    }
};
}
