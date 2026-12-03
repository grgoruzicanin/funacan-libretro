// funacan - Libretro core for the Funtech Super A'Can
// Copyright (C) 2026 Grgo Ružičanin and funacan contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Portions of the bus scaffolding were adapted from the Super A'Can Emulator
// (Copyright (c) 2026 ACR-GD, MIT). See NOTICE.md for the full notice.
// Funacan adaptation as of 2026-11-30.
//
// The 68000 bus, UM6619 host registers, free-running counter, both DMA
// engines, the UM6650 lockout chip, battery SRAM and the cartridge windows.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "joypad.h"
#include "state_io.h"
#include "timing.h"
#include "sound/apu.h"
#include "video/ppu.h"

namespace funacan {

enum class CartDataPolicy { Verify, AllowUnverifiedCombined };

class Bus {
public:
    // 68000 clocks in one scanline: 3420 master clocks / 5.
    static constexpr int CPU_CYCLES_PER_LINE = timing::MAIN_PER_LINE;

    Bus();

    bool set_cartridge(std::vector<uint8_t> image, std::string* error,
                       const std::string& path = {},
                       CartDataPolicy policy = CartDataPolicy::Verify,
                       std::string* warning = nullptr);
    void set_bios(const std::vector<uint8_t>& boot68k,
                  const std::vector<uint8_t>& sound1,
                  const std::vector<uint8_t>& sound2,
                  const std::vector<uint8_t>& key6650);
    bool has_bios() const { return !boot68k_.empty(); }
    bool cart_word_swapped() const { return cart_word_swapped_; }
    uint64_t cart_fingerprint() const { return cart_fingerprint_; }
    bool matches_cart_fingerprint(uint64_t fingerprint) const {
        return fingerprint == cart_fingerprint_ ||
               (legacy_cart_fingerprint_ && fingerprint == legacy_cart_fingerprint_);
    }

    void reset();
    // The 16-bit free-running counter read at $E90018 is derived from the
    // machine time base, so it must be kept in step with the serialized
    // frame count and scanline phase.
    void set_machine_frame(uint64_t frame) { machine_frame_ = frame; }

    uint8_t read8(uint32_t addr);
    uint16_t read16(uint32_t addr);
    uint32_t read32(uint32_t addr);
    void write8(uint32_t addr, uint8_t value);
    void write16(uint32_t addr, uint16_t value);
    void write32(uint32_t addr, uint32_t value);

    PPU& ppu() { return ppu_; }
    const PPU& ppu() const { return ppu_; }
    APU& apu() { return apu_; }
    const APU& apu() const { return apu_; }
    Joypad& joypad() { return joypad_; }
    const Joypad& joypad() const { return joypad_; }

    std::array<uint8_t, 0x8000>& sram() { return sram_; }
    const std::array<uint8_t, 0x8000>& sram() const { return sram_; }
    size_t save_ram_size() const { return expose_save_ram_ ? sram_.size() : 0; }

    void begin_line(int line);
    // Advance the machine by CPU clocks.  This is the single time base for
    // the beam, the free-running counter, the sound CPU and any bus master
    // transfer in progress.  A scanline boundary is a real machine event:
    // the beam, the line latches and the frame counter tick when the phase
    // crosses it, even if the 68000 instruction or DMA unit continues.
    void advance_cpu_cycles(int cycles);
    int line_cpu_cycles() const { return line_cpu_cycles_; }
    int current_line() const { return line_; }
    // CPU clocks until the next interrupt source that could wake a stopped
    // 68000.  Used instead of polling every clock while STOP is active.
    int cycles_to_next_wake_event() const;
    bool dma_active() const { return xfer_.active; }
    bool dma_busy() const { return xfer_.active || dma_start_pending_; }
    // The Machine brackets m68k_execute() so a transfer programmed by an
    // instruction starts after that instruction's remaining bus cycles.
    void set_cpu_executing(bool value) { cpu_executing_ = value; }
    void set_rendering(bool value) { rendering_ = value; }
    void begin_deferred_dma();
    // CPU clocks until the next observable bus-master transfer phase.
    int dma_cycles_to_next_event() const { return xfer_.timer; }
    void service_apu();
    void frc_vblank_tick();

