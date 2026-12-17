// H3500 OLED screen: draws the emulated 2x40 HD44780 display of the original OS on the 256x64 SSD1362
// in a graphical layout. The OS stays the source of truth: everything shown is derived from its display
// memory, the current-edit record (state blob) and the NRPN messages it transmits.
//
//   y  0..13  header: program number + name, algorithm, status (MIDI, bypass)
//   y 16..49  main:   parameter label, large value + unit, range bar  (or menu text / program browser)
//   y 52..63  four soft-key labels, aligned over the four encoders (64 px each)
#pragma once
#include <cstdint>
#include <cstring>
#include <cstdio>
#include "fb.h"

namespace h3500ui {

struct ParamInfo { const char* label; int16_t nrpn; int32_t min, max; int16_t nv_offset; int8_t nv_size, sgn; int32_t scale, bias; };
struct AlgInfo { uint8_t id; const char* name; const ParamInfo* params; uint16_t count; };

struct UiContext {
    const uint8_t* ddram = nullptr;          // HD44780 display RAM (0x80 bytes; line 1 at 0x40)
    const uint8_t* blob = nullptr;           // current-edit record (NVRAM page $A0 offset 0)
    const AlgInfo* (*find_alg)(int id) = nullptr;
    const char* (*program_name)(int prog) = nullptr;   // factory/user program names, null if unknown
    int last_nrpn = -1, last_nrpn_value = 0; // last parameter NRPN the OS transmitted
    int browse_prog = -1;                    // program browser selection (device side), -1 = none
    bool bypass = false; uint8_t midi_activity = 0;
    bool meters = false; float out_l = 0, out_r = 0;   // 0..1, peak
};

class Screen {
public:
    // ---- helpers on the display memory
    static void field(const uint8_t* src, int n, char* out) {   // copy n LCD chars, map to font codes, trim
        int k = 0;
        for (int i = 0; i < n; i++) out[k++] = map(src[i]);
        out[k] = 0; trim(out);
    }
    static char map(uint8_t c) {
        if (c >= 32 && c < 0x7E) return (char)c;
        switch (c) {
        case 0x7E: return (char)0x83;  case 0x7F: return (char)0x84;   // arrows
        case 0xF3: return (char)0x80;  case 0xE4: return (char)0x81;   // infinity, micro
        case 0xDF: return (char)0x82;                                   // degree
        case 0x0C: return '\x01';                                       // slider marker (drawn specially)
        default: return ' ';                                            // brackets, dividers, blanks
        }
    }
    static void trim(char* s) {
        int n = (int)strlen(s); while (n && s[n - 1] == ' ') s[--n] = 0;
        int i = 0; while (s[i] == ' ') i++; if (i) memmove(s, s + i, n - i + 1);
    }

    void render(const UiContext& u, Framebuffer& fb) {
        fb.no_clip(); fb.clear(0);
        const uint8_t* l0 = u.ddram; const uint8_t* l1 = u.ddram + 0x40;
        header(u, fb, l0);
        bool param_screen = is_digit(l0[0]) && is_digit(l0[1]) && is_digit(l0[2]) && l0[3] == ' ' && (l0[19] == 0x0A || l0[19] == '|');
        if (param_screen) parameter(u, fb, l0 + 20);
        else if (!memcmp(l0, "Selected Program", 16)) browser(u, fb, l0);
        else classic(fb, l0);
        softkeys(fb, l1);
        if (u.meters) meters(u, fb);
    }

private:
    static bool is_digit(uint8_t c) { return c >= '0' && c <= '9'; }

    void header(const UiContext& u, Framebuffer& fb, const uint8_t* l0) {
        char num[8] = "", name[20] = "";
        int prog = -1;
        if (is_digit(l0[0]) && is_digit(l0[1]) && is_digit(l0[2]) && l0[3] == ' ') {
            memcpy(num, l0, 3); num[3] = 0; prog = (l0[0] - '0') * 100 + (l0[1] - '0') * 10 + (l0[2] - '0');
            field(l0 + 4, 15, name);
        } else if (u.blob) {                                    // menus: keep showing the current program
            uint16_t id = (uint16_t)((u.blob[0] << 8) | u.blob[1]);
            for (int i = 0; i < 16; i++) name[i] = map(u.blob[10 + i]);
            name[16] = 0; trim(name);
            prog = id_to_program(id);
            if (prog >= 0) snprintf(num, sizeof num, "%d", prog);
        }
        int x = fb.text(FONT_LABEL, 0, 1, num, 7);
        fb.text(FONT_MEDIUM, x + 4, -1, name, 15);
        int xr = 255;
        if (u.bypass) { int w = FONT_LABEL.height + 14; fb.round_rect(xr - w + 1, 1, w, 11, 15, true); fb.text_center(FONT_LABEL, xr - w / 2 + 1, 1, "BYP", 0); xr -= w + 4; }
        if (u.midi_activity) { fb.fill(xr - 4, 4, 4, 4, (uint8_t)(u.midi_activity > 15 ? 15 : u.midi_activity)); xr -= 8; }
        if (u.blob && u.find_alg) {
            const AlgInfo* a = u.find_alg(u.blob[8]);
            if (a && a->name && strcmp(a->name, name)) fb.text_right(FONT_SMALL, xr, 2, a->name, 6);
        }
        fb.hline(0, 14, 256, 3);
    }

