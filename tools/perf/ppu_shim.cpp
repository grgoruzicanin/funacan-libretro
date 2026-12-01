// SPDX-License-Identifier: GPL-3.0-or-later
// Test-only C shim around PPU. Compiled twice: once against the immutable
// reference source (namespace renamed) and once against the candidate.
#include "ppu.h"

#include <cstdint>
#include <cstring>
#include <vector>

using funacan::PPU;

namespace {
struct Shim {
    PPU ppu;
    bool corrupt = false;
};
} // namespace

extern "C" {
void* ppu_create() { return new Shim(); }
void ppu_destroy(void* p) { delete static_cast<Shim*>(p); }
void ppu_reset(void* p) { static_cast<Shim*>(p)->ppu.reset(); }
void ppu_start_frame(void* p) { static_cast<Shim*>(p)->ppu.start_frame(); }
void ppu_end_frame(void* p) { static_cast<Shim*>(p)->ppu.end_frame(); }
void ppu_render_line(void* p, int line) {
    Shim* s = static_cast<Shim*>(p);
    s->ppu.render_line(line);
    if (s->corrupt && line >= 0 && line < PPU::SCREEN_HEIGHT) {
        uint32_t* fb = s->ppu.framebuffer();
        fb[static_cast<size_t>(line) * PPU::SCREEN_WIDTH] ^= 0x0000FF00u;
    }
}
void ppu_write_reg(void* p, uint32_t i, uint16_t v) {
    static_cast<Shim*>(p)->ppu.write_reg(i, v);
}
void ppu_write_palette(void* p, uint32_t i, uint16_t v) {
    static_cast<Shim*>(p)->ppu.write_palette(i, v);
}
void ppu_write_vram(void* p, uint32_t addr, uint16_t v) {
    static_cast<Shim*>(p)->ppu.write_vram(addr, v);
}
void ppu_write_vram_byte(void* p, uint32_t addr, uint8_t v) {
    static_cast<Shim*>(p)->ppu.write_vram_byte(addr, v);
}
uint8_t ppu_read_vram_byte(void* p, uint32_t addr) {
    return static_cast<Shim*>(p)->ppu.read_vram_byte(addr);
}
uint16_t ppu_read_reg(void* p, uint32_t i) {
    return static_cast<Shim*>(p)->ppu.read_reg(i);
}
size_t ppu_state_size(void* p) {
    funacan::StateIO io;
    static_cast<Shim*>(p)->ppu.serialize(io);
    return io.buf.size();
}
size_t ppu_state(void* p, uint8_t* out, size_t cap) {
    funacan::StateIO io;
    static_cast<Shim*>(p)->ppu.serialize(io);
    if (cap && out)
        std::memcpy(out, io.buf.data(), io.buf.size() < cap ? io.buf.size() : cap);
    return io.buf.size();
}
size_t ppu_load_state(void* p, const uint8_t* in, size_t size) {
    funacan::StateIO io;
    io.loading = true;
    io.buf.assign(in, in + size);
    static_cast<Shim*>(p)->ppu.serialize(io);
    return io.ok ? io.pos : 0;
}
// Older state layouts included the derived framebuffer. Return its offset
// and length so the fuzzer can skip it when present and compare only
// non-derived machine state across revisions.
void ppu_state_framebuffer(void*, size_t* offset, size_t* length) {
    // The known serialized prefix is regs (512) + palette (512) + VRAM
    // (131072) bytes; the derived framebuffer, when present, follows it.
    *offset = 512u + 512u + 131072u;
    *length = 320u * 240u * 4u;
}
const uint32_t* ppu_framebuffer(void* p) {
    return static_cast<Shim*>(p)->ppu.framebuffer();
}
unsigned ppu_active_width(void* p) {
    return static_cast<unsigned>(static_cast<Shim*>(p)->ppu.active_width());
}
unsigned ppu_active_height(void* p) {
    return static_cast<unsigned>(static_cast<Shim*>(p)->ppu.active_height());
}
int ppu_output_offset(void* p) {
    return static_cast<Shim*>(p)->ppu.output_offset();
}
void ppu_set_corrupt(void* p, int value) {
    static_cast<Shim*>(p)->corrupt = value != 0;
}
}