    void ack_irq(int level);
    void update_irq();
    unsigned irq_level() const { return static_cast<unsigned>(current_irq_level_); }

    uint8_t irq_mask() const { return irq_mask_; }
    // True when the current IPL level changed since the last instruction
    // boundary.  Used to avoid a Musashi interrupt check on every hook.
    bool take_irq_change() {
        const bool v = irq_changed_;
        irq_changed_ = false;
        return v;
    }

    template <class IO>
    void serialize(IO& io) {
        io.array(wram_);
        io.array(sram_);
        io.pod(overlay_);
        io.pod(irq_mask_);
        io.pod(vblank_latch_); io.pod(line_latch_);
        io.pod(raster_latch_); io.pod(frc_latch_); io.pod(mailbox_latch_);
        io.pod(current_irq_level_); io.pod(irq_changed_);
        io.pod(frc_ctrl_); io.pod(frc_reload_); io.pod(frc_value_);
        io.pod(frc_sub_);
        io.pod(egg_);
        io.pod(lock_addr_); io.array(lock_ram_);
        for (auto& d : dma_) {
            io.pod(d.src); io.pod(d.dst); io.pod(d.count); io.pod(d.ctrl);
        }
        io.pod(line_);
        io.pod(line_cpu_cycles_);
        io.pod(dma_start_pending_);
        serialize_dma(io);
        if (!io.loading)
            update_hpos();
        ppu_.serialize(io);
        apu_.serialize(io);
        joypad_.serialize(io);
        if (io.loading && io.ok)
            io.require(valid_state());
    }

private:
    struct DmaChannel {
        uint32_t src = 0;
        uint32_t dst = 0;
        uint16_t count = 0;
        uint16_t ctrl = 0;
    };

    std::vector<uint8_t> u5_;       // first 2 MiB window
    std::vector<uint8_t> u6_;       // optional second mask ROM
    uint32_t u6_mask_ = 0;
    uint32_t high_u6_offset_ = 0;
    bool cart_present_ = false;
    bool expose_save_ram_ = false; // Frontend policy, not a bus decode.
    bool high_socket_empty_ = false;
    bool cart_word_swapped_ = false;
    uint64_t cart_fingerprint_ = 0;
    uint64_t legacy_cart_fingerprint_ = 0;

    std::vector<uint8_t> boot68k_;  // native 68k byte order
    std::vector<uint8_t> sound_boot_image_; // Two 8 KiB dumps in sample-address order
    std::array<uint8_t, 16> key6650_{};
    std::array<uint8_t, 32> lock_ram_{};
    uint8_t lock_addr_ = 0x7F;

    std::array<uint8_t, 0x10000> wram_{};
    std::array<uint8_t, 0x8000> sram_{};

    PPU ppu_;
    APU apu_;
    Joypad joypad_;

    uint16_t overlay_ = 0;
    uint8_t irq_mask_ = 0;
    bool vblank_latch_ = false;
    bool line_latch_ = false;
    bool raster_latch_ = false;
    bool frc_latch_ = false;
    bool mailbox_latch_ = false;
    int32_t current_irq_level_ = 0;
    bool irq_changed_ = false;

    uint16_t frc_ctrl_ = 0;
    uint16_t frc_reload_ = 0;
    uint16_t frc_value_ = 0;
    uint32_t frc_sub_ = 0;
    uint64_t machine_frame_ = 0;   // serialized frame count, for the FRC read
    uint16_t egg_ = 0;

    DmaChannel dma_[2];
    int32_t line_ = -1;         // current scanline, -1 before the first begin_line()
    int32_t line_cpu_cycles_ = 0;

