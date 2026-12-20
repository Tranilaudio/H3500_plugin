// H3000/H3500 compatible plugin core: the same emulated unit the Daisy firmware runs (brain + three PELs),
// at the host's sample rate, plus the firmware's editor protocol (F0 7D 48 35 ...) so the web editor can
// drive it exactly as it drives the hardware. No JUCE in here: the wrapper only moves audio, bytes and state.
//
// Threads
//   audio thread   process(): runs the unit in 1 ms steps, handles editor/host bytes, answers the editor
//   message thread gui_send() / gui_receive(): byte queues to and from the editor; get_state()
//   idle runner    keep_alive(): when the host stops calling process() (transport stopped, track idle) the
//                  wrapper calls this from a timer so the screen, editor and MIDI keep working
// Only one of process()/keep_alive() runs the engine at a time (a mutex the audio thread only try-locks).
#pragma once
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#define H3500_STREAM_CAP 1024
#include "../../firmware/engine.h"
#include "../../src/bootprom.h"
#include "../../src/presets.h"
#include "../../src/ui/screen.h"

namespace h3500plug {

inline uint32_t crc32(const uint8_t* p, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) { c ^= p[i]; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1))); }
    return ~c;
}

// ROM set, from the user's own files. Slots: os, c0 (ROM 5, the Stutter chip, or MERGED_ROM5), c1..c3, and the
// six boot PROMs. Files are recognised by their content, whatever their name or dump size:
//  - a chip dumped twice in a 256 KB file (a 1 Mbit chip read as 2 Mbit) is used once;
//  - every Eventide ROM has a 16-bit byte sum ending in 00; its high byte names the chip (the "A500", "5D00"
//    in the H3500 part names). A file whose sum does not end in 00 is a bad dump and is not used;
//  - effect ROMs go to the socket of their chip: 2E = ROM 5 (Stutter), A5 = U251, 0C = U252, 5D = U253;
//    the H3000 upgrade set's ROM 3 (6D) takes U253's place when there is no 5D chip.
struct RomSet {
    std::vector<uint8_t> os, chip[4];
    uint8_t prom[6][32] = {};          // p1a p1b p2a p2b p3a p3b
    bool have_prom[6] = {};
    std::string names[5];
    int chip_rank[4] = {0, 0, 0, 0};   // a better candidate for a socket replaces a weaker one
    std::vector<std::string> notes;    // files that were looked at and not used, and why

    static std::vector<uint8_t> unmirror(const std::vector<uint8_t>& b) {
        size_t n = b.size();
        if (n >= 0x20000 && !(n & (n - 1)) && !memcmp(b.data(), b.data() + n / 2, n / 2))
            return unmirror(std::vector<uint8_t>(b.begin(), b.begin() + (long)(n / 2)));
        return b;
    }
    static uint16_t sum16(const std::vector<uint8_t>& b) { uint32_t s = 0; for (uint8_t v : b) s += v; return (uint16_t)s; }
    static bool has_banks(const std::vector<uint8_t>& b) {   // effect-ROM record format: AA55 0008 at a 16 KB bank start
        for (size_t o = 0; o + 4 <= b.size(); o += 0x4000) if (b[o] == 0xAA && b[o + 1] == 0x55 && b[o + 2] == 0x00 && b[o + 3] == 0x08) return true;
        return false;
    }

