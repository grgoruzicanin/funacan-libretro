// funacan - Libretro core for the Funtech Super A'Can
// Copyright (C) 2026 Grgo Ružičanin and funacan contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Portions of the 68000 integration and BIOS loader were adapted from
// src/emu.cpp in the Super A'Can Emulator (Copyright (c) 2026 ACR-GD, MIT).
// Funacan adaptation as of 2026-11-30. See NOTICE.md for the full notice.
#include "machine.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>

#include "crc32.h"

extern "C" {
#include "m68k.h"
}

namespace funacan {

namespace {

Machine* g_machine = nullptr;

// ROM, WRAM and the disconnected lanes have no time-dependent read side
// effects. Video state (including VRAM/palette) can affect a line boundary.
constexpr bool timed_address(unsigned int address) {
    return (address & 0xFFFFFFu) - 0xE80000u < 0x100000u;
}

} // namespace

extern "C" {

unsigned int m68k_read_memory_8(unsigned int address) {
    return g_machine ? g_machine->bus().read8(address) : 0xFF;
}

unsigned int m68k_read_memory_16(unsigned int address) {
    return g_machine ? g_machine->bus().read16(address) : 0xFFFF;
}

unsigned int m68k_read_memory_32(unsigned int address) {
    return g_machine ? g_machine->bus().read32(address) : 0xFFFFFFFF;
}

void m68k_write_memory_8(unsigned int address, unsigned int value) {
    if (g_machine)
        g_machine->bus().write8(address, static_cast<uint8_t>(value));
}

void m68k_write_memory_16(unsigned int address, unsigned int value) {
    if (g_machine)
        g_machine->bus().write16(address, static_cast<uint16_t>(value));
}

void m68k_write_memory_32(unsigned int address, unsigned int value) {
    if (g_machine)
        g_machine->bus().write32(address, value);
}

int m68k_int_ack(int level) {
    if (g_machine)
        g_machine->bus().ack_irq(level);
    return M68K_INT_ACK_AUTOVECTOR;
}

unsigned int m68k_read_memory_8_at(unsigned int address, unsigned int clock) {
    if (!g_machine)
        return 0xFF;
    if (timed_address(address))
        g_machine->sync_cpu_cycles(static_cast<int>(clock));
    return g_machine->bus().read8(address);
}

unsigned int m68k_read_memory_16_at(unsigned int address, unsigned int clock) {
    if (!g_machine)
        return 0xFFFF;
    if (timed_address(address))
        g_machine->sync_cpu_cycles(static_cast<int>(clock));
    return g_machine->bus().read16(address);
}

unsigned int m68k_read_memory_32_at(unsigned int address, unsigned int clock) {
    if (!g_machine)
        return 0xFFFFFFFF;
    if (!timed_address(address) && !timed_address(address + 2))
        return g_machine->bus().read32(address);
    const uint32_t hi = m68k_read_memory_16_at(address, clock);
    const uint32_t lo = m68k_read_memory_16_at(address + 2, clock + 4);
    return (hi << 16) | lo;
}

void m68k_write_memory_8_at(unsigned int address, unsigned int value, unsigned int clock) {
    if (!g_machine)
        return;
    if (timed_address(address))
        g_machine->sync_cpu_cycles(static_cast<int>(clock));
    g_machine->bus().write8(address, static_cast<uint8_t>(value));
}

void m68k_write_memory_16_at(unsigned int address, unsigned int value, unsigned int clock) {
    if (!g_machine)
        return;
    if (timed_address(address))
        g_machine->sync_cpu_cycles(static_cast<int>(clock));
    g_machine->bus().write16(address, static_cast<uint16_t>(value));
}

void m68k_write_memory_32_at(unsigned int address, unsigned int value, unsigned int clock) {
    if (!g_machine)
        return;
    if (!timed_address(address) && !timed_address(address + 2)) {
        g_machine->bus().write32(address, value);
        return;
    }
    m68k_write_memory_16_at(address, value >> 16, clock);
    m68k_write_memory_16_at(address + 2, value, clock + 4);
}

void m68k_sync_bus() {
    if (g_machine) {
        g_machine->sync_cpu_cycles();
        g_machine->bus().take_irq_change();
    }
}

} // extern "C"

namespace {

bool read_file(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return false;
    out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return file.good() || file.eof();
}

void swap_words(std::vector<uint8_t>& data, size_t first = 0) {
    for (size_t i = first; i + 1 < data.size(); i += 2)
        std::swap(data[i], data[i + 1]);
}

std::string join_path(const std::string& dir, const std::string& name) {
    if (dir.empty())
        return name;
    if (dir.back() == '/' || dir.back() == '\\')
        return dir + name;
    return dir + "/" + name;
}

} // namespace

Machine::Machine() = default;

Machine::~Machine() {
    if (g_machine == this)
        g_machine = nullptr;
}

void Machine::init() {
    g_machine = this;
    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68000);
    restore_hooks();
}

