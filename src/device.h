// The H3500 device around the emulated brain: front-panel controls (4 push-encoders, wheel encoder,
// buttons) mapped onto the original keys and wheel, MIDI in/out, and the OLED screen context.
// Works with Board (brain only: UI simulation) or CoSim (brain + DSPs: the real unit).
#pragma once
#include <cstdint>
#include <cstring>
#include "board.h"
#include "ui/param_table.h"

namespace h3500 {

enum Button : uint8_t { BTN_PROGRAM, BTN_FUNCTION, BTN_LEVELS, BTN_PARAMETER, BTN_PAGE, BTN_BYPASS, BTN_UP, BTN_DOWN, BTN_COUNT };

template <class B>
class Device : public B {
public:
    using B::B;
    // ---------------- controls (call from the UI thread; executed in emulated time)
    void encoder(int k, int delta) {               // k = 0..3, under soft key k
        if (!delta) return;
        // keys from an earlier turn of this encoder are still being pressed: the display is not up to date yet
        if (active_soft == k && (kq_head != kq_tail || key_phase != 0)) { wheel_pending += delta; return; }
        // select the parameter under encoder k unless it is already the one the wheel controls on this page
        bool same_page = !memcmp(page_sig, this->lcd.ddram + 0x40, 40);
        if (tap_mode()) {
            // the bpm key is counting taps and the wheel is dead. Another soft key cancels the tap (tempo stays
            // selected) without selecting its own parameter; the bpm key itself would count one more tap.
            if (softkey_shows(k, "tempo")) { for (int j = 0; j < 4; j++) if (j != k && !softkey_empty(j)) { push_key(SOFT[j]); break; } }
            else if (!softkey_empty(k)) { push_key(SOFT[k]); push_key(SOFT[k]); }
        } else if (!(same_page && active_soft == k) && !softkey_selected(k) && !softkey_empty(k) && !softkey_shows(k, shown_label()))
            push_key(SOFT[k]);  // pressing the key of the parameter already shown would re-trigger it (bpm: start a tap)
        active_soft = k; memcpy(page_sig, this->lcd.ddram + 0x40, 40);
        wheel_pending += delta;
    }
    void encoder_push(int k) { push_key(SOFT[k]); active_soft = -1; }
    void wheel(int delta) {
        if (on_program_screen() && program_name) { browse(delta); return; }   // program browser
        wheel_pending += delta;
    }
    void wheel_push() {                           // context action: load the browsed program / "Load"
        if (on_program_screen() && browse_prog >= 0 && running) {
            // load through MIDI (bank NRPN + program change) so no keypad digits are left in the entry buffer
            int p = browse_prog;
            uint8_t m[14] = {0xBF, 0x63, 0x40, 0xBF, 0x62, 0x05, 0xBF, 0x06, 0x00, 0xBF, 0x26, (uint8_t)(p / 100), 0xCF, (uint8_t)(p % 100)};
            midi_in(m, 14); push_key(0x07);         // PROGRAM again leaves the selector
            browse_prog = -1; return;
        }
        if (on_program_screen() && browse_prog >= 0) {  // start-up banner: program change is ignored, type it
            push_key(0x10 + browse_prog / 100); push_key(0x10 + (browse_prog / 10) % 10); push_key(0x10 + browse_prog % 10);
        }
        for (int k = 0; k < 4; k++) if (softkey_is(k, "Load")) { push_key(SOFT[k]); break; }
        browse_prog = -1;
    }
    const char* (*program_name)(int) = nullptr;   // names from the ROM scan (enables the program browser)
    void key(uint8_t code) { push_key(code); }   // any key code of the original keyboard
    int browse_prog = -1;
    bool running = false;                         // a program has been running (program change accepted)
    void button(Button b) {
        static const uint8_t code[BTN_COUNT] = {0x07, 0x06, 0x08, 0x0D, 0x05, 0x09, 0x0A, 0x0B};   // PARAMETER (0D) also deletes a typed digit
        push_key(code[b]);
    }
    int midi_room() const { return 1024 - (int)(mq_head - mq_tail); }
    void midi_in(const uint8_t* d, int n) { for (int i = 0; i < n; i++) midi_q[mq_head++ & 1023] = d[i]; }

    // ---------------- time: advance the emulation, feeding queued inputs at hardware speed
    void run_ms(int ms) {
        for (int i = 0; i < ms; i++) { tick_ms(); this->run_cycles(E_CLOCK / 1000); }
    }
    // one millisecond of control timing (keys, wheel, MIDI pacing) without running the CPU: the firmware
    // calls this once per audio block and runs the emulation itself, in step with the codec
    void tick_ms() {
        this->start();
        service_inputs();
        now_ms++;
        if (midi_act) midi_act--;
    }
    int midi_activity() const { return midi_act; }

