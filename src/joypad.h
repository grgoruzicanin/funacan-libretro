// funacan - Libretro core for the Funtech Super A'Can
// Copyright (C) 2026 Grgo Ružičanin and funacan contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Super A'Can pad is a 16-bit parallel-to-serial shift register wired
// with five used wires: pin 1 latch, pin 7 clock, pin 3 data, pin 5 +5V,
// pin 8 ground (Cyberphreak's original-controller adapter/captures).
// Pressed buttons read as zero; the four unused bits read as one.
// This logical model does not establish the data driver's electrical type.
#pragma once

#include <cstdint>

namespace funacan {

enum JoypadButton : uint16_t {
    JOY_R      = 1u << 0,
    JOY_L      = 1u << 1,
    JOY_Y      = 1u << 2,
    JOY_X      = 1u << 3,
    JOY_RIGHT  = 1u << 4,
    JOY_LEFT   = 1u << 5,
    JOY_DOWN   = 1u << 6,
    JOY_UP     = 1u << 7,
    JOY_SELECT = 1u << 8,
    JOY_START  = 1u << 9,
    JOY_B      = 1u << 10,
    JOY_A      = 1u << 11,
};

class Joypad {
public:
    void reset() {
        buttons_[0] = buttons_[1] = 0;
    }

    void set_button(int port, JoypadButton button, bool pressed) {
        if (port < 0 || port > 1)
            return;
        uint16_t& state = buttons_[port];
        if (pressed)
            state |= static_cast<uint16_t>(button);
        else
            state &= static_cast<uint16_t>(~button);
    }

    // Active-low state presented to the pad's parallel load.  The first eight
    // bits clocked out are A B Start Select Up Down Left Right; the second
    // byte is X Y L R followed by four one bits.
    uint16_t parallel_state(int port) const {
        return encode_buttons(buttons_[port]);
    }

    static uint16_t encode_buttons(uint16_t buttons) {
        // JoypadButton bits 11..0 map to serial bits 15..4; bits 3..0 stay high.
        return static_cast<uint16_t>(~(buttons << 4));
    }

    uint16_t raw_buttons(int port) const { return buttons_[port]; }

    template <class IO>
    void serialize(IO& io) {
        io.pod(buttons_[0]);
        io.pod(buttons_[1]);
        if (io.loading)
            io.require(((buttons_[0] | buttons_[1]) & ~0x0FFFu) == 0);
    }

private:
    uint16_t buttons_[2] = {0, 0};
};

} // namespace funacan
