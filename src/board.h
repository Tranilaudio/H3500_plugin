// H3500 brain board: 68A09 memory map, page latch, OS/effect ROMs, NVRAM, LCD (HD44780), keypad matrix,
// MIDI UART (68A50), U62 latch, 1 kHz NMI flip-flop, host port and global-bus writes.
// Port of re/h3500emu.py (Board), matching it exactly.
#pragma once
#include <cstdint>
#include <cstring>
#include "cpu6809.h"

namespace h3500 {

constexpr uint32_t E_CLOCK = 1146000;      // 4.58 MHz / 4
constexpr uint32_t NMI_HZ = 1000;

struct LCD {
    uint8_t ddram[0x80], cgram[64];
    uint8_t ac = 0; bool to_cg = false; int inc = 1; bool on = false;
    LCD() { memset(ddram, ' ', sizeof ddram); memset(cgram, 0, sizeof cgram); }
    void command(uint8_t v) {
        if (v & 0x80) { ac = v & 0x7F; to_cg = false; }
        else if (v & 0x40) { ac = v & 0x3F; to_cg = true; }
        else if (v & 0x20) {}
        else if (v & 0x10) {}
        else if (v & 0x08) on = (v & 4) != 0;
        else if (v & 0x04) inc = (v & 2) ? 1 : -1;
        else if (v & 0x02) { ac = 0; to_cg = false; }
        else if (v & 0x01) { memset(ddram, ' ', sizeof ddram); ac = 0; to_cg = false; }
    }
    void data(uint8_t v) {
        if (to_cg) { cgram[ac & 63] = v; ac = (uint8_t)((ac + inc) & 63); }
        else { ddram[ac & 0x7F] = v; ac = (uint8_t)((ac + inc) & 0x7F); }
    }
};

struct RomImage { const uint8_t* data = nullptr; uint32_t size = 0; };

class Board {
public:
    // ROMs: OS (64 KB) and up to four effect-ROM chips (page high nibble 0..3). Mirrored dumps should be
    // passed as their real size (first half).
    RomImage os; RomImage chips[4];
    uint8_t ram[0x2000];
    uint8_t nvram[0x2000];
    uint8_t page = 0;
    LCD lcd;
    uint8_t latch[8] = {0};
    uint8_t uart_ctrl = 0;
    uint8_t uart_rx[256]; uint8_t rx_head = 0, rx_tail = 0;
    uint8_t switches = 0xFF;
    uint8_t wheel_q = 3;        // wheel quadrature state, read on $8056 bits 7:6 (sampled by the 1 kHz NMI)
    uint8_t row_sel = 0;
    struct Key { uint8_t row, colmask; };
    Key keys_down[4]; int nkeys = 0;
    bool nmi_ff = false;
    uint8_t pel_hi = 0, g_hi = 0;
    bool started = false;
    int64_t next_nmi = 0;
    CPU6809<Board> cpu;

    Board() : cpu(this) { memset(ram, 0, sizeof ram); memset(nvram, 0xFF, sizeof nvram); }
    virtual ~Board() {}

    // ---- hooks (logging in tests, wiring to the DSPs in the co-simulation)
    virtual void on_host_write(int64_t cycle, uint8_t reset_released, unsigned pel, unsigned addr, uint16_t word) {}
    virtual void on_gbus_write(int64_t cycle, unsigned port, uint16_t word) {}
    virtual void on_uart_tx(uint8_t) {}
    virtual uint8_t io_read_ext(uint16_t a, bool& handled) { handled = false; return 0; }
    virtual bool io_write_ext(uint16_t a, uint8_t v) { return false; }

    bool uart_rx_pending() const { return rx_head != rx_tail; }
    void uart_receive(uint8_t v) { uart_rx[rx_head++] = v; }

