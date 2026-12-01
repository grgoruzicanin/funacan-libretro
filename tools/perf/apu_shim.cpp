// SPDX-License-Identifier: GPL-3.0-or-later
#include "apu.h"
#include "joypad.h"
#include <cstdint>
#include <cstring>
#include <vector>
using funacan::APU;
using funacan::Joypad;
struct Ctx {
    APU apu;
    Joypad pads;
    uint64_t audio_hash = 1469598103934665603ULL;
    size_t audio_count = 0;
    size_t audio_nonzero = 0;
    // Rehash queued samples incrementally: clear_audio() after each compare.
    void refresh_audio() {
        const auto& a = apu.audio();
        for (int16_t s : a) {
            if (s != 0)
                ++audio_nonzero;
            const uint16_t u = static_cast<uint16_t>(s);
            audio_hash ^= u & 0xFF; audio_hash *= 1099511628211ULL;
            audio_hash ^= u >> 8; audio_hash *= 1099511628211ULL;
        }
        audio_count += a.size();
        apu.clear_audio();
    }
};
extern "C" {
void* a_create() { return new Ctx(); }
void a_destroy(void* p) { delete static_cast<Ctx*>(p); }
void a_reset(void* p, const uint8_t* bios, size_t n) {
    static_cast<Ctx*>(p)->apu.reset(std::vector<uint8_t>(bios, bios + n));
}
void a_host_write(void* p, uint16_t a, uint8_t v) { static_cast<Ctx*>(p)->apu.host_write(a, v); }
uint8_t a_host_read(void* p, uint16_t a) { return static_cast<Ctx*>(p)->apu.host_read(a); }
void a_running(void* p, bool r) { static_cast<Ctx*>(p)->apu.set_cpu_running(r); }
void a_advance(void* p, int n) { static_cast<Ctx*>(p)->apu.advance_cpu_clocks(n); }
void a_buttons(void* p, uint16_t b0, uint16_t b1) {
    Ctx* c = static_cast<Ctx*>(p);
    c->pads.reset();
    for (int i = 0; i < 12; ++i) {
        c->pads.set_button(0, static_cast<funacan::JoypadButton>(1u << i), (b0 >> i) & 1);
        c->pads.set_button(1, static_cast<funacan::JoypadButton>(1u << i), (b1 >> i) & 1);
    }
    c->apu.set_inputs(c->pads);
}
void a_vblank(void* p, bool en) { static_cast<Ctx*>(p)->apu.vblank_nmi(en); }
void a_command(void* p) { static_cast<Ctx*>(p)->apu.command_from_68k(); }
size_t a_state_size(void* p) {
    funacan::StateIO io; static_cast<Ctx*>(p)->apu.serialize(io); return io.buf.size();
}
size_t a_state(void* p, uint8_t* out, size_t cap) {
    funacan::StateIO io; static_cast<Ctx*>(p)->apu.serialize(io);
    if (out && cap) std::memcpy(out, io.buf.data(), io.buf.size() < cap ? io.buf.size() : cap);
    return io.buf.size();
}
void a_commit_audio(void* p) {
    Ctx* c = static_cast<Ctx*>(p);
    c->refresh_audio();
}
uint64_t a_audio_hash(void* p) { return static_cast<Ctx*>(p)->audio_hash; }
size_t a_audio_count(void* p) { return static_cast<Ctx*>(p)->audio_count; }
size_t a_audio_nonzero(void* p) { return static_cast<Ctx*>(p)->audio_nonzero; }
}