    // ---------------- screen
    void ui_context(h3500ui::UiContext& u) {
        u.ddram = this->lcd.ddram; u.blob = this->nvram;
        u.last_nrpn = last_nrpn; u.last_nrpn_value = last_nrpn_value;
        u.midi_activity = (uint8_t)(midi_act > 15 ? 15 : midi_act);
        u.bypass = bypass;
        const uint8_t* l0 = this->lcd.ddram;
        if (l0[0] >= '0' && l0[0] <= '9' && l0[3] == ' ' && (l0[19] == 0x0A || l0[19] == '|')) running = true;
        if (!on_program_screen()) browse_prog = -1;
        u.browse_prog = browse_prog;
    }

    // MIDI the OS transmitted (to forward to USB/DIN): read and clear
    int midi_out(uint8_t* d, int max) { int n = 0; while (tx_tail != tx_head && n < max) d[n++] = tx_buf[tx_tail++ & 1023]; return n; }

    int last_nrpn = -1, last_nrpn_value = 0; bool bypass = false;
    uint32_t now_ms = 0;

    void on_uart_tx(uint8_t v) override {
        tx_buf[tx_head++ & 1023] = v; midi_act = 40;
        // follow the parameter NRPNs the OS sends (screen feedback)
        if (v & 0x80) { st = v; cc = -1; return; }
        if ((st & 0xF0) != 0xB0) return;
        if (cc < 0) { cc = v; return; }
        if (cc == 99) nh = v; else if (cc == 98) nl = v; else if (cc == 6) vh = v;
        else if (cc == 38) { int n = (nh << 7) | nl, val = (vh << 7) | v; if (val & 0x2000) val -= 0x4000;
                             if (n < 0x2000) { last_nrpn = n; last_nrpn_value = val; } else if (n == 8196) bypass = val != 0; }
        cc = -1;
    }

private:
    static constexpr uint8_t SOFT[4] = {0x01, 0x02, 0x03, 0x04};
    // key queue: each press = 60 ms down, 60 ms up
    uint8_t keyq[32]; int kq_head = 0, kq_tail = 0; int key_phase = 0; uint32_t key_t = 0;
    int wheel_pending = 0; uint32_t wheel_t = 0; int wheel_half = 0;
    uint8_t midi_q[1024]; uint32_t mq_head = 0, mq_tail = 0; uint32_t midi_next = 0;
    uint8_t tx_buf[1024]; uint32_t tx_head = 0, tx_tail = 0;
    int midi_act = 0; int st = 0, cc = -1, nh = 0, nl = 0, vh = 0;

    int active_soft = -1; uint8_t page_sig[40] = {0};
    bool softkey_empty(int k) const { const uint8_t* f = this->lcd.ddram + 0x40 + 10 * k; for (int i = 0; i < 10; i++) if (f[i] > ' ' && f[i] < 127) return false; return true; }
    bool on_program_screen() const { return !memcmp(this->lcd.ddram, "Selected Program", 16); }
    int displayed_program() const {
        for (int i = 16; i < 36; i++) if (this->lcd.ddram[i] == '[') { int p = 0; for (int k = i + 1; k < i + 5 && this->lcd.ddram[k] >= '0' && this->lcd.ddram[k] <= '9'; k++) p = p * 10 + this->lcd.ddram[k] - '0'; return p; }
        return -1;
    }
    void browse(int delta) {
        if (browse_prog < 0) browse_prog = displayed_program();
        if (browse_prog < 0) return;
        int dir = delta > 0 ? 1 : -1;
        for (int n = delta > 0 ? delta : -delta; n > 0; n--) {
            int p = browse_prog;
            do { p += dir; } while (p >= 0 && p < 1000 && !program_name(p));
            if (p >= 0 && p < 1000) browse_prog = p;
        }
    }
    void push_key(uint8_t code) { if (kq_head - kq_tail < 32) keyq[kq_head++ & 31] = code; }