    // ---- memory
    uint8_t read(uint16_t a) {
        if (a >= 0x8400) return os.data[a - 0x8000];
        if (a >= 0x8000) return io_read(a);
        if (a >= 0x4000) return ram[a & 0x1FFF];
        uint8_t p = page;
        if (p < 0x80) {
            const RomImage& c = chips[(p >> 4) & 3];
            if (!c.data || !c.size) return 0xFF;
            uint32_t off = ((uint32_t)(p & 0xF) << 14) | a;
            return c.data[off % c.size];
        }
        if (p < 0xA0) return 0xFF;
        if (p < 0xC0) return nvram[a & 0x1FFF];
        if (p < 0xE0) return ram[a & 0x1FFF];
        return os.data[((uint32_t)(p & 3) << 14) | a];
    }
    void write(uint16_t a, uint8_t v) {
        if (a >= 0x8400) return;
        if (a >= 0x8000) { io_write(a, v); return; }
        if (a >= 0x4000) { ram[a & 0x1FFF] = v; return; }
        uint8_t p = page;
        if (p >= 0x80 && p < 0xA0) {                        // PEL host port: word at CPU address 2*addr
            if (!(a & 1)) pel_hi = v;
            else on_host_write(cpu.cycles, latch[2], p & 0xF, (a >> 1) & 0xFFF, (uint16_t)((pel_hi << 8) | v));
            return;
        }
        if (p >= 0xA0 && p < 0xC0) { nvram[a & 0x1FFF] = v; return; }
        if (p >= 0xC0 && p < 0xE0) { ram[a & 0x1FFF] = v; return; }
    }

    uint8_t io_read(uint16_t a) {
        bool h; uint8_t v = io_read_ext(a, h); if (h) return v;
        if (a == 0x8060 || a == 0x8061) return lcd.ac & 0x7F;
        if (a == 0x8062 || a == 0x8063) return lcd.ddram[lcd.ac & 0x7F];
        if (a == 0x8300) {
            bool rx = uart_rx_pending();
            return (uint8_t)(0x02 | (rx ? 0x01 : 0) | ((rx && (uart_ctrl & 0x80)) ? 0x80 : 0));
        }
        if (a == 0x8301) return uart_rx_pending() ? uart_rx[rx_tail++] : 0;
        if (a == 0x8053) return 0x41;
        if (a == 0x8056) {
            uint8_t s = (uint8_t)((switches & 0x3F) | (wheel_q << 6));
            for (int i = 0; i < nkeys; i++) if (row_sel & keys_down[i].row) s &= ~keys_down[i].colmask;
            return s;
        }
        return 0x00;
    }
    void io_write(uint16_t a, uint8_t v) {
        if (io_write_ext(a, v)) return;
        if (a == 0x8052) { page = v; return; }
        if (a >= 0x8000 && a <= 0x800F) {
            if (!(a & 1)) g_hi = v;
            else on_gbus_write(cpu.cycles, (a & 0xF) >> 1, (uint16_t)((g_hi << 8) | v));
            return;
        }
        if (a == 0x8060) { lcd.command(v); return; }
        if (a == 0x8062) { lcd.data(v); return; }
        if (a == 0x8061 || a == 0x8063) return;
        if (a >= 0x80A0 && a <= 0x80A7) {
            latch[a & 7] = v & 1;
            if (a == 0x80A7 && !(v & 1)) nmi_ff = false;
            return;
        }
        if (a == 0x8300) { uart_ctrl = v; return; }
        if (a == 0x8301) { on_uart_tx(v); return; }
        if (a == 0x8057) { row_sel = v; return; }
    }

    // ---- run: same loop as the Python Board.run (one NMI check per instruction)
    virtual void step_one() {
        cpu.irq_line = uart_rx_pending() && (uart_ctrl & 0x80);
        cpu.step();
        if (cpu.cycles >= next_nmi) {
            next_nmi += E_CLOCK / NMI_HZ;
            if (latch[7] && !nmi_ff) { nmi_ff = true; cpu.nmi(); }
        }
    }
    void start() { if (!started) { cpu.reset(); started = true; next_nmi = E_CLOCK / NMI_HZ; } }
    void run_cycles(int64_t n) {
        start();
        int64_t end = cpu.cycles + n;
        while (cpu.cycles < end) step_one();
    }
    void run(double seconds) { start(); run_cycles((int64_t)(seconds * E_CLOCK)); }
    void press(uint8_t row, uint8_t colmask, double hold = 0.15, double after = 0.6) {
        keys_down[0] = {row, colmask}; nkeys = 1; run(hold);
        nkeys = 0; run(after);
    }
};

} // namespace h3500