    // which slot a file is: "os", "c0".."c3", "p1a" "p2a" "p3a", "pb" (all three B PROMs are identical),
    // "pb1".."pb3", or "" (not used; `why` says why when it looked like a ROM). `rank` orders candidates.
    static std::string identify(const std::string& filename, const std::vector<uint8_t>& raw, std::string* why = nullptr, int* rank = nullptr) {
        if (raw.size() == 32) {
            switch (crc32(raw.data(), raw.size())) {
            case 0x4685A4A5: return "p1a";
            case 0x72023F23: return "p2a";
            case 0x499D9C67: return "p3a";
            case 0xB0AFD675: return "pb";
            }
            std::string n; for (char c : filename) n += (char)toupper((unsigned char)c);
            size_t i = n.find("PROMSL");
            if (i == std::string::npos || i + 8 > n.size()) return "";
            char d = n[i + 6], ab = n[i + 7];
            if (d < '1' || d > '3' || (ab != 'A' && ab != 'B')) return "";
            return ab == 'B' ? std::string("pb") + d : std::string("p") + d + "a";
        }
        std::vector<uint8_t> b = unmirror(raw);
        if (b.size() != 0x10000 && b.size() != 0x20000 && b.size() != 0x40000) return "";
        if (!has_banks(b)) { if (why) *why = "does not look like an Eventide ROM (scrambled or incomplete dump): not used"; return ""; }
        const uint16_t sum = sum16(b);
        const uint32_t crc = crc32(b.data(), b.size());
        if (sum & 0xFF) { if (why) *why = "looks damaged (its checksum is wrong): not used"; return ""; }
        const int id = sum >> 8;
        if (b.size() == 0x10000 && b[0x7FFE] == 0x84 && b[0x7FFF] == 0x00) {   // an operating system (reset vector $8400)
            if (crc == 0x6255D577) return "os";
            if (why) *why = "is another operating system version; the H3500 set needs OS 2.17";
            return "";
        }
        int r = 1;
        if (crc == 0x9D3AFAC4) r = 3;                                     // MERGED_ROM5: ROM 5 plus extra programs
        else if (crc == 0xB16CE8E4 || crc == 0xFF83FACA || crc == 0x2E8CBB2A || crc == 0x93CB49D4) r = 2;   // the H3500 chips
        if (rank) *rank = r;
        switch (id) {
        case 0x2E: return "c0";
        case 0xA5: return "c1";
        case 0x0C: return "c2";
        case 0x5D: return "c3";
        case 0x6D: if (rank) *rank = 0; return "c3";                     // H3000 upgrade set's ROM 3: only without a 5D chip
        }
        if (why) { char t[96]; snprintf(t, sizeof t, "is an effect ROM (%02X00) that is not part of the H3500 set: not used", id); *why = t; }
        return "";
    }
    // offer one file; returns the slot it went to ("" = not used)
    std::string add(const std::string& filename, const std::vector<uint8_t>& raw) {
        std::string why; int rank = 0;
        std::string s = identify(filename, raw, &why, &rank);
        if (s.empty() && !why.empty()) notes.push_back(filename + " " + why);
        if (s == "os") { os = unmirror(raw); names[0] = filename; }
        else if (s.size() == 2 && s[0] == 'c') {
            int i = s[1] - '0';
            if (chip[i].empty() || rank > chip_rank[i]) { chip[i] = unmirror(raw); names[1 + i] = filename; chip_rank[i] = rank; }
        }
        else if (s == "pb") { for (int i : {1, 3, 5}) { memcpy(prom[i], raw.data(), 32); have_prom[i] = true; } }
        else if (s.size() == 3 && s[0] == 'p' && s[1] == 'b') { int i = 2 * (s[2] - '1') + 1; memcpy(prom[i], raw.data(), 32); have_prom[i] = true; }
        else if (s.size() == 3 && s[0] == 'p' && s[2] == 'a') { int i = 2 * (s[1] - '1'); memcpy(prom[i], raw.data(), 32); have_prom[i] = true; }
        return s;
    }
    bool proms_ok() const { for (bool h : have_prom) if (!h) return false; return true; }
    bool complete() const { return !os.empty() && !chip[0].empty() && proms_ok(); }
    std::string missing() const {
        std::string m;
        if (os.empty()) m += "the operating system ROM 2.17 (OPSYS / ROM 1 / U53); ";
        if (chip[0].empty()) m += "effect ROM 5 (the Stutter chip, or MERGED_ROM5); ";
        if (!proms_ok()) m += "the six boot PROMs (PROMSL1A ... PROMSL3B); ";
        for (const auto& n : notes) m += n + "; ";
        return m;
    }
    // effect ROM sockets left empty (the unit starts, but their programs are missing)
    std::string optional_missing() const {
        static const char* nm[4] = {"", "U251 (A500)", "U252 (0C00)", "U253 (5D00)"};
        std::string m; for (int i = 1; i < 4; i++) if (chip[i].empty()) m += std::string(nm[i]) + " ";
        return m;
    }
};

