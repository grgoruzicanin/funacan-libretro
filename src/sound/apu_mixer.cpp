// funacan - Libretro core for the Funtech Super A'Can
// Copyright (C) 2026 Grgo Ružičanin and funacan contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// UM6619 sampler sequencer.  Kept in its own translation unit so the
// per-instruction clock advance in apu.cpp stays small.
#include "apu.h"

#include <algorithm>
#include <cstring>

namespace funacan {

#if defined(__GNUC__)
#define FUNACAN_ALWAYS_INLINE __attribute__((always_inline)) inline
#else
#define FUNACAN_ALWAYS_INLINE inline
#endif

FUNACAN_ALWAYS_INLINE void APU::process_channel(int c) {
    Channel& ch = ch_[c];
    if (!ch.active)
        return;

    const uint8_t sample = sound_ram_[ch.current];
    if (sample == 0 && ch.dma_flag != 0 && ch.one_shot) {
        // A streamed effect ends on a zero byte before it is mixed.
        ch.active = false;
        update_dma_mask(c);
        irq_dma_ = true;
        refresh_irq();
        return;
    }

    const int32_t pcm = static_cast<int32_t>(sample) - 128;
    int32_t eff_l = ch.vol_l;
    int32_t eff_r = ch.vol_r;

    const bool ctrl1 = (regs_[0x40 + c] & 0x02) != 0;
    const bool envelope = ctrl1 && ch.dma_flag == 0;
    if (ch.releasing || envelope) {
        const uint32_t level = ch.release_level >> 24;
        eff_l = static_cast<int32_t>((static_cast<uint32_t>(ch.vol_l) * level + ch.vol_l) >> 8);
        eff_r = static_cast<int32_t>((static_cast<uint32_t>(ch.vol_r) * level + ch.vol_r) >> 8);
    }

    mix_acc_l_ += pcm * eff_l;
    mix_acc_r_ += pcm * eff_r;

    // Envelope advances after mixing, as in M_STEP in the reconstructed RTL.
    if (ch.releasing) {
        const uint8_t rate = regs_[0xD0 + c] & 0x0F;
        const uint32_t step = (rate == 0) ? 0xFFFFFFFFu : (857u << rate);
        if (ch.release_level <= step) {
            ch.release_level = 0;
            ch.active = false;
            update_dma_mask(c);
        } else {
            ch.release_level -= step;
        }
    } else if (envelope) {
        const uint8_t attack_rate = regs_[0xA0 + c] & 0x1F;
        const uint8_t decay_rate = regs_[0xB0 + c] & 0x1F;
        const uint8_t sustain_rate = regs_[0xC0 + c] & 0x1F;
        const uint32_t sustain_level =
            0xFFFFFFFFu - (static_cast<uint32_t>(regs_[0xD0 + c] & 0xF0) << 24);

        if (ch.attacking) {
            if (attack_rate != 0) {
                const uint32_t gap = ~ch.release_level;
                if (attack_rate == 31 || gap <= 0x01FFFFFFu) {
                    ch.release_level = 0xFFFFFFFFu;
                    ch.attacking = false;
                } else {
                    const int shift = 18 - (attack_rate >> 1);
                    ch.release_level += gap >> (shift > 0 ? shift : 0);
                }
            }
        } else if (ch.decaying) {
            if (decay_rate != 0) {
                const uint32_t gap = ch.release_level > sustain_level
                                         ? ch.release_level - sustain_level
                                         : 0;
                if (gap <= 0x00FFFFFFu) {
                    ch.release_level = sustain_level;
                    ch.decaying = false;
                } else {
                    const int shift = 20 - (decay_rate >> 1);
                    ch.release_level -= gap >> (shift > 0 ? shift : 0);
                }
            }
        } else if (sustain_rate != 0) {
            const uint32_t step = 857u << (sustain_rate >> 1);
            if (ch.release_level <= step) {
                ch.release_level = 0;
                ch.active = false;
            } else {
                ch.release_level -= step;
            }
        }
    }

    const uint32_t step_sum = static_cast<uint32_t>(ch.fraction) + ch.incr;
    ch.fraction = static_cast<uint16_t>(step_sum & 0xFFFF);
    const uint16_t next = static_cast<uint16_t>(ch.current + (step_sum >> 16));
    if (next >= ch.end_addr) {
        if (ch.dma_flag != 0) {
            irq_dma_ = true;
            ch.current = static_cast<uint16_t>(ch.start << 6);
            ch.end_addr = static_cast<uint16_t>(ch.current + ch.length);
            refresh_irq();
        } else if (ch.one_shot) {
            ch.active = false;
        } else if (ch.length != 0) {
            ch.current = static_cast<uint16_t>(next - ch.length);
        } else {
            ch.current = next;
        }
    } else {
        ch.current = next;
    }
    update_dma_mask(c);
}

void APU::start_mix() {
    mix_acc_l_ = 0;
    mix_acc_r_ = 0;
    next_channel_ = 0;
    pending_bloom_dirty_ = true;
}

void APU::flush_channels_to_sample() {
    // Channel c is due after sound clock 5*c of the 80-clock period.  Mix
    // every voice whose slot has passed before a register write can change
    // its state, so a write between slots only affects later voices.
    const int slot = static_cast<int>(sample_count_) / timing::SOUND_PER_VOICE_SLOT;
    const int before = next_channel_;
    while (next_channel_ < 16 &&
           static_cast<int>(next_channel_) <= slot) {
        process_channel(next_channel_);
        ++next_channel_;
    }
    if (next_channel_ != before) {
        pending_bloom_dirty_ = true;
        next_event_ = compute_next_event();
    }
}

void APU::flush_all_channels() {
    while (next_channel_ < 16) {
        process_channel(next_channel_);
        ++next_channel_;
    }
    pending_bloom_dirty_ = true;
}

bool APU::channel_will_raise_dma_irq(int c) const {
    const Channel& ch = ch_[c];
    if (!ch.active || ch.dma_flag == 0)
        return false;
    const uint8_t sample = sound_ram_[ch.current];
    if (sample == 0 && ch.one_shot)
        return true;
    const uint32_t step_sum = static_cast<uint32_t>(ch.fraction) + ch.incr;
    const uint16_t next = static_cast<uint16_t>(ch.current + (step_sum >> 16));
    return next >= ch.end_addr;
}

bool APU::dma_irq_relevant() const {
    return (irq_enable_ & 0x40) != 0 && dma_active_mask_ != 0;
}

int APU::dma_slot_distance() const {
    // Channel c is processed after 5*c sound clocks of the 80-clock sample.
    // Only a voice that would actually end/refill in this sample can assert
    // the stream interrupt at its slot.
    uint16_t pending = static_cast<uint16_t>(
        dma_active_mask_ & ~((1u << next_channel_) - 1u));
    while (pending != 0) {
        const int c = __builtin_ctz(static_cast<unsigned>(pending));
        pending = static_cast<uint16_t>(pending & (pending - 1));
        if (!channel_will_raise_dma_irq(c))
            continue;
        const int due = timing::SOUND_PER_VOICE_SLOT * c;
        if (due <= static_cast<int>(sample_count_))
            return 0;
        return due - static_cast<int>(sample_count_);
    }
    return 0x7FFFFFFF;
}

void APU::flush_due_dma_channels() {
    // Process all voices up to the elapsed slot in the model's order.  This
    // preserves the five-clock approximation while making the stream IRQ
    // and channel state visible at the slot instead of at 80 clocks.
    int guard = 0;
    while (dma_irq_relevant() && dma_slot_distance() <= 0 && guard++ < 16) {
        const int before = next_channel_;
        flush_channels_to_sample();
        if (next_channel_ == before)
            break;
    }
}

void APU::write_sound_ram(uint16_t addr, uint8_t value) {
    const uint8_t old = sound_ram_[addr];
    if (old == value)
        return;
    if (pending_bloom_dirty_)
        rebuild_pending_bloom();
    if (!pending_bloom_may_contain(addr)) {
        sound_ram_[addr] = value;
        return;
    }
    // A deferred fetch must see the old byte if its slot has already passed.
    // Only upcoming enabled, active one-shot streams can change deadline
    // based on RAM, and only on a transition to or from their zero marker.
    const unsigned elapsed = (1u << (sample_count_ / timing::SOUND_PER_VOICE_SLOT + 1)) - 1u;
    const bool zero_changed = ((old == 0) != (value == 0)) && dma_irq_relevant();
    uint16_t pending = static_cast<uint16_t>(
        active_mask_ & ~((1u << next_channel_) - 1u) &
        (elapsed | (zero_changed ? dma_active_mask_ : 0)));
    int last = -1;
    bool prediction_changed = false;
    while (pending != 0) {
        const int c = __builtin_ctz(static_cast<unsigned>(pending));
        pending = static_cast<uint16_t>(pending & (pending - 1));
        if (ch_[c].current != addr)
            continue;
        if (elapsed & (1u << c))
            last = c;
        else if (ch_[c].one_shot)
            prediction_changed = true;
    }
    if (last >= 0) {
        while (next_channel_ <= last) {
            process_channel(next_channel_);
            ++next_channel_;
        }
        pending_bloom_dirty_ = true;
    }
    sound_ram_[addr] = value;
    if (last >= 0 || prediction_changed)
        next_event_ = compute_next_event();
}

void APU::finish_sample() {
    flush_all_channels();
    // Follow the reconstructed RTL: wrap to 24 bits, then shift and saturate.
    auto wrap24 = [](int32_t v) -> int32_t {
        v &= 0x00FFFFFF;
        if (v & 0x00800000)
            v |= ~0x00FFFFFF;
        return v;
    };
    const int32_t acc_l = wrap24(mix_acc_l_);
    const int32_t acc_r = wrap24(mix_acc_r_);
    audio_.push_back(sat16(acc_l >> 4));
    audio_.push_back(sat16(acc_r >> 4));
}

int APU::compute_next_event() const {
    // Prediction depends on the sample cursor, timer countdown, and
    // enabled pending streams (current/end/fraction/pitch, DMA/one-shot
    // mode, and the addressed byte's zero marker). IRQ status/ack does
    // not enter the prediction: another event can happen with IRQ held.
    int distance = timing::SOUND_PER_SAMPLE - sample_count_;
    if (timer_running_) {
        const int timer_dist = timer_left_ <= 1 ? 1 : timer_left_;
        if (timer_dist < distance)
            distance = timer_dist;
    }
    if (dma_irq_relevant()) {
        const int slot_dist = dma_slot_distance();
        if (slot_dist != 0x7FFFFFFF) {
            const int d = slot_dist <= 0 ? 1 : slot_dist;
            if (d < distance)
                distance = d;
        }
    }
    if (distance <= 0)
        distance = 1;
    return distance;
}

void APU::advance_sound_clocks(int clocks) {
    if (clocks <= 0)
        return;
#ifdef FUNACAN_TEST
    if (eager_mixer_) {
        flush_channels_to_sample();
        while (clocks > 0) {
            ++sound_clock_count_;
            if (timer_running_) {
                if (timer_left_ <= 1) {
                    timer_left_ = timer_period();
                    timer_phase_ = !timer_phase_;
                    irq_timer_ = true;
                    refresh_irq();
                } else {
                    --timer_left_;
                }
            }
            if (++sample_count_ >= timing::SOUND_PER_SAMPLE) {
                sample_count_ = 0;
                finish_sample();
                start_mix();
            }
            flush_channels_to_sample();
            --clocks;
        }
        next_event_ = compute_next_event();
        return;
    }
#else
    sound_clock_count_ += static_cast<uint32_t>(clocks);
#endif

    // Voices are mixed lazily at a register write or at the sample boundary,
    // so the common path only tracks the timer, sample and stream-slot
    // events.  Check the fast path before scanning for a due stream slot:
    // next_event_ already includes the earliest such slot, and a register or
    // RAM write that changes it recomputes the value.
    if (clocks < next_event_) {
#ifdef FUNACAN_TEST
        sound_clock_count_ += static_cast<uint32_t>(clocks);
#endif
        if (timer_running_)
            timer_left_ -= clocks;
        sample_count_ = static_cast<uint8_t>(sample_count_ + clocks);
        next_event_ -= clocks;
        return;
    }

    if (dma_irq_relevant() && dma_slot_distance() <= 0) {
        flush_due_dma_channels();
        next_event_ = compute_next_event();
    }

    while (clocks > 0) {
        int step = clocks < next_event_ ? clocks : next_event_;
#ifdef FUNACAN_TEST
        sound_clock_count_ += static_cast<uint32_t>(step);
#endif

        if (timer_running_) {
            if (step >= timer_left_) {
                timer_left_ = timer_period();
                timer_phase_ = !timer_phase_;
                irq_timer_ = true;
                refresh_irq();
            } else {
                timer_left_ -= step;
            }
        }

        const int sample_dist = timing::SOUND_PER_SAMPLE - sample_count_;
        if (step >= sample_dist) {
            sample_count_ = 0;
            finish_sample();
            start_mix();
        } else {
            sample_count_ = static_cast<uint8_t>(sample_count_ + step);
        }

        // The step may have crossed one or more five-clock slots.  Process
        // the stream voices that can assert the sample interrupt at exactly
        // this machine time; other voices stay lazy until the boundary.
        if (dma_irq_relevant() && dma_slot_distance() <= 0)
            flush_due_dma_channels();

        clocks -= step;
        next_event_ = compute_next_event();
    }
}

} // namespace funacan
