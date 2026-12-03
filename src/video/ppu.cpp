// funacan - Libretro core for the Funtech Super A'Can
// Copyright (C) 2026 Grgo Ružičanin and funacan contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ppu.h"

#include <algorithm>
#include <cstring>

namespace funacan {

namespace {

int ysize_tiles(int code) {
    static const int table[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 12, 16, 20, 22, 24, 26};
    return table[code & 15];
}

struct MosaicSize { int x, y; };

int signed_scroll10(uint16_t value) {
    const int low = value & 0x3FF;
    return low < 0x200 ? low : low - 0x400;
}

MosaicSize mosaic_size(int code) {
    static const MosaicSize table[8] = {
        {1, 1}, {2, 2}, {4, 2}, {4, 4}, {4, 8}, {8, 8}, {16, 8}, {16, 16}
    };
    return table[code & 7];
}

} // namespace

PPU::PPU() {
    reset();
}

void PPU::reset() {
    regs_.fill(0);
    palette_.fill(0);
    vram_.fill(0);
    framebuffer_.fill(0xFF000000u);
    palette_dirty_ = true;
    vpos_ = 0;
    hpos_ = 0;
    vblank_ = false;
    frame_parity_ = 0;
    frame_width_ = SCREEN_WIDTH;
    frame_height_ = SCREEN_HEIGHT;
    next_frame_mode_ = 0;
    next_frame_first_line_.fill(0xFF000000u);
    roz_yacc_b_ = roz_yacc_d_ = 0;
    roz_yblk_b_ = roz_yblk_d_ = 0;
    roz_frame_x_ = 0;
    roz_frame_x_valid_ = false;
    frame_masked_ = false;
    masked_acc_ = false;
    sprite_desc_valid_ = false;
    sprite_desc_count_ = 0;
    rebuild_palette();
}

uint32_t PPU::color_to_argb(uint16_t c) const {
    // Model CPU palette words as xBGR555. Bit 15 is stored but not displayed.
    // Bit replication is a digital output convention, not a DAC curve.
    const uint32_t r = c & 0x1F;
    const uint32_t g = (c >> 5) & 0x1F;
    const uint32_t b = (c >> 10) & 0x1F;
    const uint32_t r8 = (r << 3) | (r >> 2);
    const uint32_t g8 = (g << 3) | (g >> 2);
    const uint32_t b8 = (b << 3) | (b >> 2);
    return 0xFF000000u | (r8 << 16) | (g8 << 8) | b8;
}

void PPU::rebuild_palette() {
    for (int i = 0; i < 256; ++i)
        palette_cache_[i] = color_to_argb(palette_[i]);
    palette_dirty_ = false;
}

uint16_t PPU::read_reg(uint32_t index) const {
    index &= 0xFF;
    switch (index) {
    case 0x00:
        return static_cast<uint16_t>((vblank_ ? 0x8000 : 0) |
                                     ((frame_parity_ & 1) ? 0x0002 : 0));
    case 0x01:
        return static_cast<uint16_t>(vpos_ & 0x1FF);
    case 0x02:
        return static_cast<uint16_t>(hpos_ & 0x3FF);
    default:
        return regs_[index];
    }
}

void PPU::write_reg(uint32_t index, uint16_t value) {
    index &= 0xFF;
    regs_[index] = value;
    // The sprite table base, count and depth select which descriptors are
    // evaluated.  Any of them changing forces a re-read.
    if (index == 0x10 || index == 0x11 || index == 0x13)
        invalidate_sprite_cache();
}

void PPU::invalidate_sprite_cache() {
    sprite_desc_valid_ = false;
    sprite_desc_count_ = 0;
}

void PPU::invalidate_sprite_cache_word(uint32_t word_index) {
    if (!sprite_desc_valid_)
        return;
    const uint32_t rel = (word_index - sprite_table_base_) & 0xFFFF;
    if (rel < sprite_table_words_)
        sprite_desc_valid_ = false;
}

uint16_t PPU::read_palette(uint32_t index) const {
    return palette_[index & 0xFF];
}

void PPU::write_palette(uint32_t index, uint16_t value) {
    index &= 0xFF;
    if (palette_[index] != value) {
        palette_[index] = value;
        palette_dirty_ = true;
    }
}

uint32_t PPU::vram_byte(uint32_t addr) const {
    const uint16_t word = vram_[(addr >> 1) & 0xFFFF];
    return (addr & 1) ? (word & 0xFF) : (word >> 8);
}

void PPU::vram_byte_write(uint32_t addr, uint8_t value) {
    const uint32_t index = (addr >> 1) & 0xFFFF;
    uint16_t word = vram_[index];
    if (addr & 1)
        word = static_cast<uint16_t>((word & 0xFF00) | value);
    else
        word = static_cast<uint16_t>((word & 0x00FF) | (value << 8));
    vram_[index] = word;
}

uint16_t PPU::read_vram(uint32_t byte_addr) const {
    return vram_[(byte_addr >> 1) & 0xFFFF];
}

void PPU::write_vram(uint32_t byte_addr, uint16_t value) {
    const uint32_t word = (byte_addr >> 1) & 0xFFFF;
    vram_[word] = value;
    invalidate_sprite_cache_word(word);
}

uint8_t PPU::read_vram_byte(uint32_t byte_addr) const {
    return static_cast<uint8_t>(vram_byte(byte_addr));
}

void PPU::write_vram_byte(uint32_t byte_addr, uint8_t value) {
    vram_byte_write(byte_addr, value);
    invalidate_sprite_cache_word((byte_addr >> 1) & 0xFFFF);
}

void PPU::start_frame() {
    set_output_mode(regs_[0x04]);
    latch_frame_start();
    if (palette_dirty_)
        rebuild_palette();
    framebuffer_.fill(0xFF000000u);
}

void PPU::set_output_mode(uint16_t mode) {
    frame_width_ = (mode & 0x0100) ? SCREEN_WIDTH : 256;
    frame_height_ = (mode & 0x0200) ? 224 : SCREEN_HEIGHT;
}

void PPU::capture_frame_start() {
    next_frame_mode_ = regs_[0x04] & 0x0300;
    latch_frame_start();
    render_line(0, next_frame_first_line_.data());
}

void PPU::publish_frame_start() {
    // Only publish pixels/geometry here. ROZ and sprite-mask state already
    // advanced when line zero was sampled, not when the frontend called us.
    set_output_mode(next_frame_mode_);
    std::copy(next_frame_first_line_.begin(), next_frame_first_line_.end(),
              framebuffer_.begin());
}

void PPU::latch_frame_start() {
    roz_yacc_b_ = roz_yacc_d_ = 0;
    roz_yblk_b_ = roz_yblk_d_ = 0;

    const uint16_t sxh = regs_[0xC2];
    const uint16_t sxl = regs_[0xC3];
    int32_t sx = static_cast<int32_t>((static_cast<uint32_t>(sxh & 0xFF) << 16) | sxl);
    if (sx & 0x800000)
        sx |= ~0xFFFFFF;
    roz_frame_x_ = sx;
    roz_frame_x_valid_ = true;
}

void PPU::end_frame() {
    // Publish mask-sprite history for the next frame.
    frame_masked_ = masked_acc_;
    masked_acc_ = false;
    frame_parity_ ^= 1;
    vpos_ = 0;
    hpos_ = 0;
}

void PPU::render_tilemap(int layer, int line, LayerLine& out) {
    out = LayerLine{};
    const uint32_t base = 0x80u + static_cast<uint32_t>(layer) * 0x10u;
    const uint16_t flags = regs_[base + 0];
    const uint16_t tile_mode = regs_[base + 1];
    const uint16_t scr_x_reg = regs_[base + 2];
    const uint16_t scr_y_reg = regs_[base + 3];
    const uint16_t map_base = regs_[base + 4];
    const uint16_t mode = regs_[base + 5];
    const uint16_t lsx_base = regs_[base + 6];
    const uint16_t lsel_base = regs_[base + 7];

    const uint32_t map_base_words = (static_cast<uint32_t>(map_base) << 1) & 0xFFFF;
    const uint32_t lsx_base_words = (static_cast<uint32_t>(lsx_base) << 1) & 0xFFFF;
    const uint32_t lsel_base_words = (static_cast<uint32_t>(lsel_base) << 1) & 0xFFFF;

    const int priority = (flags >> 13) & 7;
    const bool wrap = (flags & 0x20) != 0;
    const bool pal_hi = (tile_mode & 0x0200) != 0;
    const bool use_lsx = (tile_mode & 0x4000) != 0;
    const bool use_sel = (tile_mode & 0x0800) != 0;
    const bool per_line = (tile_mode & 0x0100) != 0;
    const bool add = (flags & 0x40) != 0;

    int xs_log = 5, ys_log = 5;
    switch ((flags >> 8) & 0xF) {
    case 0x2: xs_log = 4; ys_log = 4; break;
    case 0x4: xs_log = 5; ys_log = 5; break;
    case 0x6: xs_log = 6; ys_log = 5; break;
    case 0xA: xs_log = 7; ys_log = 5; break;
    case 0xC: xs_log = 6; ys_log = 6; break;
    default: xs_log = 5; ys_log = 5; break;
    }

    const int x_mask = (1 << (xs_log + 3)) - 1;
    const int y_mask = (1 << (ys_log + 3)) - 1;
    const MosaicSize mosaic = mosaic_size(flags >> 2);
    const int mosaic_x = mosaic.x;
    const int mosaic_y = mosaic.y;

    int16_t scroll_x = static_cast<int16_t>(scr_x_reg & 0x7FF);
    if (scroll_x & 0x0400)
        scroll_x = static_cast<int16_t>(scroll_x | 0xF800);
    int16_t scroll_y = static_cast<int16_t>(scr_y_reg & 0x0FFF);
    if (scroll_y & 0x0800)
        scroll_y = static_cast<int16_t>(scroll_y | 0xF000);
    if (flags & 0x02)
        scroll_x ^= static_cast<int16_t>(x_mask);
    if (flags & 0x01)
        scroll_y ^= static_cast<int16_t>(y_mask);

    const int y_check = line + scroll_y;
    const bool blank = !wrap && (y_check < 0 || y_check > y_mask);

    int real_y;
    if (use_sel) {
        const int16_t ysel = static_cast<int16_t>(vram_[(lsel_base_words + line) & 0xFFFF]);
        real_y = (ysel + scroll_y) & y_mask;
    } else {
        const int mq_y = line & ~(mosaic_y - 1);
        real_y = (mq_y + scroll_y) & y_mask;
    }

    int16_t line_scroll = scroll_x;
    if (use_lsx) {
        const uint32_t addr = (lsx_base_words + (per_line ? line : 0)) & 0xFFFF;
        line_scroll = static_cast<int16_t>(line_scroll +
                                           static_cast<int16_t>(vram_[addr]));
    }

    const int gfx_mode = regs_[0xF8] & 7;
    int region;
    if (layer == 0) {
        switch (gfx_mode) {
        case 0: region = 2; break;
        case 1: region = 1; break;
        case 2: region = 0; break;
        case 3: region = 1; break;
        default: region = 0; break;
        }
    } else if (layer == 1) {
        switch (gfx_mode) {
        case 0: region = 2; break;
        case 1: region = 1; break;
        case 2: region = 1; break;
        case 3: region = 1; break;
        default: region = 2; break;
        }
    } else {
        region = 2;
    }

    const uint32_t pat_base =
        static_cast<uint32_t>((mode >> 12) & 7) << (8 + region);
    const int line_width = (regs_[0x04] & 0x0100) ? SCREEN_WIDTH : 256;
    const int tile_row = real_y >> 3;
    const int py_base = real_y & 7;

    if (blank)
        return;

    // Decode one pixel from the packed tile row.  A zero result is
    // transparent for every region.
    auto decode = [&](uint32_t tile_no, int py, int px, uint8_t pal) -> uint8_t {
        if (region == 0) {
            const uint32_t addr = tile_no * 64u + static_cast<uint32_t>(py) * 8u +
                                  static_cast<uint32_t>(px);
            return static_cast<uint8_t>(vram_byte(addr));
        }
        if (region == 1) {
            const uint32_t addr = tile_no * 32u + static_cast<uint32_t>(py) * 4u +
                                  static_cast<uint32_t>(px >> 1);
            const uint8_t b = static_cast<uint8_t>(vram_byte(addr));
            const uint8_t nib = (px & 1) ? (b & 0x0F) : (b >> 4);
            return nib ? static_cast<uint8_t>((pal << 4) | nib) : uint8_t{0};
        }
        const uint32_t addr = tile_no * 16u + static_cast<uint32_t>(py) * 2u +
                              static_cast<uint32_t>(px >> 2);
        const uint8_t b = static_cast<uint8_t>(vram_byte(addr));
        const uint8_t bits = static_cast<uint8_t>((b >> ((3 - (px & 3)) * 2)) & 3);
        return bits ? static_cast<uint8_t>((pal << 4) | bits) : uint8_t{0};
    };

    // Decode a complete eight-pixel tile row.  The tilemap path only needs
    // the row once per tile cell; reading words and extracting all eight
    // pixels is much cheaper than eight independent byte fetches.
    auto decode_row = [&](uint32_t tile_no, int py, uint8_t pal, uint8_t row_out[8]) {
        if (region == 0) {
            uint32_t index = (tile_no * 64u + static_cast<uint32_t>(py) * 8u) >> 1;
            for (int i = 0; i < 4; ++i) {
                const uint16_t w = vram_[(index + i) & 0xFFFF];
                row_out[i * 2] = static_cast<uint8_t>(w >> 8);
                row_out[i * 2 + 1] = static_cast<uint8_t>(w);
            }
        } else if (region == 1) {
            uint32_t index = (tile_no * 32u + static_cast<uint32_t>(py) * 4u) >> 1;
            for (int i = 0; i < 2; ++i) {
                const uint16_t w = vram_[(index + i) & 0xFFFF];
                const uint8_t hi = static_cast<uint8_t>(w >> 8);
                const uint8_t lo = static_cast<uint8_t>(w);
                const uint8_t a = (hi >> 4) & 0x0F;
                const uint8_t b = hi & 0x0F;
                const uint8_t c = (lo >> 4) & 0x0F;
                const uint8_t d = lo & 0x0F;
                row_out[i * 4 + 0] = a ? static_cast<uint8_t>((pal << 4) | a) : 0;
                row_out[i * 4 + 1] = b ? static_cast<uint8_t>((pal << 4) | b) : 0;
                row_out[i * 4 + 2] = c ? static_cast<uint8_t>((pal << 4) | c) : 0;
                row_out[i * 4 + 3] = d ? static_cast<uint8_t>((pal << 4) | d) : 0;
            }
        } else {
            uint32_t index = (tile_no * 16u + static_cast<uint32_t>(py) * 2u) >> 1;
            const uint16_t w = vram_[index & 0xFFFF];
            const uint8_t bytes[2] = {static_cast<uint8_t>(w >> 8),
                                      static_cast<uint8_t>(w)};
            for (int bx = 0; bx < 2; ++bx) {
                for (int i = 0; i < 4; ++i) {
                    const uint8_t bits = static_cast<uint8_t>(
                        (bytes[bx] >> ((3 - i) * 2)) & 3);
                    row_out[bx * 4 + i] = bits
                        ? static_cast<uint8_t>((pal << 4) | bits) : 0;
                }
            }
        }
    };

    auto visible_range = [&](int x0, int x1, int& v0, int& v1) {
        v0 = x0;
        v1 = x1;
        if (!wrap) {
            // The raw (non-mosaic) position decides clipping.
            const int lo = -static_cast<int>(line_scroll);
            const int hi = x_mask - static_cast<int>(line_scroll) + 1;
            if (v0 < lo)
                v0 = lo;
            if (v1 > hi)
                v1 = hi;
        }
    };

    auto store_run = [&](int v0, int v1, uint8_t pixel, int run_priority,
                         bool tie, bool run_add) {
        for (int x = v0; x < v1; ++x) {
            out.index[x] = pixel;
            out.priority[x] = static_cast<uint8_t>(run_priority);
            out.opaque[x] = 1;
            out.tie[x] = tie ? 1 : 0;
            out.add[x] = run_add ? 1 : 0;
        }
    };

    if (mosaic_x == 1) {
        // One map entry and tile row per eight-pixel source run.  The raw
        // destination position still controls clipping at the map edges.
        for (int x = 0; x < line_width;) {
            const int real_x = (x + line_scroll) & x_mask;
            const int tile_col = real_x >> 3;
            const int px_base = real_x & 7;
            const int run = std::min(line_width - x, 8 - px_base);

            const uint32_t map_index =
                (static_cast<uint32_t>(tile_row) << xs_log) |
                static_cast<uint32_t>(tile_col);
            const uint16_t entry = vram_[(map_base_words + map_index) & 0xFFFF];

            const uint32_t tile_no = (entry & 0x03FF) + pat_base;
            const bool flip_v = (entry & 0x0400) != 0;
            const bool flip_h = (entry & 0x0800) != 0;
            const uint8_t pal = static_cast<uint8_t>((entry >> 12) | (pal_hi ? 8 : 0));
            const bool tie = pal_hi && !(entry & 0x8000);
            const int py = flip_v ? (py_base ^ 7) : py_base;

            int v0, v1;
            visible_range(x, x + run, v0, v1);
            if (v0 < v1) {
                uint8_t row[8];
                decode_row(tile_no, py, pal, row);
                for (int out_x = v0; out_x < v1; ++out_x) {
                    int px = (px_base + (out_x - x)) & 7;
                    if (flip_h)
                        px ^= 7;
                    const uint8_t pixel = row[px];
                    if (pixel) {
                        out.index[out_x] = pixel;
                        out.priority[out_x] = static_cast<uint8_t>(priority);
                        out.opaque[out_x] = 1;
                        out.tie[out_x] = tie ? 1 : 0;
                        out.add[out_x] = add ? 1 : 0;
                    }
                }
            }
            x += run;
        }
    } else {
        // Mosaic holds the source position across a whole block, so decode
        // the pixel once and replicate it over the visible part of the block.
        for (int x = 0; x < line_width;) {
            const int mx = x & ~(mosaic_x - 1);
            const int block_end = std::min(line_width, mx + mosaic_x);
            const int real_x = (mx + line_scroll) & x_mask;
            const int tile_col = real_x >> 3;
            const int px_base = real_x & 7;

            const uint32_t map_index =
                (static_cast<uint32_t>(tile_row) << xs_log) |
                static_cast<uint32_t>(tile_col);
            const uint16_t entry = vram_[(map_base_words + map_index) & 0xFFFF];

            const uint32_t tile_no = (entry & 0x03FF) + pat_base;
            const bool flip_v = (entry & 0x0400) != 0;
            const bool flip_h = (entry & 0x0800) != 0;
            const uint8_t pal = static_cast<uint8_t>((entry >> 12) | (pal_hi ? 8 : 0));
            const bool tie = pal_hi && !(entry & 0x8000);
            const int py = flip_v ? (py_base ^ 7) : py_base;
            const int px = flip_h ? (px_base ^ 7) : px_base;
            const uint8_t pixel = decode(tile_no, py, px, pal);

            if (pixel) {
                int v0, v1;
                visible_range(x, block_end, v0, v1);
                if (v0 < v1)
                    store_run(v0, v1, pixel, priority, tie, add);
            }
            x = block_end;
        }
    }

}

void PPU::advance_roz_y(int line) {
    if (line <= 0)
        return;
    const MosaicSize mosaic = mosaic_size(regs_[0xC0] >> 2);
    roz_yacc_b_ += static_cast<int16_t>(regs_[0xC7]);
    roz_yacc_d_ += static_cast<int16_t>(regs_[0xC9]);
    if ((line & (mosaic.y - 1)) == 0) {
        roz_yblk_b_ = roz_yacc_b_;
        roz_yblk_d_ = roz_yacc_d_;
    }
}

void PPU::render_roz(int line, LayerLine& out) {
    out = LayerLine{};
    const uint16_t mode = regs_[0xC0];
    const uint16_t tile_mode = regs_[0xC1];
    const uint16_t scroll_xh = regs_[0xC2];
    const uint16_t scroll_xl = regs_[0xC3];
    const uint16_t scroll_yh = regs_[0xC4];
    const uint16_t scroll_yl = regs_[0xC5];
    const int16_t coef_a = static_cast<int16_t>(regs_[0xC6]);
    const int16_t coef_c = static_cast<int16_t>(regs_[0xC8]);
    const uint16_t map_base = regs_[0xCA];
    const uint16_t bank_reg = regs_[0xCB];
    const uint16_t tab0_base = regs_[0xCC];
    const uint16_t tabx_base = regs_[0xCD];
    const uint16_t taby_base = regs_[0xCF];
    const uint16_t pixel_mode = regs_[0xF8];

    int region;
    switch (mode & 3) {
    case 0: region = 4; break;   // 1bpp boot-logo tile layout
    case 1: region = 2; break;   // 2bpp
    case 2: region = 1; break;   // 4bpp
    default: region = 0; break;  // 8bpp
    }

    const bool bitmap = (region == 0) && (((pixel_mode >> 3) & 3) == 1);
    int xs_log = 5, ys_log = 5;
    switch ((mode >> 8) & 0xF) {
    case 0x0:
        // Rebel Star's ending uses a 64-entry 8bpp map. Infer the same
        // geometry at 2/4bpp; bitmap and the boot logo keep 256x256.
        if (!bitmap && region != 4)
            xs_log = ys_log = 3;
        break;
    case 0x2: xs_log = 4; ys_log = 4; break;
    case 0x4: xs_log = 5; ys_log = 5; break;
    case 0x6: xs_log = 6; ys_log = 5; break;
    case 0xA: xs_log = 7; ys_log = 5; break;
    case 0xC: xs_log = 6; ys_log = 6; break;
    default: break; // Other undocumented codes keep the 32x32 fallback.
    }
    const int x_limit = 1 << (xs_log + 3);
    const int y_limit = 1 << (ys_log + 3);

    const bool use_lines = (tile_mode & 0x4000) != 0;
    const bool use_y_lines = (tile_mode & 0x8000) != 0;
    const bool x_per_line = (tile_mode & 0x0100) || bitmap || ((mode & 3) == 0);
    const bool usable_t0 = (tile_mode & 0x0040) != 0;
    const bool wrap = (mode & 0x20) != 0;
    const int priority = (mode >> 13) & 7;
    const bool add = (mode & 0x40) != 0;
    const MosaicSize mosaic = mosaic_size(mode >> 2);

    int32_t scroll_x_reg = static_cast<int32_t>(
        (static_cast<uint32_t>(scroll_xh & 0xFF) << 16) | scroll_xl);
    if (scroll_x_reg & 0x800000)
        scroll_x_reg |= ~0xFFFFFF;
    int32_t scroll_y_reg = static_cast<int32_t>(
        (static_cast<uint32_t>(scroll_yh & 0xFF) << 16) | scroll_yl);
    if (scroll_y_reg & 0x800000)
        scroll_y_reg |= ~0xFFFFFF;

    // Keep the existing 32-bit accumulator model, including overflow from
    // full-width line-table entries, without signed overflow on the host.
    uint32_t scroll_x_line = static_cast<uint32_t>(
        (line == 0 || !use_lines || !roz_frame_x_valid_) ? scroll_x_reg : roz_frame_x_);
    uint32_t scroll_y_line = static_cast<uint32_t>(scroll_y_reg);

    int32_t line_a = coef_a;
    bool blank = false;
    if (use_lines) {
        if (usable_t0) {
            const uint32_t a = ((static_cast<uint32_t>(tab0_base) << 1) + line) & 0xFFFF;
            line_a = static_cast<int16_t>(vram_[a]);
            if (line_a == 0)
                blank = true;
        }
        const uint32_t tx = ((static_cast<uint32_t>(tabx_base) << 1) +
                             (x_per_line ? static_cast<uint32_t>(line) * 2u : 0u)) & 0xFFFF;
        if (x_per_line) {
            const uint32_t hi = vram_[tx];
            const uint32_t lo = vram_[(tx + 1) & 0xFFFF];
            scroll_x_line += (hi << 16) | lo;
        } else {
            scroll_x_line += static_cast<int32_t>(
                static_cast<int16_t>(vram_[tx])) * 256;
        }
    }
    // The Y table substitutes for the D accumulator independently of A/X.
    if (use_y_lines) {
        const uint32_t ty = ((static_cast<uint32_t>(taby_base) << 1) +
                             static_cast<uint32_t>(line) * 2u) & 0xFFFF;
        const uint32_t hi = vram_[ty];
        const uint32_t lo = vram_[(ty + 1) & 0xFFFF];
        scroll_y_line += (hi << 16) | lo;
    }

    uint32_t tile_bank;
    if (region == 0)
        tile_bank = ((bank_reg >> 12) & 0xF) << 8;
    else if (region == 1)
        tile_bank = ((bank_reg >> 12) & 0xF) << 9;
    else
        tile_bank = ((bank_reg >> 12) & 0x7) << 10;

    const uint32_t map_base_words = (static_cast<uint32_t>(map_base) << 1) & 0xFFFF;
    const int line_width = (regs_[0x04] & 0x0100) ? SCREEN_WIDTH : 256;

    // The affine coordinates advance by one coefficient per dot.  Sampling
    // them at mosaic block origins is equivalent to multiplying the block
    // origin by the coefficient, without a 64-bit multiply per pixel.
    // Interpret each sample as an unsigned residue. Negative coordinates
    // are above either map bound when clipping, and masking to a power of
    // two gives the same wrapped address with or without sign extension.
    uint32_t cx = scroll_x_line + roz_yblk_b_;
    uint32_t cy = use_y_lines ? scroll_y_line : (scroll_y_line + roz_yblk_d_);
    uint32_t src_x = 0;
    uint32_t src_y = 0;
    uint32_t last_map_index = 0xFFFFFFFFu;
    uint16_t map_entry = 0;
    uint32_t map_tile_no = 0;
    uint8_t map_pal = 0;
    bool map_flip_x = false;
    bool map_flip_y = false;
    bool map_tie = false;
    uint32_t last_data_addr = 0xFFFFFFFFu;
    uint8_t last_data_byte = 0;

    for (int x = 0; x < line_width; ++x) {
        if (blank)
            break;
        if ((x & (mosaic.x - 1)) == 0) {
            src_x = cx >> 8;
            src_y = cy >> 8;
        }
        cx += line_a;
        cy += coef_c;

        if (!wrap && (src_x >= static_cast<uint32_t>(x_limit) ||
                      src_y >= static_cast<uint32_t>(y_limit)))
            continue;

        const int mx = src_x & (x_limit - 1);
        const int my = src_y & (y_limit - 1);

        uint8_t pixel = 0;
        bool opaque = false;
        bool tie = false;

        if (bitmap) {
            const uint32_t addr = (static_cast<uint32_t>(bank_reg) << 2) +
                                  (static_cast<uint32_t>(my) << (xs_log + 3)) + mx;
            const uint8_t b = static_cast<uint8_t>(vram_byte(addr));
            if (b) {
                pixel = b;
                opaque = true;
            }
        } else if (region == 4) {
            const int mx3 = mx >> 3;
            const int my3 = my;
            const uint32_t lcount = (static_cast<uint32_t>((my3 >> 8) & 7) << 13) |
                                    (static_cast<uint32_t>((my3 >> 3) & 0x1F) << 5) |
                                    static_cast<uint32_t>(mx3);
            uint32_t logo_tile = 0x880u + ((lcount & 7) << 1);
            if (lcount & 0x20)
                logo_tile ^= 1;
            logo_tile |= ((lcount >> 6) & 3) << 4;
            const uint32_t raw = (logo_tile << 3) + (my3 & 7);
            const uint32_t addr = (raw & ~0x7Fu) | ((raw & 0x0Fu) << 3) | ((raw >> 4) & 7);
            if (addr != last_data_addr) {
                last_data_addr = addr;
                last_data_byte = static_cast<uint8_t>(vram_byte(addr));
            }
            const uint8_t b = last_data_byte;
            if (b & (1u << (7 - (mx & 7)))) {
                pixel = 1;
                opaque = true;
            }
        } else {
            const uint32_t map_index = (static_cast<uint32_t>(my >> 3) << xs_log) |
                                       static_cast<uint32_t>(mx >> 3);
            if (map_index != last_map_index) {
                last_map_index = map_index;
                map_entry = vram_[(map_base_words + map_index) & 0xFFFF];
                map_tile_no = (map_entry & 0x03FF) + tile_bank;
                map_flip_x = (map_entry & 0x0800) != 0;
                map_flip_y = (map_entry & 0x0400) != 0;
                map_pal = static_cast<uint8_t>((map_entry >> 12) |
                                               ((tile_mode & 0x0200) ? 8 : 0));
                map_tie = (tile_mode & 0x0200) && !(map_entry & 0x8000);
            }
            const int tile_px = (mx & 7) ^ (map_flip_x ? 7 : 0);
            const int tile_py = (my & 7) ^ (map_flip_y ? 7 : 0);
            tie = map_tie;

            if (region == 0) {
                const uint32_t addr = map_tile_no * 64u + tile_py * 8u + tile_px;
                const uint8_t b = static_cast<uint8_t>(vram_byte(addr));
                if (b) {
                    pixel = b;
                    opaque = true;
                }
            } else if (region == 1) {
                const uint32_t addr = map_tile_no * 32u + tile_py * 4u + (tile_px >> 1);
                if (addr != last_data_addr) {
                    last_data_addr = addr;
                    last_data_byte = static_cast<uint8_t>(vram_byte(addr));
                }
                const uint8_t nib = (tile_px & 1) ? (last_data_byte & 0x0F)
                                                  : (last_data_byte >> 4);
                if (nib) {
                    pixel = static_cast<uint8_t>((map_pal << 4) | nib);
                    opaque = true;
                }
            } else {
                const uint32_t addr = map_tile_no * 16u + tile_py * 2u + (tile_px >> 2);
                if (addr != last_data_addr) {
                    last_data_addr = addr;
                    last_data_byte = static_cast<uint8_t>(vram_byte(addr));
                }
                const uint8_t bits = (last_data_byte >> ((3 - (tile_px & 3)) * 2)) & 3;
                if (bits) {
                    pixel = static_cast<uint8_t>((map_pal << 4) | bits);
                    opaque = true;
                }
            }
        }

        if (opaque) {
            out.index[x] = pixel;
            out.priority[x] = static_cast<uint8_t>(priority);
            out.opaque[x] = 1;
            out.tie[x] = tie ? 1 : 0;
            out.add[x] = add ? 1 : 0;
        }
    }
}

void PPU::build_sprite_cache() {
    sprite_desc_valid_ = true;
    sprite_table_base_ = (static_cast<uint32_t>(regs_[0x10]) << 1) & 0xFFFF;
    int count = (regs_[0x11] & 0x7FFF) + 1;
    if (count > 128)
        count = 128;
    sprite_desc_count_ = count;
    sprite_table_words_ = static_cast<uint32_t>(count) * 4u;

    for (int i = 0; i < count; ++i) {
        SpriteDesc& d = sprite_desc_[i];
        d = SpriteDesc{};
        const uint32_t a = (sprite_table_base_ + static_cast<uint32_t>(i) * 4u) & 0xFFFF;
        const uint16_t w0 = vram_[a];
        const uint16_t w3 = vram_[(a + 3) & 0xFFFF];
        if (w3 == 0)
            continue;

        int y = w0 & 0x01FF;
        if (y >= 0x180)
            y -= 0x200;

        const int ytiles = ysize_tiles((w0 >> 9) & 0xF);
        const int vscale = (w0 >> 13) & 7;

        const uint16_t w1 = vram_[(a + 1) & 0xFFFF];
        const int xtiles = 1 << (w1 & 7);
        const bool direct = (w3 & 0x8000) || (xtiles == 1 && ytiles == 1);
        const int nw = direct ? 8 : xtiles * 8;
        const int nh = direct ? 8 : ytiles * 8;
        const uint16_t w2 = vram_[(a + 2) & 0xFFFF];

        int height;
        if (vscale == 0)
            height = std::min(nh * 3, 256);
        else
            height = (vscale + 2 * nh - 1) / vscale;
        height = std::clamp(height, 1, 256);

        const int hscale = (w2 >> 11) & 0x1F;
        int width = (6 * nw + hscale) / (hscale + 1);
        width = std::clamp(width, 1, 256);

        const MosaicSize mosaic = mosaic_size(w1 >> 3);

        d.x = w2 & 0x01FF;
        d.y = y;
        d.width = width;
        d.height = height;
        d.nw = nw;
        d.nh = nh;
        d.stepx = std::min(nw / width, 15);
        d.remx = nw % width;
        d.stepy = std::min(nh / height, 15);
        d.remy = nh % height;
        d.xs_log = direct ? 0 : (w1 & 7);
        d.mosaic_x = mosaic.x;
        d.mosaic_y = mosaic.y;
        d.mask = (w1 >> 8) & 3;
        d.priority = (w2 >> 9) & 3;
        d.bank = (w1 >> 12) & 0xF;
        d.w2 = w2;
        d.w3 = w3;
        d.flipx = (w1 & 0x0800) != 0;
        d.flipy = (w1 & 0x0400) != 0;
        d.direct = direct;
        d.valid = true;
    }
}

void PPU::render_sprites(int line) {
    if (!(regs_[0x04] & 0x08))
        return;
    spr_line_ = SpriteLine{};
    spr_line_.line_masked = frame_masked_;
    if (!sprite_desc_valid_)
        build_sprite_cache();

    const uint16_t flag_reg = regs_[0x13];
    const bool region4 = (flag_reg & 1) == 0;   // flag bit 0: 1 = 8bpp, 0 = 4bpp
    const int line_width = (regs_[0x04] & 0x0100) ? SCREEN_WIDTH : 256;

    for (int i = 0; i < sprite_desc_count_; ++i) {
        const SpriteDesc& d = sprite_desc_[i];
        if (!d.valid)
            continue;
        if (line < d.y || line >= d.y + d.height)
            continue;

        int row = line - d.y;
        const int block_row = row & ~(d.mosaic_y - 1);
        int src_y_raw = block_row * d.stepy;
        src_y_raw += (block_row * d.remy) / d.height;
        src_y_raw = std::clamp(src_y_raw, 0, d.nh - 1);
        const int use_y = d.flipy ? (d.nh - 1 - src_y_raw) : src_y_raw;

        // Bresenham source stepping.  This is the same sequence as
        // floor(dx * nw / width), without a division for every pixel.
        int sx_acc = 0;
        int sx_rem = 0;
        int sx_blk = 0;
        for (int dx = 0; dx < d.width; ++dx) {
            if ((dx & (d.mosaic_x - 1)) == 0)
                sx_blk = sx_acc;
            const int src_x = d.flipx ? (d.nw - 1 - sx_blk) : sx_blk;
            // Wrap in the 9-bit sprite coordinate space before clipping to
            // the display aperture. Keep source stepping relative to d.x.
            const int screen_x = (d.x + dx) & 0x01FF;
            if (screen_x < line_width) {
                uint16_t entry;
                if (d.direct) {
                    entry = d.w3;
                } else {
                    const uint32_t map_addr =
                        (static_cast<uint32_t>(d.w3 & 0x7FFF) << 1) +
                        (static_cast<uint32_t>(use_y >> 3) << d.xs_log) +
                        static_cast<uint32_t>(src_x >> 3);
                    entry = vram_[map_addr & 0xFFFF];
                }
                if (entry != 0 || (!region4 && d.bank != 0)) {
                    const uint32_t tile_no =
                        (entry & 0x03FF) + (d.bank << (region4 ? 9 : 8));
                    const int tile_px = (src_x & 7) ^ ((entry & 0x0800) ? 7 : 0);
                    const int tile_py = (use_y & 7) ^ ((entry & 0x0400) ? 7 : 0);

                    uint8_t pixel;
                    bool opaque;
                    if (region4) {
                        const uint32_t addr = tile_no * 32u + tile_py * 4u +
                                              (tile_px >> 1);
                        const uint8_t b = static_cast<uint8_t>(vram_byte(addr));
                        const uint8_t nib = (tile_px & 1) ? (b & 0x0F) : (b >> 4);
                        pixel = static_cast<uint8_t>(((entry >> 12) << 4) | nib);
                        opaque = nib != 0;
                    } else {
                        const uint32_t addr = tile_no * 64u + tile_py * 8u + tile_px;
                        pixel = static_cast<uint8_t>(vram_byte(addr));
                        opaque = pixel != 0;
                    }
                    if (opaque) {
                        if (d.mask >= 2) {
                            spr_line_.mask[screen_x] = 1;
                            masked_acc_ = true;
                            if (d.mask == 3)
                                spr_line_.priority[screen_x] =
                                    static_cast<uint8_t>(d.priority);
                        } else {
                            const bool can_write =
                                spr_line_.index[screen_x] == 0 ||
                                d.priority <= spr_line_.priority[screen_x];
                            if (can_write) {
                                if (d.mask == 1)
                                    spr_line_.backup[screen_x] =
                                        spr_line_.index[screen_x];
                                spr_line_.index[screen_x] = pixel;
                                spr_line_.priority[screen_x] =
                                    static_cast<uint8_t>(d.priority);
                                spr_line_.blend[screen_x] = (d.mask == 1) ? 1 : 0;
                            }
                        }
                    }
                }
            }
            sx_rem += d.remx;
            if (sx_rem >= d.width) {
                sx_rem -= d.width;
                ++sx_acc;
            }
            sx_acc += d.stepx;
        }
    }
}

void PPU::render_windows(int line) {
    const uint16_t video_flags = regs_[0x04];
    const uint16_t ctrl[2] = {regs_[0xE8], regs_[0xEC]};
    const uint16_t base[2] = {regs_[0xE9], regs_[0xED]};
    const uint16_t scrx[2] = {regs_[0xEA], regs_[0xEE]};

    for (int w = 0; w < 2; ++w) {
        const bool enabled = (w == 0) ? ((video_flags & 0x02) != 0)
                                      : ((video_flags & 0x01) != 0 && ctrl[w] != 0);
        win_line_.active[w] = enabled;
        if (!enabled)
            continue;

        const int sx = signed_scroll10(scrx[w]);
        int pair = base[w] & 0x7FFF;
        if (ctrl[w] & 0x0100) {
            // Window 1's Y changes the table row, not the output line.
            const int sy = w == 0 ? signed_scroll10(regs_[0xEB]) : 0;
            pair += line + sy;
        }
        const uint32_t addr = (static_cast<uint32_t>(pair) * 2u) & 0xFFFF;
        const int wmin = static_cast<int16_t>(vram_[addr]) + sx;
        const int wmax = static_cast<int16_t>(vram_[(addr + 1) & 0xFFFF]) + sx;
        const bool invert = (ctrl[w] & 0x0800) != 0;

        win_line_.pen[w] = static_cast<uint8_t>(ctrl[w] & 0xFF);
        win_line_.priority[w] = static_cast<uint8_t>((ctrl[w] >> 13) & 3);
        win_line_.additive[w] = (ctrl[w] & 0x0400) != 0;
        const int line_width = (video_flags & 0x0100) ? SCREEN_WIDTH : 256;
        for (int px = 0; px < line_width; ++px)
            win_line_.inside[w][px] = ((px >= wmin) && (px < wmax)) != invert;
    }
}

void PPU::mix_line(int width, uint32_t* pixels) {
    const uint16_t video_flags = regs_[0x04];
    const bool spr_enabled = (video_flags & 0x08) != 0;
    const unsigned layers = video_flags & 0xF4; // BG0..3 and ROZ
    // At most one background and no windows: no candidate blocking.
    // A lone additive layer only needs the general path when sprites are on.
    if ((layers & (layers - 1)) == 0 && !win_line_.active[0] && !win_line_.active[1]) {
        static constexpr LayerLine backdrop{};
        const LayerLine* layer = &backdrop;
        uint16_t layer_flags = 0xE000;
        if (layers == 4) {
            layer = &roz_line_;
            layer_flags = regs_[0xC0];
        } else if (layers != 0) {
            int i = 0;
            while (layers != (0x80u >> i))
                ++i;
            layer = &tm_line_[i];
            layer_flags = regs_[0x80 + i * 0x10];
        }
        if (!spr_enabled) {
            if (layers == 0)
                std::fill_n(pixels, width, palette_cache_[0]);
            else
                for (int x = 0; x < width; ++x)
                    pixels[x] = palette_cache_[layer->opaque[x] ? layer->index[x] : 0];
        } else if (!(layer_flags & 0x40)) {
            // Without an additive background, a sprite cannot be
            // injected into the background sum.
            const int priority = layer_flags >> 13;
            const bool line_masked = spr_line_.line_masked;
            for (int x = 0; x < width; ++x) {
                const bool opaque = layer->opaque[x] != 0;
                uint8_t pen = opaque ? layer->index[x] : 0;
                const uint8_t sprite = spr_line_.index[x];
                if (sprite != 0 &&
                    (!opaque || spr_line_.priority[x] < priority ||
                     (spr_line_.priority[x] == priority && !layer->tie[x]))) {
                    if (!spr_line_.blend[x] || (line_masked && spr_line_.mask[x])) {
                        pen = sprite;
                    } else if (!line_masked) {
                        const uint8_t under =
                            spr_line_.backup[x] ? spr_line_.backup[x] : pen;
                        pen = static_cast<uint8_t>((sprite & 0xF0) + ((sprite + under) & 0x0F));
                    }
                }
                pixels[x] = palette_cache_[pen];
            }
        }
        if (!spr_enabled || !(layer_flags & 0x40)) {
            std::fill(pixels + width, pixels + SCREEN_WIDTH, 0xFF000000u);
            return;
        }
    }

    const bool enabled[4] = {
        (video_flags & 0x80) != 0, (video_flags & 0x40) != 0,
        (video_flags & 0x20) != 0, (video_flags & 0x10) != 0
    };
    const bool roz_enabled = (video_flags & 0x04) != 0;

    // Candidate order is BG0..BG3, ROZ, window 0, window 1.  Lower
    // priorities are nearer; a later index wins an equal-priority tie.  The
    // compositor is evaluated per pixel, but its static properties (priority,
    // additive flag, source pointer) are fixed for the line.
    static constexpr int kCandidates = 7;
    const LayerLine* const lines[kCandidates] = {
        &tm_line_[0], &tm_line_[1], &tm_line_[2], &tm_line_[3], &roz_line_,
        nullptr, nullptr
    };
    const bool active[kCandidates] = {
        enabled[0], enabled[1], enabled[2], enabled[3], roz_enabled,
        win_line_.active[0], win_line_.active[1]
    };
    int priority[kCandidates]{};
    bool additive[kCandidates]{};
    for (int i = 0; i < 4; ++i) {
        const uint16_t flags = regs_[0x80 + i * 0x10];
        priority[i] = (flags >> 13) & 7;
        additive[i] = (flags & 0x40) != 0;
    }
    priority[4] = (regs_[0xC0] >> 13) & 7;
    additive[4] = (regs_[0xC0] & 0x40) != 0;
    priority[5] = win_line_.priority[0];
    priority[6] = win_line_.priority[1];
    additive[5] = win_line_.additive[0];
    additive[6] = win_line_.additive[1];

    // Nearest-to-farthest order.  Inactive candidates stay in the arrays so
    // the bit indices remain the documented layer numbers.
    int order[kCandidates];
    int orderpos[kCandidates];
    int norder = 0;
    for (int i = 0; i < kCandidates; ++i) {
        if (!active[i])
            continue;
        int at = norder;
        while (at > 0) {
            const int prev = order[at - 1];
            if (priority[prev] < priority[i] ||
                (priority[prev] == priority[i] && prev > i))
                break;
            order[at] = order[at - 1];
            --at;
        }
        order[at] = i;
        ++norder;
    }
    for (int k = 0; k < norder; ++k)
        orderpos[order[k]] = k;

    // A tilemap is suppressed by an earlier tilemap of the same priority when
    // the earlier layer raises T, or when the later layer does not.  Window 1
    // is suppressed by window 0 at the same priority, with no T term.
    uint8_t same_priority[kCandidates]{};
    bool unconditional[kCandidates]{};
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < i; ++j) {
            if (priority[j] == priority[i])
                same_priority[i] |= static_cast<uint8_t>(1u << j);
        }
    }
    if (win_line_.active[0] && win_line_.active[1] &&
        priority[5] == priority[6]) {
        same_priority[6] = static_cast<uint8_t>(1u << 5);
        unconditional[6] = true;
    }

    std::array<uint8_t, SCREEN_WIDTH> valid{};
    std::array<uint8_t, SCREEN_WIDTH> tie_bits{};
    std::array<uint8_t, SCREEN_WIDTH> eligible{};
    std::array<uint8_t, SCREEN_WIDTH> bg_priority{};
    std::array<uint8_t, SCREEN_WIDTH> bg_tie{};

    for (int i = 0; i < kCandidates; ++i) {
        if (!active[i])
            continue;
        const uint8_t bit = static_cast<uint8_t>(1u << i);
        if (i < 5) {
            const LayerLine& l = *lines[i];
            for (int x = 0; x < width; ++x) {
                if (!l.opaque[x])
                    continue;
                valid[x] = static_cast<uint8_t>(valid[x] | bit);
                if (l.tie[x])
                    tie_bits[x] = static_cast<uint8_t>(tie_bits[x] | bit);
            }
        } else {
            const int w = i - 5;
            for (int x = 0; x < width; ++x) {
                if (!win_line_.inside[w][x])
                    continue;
                valid[x] = static_cast<uint8_t>(valid[x] | bit);
                tie_bits[x] = static_cast<uint8_t>(tie_bits[x] | bit);
            }
        }
    }

    auto color_at = [&](int id, int x) -> uint8_t {
        if (id < 5)
            return lines[id]->index[x];
        return win_line_.pen[id - 5];
    };

    bool any_blocking = false;
    for (int i = 0; i < kCandidates; ++i)
        if (same_priority[i] != 0)
            any_blocking = true;

    // Per-tile T bits are the only reason blocking depends on the pixel.
    // When no active tilemap or ROZ selects the high palette page, the
    // eligibility mask can be reduced directly from the valid bits.
    bool tie_capable = false;
    for (int i = 0; i < 4; ++i)
        if (active[i] && (regs_[0x81 + i * 0x10] & 0x0200))
            tie_capable = true;
    if (active[4] && (regs_[0xC1] & 0x0200))
        tie_capable = true;

    // Background pass.  It covers every pixel; sprites are overlaid below.
    // Eligibility and the front-to-back sum are resolved in one pass.
    if (!tie_capable) {
        for (int x = 0; x < width; ++x) {
            const uint8_t v = valid[x];
            if (v == 0) {
                eligible[x] = 0;
                bg_priority[x] = 15;
                bg_tie[x] = 0;
                pixels[x] = palette_cache_[0];
                continue;
            }
            uint8_t elig = v;
            for (int i = 0; i < 4; ++i)
                if (v & same_priority[i])
                    elig &= static_cast<uint8_t>(~(1u << i));
            if (v & same_priority[6])
                elig &= static_cast<uint8_t>(~(1u << 6));
            const uint8_t t = tie_bits[x];
            uint8_t sum = 0;
            int top = -1;
            for (int k = 0; k < norder; ++k) {
                const int i = order[k];
                const uint8_t bit = static_cast<uint8_t>(1u << i);
                if (!(elig & bit))
                    continue;
                if (top < 0)
                    top = i;
                sum = static_cast<uint8_t>(sum + color_at(i, x));
                if (!additive[i])
                    break;
            }
            eligible[x] = elig;
            bg_priority[x] = (top >= 0) ? static_cast<uint8_t>(priority[top]) : 15;
            bg_tie[x] = (top >= 0 && (t & (1u << top))) ? 1 : 0;
            pixels[x] =
                palette_cache_[sum];
        }
    } else if (!any_blocking) {
        for (int x = 0; x < width; ++x) {
            const uint8_t v = valid[x];
            if (v == 0) {
                eligible[x] = 0;
                bg_priority[x] = 15;
                bg_tie[x] = 0;
                pixels[x] =
                    palette_cache_[0];
                continue;
            }
            const uint8_t t = tie_bits[x];
            uint8_t sum = 0;
            int top = -1;
            for (int k = 0; k < norder; ++k) {
                const int i = order[k];
                const uint8_t bit = static_cast<uint8_t>(1u << i);
                if (!(v & bit))
                    continue;
                if (top < 0)
                    top = i;
                sum = static_cast<uint8_t>(sum + color_at(i, x));
                if (!additive[i])
                    break;
            }
            eligible[x] = v;
            bg_priority[x] = (top >= 0) ? static_cast<uint8_t>(priority[top]) : 15;
            bg_tie[x] = (top >= 0 && (t & (1u << top))) ? 1 : 0;
            pixels[x] =
                palette_cache_[sum];
        }
    } else {
        for (int x = 0; x < width; ++x) {
            const uint8_t v = valid[x];
            if (v == 0) {
                eligible[x] = 0;
                bg_priority[x] = 15;
                bg_tie[x] = 0;
                pixels[x] =
                    palette_cache_[0];
                continue;
            }
            const uint8_t t = tie_bits[x];
            uint8_t elig = 0;
            uint8_t sum = 0;
            int top = -1;
            bool closed = false;
            for (int k = 0; k < norder; ++k) {
                const int i = order[k];
                const uint8_t bit = static_cast<uint8_t>(1u << i);
                if (!(v & bit))
                    continue;
                const uint8_t blockers = static_cast<uint8_t>(same_priority[i] & v);
                if (blockers) {
                    if (unconditional[i])
                        continue;
                    if ((blockers & t) || (!(t & bit) && (blockers & ~t)))
                        continue;
                }
                elig = static_cast<uint8_t>(elig | bit);
                if (closed)
                    continue;
                if (top < 0)
                    top = i;
                sum = static_cast<uint8_t>(sum + color_at(i, x));
                if (!additive[i])
                    closed = true;
            }
            eligible[x] = elig;
            bg_priority[x] = (top >= 0) ? static_cast<uint8_t>(priority[top]) : 15;
            bg_tie[x] = (top >= 0 && (t & (1u << top))) ? 1 : 0;
            pixels[x] =
                palette_cache_[sum];
        }
    }

    // Every row overwrites the inactive columns too, even when there is no
    // sprite pass. The framebuffer is no longer cleared at frame start.
    std::fill(pixels + width, pixels + SCREEN_WIDTH, 0xFF000000u);

    // Sprite overlay.  Non-covered pixels keep the background result.
    if (!spr_enabled)
        return;
    const bool line_masked = spr_line_.line_masked;
    for (int x = 0; x < width; ++x) {
        const uint8_t sprite = spr_line_.index[x];
        if (sprite == 0)
            continue;

        const uint8_t elig = eligible[x];
        const uint8_t t = tie_bits[x];
        const int sprite_priority = spr_line_.priority[x];

        int ahead_far = -1;
        int behind_far = -1;
        int nearest_nonadd = -1;
        for (int k = 0; k < norder; ++k) {
            const int i = order[k];
            const uint8_t bit = static_cast<uint8_t>(1u << i);
            if (!(elig & bit))
                continue;
            // A window covers an equal-priority sprite. In mix mode it
            // still sits in front, but adds its pen to the sprite below it.
            if (priority[i] < sprite_priority ||
                (i >= 5 && additive[i] && priority[i] == sprite_priority))
                ahead_far = i;
            else
                behind_far = i;
            if (nearest_nonadd < 0 && !additive[i])
                nearest_nonadd = i;
        }

        const bool sprite_covered =
            behind_far >= 0 && priority[behind_far] == sprite_priority &&
            (t & (1u << behind_far));
        const bool sprite_base = !sprite_covered;
        const bool inject =
            sprite_base && ahead_far >= 0 && additive[ahead_far] &&
            (nearest_nonadd < 0 ||
             orderpos[ahead_far] < orderpos[nearest_nonadd]);
        const int barrier = inject ? ahead_far : nearest_nonadd;

        const int top_priority = bg_priority[x];
        const bool top_tie = bg_tie[x] != 0;
        const bool sprite_hit =
            sprite_priority < top_priority ||
            (sprite_priority == top_priority && !top_tie);

        // A full replacement does not need the background sum.  Blends and
        // sprites injected among additive layers do.
        if (sprite_hit && !spr_line_.blend[x]) {
            pixels[x] =
                palette_cache_[sprite];
            continue;
        }

        uint8_t sum = 0;
        for (int k = 0; k < norder; ++k) {
            const int i = order[k];
            const uint8_t bit = static_cast<uint8_t>(1u << i);
            if (!(elig & bit))
                continue;
            sum = static_cast<uint8_t>(sum + color_at(i, x));
            if (i == barrier)
                break;
        }
        if (inject)
            sum = static_cast<uint8_t>(sum + sprite);

        uint8_t result = sum;
        if (sprite_hit) {
            if (!spr_line_.blend[x]) {
                result = sprite;
            } else if (line_masked) {
                result = spr_line_.mask[x] ? sprite : sum;
            } else {
                const uint8_t under =
                    spr_line_.backup[x] ? spr_line_.backup[x] : sum;
                result = static_cast<uint8_t>((sprite & 0xF0) +
                                              ((sprite + under) & 0x0F));
            }
        }
        pixels[x] = palette_cache_[result];
    }
}

void PPU::render_line(int line) {
    if (line < 0 || line >= SCREEN_HEIGHT)
        return;
    render_line(line, framebuffer_.data() + static_cast<size_t>(line) * SCREEN_WIDTH);
}

void PPU::render_line(int line, uint32_t* pixels) {
    if (palette_dirty_)
        rebuild_palette();

    const uint16_t video_flags = regs_[0x04];
    // The compositor only reads enabled scratch rows. Each producer
    // initializes its active row before the compositor can use it again.
    for (int layer = 0; layer < 4; ++layer) {
        if (video_flags & (0x80u >> layer))
            render_tilemap(layer, line, tm_line_[layer]);
    }
    advance_roz_y(line);
    if (video_flags & 0x04)
        render_roz(line, roz_line_);
    if (video_flags & 0x03)
        render_windows(line);
    else
        win_line_.active[0] = win_line_.active[1] = false;
    render_sprites(line);
    mix_line((video_flags & 0x0100) ? SCREEN_WIDTH : 256, pixels);
}

} // namespace funacan
