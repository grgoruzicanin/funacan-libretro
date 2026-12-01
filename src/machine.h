// funacan - Libretro core for the Funtech Super A'Can
// Copyright (C) 2026 Grgo Ružičanin and funacan contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "bus/bus.h"
#include "state_io.h"

namespace funacan {

class Machine {
public:
    Machine();
    ~Machine();

    void init();
    bool load_bios(const std::string& directory, std::string* error);
    bool load_cart(const std::string& path, std::string* error,
                   CartDataPolicy policy = CartDataPolicy::Verify, std::string* warning = nullptr);
    void reset();

    void run_frame();

    Bus& bus() { return bus_; }
    const Bus& bus() const { return bus_; }

    uint64_t frame_count() const { return frame_count_; }
    uint64_t rom_fingerprint() const { return bus_.cart_fingerprint(); }

    void serialize(StateIO& io);

    // Synchronize to the current instruction boundary plus a nominal
    // data-cycle offset. Wait clocks are elapsed separately by the bus.
    void sync_cpu_cycles(int offset = 0);

    // Number of 68000 clocks in one scanline.  The 68000 runs at
    // 10,738,635 Hz and a scanline is 15,699.7588 Hz.
    static constexpr int CPU_CYCLES_PER_LINE = Bus::CPU_CYCLES_PER_LINE;

private:
    Bus bus_;
    uint64_t frame_count_ = 0;

    // Musashi's cycle counter for the current m68k_execute() call.  Every
    // completed instruction (and exception) is advanced on the machine time
    // base exactly once.
    int last_cycles_run_ = 0;

    void run_line();
    bool wake_stopped_cpu();
    void restore_hooks();
};

// Libretro state header identification.
struct SaveInfo {
    static constexpr uint32_t MAGIC = 0x46414341; // "FACA"
    static constexpr uint32_t VERSION = 7;
};

} // namespace funacan