void Machine::restore_hooks() {
    m68k_set_cpu_type(M68K_CPU_TYPE_68000);
    m68k_set_int_ack_callback(m68k_int_ack);
    m68k_set_bkpt_ack_callback(nullptr);
    m68k_set_reset_instr_callback(nullptr);
    m68k_set_pc_changed_callback(nullptr);
    m68k_set_tas_instr_callback(nullptr);
    m68k_set_illg_instr_callback(nullptr);
    m68k_set_trap_instr_callback(nullptr);
    m68k_set_fc_callback(nullptr);
}

bool Machine::load_bios(const std::string& directory, std::string* error) {
    struct BiosFile {
        const char* name;
        size_t size;
        uint32_t crc;
        std::vector<uint8_t> data;
    };

    BiosFile files[4] = {
        {"internal_68k.bin", 0x1000, 0x8D575662u, {}},
        {"internal_6502_1.bin", 0x2000, 0xFC9FB05Fu, {}},
        {"internal_6502_2.bin", 0x2000, 0xBF950AB7u, {}},
        {"umc6650.bin", 0x10, 0x0BA78597u, {}},
    };

    for (auto& f : files) {
        const std::string path = join_path(directory, f.name);
        if (!read_file(path, f.data)) {
            if (error)
                *error = "missing required BIOS file: " + path;
            return false;
        }
        if (f.data.size() != f.size) {
            if (error)
                *error = "wrong size for BIOS file " + path;
            return false;
        }
        const uint32_t actual = crc32(f.data.data(), f.data.size());
        if (actual != f.crc) {
            if (error)
                *error = "unrecognised BIOS file " + path;
            return false;
        }
    }

    // The 68000 boot dump is word-swapped relative to its bus byte order.
    swap_words(files[0].data);
    // Normalize the PCM waveforms once, not on cartridge uploads or RAM
    // access. The sparse first 4 KiB of sound1 is not waveform data.
    swap_words(files[1].data, 0x1000);
    swap_words(files[2].data);
    bus_.set_bios(files[0].data, files[1].data, files[2].data, files[3].data);
    return true;
}

bool Machine::load_cart(const std::string& path, std::string* error,
                        CartDataPolicy policy, std::string* warning) {
    std::vector<uint8_t> image;
    if (!read_file(path, image)) {
        if (error)
            *error = "cannot open cartridge: " + path;
        return false;
    }
    if (!bus_.set_cartridge(std::move(image), error, path, policy, warning))
        return false;

    reset();
    return true;
}

void Machine::reset() {
    bus_.reset();
    frame_count_ = 0;
    bus_.set_machine_frame(0);
    last_cycles_run_ = 0;
    m68k_pulse_reset();
}

void Machine::sync_cpu_cycles(int offset) {
    const int run = m68k_cycles_run() + offset;
    const int delta = run - last_cycles_run_;
    if (delta <= 0)
        return;
    last_cycles_run_ = run;
    bus_.advance_cpu_cycles(delta);
}

