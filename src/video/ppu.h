// funacan - Libretro core for the Funtech Super A'Can
// Copyright (C) 2026 Grgo Ružičanin and funacan contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// UM6618 video: four tilemaps, the rotate/zoom layer, 128 sprites including
// mask and blend sprites, two window clippers, and the palette-index mixer.
//
// The renderer samples video state at modeled scanline starts. The physical
// UM6618 register latch and memory fetch points are not established.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "state_io.h"
#include "timing.h"

namespace funacan {

class PPU {
public:
    static constexpr int SCREEN_WIDTH = 320;
    static constexpr int SCREEN_HEIGHT = 240;
    static constexpr int TOTAL_LINES = timing::LINES_PER_FRAME;

    PPU();

    void reset();
    void start_frame();
    void end_frame();
    void render_line(int line);
    void capture_frame_start();
    void publish_frame_start();

    // CPU window: $F00000-$F001FF (word index 0..255).
    uint16_t read_reg(uint32_t word_index) const;
    void write_reg(uint32_t word_index, uint16_t value);

    // $F00200-$F003FF.
    uint16_t read_palette(uint32_t word_index) const;
    void write_palette(uint32_t word_index, uint16_t value);

    // $F40000-$F5FFFF.  Addresses are byte offsets inside the 128 KiB VRAM.
    uint16_t read_vram(uint32_t byte_addr) const;
    void write_vram(uint32_t byte_addr, uint16_t value);
    uint8_t read_vram_byte(uint32_t byte_addr) const;
    void write_vram_byte(uint32_t byte_addr, uint8_t value);

    void set_vpos(int line) { vpos_ = line; }
    int vpos() const { return vpos_; }
    void set_hpos(int hpos) { hpos_ = hpos; }
    int hpos() const { return hpos_; }
    void set_vblank(bool v) { vblank_ = v; }
    bool in_vblank() const { return vblank_; }
    bool frame_complete(uint64_t frames) const {
        // Line zero may already have found a mask sprite in the new frame.
        return frame_parity_ == (frames & 1u) && (!masked_acc_ || frames != 0);
    }

    const uint32_t* framebuffer() const { return framebuffer_.data(); }
    uint32_t* framebuffer() { return framebuffer_.data(); }
    int active_width() const { return frame_width_; }
    int active_height() const { return frame_height_; }
    int output_offset() const { return (frame_height_ == 224) ? 8 * SCREEN_WIDTH : 0; }

    uint16_t video_flags() const { return regs_[0x04]; }
    uint16_t raster_on() const { return regs_[0x05]; }
    uint16_t raster_off() const { return regs_[0x06]; }

    template <class IO>
    void serialize(IO& io) {
        io.array(regs_);
        io.array(palette_);
        io.array(vram_);
        // The completed framebuffer is not part of machine state. The next
        // frame's first line, however, has already been sampled at the wrap
        // and cannot be rebuilt from VRAM/registers after CPU or DMA writes.
        io.pod(vpos_); io.pod(hpos_); io.pod(vblank_);
        io.pod(frame_parity_);
        io.pod(frame_width_); io.pod(frame_height_);
        io.pod(roz_yacc_b_); io.pod(roz_yacc_d_);
        io.pod(roz_yblk_b_); io.pod(roz_yblk_d_);
        io.pod(roz_frame_x_); io.pod(roz_frame_x_valid_);
        io.pod(frame_masked_); io.pod(masked_acc_);
        io.pod(palette_dirty_);
        io.pod(next_frame_mode_);
        io.array(next_frame_first_line_);
        if (io.loading && io.ok) {
            constexpr int roz_limit = SCREEN_HEIGHT * 32768;
            const auto valid_y = [=](int32_t v) {
                return v >= -roz_limit && v <= roz_limit;
            };
            io.require(vpos_ >= 0 && vpos_ < TOTAL_LINES &&
                       hpos_ >= 0 && hpos_ < timing::H320_DOTS &&
                       frame_parity_ <= 1 && (frame_width_ == 256 || frame_width_ == SCREEN_WIDTH) &&
                       (frame_height_ == 224 || frame_height_ == SCREEN_HEIGHT) &&
                       (next_frame_mode_ & ~0x0300) == 0 &&
                       valid_y(roz_yacc_b_) && valid_y(roz_yacc_d_) &&
                       valid_y(roz_yblk_b_) && valid_y(roz_yblk_d_) &&
                       roz_frame_x_ >= -0x800000 && roz_frame_x_ <= 0x7FFFFF);
            if (!io.ok)
                return;
            // Rebuild the derived ARGB cache, but preserve the serialized
            // dirty bit: a palette write late in the frame is part of state,
            // and clearing it would make a save/load round trip differ.
            const bool dirty = palette_dirty_;
            rebuild_palette();
            palette_dirty_ = dirty;
            sprite_desc_valid_ = false;
        }
    }

private:
    struct LayerLine {
        std::array<uint8_t, SCREEN_WIDTH> index{};
        std::array<uint8_t, SCREEN_WIDTH> priority{};
        std::array<uint8_t, SCREEN_WIDTH> opaque{};
        std::array<uint8_t, SCREEN_WIDTH> tie{};
        std::array<uint8_t, SCREEN_WIDTH> add{};
    };