    static int id_to_program(uint16_t id) {             // ROM record id -> program number (see romfmt)
        int hi = id >> 8, lo = id & 0xFF;
        if (hi >= 0xC8 && hi <= 0xCB) return 200 + 200 * (hi - 0xC8) + lo;
        if (hi >= 0x96 && hi <= 0xC7) return 150 + (hi - 0x96);
        if ((id & 0xFF) == 0 && hi >= 100 && hi < 150) return hi;
        return -1;
    }

    const ParamInfo* find_param(const UiContext& u, const char* label) {
        if (!u.blob || !u.find_alg) return nullptr;
        const AlgInfo* a = u.find_alg(u.blob[8]); if (!a) return nullptr;
        for (int i = 0; i < a->count; i++) if (a->params[i].label && !strcmp(a->params[i].label, label)) return &a->params[i];
        return nullptr;
    }
    bool param_value(const UiContext& u, const ParamInfo* p, int& v) {
        if (p->nv_offset >= 0) {
            int w = p->nv_size == 2 ? (u.blob[p->nv_offset] << 8) | u.blob[p->nv_offset + 1] : u.blob[p->nv_offset];
            if (p->sgn && w >= (1 << (8 * p->nv_size - 1))) w -= 1 << (8 * p->nv_size);
            v = (w - p->bias) / p->scale; return true;
        }
        if (u.last_nrpn == p->nrpn) { v = u.last_nrpn_value; return true; }
        return false;
    }

    void parameter(const UiContext& u, Framebuffer& fb, const uint8_t* t) {
        char s[24]; field(t, 20, s);
        char label[24] = "", value[24] = "", unit[24] = "";
        char* sep = nullptr; for (char* c = s; *c; c++) if (*c == ':' || *c == '=') { sep = c; break; }
        if (sep) {
            memcpy(label, s, sep - s); label[sep - s] = 0; trim(label);
            strcpy(value, sep + 1); trim(value);
            char* sp = strchr(value, ' ');
            if (sp && value[0] != '\x01') { *sp = 0; strcpy(unit, sp + 1); trim(unit); }
        } else strcpy(value, s);
        if (strchr(value, '\x01') || strchr(s, '\x01')) { slider(fb, t, label); return; }
        fb.text(FONT_SMALL, 0, 16, label, 10);
        const Font& vf = Framebuffer::width(FONT_BIG, value) + Framebuffer::width(FONT_SMALL, unit) + 6 <= 250 ? FONT_BIG : FONT_MEDIUM;
        int x = fb.text(vf, 0, &vf == &FONT_BIG ? 24 : 28, value, 15);
        fb.text(FONT_SMALL, x + 4, 35, unit, 9);
        const ParamInfo* p = label[0] ? find_param(u, label) : nullptr;
        int v;
        if (p && p->max > p->min && param_value(u, p, v)) {
            bar(fb, 0, 47, 248, (float)(v - p->min) / (float)(p->max - p->min), p->min < 0 && p->max > 0 ? (float)(-p->min) / (p->max - p->min) : -1);
        }
    }
    // balance-type displays ("FRONT  <marker>   BACK"): the OS moves glyph 0C along a 15-char track
    void slider(Framebuffer& fb, const uint8_t* t, const char* label) {
        int first = -1, last = -1, pos = -1;
        for (int i = 0; i < 20; i++) { if (t[i] == 0x0C) pos = i; if (t[i] != ' ' && t[i] != 0x0C && t[i] != 0x14) { if (first < 0) first = i; last = i; } }
        char left[24] = "", right[24] = "";
        int i = 0; while (i < 20 && t[i] != ' ' && t[i] != 0x0C && t[i] != '|') i++;          // left word
        field(t, i, left);
        int j = 19; while (j > 0 && t[j] != ' ' && t[j] != '|' && t[j] != 0x0C) j--;
        field(t + j + 1, 19 - j, right);
        if (label[0]) fb.text(FONT_SMALL, 0, 16, label, 10);
        fb.text(FONT_LABEL, 0, 30, left, 12); fb.text_right(FONT_LABEL, 248, 30, right, 12);
        int x0 = Framebuffer::width(FONT_LABEL, left) + 8, x1 = 248 - Framebuffer::width(FONT_LABEL, right) - 8;
        int ta = i, tb = j;                                    // track spans the chars between the words
        float f = tb > ta ? (float)(pos - ta) / (float)(tb - ta) : 0.5f;
        fb.hline(x0, 35, x1 - x0, 5);
        int xm = x0 + (int)(f * (x1 - x0));
        fb.fill(xm - 2, 30, 5, 11, 15);
        (void)first; (void)last;
    }
    void bar(Framebuffer& fb, int x, int y, int w, float f, float zero) {
        if (f < 0) f = 0;
        if (f > 1) f = 1;
        fb.fill(x, y, w, 3, 2);
        int xf = x + (int)(f * (w - 1));
        if (zero >= 0) { int xz = x + (int)(zero * (w - 1)); fb.vline(xz, y - 1, 5, 6);
                         if (xf >= xz) fb.fill(xz, y, xf - xz + 1, 3, 9); else fb.fill(xf, y, xz - xf + 1, 3, 9); }
        else fb.fill(x, y, xf - x + 1, 3, 9);
        fb.fill(xf - 1, y - 2, 3, 7, 15);
    }

