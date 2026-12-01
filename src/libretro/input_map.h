// funacan - Libretro core for the Funtech Super A'Can
// Copyright (C) 2026 Grgo Ružičanin and funacan contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// RetroPad-to-A'Can button mapping.
#pragma once

#include "libretro.h"

#include "../joypad.h"

namespace funacan {

struct RetropadBinding {
    unsigned id;
    JoypadButton button;
};

// The RetroPad diamond is B south, Y west, A east, X north.  The A'Can
// diamond is A south, X west, B east, Y north, so the face buttons are
// matched by physical position rather than by label.  This keeps the pad
// layout identical to the original controller on a RetroPad-ordered gamepad.
inline constexpr RetropadBinding kRetropadBindings[] = {
    {RETRO_DEVICE_ID_JOYPAD_B, JOY_A},
    {RETRO_DEVICE_ID_JOYPAD_Y, JOY_X},
    {RETRO_DEVICE_ID_JOYPAD_A, JOY_B},
    {RETRO_DEVICE_ID_JOYPAD_X, JOY_Y},
    {RETRO_DEVICE_ID_JOYPAD_L, JOY_L},
    {RETRO_DEVICE_ID_JOYPAD_R, JOY_R},
    {RETRO_DEVICE_ID_JOYPAD_SELECT, JOY_SELECT},
    {RETRO_DEVICE_ID_JOYPAD_START, JOY_START},
    {RETRO_DEVICE_ID_JOYPAD_UP, JOY_UP},
    {RETRO_DEVICE_ID_JOYPAD_DOWN, JOY_DOWN},
    {RETRO_DEVICE_ID_JOYPAD_LEFT, JOY_LEFT},
    {RETRO_DEVICE_ID_JOYPAD_RIGHT, JOY_RIGHT},
};

} // namespace funacan