class Core {
public:
    static constexpr uint32_t VERSION = 0x010100;   // answers the editor like firmware 1.1.0
    using Engine = h3500fw::Engine;

    Core() { kernel.init(); }
    ~Core() { stop(); }

    // ---------------------------------------------------------------- set-up (message thread)
    // start (or restart) the unit with these ROMs; nv = saved battery RAM (8 KB) or empty for a fresh unit
    bool start(const RomSet& r, const std::vector<uint8_t>& nv, int sample_rate) {
        if (!r.complete()) return false;
        std::lock_guard<std::mutex> g(engine_mx);
        eng.reset(); roms = r;
        for (int i = 0; i < 3; i++) h3500::bootprom_words(roms.prom[2 * i], roms.prom[2 * i + 1], boot[i]);
        if (!delay_mem) delay_mem.reset(new uint16_t[64 * 65536]);
        memset(delay_mem.get(), 0, 64 * 65536 * sizeof(uint16_t));
        h3500::ProgramNames& names = shared_names(); names.clear();
        uint32_t size[4];
        for (int i = 0; i < 4; i++) {
            uint32_t n = (uint32_t)roms.chip[i].size();
            if (n >= 0x40000 && !memcmp(roms.chip[i].data(), roms.chip[i].data() + n / 2, n / 2)) n /= 2;   // mirrored dumps
            size[i] = n;
        }
        for (int i = 3; i >= 0; i--) if (size[i]) names.scan(roms.chip[i].data(), size[i]);
        eng.reset(new Engine(boot, delay_mem.get()));
        eng->K = &kernel;
        eng->os = {roms.os.data(), (uint32_t)roms.os.size()};
        for (int i = 0; i < 4; i++) eng->chips[i] = {roms.chip[i].data(), size[i]};
        eng->program_name = &Core::name_of;
        if (nv.size() == sizeof eng->nvram) memcpy(eng->nvram, nv.data(), nv.size());
        else memset(eng->nvram, 0xFF, sizeof eng->nvram);
        eng->nvram[0x290] = 0x00;                    // SysEx device id 0
        rate = sample_rate > 0 ? sample_rate : 48000;
        eng->dry_align = true;                    // the host compensates the latency: line the dry signal up with it
        eng->set_rate(rate);
        sample_count = ms_count = 0;
        // boot faster than real time: the OS spends a few seconds starting up
        std::vector<float> z((size_t)rate / 1000 + 2, 0.f), o(z.size());
        auto run_for = [&](int ms) { for (int i = 0; i < ms; i++) step_ms(z.data(), z.data(), o.data(), o.data()); };
        run_for(3500);
        if (!running()) {
            // still on the start-up banner (a fresh unit waits for a key): load program 100, as the unit does
            // at its first power-on and as the browser simulator does
            eng->button(h3500::BTN_PROGRAM); run_for(500);
            for (int d : {1, 0, 0}) { eng->key((uint8_t)(0x10 + d)); run_for(300); }
            eng->key(0x01);
            for (int ms = 0; ms < 5000 && !running(); ms += 10) run_for(10);
            run_for(500);
        }
        nv_copy.assign(eng->nvram, eng->nvram + sizeof eng->nvram);
        return true;
    }
    void stop() { std::lock_guard<std::mutex> g(engine_mx); eng.reset(); }
    bool started() const { return (bool)eng; }
    // host sample rate changed (message thread, audio stopped)
    void set_rate(int sr) {
        std::lock_guard<std::mutex> g(engine_mx);
        rate = sr; if (eng) { eng->set_rate(sr); eng->in[0].clear(); eng->in[1].clear(); eng->out[0].clear(); eng->out[1].clear(); }
    }
    int latency_samples() const { return eng ? eng->latency_samples() : 0; }
    const Engine* engine() const { return eng.get(); }

    // ---------------------------------------------------------------- audio thread
    // host MIDI for the unit (complete messages; program changes, controllers, SysEx)
    void host_midi(const uint8_t* d, int n) { for (int i = 0; i < n; i++) host_q.push_back(d[i]); }