void Machine::run_line() {
    // Machine time is continuous.  A line is 684 CPU clocks and a crossing
    // is a real machine event: Bus::advance_machine() applies the next
    // line's latches and captures its video state at the crossing.
    // run_line() stops at the first instruction boundary after that event.
    const int line_at_entry = bus_.current_line();
    while (bus_.current_line() == line_at_entry &&
           bus_.line_cpu_cycles() < CPU_CYCLES_PER_LINE) {
        if (bus_.dma_active()) {
            // The 68000 is halted while a bus master owns the bus.  Advance
            // to the next read/write phase (or the line boundary) so VRAM
            // writes become visible when their bus cycles elapse.
            int step = CPU_CYCLES_PER_LINE - bus_.line_cpu_cycles();
            const int next = bus_.dma_cycles_to_next_event();
            if (next > 0 && next < step)
                step = next;
            bus_.advance_cpu_cycles(step);
            continue;
        }

        // Musashi consumes its whole budget when the CPU is already stopped.
        // Handle STOP explicitly so a timer, raster or mailbox event can end
        // the STOP at the clock it fires instead of at the next line.
        if (m68k_is_stopped()) {
            if (m68k_is_stopped_by_stop()) {
                if (wake_stopped_cpu())
                    continue;
                int idle = CPU_CYCLES_PER_LINE - bus_.line_cpu_cycles();
                const int next = bus_.cycles_to_next_wake_event();
                if (next > 0 && next < idle)
                    idle = next;
                bus_.advance_cpu_cycles(idle);
                bus_.take_irq_change();
                wake_stopped_cpu();
                continue;
            }

            // HALT or a double bus/address fault is not released by an
            // interrupt.  Run machine time out without pretending the CPU
            // can wake; only an external RESET leaves this state.
            const int idle = CPU_CYCLES_PER_LINE - bus_.line_cpu_cycles();
            bus_.advance_cpu_cycles(idle);
            continue;
        }

        const int budget = CPU_CYCLES_PER_LINE - bus_.line_cpu_cycles();
        last_cycles_run_ = 0;
        bus_.set_cpu_executing(true);
        m68k_execute(budget);
        bus_.set_cpu_executing(false);
        sync_cpu_cycles();
        bus_.begin_deferred_dma();
    }
}

bool Machine::wake_stopped_cpu() {
    if (!m68k_is_stopped_by_stop())
        return false;
    const int before = m68k_cycles_run();
    m68k_check_pending_interrupts();
    const int wake_cycles = m68k_cycles_run() - before;
    if (wake_cycles > 0) {
        // Exception entry consumes machine clocks before the first handler
        // instruction.  Apply them now so the handler sees the same beam,
        // timers and sound-CPU state as the hardware.
        bus_.advance_cpu_cycles(wake_cycles);
        last_cycles_run_ = 0;
    }
    return !m68k_is_stopped();
}

void Machine::run_frame() {
    bus_.apu().set_inputs(bus_.joypad());
    if (frame_count_ == 0) {
        // Reset has no preceding wrap to sample the initial row.
        bus_.begin_line(0);
        bus_.ppu().capture_frame_start();
    }
    bus_.ppu().publish_frame_start();
    bus_.set_rendering(true);

    for (int line = 0; line < PPU::TOTAL_LINES; ++line) {
        bus_.begin_line(line);
        run_line();
    }

    bus_.set_rendering(false);
    ++frame_count_;
    bus_.set_machine_frame(frame_count_);
}

void Machine::serialize(StateIO& io) {
    uint32_t cpu[M68K_68000_STATE_WORDS]{};
    if (!io.loading)
        m68k_save_68000(cpu);
    io.array(cpu);
    bus_.serialize(io);
    io.pod(frame_count_);
    bus_.set_machine_frame(frame_count_);

    if (io.loading && io.ok) {
        io.require(io.pos == io.size() && bus_.ppu().frame_complete(frame_count_) &&
                   m68k_restore_68000(cpu, bus_.irq_level()) != 0);
        if (io.ok)
            last_cycles_run_ = 0;
    }
}

} // namespace funacan
