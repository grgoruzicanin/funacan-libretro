// funacan - Libretro core for the Funtech Super A'Can
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace funacan::timing {

// Nominal board oscillator. Dividers and raster totals below are the
// retained machine model; see docs/accuracy.md for the evidence and limits.
inline constexpr int MASTER_HZ = 53693175;
inline constexpr int MASTER_PER_MAIN = 5;
inline constexpr int MASTER_PER_SOUND = 15;
inline constexpr int MAIN_PER_SOUND = MASTER_PER_SOUND / MASTER_PER_MAIN;
inline constexpr int MAIN_HZ = MASTER_HZ / MASTER_PER_MAIN;

inline constexpr int MASTER_PER_LINE = 3420;
inline constexpr int MAIN_PER_LINE = MASTER_PER_LINE / MASTER_PER_MAIN;
inline constexpr int LINES_PER_FRAME = 262;
inline constexpr int MASTER_PER_FRAME = MASTER_PER_LINE * LINES_PER_FRAME;

inline constexpr int H256_MASTER_PER_DOT = 10;
inline constexpr int H320_MASTER_PER_FAST_DOT = 8;
inline constexpr int H320_FAST_DOTS = 390; // 320 active + 70 blanking
inline constexpr int H320_FAST_END = H320_FAST_DOTS * H320_MASTER_PER_FAST_DOT;
inline constexpr int H256_DOTS = MASTER_PER_LINE / H256_MASTER_PER_DOT;
inline constexpr int H320_DOTS = H320_FAST_DOTS +
    (MASTER_PER_LINE - H320_FAST_END) / H256_MASTER_PER_DOT;

inline constexpr int SOUND_PER_SAMPLE = 80;
inline constexpr int MASTER_PER_SAMPLE = MASTER_PER_SOUND * SOUND_PER_SAMPLE;
// These are separate approximations, not consequences of the output rate.
inline constexpr int SOUND_PER_VOICE_SLOT = 5;
inline constexpr int SOUND_PER_TIMER_TICK = 5;

inline constexpr double FRAME_HZ = double(MASTER_HZ) / MASTER_PER_FRAME;
inline constexpr double SAMPLE_HZ = double(MASTER_HZ) / MASTER_PER_SAMPLE;

static_assert(MASTER_HZ % MASTER_PER_MAIN == 0);
static_assert(MASTER_PER_SOUND % MASTER_PER_MAIN == 0);
static_assert(MASTER_PER_LINE % MASTER_PER_MAIN == 0);
static_assert(MASTER_PER_LINE % H256_MASTER_PER_DOT == 0);
static_assert((MASTER_PER_LINE - H320_FAST_END) % H256_MASTER_PER_DOT == 0);

} // namespace funacan::timing