    void process(const float* inL, const float* inR, float* outL, float* outR, int n) {
        std::unique_lock<std::mutex> g(engine_mx, std::try_to_lock);
        if (!g.owns_lock() || !eng) { for (int i = 0; i < n; i++) outL[i] = outR[i] = 0; host_q.clear(); return; }
        last_audio.store(mono_ms.load());
        run(inL, inR, outL, outR, n);
    }

    // ---------------------------------------------------------------- idle runner (timer thread)
    // call every ~10 ms with the time since the last call; runs the unit with silence when the host has
    // not called process() for a while, so the screen and the editor keep working with the transport stopped
    void keep_alive(int elapsed_ms) {
        mono_ms.fetch_add(elapsed_ms);
        if (mono_ms.load() - last_audio.load() < 60) return;
        std::lock_guard<std::mutex> g(engine_mx);
        if (!eng) { serve_gui_without_engine(); return; }
        int n = rate * elapsed_ms / 1000; if (n > rate / 10) n = rate / 10;
        std::vector<float> z((size_t)n + 1, 0.f), o((size_t)n + 1);
        run(z.data(), z.data(), o.data(), o.data(), n);
    }

    // ---------------------------------------------------------------- editor bytes (message thread)
    void gui_send(const std::vector<uint8_t>& msg) { std::lock_guard<std::mutex> g(q_mx); to_core.insert(to_core.end(), msg.begin(), msg.end()); }
    std::vector<uint8_t> gui_receive() { std::lock_guard<std::mutex> g(q_mx); std::vector<uint8_t> r; r.swap(from_core); return r; }

    // ---------------------------------------------------------------- state (message thread)
    std::vector<uint8_t> nvram_copy() { std::lock_guard<std::mutex> g(nv_mx); return nv_copy; }
    const RomSet& rom_set() const { return roms; }

    // panel (wrapper's own GUI, if any): same as the editor's remote panel
    uint8_t lcd_line0(int i) const { return eng ? eng->lcd.ddram[i] : 0; }
    // the OS asks for program names through a plain function pointer: one table for all instances (same ROMs)
    static h3500::ProgramNames& shared_names() { static h3500::ProgramNames n; return n; }
    bool running() const {
        if (!eng) return false;
        const uint8_t* l0 = eng->lcd.ddram;
        return l0[0] >= '0' && l0[0] <= '9' && l0[3] == ' ' && (l0[19] == 0x0A || l0[19] == '|');
    }

private:
    // one host block, cut at 1 ms boundaries (the unit's controls and MIDI pacing tick every 1 ms)
    void run(const float* inL, const float* inR, float* outL, float* outR, int n) {
        int done = 0;
        while (done < n) {
            // samples up to the next whole millisecond at this rate
            int64_t next = (ms_count + 1) * (int64_t)rate / 1000;
            int k = (int)(next - sample_count); if (k < 1) k = 1;
            if (k > n - done) k = n - done;
            chunk(inL + done, inR + done, outL + done, outR + done, k);
            sample_count += k; done += k;
            if (sample_count >= next) { ms_count++; tick(); }
        }
    }
    void chunk(const float* inL, const float* inR, float* outL, float* outR, int n) {
        eng->process(inL, inR, outL, outR, (size_t)n);   // note: process() advances the controls 1 ms per call
        if (eng->bypass) for (int i = 0; i < n; i++) { outL[i] = inL[i]; outR[i] = inR[i]; }
    }
    void step_ms(const float* inL, const float* inR, float* outL, float* outR) {
        int64_t next = (ms_count + 1) * (int64_t)rate / 1000;
        int k = (int)(next - sample_count); if (k < 1) k = 1;
        chunk(inL, inR, outL, outR, k); sample_count += k; ms_count++; tick();
    }
    // once per emulated millisecond, after the audio
    void tick() {
        // MIDI to the OS: host messages first, then the editor's (whole messages only, the OS paces them)
        if (!host_q.empty()) { take_bytes(host_q); }
        {
            std::lock_guard<std::mutex> g(q_mx);
            for (uint8_t v : to_core) split(v);
            to_core.clear();
        }
        if (!os_q.empty()) take_bytes(os_q);
        // MIDI from the OS to the editor
        uint8_t b[256]; int m;
        while ((m = eng->midi_out(b, sizeof b)) > 0) { std::lock_guard<std::mutex> g(q_mx); from_core.insert(from_core.end(), b, b + m); }
        // battery RAM copy for the host's project, every 100 ms
        if (ms_count % 100 == 0) { std::unique_lock<std::mutex> g(nv_mx, std::try_to_lock); if (g.owns_lock()) nv_copy.assign(eng->nvram, eng->nvram + sizeof eng->nvram); }
    }
    void take_bytes(std::vector<uint8_t>& q) {
        int room = eng->midi_room(); if (room <= 0) return;
        int n = (int)q.size() < room ? (int)q.size() : room;
        eng->midi_in(q.data(), n); q.erase(q.begin(), q.begin() + n);
    }

