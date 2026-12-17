// 256x64, 16-grey framebuffer (SSD1362 native depth: 4 bits per pixel, two pixels per byte, left pixel
// in the high nibble). Portable: no allocation, no libc beyond memset/memcpy.
#pragma once
#include <cstdint>
#include <cstring>
#include "fonts_data.h"

namespace h3500ui {

constexpr int W = 256, H = 64;

struct Framebuffer {
    uint8_t px[W * H / 2];
    int clip_x0 = 0, clip_y0 = 0, clip_x1 = W, clip_y1 = H;

    void clear(uint8_t g = 0) { memset(px, (g << 4) | g, sizeof px); }
    void set_clip(int x0, int y0, int x1, int y1) { clip_x0 = x0 < 0 ? 0 : x0; clip_y0 = y0 < 0 ? 0 : y0; clip_x1 = x1 > W ? W : x1; clip_y1 = y1 > H ? H : y1; }
    void no_clip() { clip_x0 = 0; clip_y0 = 0; clip_x1 = W; clip_y1 = H; }
    uint8_t get(int x, int y) const { uint8_t b = px[(y * W + x) >> 1]; return (x & 1) ? (b & 15) : (b >> 4); }
    void set(int x, int y, uint8_t g) {
        if (x < clip_x0 || x >= clip_x1 || y < clip_y0 || y >= clip_y1) return;
        uint8_t& b = px[(y * W + x) >> 1];
        b = (x & 1) ? (uint8_t)((b & 0xF0) | g) : (uint8_t)((b & 0x0F) | (g << 4));
    }
    // antialiased glyph pixel: coverage c (0..15) of colour g over the background
    void blend(int x, int y, uint8_t c, uint8_t g) {
        if (!c || x < clip_x0 || x >= clip_x1 || y < clip_y0 || y >= clip_y1) return;
        uint8_t bg = get(x, y);
        set(x, y, (uint8_t)((bg * (15 - c) + g * c + 7) / 15));
    }
    void fill(int x, int y, int w, int h, uint8_t g) { for (int j = y; j < y + h; j++) for (int i = x; i < x + w; i++) set(i, j, g); }
    void hline(int x, int y, int w, uint8_t g) { fill(x, y, w, 1, g); }
    void vline(int x, int y, int h, uint8_t g) { fill(x, y, 1, h, g); }
    void rect(int x, int y, int w, int h, uint8_t g) { hline(x, y, w, g); hline(x, y + h - 1, w, g); vline(x, y, h, g); vline(x + w - 1, y, h, g); }
    void round_rect(int x, int y, int w, int h, uint8_t g, bool filled) {
        if (filled) { fill(x + 1, y, w - 2, h, g); vline(x, y + 1, h - 2, g); vline(x + w - 1, y + 1, h - 2, g); }
        else { hline(x + 1, y, w - 2, g); hline(x + 1, y + h - 1, w - 2, g); vline(x, y + 1, h - 2, g); vline(x + w - 1, y + 1, h - 2, g); }
    }

    // ---- text. Character codes: 32..126 ASCII, 0x80+k extra glyphs (see gen_fonts.py)
    static const Glyph* glyph(const Font& f, uint8_t c) {
        int i = c >= 32 && c < 127 ? c - 32 : (c >= 0x80 && c < 0x80 + f.count - 95) ? 95 + (c - 0x80) : -1;
        return i < 0 ? &f.glyphs[0] : &f.glyphs[i];
    }
    static int width(const Font& f, const char* s, int n = -1) {
        int w = 0; for (int i = 0; s[i] && (n < 0 || i < n); i++) w += glyph(f, (uint8_t)s[i])->adv; return w;
    }
    // y = top of the text line; returns the x after the text
    int text(const Font& f, int x, int y, const char* s, uint8_t g, int n = -1) {
        for (int i = 0; s[i] && (n < 0 || i < n); i++) {
            const Glyph* gl = glyph(f, (uint8_t)s[i]);
            const uint8_t* bp = f.bits + gl->off; int stride = (gl->w + 1) / 2;
            for (int r = 0; r < gl->h; r++)
                for (int c = 0; c < gl->w; c++) {
                    uint8_t b = bp[r * stride + (c >> 1)]; uint8_t cov = (c & 1) ? (b & 15) : (b >> 4);
                    blend(x + gl->x + c, y + gl->y + r, cov, g);
                }
            x += gl->adv;
        }
        return x;
    }
    int text_right(const Font& f, int xr, int y, const char* s, uint8_t g) { return text(f, xr - width(f, s), y, s, g); }
    int text_center(const Font& f, int xc, int y, const char* s, uint8_t g) { return text(f, xc - width(f, s) / 2, y, s, g); }
};

// Changed area between two frames, for partial updates over I2C: per 8-row band, the column range
// (in 2-pixel bytes) that differs. Returns the number of bytes that must be sent.
struct Dirty { int band_x0[8], band_x1[8]; };
inline int diff(const Framebuffer& a, const Framebuffer& b, Dirty& d) {
    int bytes = 0;
    for (int band = 0; band < 8; band++) {
        int x0 = W / 2, x1 = -1;
        for (int y = band * 8; y < band * 8 + 8; y++)
            for (int x = 0; x < W / 2; x++)
                if (a.px[y * W / 2 + x] != b.px[y * W / 2 + x]) { if (x < x0) x0 = x; if (x > x1) x1 = x; }
        d.band_x0[band] = x0; d.band_x1[band] = x1;
        if (x1 >= x0) bytes += (x1 - x0 + 1) * 8;
    }
    return bytes;
}

} // namespace h3500ui