    void browser(const UiContext& u, Framebuffer& fb, const uint8_t* l0) {
        int prog = -1;
        for (int i = 16; i < 36; i++) if (l0[i] == '[') { prog = 0; for (int k = i + 1; k < i + 5 && is_digit(l0[k]); k++) prog = prog * 10 + (l0[k] - '0'); break; }
        char cur[24]; field(l0 + 26, 14, cur);
        if (u.browse_prog >= 0 && u.browse_prog != prog) { prog = u.browse_prog; cur[0] = 0; }
        bool browsing = u.browse_prog >= 0;
        if (prog < 0) { classic(fb, l0); return; }
        auto name_of = [&](int p) -> const char* { return u.program_name ? u.program_name(p) : nullptr; };
        int prev = prog - 1, next = prog + 1;
        while (prev >= 0 && !name_of(prev) && prog - prev < 1000) prev--;
        while (next < 1000 && !name_of(next)) next++;
        char buf[40];
        // left: the number; right: previous / current / next names
        snprintf(buf, sizeof buf, "%d", prog);
        fb.text(FONT_BIG, 0, 25, buf, 15);
        fb.text(FONT_SMALL, 0, 16, browsing ? "push wheel: load" : "select program", 6);
        if (prev >= 0 && name_of(prev)) { snprintf(buf, sizeof buf, "%3d %s", prev, name_of(prev)); fb.text(FONT_SMALL, 86, 16, buf, 5); }
        fb.fill(82, 28, 2, 11, 15);
        fb.text(FONT_MEDIUM, 88, 26, cur[0] ? cur : (name_of(prog) ? name_of(prog) : "(empty)"), 15);
        if (next < 1000 && name_of(next)) { snprintf(buf, sizeof buf, "%3d %s", next, name_of(next)); fb.text(FONT_SMALL, 86, 40, buf, 5); }
    }

    void classic(Framebuffer& fb, const uint8_t* l0) {   // any other screen: the OS text, 6-px cells
        char s[44]; for (int i = 0; i < 40; i++) s[i] = map(l0[i]); s[40] = 0;
        int n = 40; while (n && s[n - 1] == ' ') n--; s[n] = 0;
        int lead = 0; while (s[lead] == ' ') lead++;
        const Font& f = Framebuffer::width(FONT_MEDIUM, s + lead) <= 256 ? FONT_MEDIUM : FONT_MONO;
        if (&f == &FONT_MEDIUM) fb.text_center(f, 128, 26, s + lead, 15);
        else for (int i = 0; i < n; i++) {
            if (s[i] == '\x01') { fb.fill(8 + i * 6 + 1, 29, 4, 6, 15); continue; }
            char c[2] = {s[i], 0}; fb.text(FONT_MONO, 8 + i * 6, 27, c, 14);
        }
    }

    // soft keys: 4 fields of 10 chars. 08/09 brackets = selected, "( )" = selectable item, plain = label
    void softkeys(Framebuffer& fb, const uint8_t* l1) {
        for (int k = 0; k < 4; k++) {
            const uint8_t* f = l1 + 10 * k;
            bool sel = false, paren = false;
            for (int i = 0; i < 10; i++) { if (f[i] == 0x08 || f[i] == 0x09) sel = true; if (f[i] == '(' || f[i] == ')') paren = true; }
            char s[16]; int n = 0;
            for (int i = 0; i < 10; i++) { uint8_t c = f[i]; if (c == '(' || c == ')') continue; s[n++] = map(c); }
            s[n] = 0; trim(s);
            int x = k * 64, w = 62;
            if (!s[0] && !sel) continue;
            if (sel) { fb.round_rect(x + 1, 52, w, 12, 15, true); fb.text_center(FONT_LABEL, x + 1 + w / 2, 52, s, 0); }
            else if (paren) { fb.round_rect(x + 1, 52, w, 12, 5, false); fb.text_center(FONT_LABEL, x + 1 + w / 2, 52, s, 12); }
            else fb.text_center(FONT_LABEL, x + 1 + w / 2, 52, s, 8);
        }
    }

    void meters(const UiContext& u, Framebuffer& fb) {
        float v[2] = {u.out_l, u.out_r};
        for (int c = 0; c < 2; c++) {
            int x = 251 + 3 * c, h = (int)(v[c] * 32); if (h > 32) h = 32;
            fb.fill(x, 17, 2, 32, 1);
            fb.fill(x, 49 - h, 2, h, (uint8_t)(v[c] > 0.9f ? 15 : 9));
        }
    }
};

} // namespace h3500ui