    // editor stream: our SysEx (F0 7D 48 35 ...) is answered here, everything else goes to the OS
    enum { PASS, PREFIX, OURS } mode = PASS;
    std::vector<uint8_t> sx;
    void split(uint8_t v) {
        static const uint8_t hdr[4] = {0xF0, 0x7D, 0x48, 0x35};
        if (v >= 0xF8) { os_q.push_back(v); return; }
        if (v == 0xF0) { mode = PREFIX; sx.assign(1, v); return; }
        if (mode == PREFIX) {
            sx.push_back(v);
            if (sx.size() < 4 && v == hdr[sx.size() - 1]) return;
            if (sx.size() == 4 && v == hdr[3]) { mode = OURS; return; }
            os_q.insert(os_q.end(), sx.begin(), sx.end()); mode = PASS; return;
        }
        if (mode == OURS) {
            if (sx.size() < 2048) sx.push_back(v);
            if (v == 0xF7) { ext(sx.data(), (int)sx.size()); mode = PASS; }
            else if (v & 0x80) mode = PASS;
            return;
        }
        os_q.push_back(v);
    }
    void reply(uint8_t cmd, const uint8_t* d, int n) {   // called with q_mx held
        const uint8_t h[5] = {0xF0, 0x7D, 0x48, 0x35, cmd};
        from_core.insert(from_core.end(), h, h + 5); if (n) from_core.insert(from_core.end(), d, d + n); from_core.push_back(0xF7);
    }
    void reply_packed(uint8_t cmd, const uint8_t* head, int nh, const uint8_t* data, int n) {
        std::vector<uint8_t> p(head, head + nh);
        for (int i = 0; i < n; i += 7) {
            uint8_t msbs = 0; int k = n - i < 7 ? n - i : 7;
            for (int j = 0; j < k; j++) if (data[i + j] & 0x80) msbs |= (uint8_t)(1 << j);
            p.push_back(msbs); for (int j = 0; j < k; j++) p.push_back(data[i + j] & 0x7F);
        }
        reply(cmd, p.data(), (int)p.size());
    }
    static void put7(uint8_t* o, uint32_t v, int n) { for (int i = 0; i < n; i++) o[i] = (uint8_t)((v >> (7 * i)) & 0x7F); }
    void ext(const uint8_t* m, int n) {                // whole message F0 7D 48 35 cmd ... F7; q_mx is held
        if (n < 6) return;
        const uint8_t cmd = m[4]; const uint8_t* p = m + 5; int pn = n - 6;
        switch (cmd) {
        case 0x01: { uint8_t r[4] = {(uint8_t)(VERSION >> 16), (uint8_t)((VERSION >> 8) & 0x7F), (uint8_t)(VERSION & 0x7F), (uint8_t)(eng ? 1 : 0)}; reply(0x41, r, 4); break; }
        case 0x60: if (pn >= 1) eng->key(p[0]); break;
        case 0x61: if (pn >= 1) eng->wheel((int8_t)((p[0] & 0x40) ? p[0] - 128 : p[0])); break;
        case 0x62: { uint8_t r[80]; for (int i = 0; i < 40; i++) { r[i] = eng->lcd.ddram[i] & 0x7F; r[40 + i] = eng->lcd.ddram[0x40 + i] & 0x7F; } reply(0x72, r, 80); break; }
        case 0x64: if (pn >= 2 && p[0] == 3) brightness = p[1] & 0x7F; [[fallthrough]];
        case 0x65: { uint8_t r[4] = {0, 0, 0, brightness}; reply(0x75, r, 4); break; }
        case 0x66: {
            int len = (eng->nvram[2] << 8) | eng->nvram[3];
            if (len < 16 || len > 1024) len = 1024;
            uint8_t h[2]; put7(h, (uint32_t)len, 2); reply_packed(0x76, h, 2, eng->nvram, len); break;
        }
        case 0x67: {
            uint8_t r[16 * 19]; int k = 0;
            const h3500::ProgramNames& names = shared_names();
            for (int prog = 0; prog < 1000; prog++) {
                const char* nm = names.get(prog); if (!nm) continue;
                uint8_t* e = r + 19 * k; e[0] = (uint8_t)(prog >> 7); e[1] = prog & 0x7F; e[2] = names.alg[prog] & 0x7F;
                size_t L = strlen(nm); for (int i = 0; i < 16; i++) e[3 + i] = (uint8_t)(i < (int)L ? nm[i] & 0x7F : ' ');
                if (++k == 16) { reply(0x77, r, 19 * k); k = 0; }
            }
            if (k) reply(0x77, r, 19 * k);
            reply(0x77, nullptr, 0); break;
        }
        case 0x68: {
            h3500ui::UiContext u; eng->ui_context(u); u.find_alg = h3500ui::find_alg; u.program_name = &Core::name_of;
            screen.render(u, fb); reply_packed(0x78, nullptr, 0, fb.px, sizeof fb.px); break;
        }
        case 0x69: {
            if (pn < 3) break;
            int a = (int8_t)p[1], b = (int8_t)((p[2] & 0x40) ? p[2] - 128 : p[2]);
            if (p[0] == 0 && a >= 0 && a < 4) eng->encoder(a, b);
            else if (p[0] == 1 && a >= 0 && a < 4) eng->encoder_push(a);
            else if (p[0] == 2) eng->wheel(b);
            else if (p[0] == 3) eng->wheel_push();
            else if (p[0] == 4 && a >= 0 && a < 8) { eng->button((h3500::Button)a); if (a == h3500::BTN_BYPASS) eng->bypass = !eng->bypass; }
            break;
        }
        case 0x63: { uint8_t r[2] = {(uint8_t)load_pct, (uint8_t)running()}; reply(0x73, r, 2); break; }
        }
    }
    // no ROMs yet: still answer "hello" so the editor can say so
    void serve_gui_without_engine() {
        std::lock_guard<std::mutex> g(q_mx);
        for (size_t i = 0; i + 5 < to_core.size(); i++)
            if (to_core[i] == 0xF0 && to_core[i + 1] == 0x7D && to_core[i + 2] == 0x48 && to_core[i + 3] == 0x35 && to_core[i + 4] == 0x01) {
                uint8_t r[4] = {(uint8_t)(VERSION >> 16), (uint8_t)((VERSION >> 8) & 0x7F), (uint8_t)(VERSION & 0x7F), 0}; reply(0x41, r, 4);
            }
        to_core.clear();
    }
    static const char* name_of(int p) { return shared_names().get(p); }

public:
    int load_pct = 0;                  // set by the wrapper (audio thread load, %)
private:
    h3500fw::Kernel kernel;
    std::unique_ptr<uint16_t[]> delay_mem;
    std::unique_ptr<Engine> eng;
    uint16_t boot[3][32] = {};
    RomSet roms;
    h3500ui::Screen screen;
    h3500ui::Framebuffer fb;
    int rate = 48000;
    int64_t sample_count = 0, ms_count = 0;
    uint8_t brightness = 80;
    std::mutex engine_mx, q_mx, nv_mx;
    std::vector<uint8_t> to_core, from_core, host_q, os_q, nv_copy;
    std::atomic<int64_t> mono_ms{0}, last_audio{-1000};
};

} // namespace h3500plug
