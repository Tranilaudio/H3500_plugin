// Desktop test of the plugin core: ROMs from a folder, a program loaded through the editor protocol,
// a sine through it at several host rates and block sizes; prints level, latency and speed.
#include "h3500_core.h"
#include <chrono>
#include <cstdio>
#include <dirent.h>
#include <fstream>
#include <iterator>
using namespace h3500plug;
static std::vector<uint8_t> slurp(const std::string& p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
static void add_dir(RomSet& r, const std::string& d) {
    DIR* D = opendir(d.c_str()); if (!D) return;
    while (auto* e = readdir(D)) { std::string n = e->d_name; if (n[0] == '.' || e->d_type == DT_DIR) continue; auto b = slurp(d + "/" + n); std::string s = r.add(n, b); if (!s.empty()) printf("  %-34s -> %s\n", n.c_str(), s.c_str()); }
    closedir(D);
}
static std::vector<uint8_t> sx(std::initializer_list<int> v) { std::vector<uint8_t> m = {0xF0, 0x7D, 0x48, 0x35}; for (int x : v) m.push_back((uint8_t)x); m.push_back(0xF7); return m; }
static std::string lcd(Core& c) {
    c.gui_send(sx({0x62})); c.keep_alive(100);
    auto b = c.gui_receive(); std::string s;
    for (size_t i = 0; i + 5 < b.size(); i++) if (b[i] == 0xF0 && b[i + 4] == 0x72) { for (int k = 0; k < 80; k++) { char ch = (char)b[i + 5 + k]; s += (ch >= 32 && ch < 127) ? ch : ' '; if (k == 39) s += " / "; } }
    return s;
}
int main(int argc, char** argv) {
    RomSet r;
    add_dir(r, "/mnt/user-data/uploads/h3000/H3500_DFX");
    add_dir(r, "/home/claude/h3500core/build/merged");
    add_dir(r, "/mnt/user-data/uploads");
    printf("complete: %d  missing: %s\n", r.complete(), r.missing().c_str());
    int prog = argc > 1 ? atoi(argv[1]) : 114;
    for (int sr : {48000, 44100, 96000}) for (int bs : {512, 64}) {
        Core c; auto t0 = std::chrono::steady_clock::now();
        if (!c.start(r, {}, sr)) { puts("start failed"); return 1; }
        double boot = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        // load the program as the editor does: PROGRAM key, digits, then ENTER... the editor sends a program change
        std::vector<uint8_t> pc = {0xC0, (uint8_t)(prog % 128)};
        std::vector<uint8_t> keys = sx({0x60, 0x07});
        c.gui_send(keys);
        for (int d : {prog / 100, (prog / 10) % 10, prog % 10}) c.gui_send(sx({0x60, 0x10 + d}));
        c.gui_send(sx({0x60, 0x01}));
        for (int i = 0; i < 60; i++) c.keep_alive(100);
        std::string l = lcd(c);
        // audio: 1 kHz sine, -12 dBFS, 3 s, then 1 s silence (tails)
        int N = sr * 4; std::vector<float> L(bs), R(bs), oL(bs), oR(bs);
        double eIn = 0, eOut = 0, eTail = 0; auto a0 = std::chrono::steady_clock::now();
        for (int pos = 0; pos < N; pos += bs) {
            for (int i = 0; i < bs; i++) { int k = pos + i; float s = k < sr * 3 ? 0.25f * sinf(6.2831853f * 1000.f * k / sr) : 0.f; L[i] = R[i] = s; }
            c.process(L.data(), R.data(), oL.data(), oR.data(), bs);
            for (int i = 0; i < bs; i++) { int k = pos + i; if (k > sr && k < sr * 3) { eIn += L[i] * L[i]; eOut += oL[i] * oL[i] + oR[i] * oR[i]; } else if (k >= sr * 3) eTail += oL[i] * oL[i]; }
        }
        double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - a0).count();
        printf("sr %6d bs %4d | boot %.2f s | prog: %s\n    in %.1f dB  out L+R %.1f dB  tail %.1f dB | latency %d smp | 4 s audio in %.2f s = %.1fx real time\n",
               sr, bs, boot, l.c_str(), 10 * log10(eIn + 1e-12), 10 * log10(eOut / 2 + 1e-12), 10 * log10(eTail + 1e-12), c.latency_samples(), dt, 4.0 / dt);
    }
}