    static bool key_pos(unsigned code, uint8_t& row, uint8_t& col) {
        static const uint8_t tab[24] = {0x1A,0x1B,0x10,0x0C,0x02,0x04,0x03,0x01,0x07,0x05,0x06,0x08,0x11,0x13,0x12,0x0A,0x17,0x19,0x18,0x0D,0x14,0x16,0x15,0x0B};
        static const uint8_t cols[4] = {0x01, 0x02, 0x10, 0x20};
        for (int i = 0; i < 24; i++) if (tab[i] == code) { row = (uint8_t)(1 << (i / 4)); col = cols[i % 4]; return true; }
        return false;
    }
    void service_inputs() {
        // keys
        if (key_phase == 0 && kq_tail != kq_head) {
            uint8_t code = keyq[kq_tail++ & 31];
            if (code == 0x09) this->switches &= ~0x04;
            else { uint8_t r, c; if (key_pos(code, r, c)) { this->keys_down[0] = {r, c}; this->nkeys = 1; } }
            key_phase = 1; key_t = now_ms;
        } else if (key_phase == 1 && now_ms - key_t >= 60) { this->nkeys = 0; this->switches |= 0x04; key_phase = 2; key_t = now_ms; }
        else if (key_phase == 2 && now_ms - key_t >= 60) key_phase = 0;
        // wheel: one OS count per encoder detent = two quadrature transitions, 3 ms apart; only when no key is busy
        if (key_phase == 0 && wheel_pending && now_ms - wheel_t >= 3 && now_ms - key_t >= 160) {   // let the OS act on a key first, or the first detent is lost
            static const uint8_t seq[4] = {3, 1, 0, 2};
            int pos = 0; for (int i = 0; i < 4; i++) if (seq[i] == this->wheel_q) pos = i;
            int dir = wheel_pending > 0 ? 1 : -1;
            this->wheel_q = seq[(pos + dir + 4) & 3];
            wheel_t = now_ms;
            if (++wheel_half == 2) { wheel_half = 0; wheel_pending -= dir; }
        }
        // MIDI in at 31250 baud (one byte per 0.32 ms: up to 3 per ms)
        for (int i = 0; i < 3 && mq_tail != mq_head; i++) this->uart_receive(midi_q[mq_tail++ & 1023]);
    }
    // soft-key state from the display (line 1: four 10-char fields)
    bool softkey_selected(int k) const { const uint8_t* f = this->lcd.ddram + 0x40 + 10 * k; for (int i = 0; i < 10; i++) if (f[i] == 0x08 || f[i] == 0x09) return true; return false; }
    bool softkey_selectable(int k) const { const uint8_t* f = this->lcd.ddram + 0x40 + 10 * k; for (int i = 0; i < 10; i++) if (f[i] == '(') return true; return false; }
    bool softkey_is_param(int k) const {          // a plain field that names a parameter of the loaded algorithm
        const uint8_t* f = this->lcd.ddram + 0x40 + 10 * k; char t[12]; int n = 0;
        for (int i = 0; i < 10; i++) if (f[i] >= 32 && f[i] < 127 && f[i] != '(' && f[i] != ')') t[n++] = (char)f[i];
        t[n] = 0; h3500ui::Screen::trim(t); if (!t[0]) return false;
        const h3500ui::AlgInfo* a = h3500ui::find_alg(this->nvram[8]); if (!a) return false;
        for (int i = 0; i < a->count; i++) if (a->params[i].label && !strcmp(a->params[i].label, t)) return true;
        return false;
    }
    // the parameter the OS shows on line 0 (after the 20-char program field), as a normalised label
    const char* shown_label() const {
        static char t[24]; int n = 0; const uint8_t* l = this->lcd.ddram + 20;
        for (int i = 0; i < 20 && l[i] != ':' && l[i] != '='; i++) if ((l[i] >= 'a' && l[i] <= 'z') || (l[i] >= 'A' && l[i] <= 'Z') || (l[i] >= '0' && l[i] <= '9')) t[n++] = (char)(l[i] | (l[i] >= 'A' && l[i] <= 'Z' ? 0x20 : 0));
        t[n] = 0; return t;
    }
    bool tap_mode() const {                       // "tempo:.   beats/min": the bpm key is counting taps
        if (strcmp(shown_label(), "tempo")) return false;
        const uint8_t* l = this->lcd.ddram + 20; int i = 0; while (i < 20 && l[i] != ':') i++;
        for (i++; i < 20 && l[i] == ' '; i++) {}
        return i < 20 && l[i] == '.';
    }
    // does soft key k name the parameter with (normalised) label `label`? ("mod knob 1" = "modknob1"; the bpm key sets tempo)
    bool softkey_shows(int k, const char* label) const {
        if (!label || !label[0]) return false;
        const uint8_t* f = this->lcd.ddram + 0x40 + 10 * k; char t[12]; int n = 0;
        for (int i = 0; i < 10; i++) { uint8_t c = f[i]; if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) t[n++] = (char)(c | (c >= 'A' && c <= 'Z' ? 0x20 : 0)); }
        t[n] = 0; if (!t[0]) return false;
        if (!strcmp(t, "bpm")) return !strcmp(label, "tempo");
        return !strcmp(t, label);
    }
    bool softkey_is(int k, const char* s) const {
        const uint8_t* f = this->lcd.ddram + 0x40 + 10 * k; char t[12]; int n = 0;
        for (int i = 0; i < 10; i++) if (f[i] >= 'A' && f[i] <= 'z') t[n++] = (char)f[i];
        t[n] = 0; return !strcmp(t, s);
    }
};

} // namespace h3500