    // A bus-master transfer runs one read/write phase at a time.  Host DMA
    // holds !BR/!BG/!BGACK for the whole burst; sprite DMA is a token pair
    // with the UM6618.  The CPU is halted while either owns the bus.
    struct DmaTransfer {
        bool active = false;
        bool video = false;
        int32_t channel = 0;
        uint32_t src = 0;
        uint32_t dst = 0;
        uint32_t left = 0;      // units not yet committed
        uint16_t ctrl = 0;
        uint16_t src_inc = 0;   // video only, in words
        uint16_t dst_inc = 0;   // video only, in words
        bool fill = false;
        bool src_fixed = false;
        bool src_down = false;
        bool dst_down = false;
        bool wrap16 = false;
        int32_t timer = 0;      // clocks until the next phase completes
        int32_t phase = 0;      // 0 = grant, 1 = read/video unit, 2 = host write
        uint16_t data = 0;
        bool data_valid = false;
        uint32_t units = 0;     // original unit count, for diagnostics
    };

    struct SuspendedHost {
        bool valid = false;
        int32_t channel = 0;
        uint32_t src = 0;
        uint32_t dst = 0;
        uint32_t left = 0;
        uint16_t ctrl = 0;
        bool fill = false;
        bool src_fixed = false;
        bool src_down = false;
        bool dst_down = false;
        bool wrap16 = false;
    };

    struct PendingVideo {
        bool valid = false;
        uint16_t regs[8]{};     // $F00008-$F0000F snapshot
    };

    DmaTransfer xfer_;
    SuspendedHost suspended_;
    PendingVideo pending_video_;
    bool dma_start_pending_ = false;
    bool cpu_executing_ = false;
    bool rendering_ = false;

    bool low_overlay() const { return !(overlay_ & 0x0002); }
    bool high_overlay() const { return !(overlay_ & 0x0008); }

    uint16_t cart_read16(uint32_t offset_byte) const;
    uint8_t cart_read8(uint32_t offset_byte) const;

    uint16_t read_host_word(uint32_t offset);
    void write_host_word(uint32_t offset, uint16_t value);
    void write_host_byte(uint32_t offset, uint8_t value, bool odd);

    uint16_t read_video_word(uint32_t index);
    void write_video_word(uint32_t index, uint16_t value);

    void write_overlay(uint16_t value);

    void frc_step(int cycles);
    bool frc_enabled() const;
    void frc_reload_value();

    void start_host_dma(int channel);
    void start_video_dma();
    void start_pending_video();
    void dma_event();
    void dma_finish();
    void stop_cpu_after_instruction();

    void advance_machine(int cycles);
    void update_hpos();
    int beam_hpos() const;
    int pending_irq_level() const;
    bool valid_state() const;
    void start_line_events();
    void enter_next_line();
    int frc_cycles_to_event() const;
    int next_line_wake_distance() const;
    template <class IO>
    void serialize_dma(IO& io) {
        io.pod(xfer_.active); io.pod(xfer_.video); io.pod(xfer_.channel);
        io.pod(xfer_.src); io.pod(xfer_.dst); io.pod(xfer_.left);
        io.pod(xfer_.ctrl); io.pod(xfer_.src_inc); io.pod(xfer_.dst_inc);
        io.pod(xfer_.fill); io.pod(xfer_.src_fixed); io.pod(xfer_.src_down);
        io.pod(xfer_.dst_down); io.pod(xfer_.wrap16);
        io.pod(xfer_.timer); io.pod(xfer_.phase); io.pod(xfer_.data);
        io.pod(xfer_.data_valid); io.pod(xfer_.units);
        io.pod(suspended_.valid); io.pod(suspended_.channel);
        io.pod(suspended_.src); io.pod(suspended_.dst);
        io.pod(suspended_.left); io.pod(suspended_.ctrl);
        io.pod(suspended_.fill); io.pod(suspended_.src_fixed);
        io.pod(suspended_.src_down); io.pod(suspended_.dst_down);
        io.pod(suspended_.wrap16);
        io.pod(pending_video_.valid);
        io.array(pending_video_.regs);
    }

    uint8_t read_lockout(uint32_t addr);
    void write_lockout(uint32_t addr, uint8_t value);

    void stall_cpu(int cycles);
    void update_cart_fingerprint(size_t legacy_data_size);
};

} // namespace funacan