    struct SpriteLine {
        std::array<uint8_t, SCREEN_WIDTH> index{};
        std::array<uint8_t, SCREEN_WIDTH> priority{};
        std::array<uint8_t, SCREEN_WIDTH> blend{};
        std::array<uint8_t, SCREEN_WIDTH> mask{};
        std::array<uint8_t, SCREEN_WIDTH> backup{};
        bool line_masked = false;
    };

    struct WindowLine {
        std::array<uint8_t, SCREEN_WIDTH> inside[2]{};
        uint8_t pen[2] = {0, 0};
        uint8_t priority[2] = {0, 0};
        bool active[2] = {false, false};
        bool additive[2] = {false, false};
    };

    struct SpriteDesc {
        int x = 0;
        int y = 0;
        int width = 0;
        int height = 0;
        int nw = 8;
        int nh = 8;
        int stepx = 0;
        int remx = 0;
        int stepy = 0;
        int remy = 0;
        int xs_log = 0;
        int mosaic_x = 1;
        int mosaic_y = 1;
        int mask = 0;
        int priority = 0;
        uint32_t bank = 0;
        uint16_t w2 = 0;
        uint16_t w3 = 0;
        bool flipx = false;
        bool flipy = false;
        bool direct = false;
        bool valid = false;
    };

    std::array<uint16_t, 256> regs_{};
    std::array<uint16_t, 256> palette_{};
    std::array<uint16_t, 0x10000> vram_{};
    std::array<uint32_t, SCREEN_WIDTH * SCREEN_HEIGHT> framebuffer_{};
    std::array<uint32_t, 256> palette_cache_{};
    bool palette_dirty_ = true;

    int32_t vpos_ = 0;
    int32_t hpos_ = 0;
    bool vblank_ = false;
    uint32_t frame_parity_ = 0;
    int32_t frame_width_ = SCREEN_WIDTH;
    int32_t frame_height_ = SCREEN_HEIGHT;
    // One staging row keeps the new frame's line zero from overwriting the
    // old one before libretro presents it. Other rows render in place.
    uint16_t next_frame_mode_ = 0;
    std::array<uint32_t, SCREEN_WIDTH> next_frame_first_line_{};

    // ROZ vertical accumulators persist per frame.
    int32_t roz_yacc_b_ = 0;
    int32_t roz_yacc_d_ = 0;
    int32_t roz_yblk_b_ = 0;
    int32_t roz_yblk_d_ = 0;
    int32_t roz_frame_x_ = 0;
    bool roz_frame_x_valid_ = false;

    // A mask-only sprite anywhere in a frame switches the next frame's blend
    // path, matching the hardware's published mask behaviour.
    bool frame_masked_ = false;
    bool masked_acc_ = false;

    LayerLine tm_line_[4];
    LayerLine roz_line_;
    SpriteLine spr_line_;
    WindowLine win_line_;

    std::array<SpriteDesc, 128> sprite_desc_{};
    int sprite_desc_count_ = 0;
    bool sprite_desc_valid_ = false;
    uint32_t sprite_table_base_ = 0;
    uint32_t sprite_table_words_ = 0;

    void rebuild_palette();
    uint32_t color_to_argb(uint16_t c) const;
    uint32_t vram_byte(uint32_t byte_addr) const;
    void vram_byte_write(uint32_t byte_addr, uint8_t value);

    void latch_frame_start();
    void set_output_mode(uint16_t mode);
    void render_line(int line, uint32_t* pixels);
    void render_tilemap(int layer, int line, LayerLine& out);
    void advance_roz_y(int line);
    void render_roz(int line, LayerLine& out);
    void render_sprites(int line);
    void build_sprite_cache();
    void invalidate_sprite_cache();
    void invalidate_sprite_cache_word(uint32_t word_index);
    void render_windows(int line);
    void mix_line(int width, uint32_t* pixels);
};

} // namespace funacan
