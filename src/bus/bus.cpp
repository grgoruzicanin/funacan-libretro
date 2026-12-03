// funacan - Libretro core for the Funtech Super A'Can
// Copyright (C) 2026 Grgo Ružičanin and funacan contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Portions of the bus implementation were adapted from the Super A'Can
// Emulator (Copyright (c) 2026 ACR-GD, MIT). See NOTICE.md for the full notice.
// Funacan adaptation as of 2026-11-30.
#include "bus.h"

#include <algorithm>
#include <cstring>
#include <fstream>

#include "crc32.h"

extern "C" {
#include "m68k.h"
}

namespace funacan {

namespace {

constexpr uint32_t kWorkRamBase = 0xFC0000;
constexpr uint32_t kSoundBase = 0xE80000;
constexpr uint32_t kHostBase = 0xE90000;
constexpr uint32_t kSramBase = 0xEC0000;
constexpr uint32_t kVideoRegs = 0xF00000;
constexpr uint32_t kPalette = 0xF00200;
constexpr uint32_t kVram = 0xF40000;
constexpr uint32_t kHighCart = 0xF80000;
constexpr size_t kRomWindow = 0x200000;

// CRCs of the unpadded chip data in 68000 bus byte order. Persistence is
// enabled for the retail programs with corroborated save routines. A
// negative entry is not a claim that every PCB revision has an empty U2.
// See docs/accuracy.md for the board trace and retail evidence.
struct CartProfile {
    size_t main_size;
    uint32_t main_crc;
    bool expose_save_ram;
    size_t data_size = 0;
    uint32_t data_crc = 0;
    bool empty_high_socket = false;
};

constexpr CartProfile kRetail[] = {
    {0x100000, 0x2F6E7CE1, false},                        // F001 Formosa Duel
    {0x200000, 0xA9755FE5, false, 0x080000, 0xE2A98A7A}, // F002 Sango Fighter
    {0x200000, 0xD0CF427D, true, 0, 0, true},             // F003 The Son of Evil
    {0x200000, 0xD1718CC0, false},                        // F004 Speedy Dragon
    {0x200000, 0x15660183, true},                         // F005 Taiwanese Baseball
    {0x200000, 0xF7CD08B9, false},                        // F006 Journey to the Laugh
    {0x200000, 0x17BFA13E, true, 0x100000, 0xDF4E6CE2},   // F007 Super Dragon Force
    {0x100000, 0xC877284F, true},                         // F008 Monopoly
    {0x200000, 0xB512FCF8, false},                        // F009 Gambling Lord
    {0x100000, 0x1437FF30, false},                        // F010 Magical Pool
    {0x080000, 0x32546E05, false},                        // F011 Boom Zoo
    {0x200000, 0xA3469172, true},                         // F012 Rebel Star
};

// FRC prescalers are per-mode assumptions; only mode 0 uses a nominal
// one-second period at the modeled 68000 clock.
constexpr uint32_t frc_unit(uint8_t mode) {
    return mode == 0 ? timing::MAIN_HZ : mode == 0xF ? 9040u : 1024u;
}

uint32_t read_be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | p[3];
}

void swap_words(std::vector<uint8_t>& v) {
    for (size_t i = 0; i + 1 < v.size(); i += 2)
        std::swap(v[i], v[i + 1]);
}

size_t next_pow2(size_t n) {
    size_t p = 1;
    while (p < n)
        p <<= 1;
    return p;
}

const CartProfile* find_profile(const uint8_t* image, size_t size) {
    for (;;) {
        const uint32_t crc = crc32(image, size);
        for (const auto& p : kRetail)
            if (p.main_size == size && p.main_crc == crc)
                return &p;
        // Accept exact mirrored overdumps (e.g. Magical Pool). No trimming
        // of arbitrary padding or selection based on a matching prefix.
        if ((size != 0x200000 && size != 0x100000) ||
            std::memcmp(image, image + size / 2, size / 2) != 0)
            break;
        size /= 2;
    }
    return nullptr;
}

// A separate chip can have been dumped with a different byte order. A
// mirrored overdump is acceptable only if both copies really match.
bool normalize_data(std::vector<uint8_t>& image, const CartProfile& p) {
    if (image.size() != p.data_size &&
        !(p.data_size == 0x080000 && image.size() == 0x100000 &&
          std::equal(image.begin(), image.begin() + p.data_size,
                     image.begin() + p.data_size)))
        return false;
    if (crc32(image.data(), p.data_size) == p.data_crc)
        return true;
    swap_words(image);
    if (crc32(image.data(), p.data_size) == p.data_crc)
        return true;
    swap_words(image);
    return false;
}

bool find_companion(const std::string& path, const CartProfile* profile,
                    std::vector<uint8_t>& data) {
    const auto slash = path.find_last_of("/\\");
    const std::string dir = path.substr(0, slash == std::string::npos ? 0 : slash + 1);
    const auto dot = path.find_last_of('.');
    const std::string stem = path.substr(0, dot < dir.size() ? std::string::npos : dot);
    // Names are discovery hints only. Neither the basename of U5 nor the
    // order of the candidates determines whether we attach anything.
    const std::string candidates[] = {
        stem + ".dat", stem + " (Data).bin", dir + "08007.1", dir + "08007.1.bin",
        dir + "08002.bin", dir + "08002 (Taiwan).bin",
        dir + "Super-Dragon-Force_DAT_EN.bin", dir + "Super Dragon Force (Taiwan) (Data).bin",
    };
    // Without a verified program identity, only check basename-matched
    // hints. A chip dump elsewhere in the directory may be unrelated.
    const size_t count = profile ? sizeof(candidates) / sizeof(candidates[0]) : 2;
    for (size_t i = 0; i < count; ++i) {
        std::ifstream in(candidates[i], std::ios::binary | std::ios::ate);
        if (!in)
            continue;
        const auto size = in.tellg();
        if (!profile) {
            if (size == 0x080000 || size == 0x100000)
                return true; // Report the hint; never read or attach it.
            continue;
        }
        if (size != static_cast<std::streamoff>(profile->data_size) &&
            !(profile->data_size == 0x080000 && size == 0x100000))
            continue;
        data.resize(static_cast<size_t>(size));
        if (in.seekg(0) && in.read(reinterpret_cast<char*>(data.data()), data.size()) &&
            normalize_data(data, *profile))
            return true;
    }
    return false;
}

} // namespace

Bus::Bus() {
    u5_.assign(kRomWindow, 0xFF);
    sram_.fill(0xFF);
}

bool Bus::set_cartridge(std::vector<uint8_t> image, std::string* error,
                        const std::string& path, CartDataPolicy policy, std::string* warning) {
    if (warning) warning->clear();
    if (image.size() < 0x100) {
        if (error) *error = "cartridge image is too small";
        return false;
    }
    if (image.size() & 1) {
        if (error) *error = "cartridge image has an odd byte length";
        return false;
    }
    if (image.size() > 2 * kRomWindow) {
        if (error) *error = "cartridge image exceeds the supported 4 MiB ROM window";
        return false;
    }

    // Most dumps are stored with each 68000 word byte-swapped.  Score the
    // first 64 vector-table longwords both ways; valid vectors are even and
    // live in the 24-bit address space.
    auto vector = [&](size_t pos, bool swapped) {
        uint8_t w[4];
        for (size_t k = 0; k < 4; ++k)
            w[k] = image[(pos + k) ^ static_cast<size_t>(swapped)];
        return read_be32(w);
    };
    auto score = [&](bool swapped) {
        int good = 0;
        for (int i = 0; i < 64; ++i) {
            const uint32_t v = vector(static_cast<size_t>(i) * 4, swapped);
            if ((v & 1) == 0 && (v >> 24) == 0)
                ++good;
        }
        return good;
    };
    const int direct_score = score(false);
    const int swapped_score = score(true);
    const uint32_t direct_ssp = vector(0, false);
    const uint32_t swapped_ssp = vector(0, true);
    const bool direct_ssp_ok = direct_ssp >= 0xFC0000 && direct_ssp <= 0xFFFFFF;
    const bool swapped_ssp_ok = swapped_ssp >= 0xFC0000 && swapped_ssp <= 0xFFFFFF;

    bool swap = false;
    if (swapped_ssp_ok != direct_ssp_ok)
        swap = swapped_ssp_ok;
    else if (swapped_score != direct_score)
        swap = swapped_score > direct_score;

    if (swap)
        swap_words(image);

    const size_t main_size = std::min(kRomWindow, image.size());
    const CartProfile* profile = find_profile(image.data(), main_size);
    std::vector<uint8_t> data;
    if (image.size() > main_size) {
        data.assign(image.begin() + main_size, image.end());
        image.resize(main_size);
        if (profile && (!profile->data_size || !normalize_data(data, *profile))) {
            if (policy == CartDataPolicy::Verify) {
                if (error) *error = "combined cartridge data ROM does not match its program ROM. "
                                    "For intentional patches only, enable Allow Unverified Combined ROM Data.";
                return false;
            }
            if (warning) *warning = "Loading unverified combined cartridge data with generic mapping.";
            profile = nullptr;
        }
    } else if (profile && profile->data_size &&
               (path.empty() || !find_companion(path, profile, data))) {
        if (error) *error = "split cartridge is missing its matching data ROM";
        return false;
    } else if (!profile && main_size == kRomWindow && warning && !path.empty() &&
               find_companion(path, nullptr, data)) {
        *warning = "Possible split cartridge: unrecognized program ROM; no data ROM attached. "
                   "Use a combined image if these files belong together.";
    }

    // Retain the old padded representation for v7 fingerprints. Sango's
    // distributed 3 MiB image has two identical 512 KiB halves of U6.
    if (profile && profile->data_size == 0x080000 && data.size() == 0x080000) {
        data.resize(0x100000);
        std::memcpy(data.data() + 0x080000, data.data(), 0x080000);
    }
    if (!data.empty())
        data.resize(next_pow2(data.size()), 0xFF);
    image.resize(kRomWindow, 0xFF);
    if (kRomWindow % main_size == 0)
        for (size_t off = main_size; off < kRomWindow; off += main_size)
            std::memcpy(image.data() + off, image.data(), main_size);

    u5_ = std::move(image);
    u6_ = std::move(data);
    u6_mask_ = u6_.empty() ? 0 : static_cast<uint32_t>(u6_.size() - 1);
    // A21 selects U6 on the traced two-socket board; the high window
    // retains A19 rather than starting at offset zero within the chip.
    // Keep the legacy high alias for unclassified boards.
    high_u6_offset_ = profile && profile->data_size ? kHighCart & u6_mask_ : 0;
    high_socket_empty_ = profile && profile->empty_high_socket;
    cart_present_ = true;
    cart_word_swapped_ = swap;
    expose_save_ram_ = !profile || profile->expose_save_ram;
    sram_.fill(0xFF);
    lock_addr_ = 0x7F;
    lock_ram_.fill(0);
    update_cart_fingerprint(profile && profile->data_size < u6_.size()
                                ? profile->data_size : 0);
    return true;
}

void Bus::set_bios(const std::vector<uint8_t>& boot68k,
                   const std::vector<uint8_t>& sound1,
                   const std::vector<uint8_t>& sound2,
                   const std::vector<uint8_t>& key6650) {
    boot68k_ = boot68k;
    boot68k_.resize(0x1000, 0xFF);
    sound_boot_image_.clear();
    sound_boot_image_.insert(sound_boot_image_.end(), sound1.begin(), sound1.end());
    sound_boot_image_.insert(sound_boot_image_.end(), sound2.begin(), sound2.end());
    key6650_.fill(0xFF);
    std::copy_n(key6650.begin(), std::min<size_t>(key6650.size(), key6650_.size()),
                key6650_.begin());
}

void Bus::update_cart_fingerprint(size_t legacy_data_size) {
    uint64_t h = 1469598103934665603ULL;
    for (uint8_t b : u5_) { h ^= b; h *= 1099511628211ULL; }
    legacy_cart_fingerprint_ = 0;
    for (size_t i = 0; i < u6_.size(); ++i) {
        if (i == legacy_data_size && i != 0)
            legacy_cart_fingerprint_ = h ^ static_cast<uint64_t>(u5_.size() + i);
        h ^= u6_[i];
        h *= 1099511628211ULL;
    }
    cart_fingerprint_ = h ^ static_cast<uint64_t>(u5_.size() + u6_.size());
}

void Bus::reset() {
    wram_.fill(0);
    overlay_ = 0;
    irq_mask_ = 0;
    vblank_latch_ = line_latch_ = raster_latch_ = false;
    frc_latch_ = mailbox_latch_ = false;
    current_irq_level_ = 0;
    irq_changed_ = false;
    frc_ctrl_ = frc_reload_ = frc_value_ = 0;
    frc_sub_ = 0;
    machine_frame_ = 0;
    egg_ = 0;
    dma_[0] = DmaChannel{};
    dma_[1] = DmaChannel{};
    xfer_ = DmaTransfer{};
    suspended_ = SuspendedHost{};
    pending_video_ = PendingVideo{};
    dma_start_pending_ = false;
    cpu_executing_ = false;
    line_ = -1;
    line_cpu_cycles_ = 0;
    // The traced cartridge has no reset connection to UM6650. A warm
    // console reset leaves the cartridge's scratch RAM and index alone,
    // just as it leaves the separate battery SRAM alone.
    ppu_.reset();
    apu_.reset(sound_boot_image_);
    joypad_.reset();
    apu_.set_inputs(joypad_);
    m68k_set_irq(0);
}

uint8_t Bus::read_lockout(uint32_t addr) {
    if (!cart_present_)
        return 0xFF;
    if (addr & 2)
        return lock_addr_;
    const uint8_t a = lock_addr_ & 0x7F;
    if (a >= 0x20 && a < 0x30)
        return key6650_[a - 0x20];
    if (a >= 0x40 && a < 0x60)
        return lock_ram_[a - 0x40];
    return 0;
}

void Bus::write_lockout(uint32_t addr, uint8_t value) {
    if (!cart_present_)
        return;
    if (addr & 2) {
        lock_addr_ = value & 0x7F;
        return;
    }
    const uint8_t a = lock_addr_ & 0x7F;
    if (a >= 0x40 && a < 0x60)
        lock_ram_[a - 0x40] = value;
}

inline uint8_t Bus::cart_read8(uint32_t addr) const {
    if (addr < 0x200000)
        return u5_[addr & 0x1FFFFF];
    if (addr < 0x400000) {
        if (u6_.empty())
            return 0xFF;
        return u6_[addr & u6_mask_];
    }
    if (addr >= kHighCart && addr < 0xFC0000) {
        const uint32_t off = addr - kHighCart;
        if (!u6_.empty())
            return u6_[(off + high_u6_offset_) & u6_mask_];
        return high_socket_empty_ ? 0xFF : u5_[off];
    }
    return 0xFF;
}

inline uint16_t Bus::cart_read16(uint32_t addr) const {
    // The bus already removed A0, so a word never straddles a window or
    // a chip mirror. Mask the index once and read the adjacent bytes.
    if (addr < 0x200000)
        return static_cast<uint16_t>((u5_[addr] << 8) | u5_[addr + 1]);
    if (addr < 0x400000) {
        if (u6_.empty())
            return 0xFFFF;
        const uint32_t off = addr & u6_mask_;
        return static_cast<uint16_t>((u6_[off] << 8) | u6_[off + 1]);
    }
    // The only remaining caller is the high cartridge window.
    const uint32_t off = addr - kHighCart;
    if (!u6_.empty()) {
        const uint32_t data = (off + high_u6_offset_) & u6_mask_;
        return static_cast<uint16_t>((u6_[data] << 8) | u6_[data + 1]);
    }
    return high_socket_empty_ ? 0xFFFF : static_cast<uint16_t>((u5_[off] << 8) | u5_[off + 1]);
}

uint16_t Bus::read_host_word(uint32_t offset) {
    switch (offset & 0x3E) {
    case 0x04:
        return static_cast<uint16_t>((apu_.mailbox_c() << 8) | apu_.mailbox_d());
    case 0x0C: {
        const uint8_t a = apu_.mailbox_a();
        mailbox_latch_ = false;
        update_irq();
        return static_cast<uint16_t>((a << 8) | a);
    }
    case 0x10:
        return static_cast<uint16_t>((irq_mask_ << 8) | irq_mask_);
    case 0x14:
        return frc_ctrl_;
    case 0x16:
        return frc_reload_;
    case 0x18: {
        // The free-running counter is an independent 16-bit CPU_CLK counter.
        // It is derived from the machine time base rather than the timer's
        // down-counter: software reads it as an entropy source (the RNG
        // seed and per-call mixers), and it is read before the timer is
        // programmed.  Reading it also releases the level-3 timer latch.
        const uint64_t line = static_cast<uint64_t>(std::max(0, line_));
        const uint64_t cycles = machine_frame_ *
                                    static_cast<uint64_t>(PPU::TOTAL_LINES) *
                                    static_cast<uint64_t>(CPU_CYCLES_PER_LINE) +
                                line * static_cast<uint64_t>(CPU_CYCLES_PER_LINE) +
                                static_cast<uint64_t>(std::max(0, line_cpu_cycles_));
        const uint16_t v = static_cast<uint16_t>(cycles);
        frc_latch_ = false;
        update_irq();
        return v;
    }
    case 0x1C:
        return static_cast<uint16_t>(overlay_ & 0x0F);
    default:
        break;
    }

    const uint32_t off = offset & 0x3F;
    if (off >= 0x20) {
        const int ch = (off >= 0x30) ? 1 : 0;
        const uint32_t reg = off & 0x0F;
        switch (reg) {
        case 0x0: return static_cast<uint16_t>(dma_[ch].src >> 16);
        case 0x2: return static_cast<uint16_t>(dma_[ch].src & 0xFFFF);
        case 0x4: return static_cast<uint16_t>(dma_[ch].dst >> 16);
        case 0x6: return static_cast<uint16_t>(dma_[ch].dst & 0xFFFF);
        case 0x8: return dma_[ch].count;
        case 0xA: return dma_[ch].ctrl;
        default: return 0;
        }
    }
    return 0;
}

void Bus::write_overlay(uint16_t value) {
    uint16_t next = overlay_;
    next = static_cast<uint16_t>((next & 0x000A) | (value & 0x0005));
    next |= static_cast<uint16_t>(value & 0x000A);
    overlay_ = next;
    apu_.set_cpu_running((overlay_ & 1) != 0);
}

void Bus::write_host_word(uint32_t offset, uint16_t value) {
    const uint32_t off = offset & 0x3E;
    switch (off) {
    case 0x0A:
        apu_.command_from_68k();
        return;
    case 0x10:
        irq_mask_ = static_cast<uint8_t>(value & 0xFF);
        update_irq();
        return;
    case 0x14:
        frc_ctrl_ = value;
        if ((value >> 8) == 0xA2 || value == 0xA300) {
            frc_value_ = frc_reload_;
            frc_sub_ = 0;
        }
        return;
    case 0x16:
        frc_reload_ = value;
        return;
    case 0x18:
        return;
    case 0x1C:
        write_overlay(value);
        return;
    default:
        break;
    }

    const uint32_t doff = offset & 0x3F;
    if (doff >= 0x20) {
        const int ch = (doff >= 0x30) ? 1 : 0;
        const uint32_t reg = doff & 0x0F;
        switch (reg) {
        case 0x0: dma_[ch].src = (dma_[ch].src & 0x0000FFFF) | (static_cast<uint32_t>(value) << 16); break;
        case 0x2: dma_[ch].src = (dma_[ch].src & 0xFFFF0000) | value; break;
        case 0x4: dma_[ch].dst = (dma_[ch].dst & 0x0000FFFF) | (static_cast<uint32_t>(value) << 16); break;
        case 0x6: dma_[ch].dst = (dma_[ch].dst & 0xFFFF0000) | value; break;
        case 0x8: dma_[ch].count = value; break;
        case 0xA:
            dma_[ch].ctrl = value;
            if ((value & 0x8800) && !dma_busy())
                start_host_dma(ch);
            break;
        default: break;
        }
    }
}

void Bus::write_host_byte(uint32_t offset, uint8_t value, bool odd) {
    const uint32_t off = offset & 0x3F;
    if (off == 0x0A) {
        apu_.command_from_68k();
        return;
    }
    if (off == 0x10 || off == 0x11) {
        // The mask is an eight-bit register mirrored on both lanes.
        irq_mask_ = value;
        update_irq();
        return;
    }
    if (off == 0x1C || off == 0x1D) {
        uint16_t v = overlay_;
        if (odd)
            v = static_cast<uint16_t>((v & 0xFF00) | value);
        else
            v = static_cast<uint16_t>((v & 0x00FF) | (value << 8));
        write_overlay(static_cast<uint16_t>(v & 0x0F));
        return;
    }
    if (off == 0x14 || off == 0x15) {
        uint16_t v = frc_ctrl_;
        if (odd)
            v = static_cast<uint16_t>((v & 0xFF00) | value);
        else
            v = static_cast<uint16_t>((v & 0x00FF) | (value << 8));
        frc_ctrl_ = v;
        if ((v >> 8) == 0xA2 || v == 0xA300) {
            frc_value_ = frc_reload_;
            frc_sub_ = 0;
        }
        return;
    }
    if (off == 0x16 || off == 0x17) {
        uint16_t v = frc_reload_;
        if (odd)
            v = static_cast<uint16_t>((v & 0xFF00) | value);
        else
            v = static_cast<uint16_t>((v & 0x00FF) | (value << 8));
        frc_reload_ = v;
        return;
    }
    if (off >= 0x20) {
        const int ch = (off >= 0x30) ? 1 : 0;
        const uint32_t reg = off & 0x0F;
        uint16_t merged = 0;
        switch (reg) {
        case 0x0: merged = static_cast<uint16_t>(dma_[ch].src >> 16); break;
        case 0x2: merged = static_cast<uint16_t>(dma_[ch].src & 0xFFFF); break;
        case 0x4: merged = static_cast<uint16_t>(dma_[ch].dst >> 16); break;
        case 0x6: merged = static_cast<uint16_t>(dma_[ch].dst & 0xFFFF); break;
        case 0x8: merged = dma_[ch].count; break;
        case 0xA: merged = dma_[ch].ctrl; break;
        default: return;
        }
        if (odd)
            merged = static_cast<uint16_t>((merged & 0xFF00) | value);
        else
            merged = static_cast<uint16_t>((merged & 0x00FF) | (value << 8));
        switch (reg) {
        case 0x0: dma_[ch].src = (dma_[ch].src & 0x0000FFFF) | (static_cast<uint32_t>(merged) << 16); break;
        case 0x2: dma_[ch].src = (dma_[ch].src & 0xFFFF0000) | merged; break;
        case 0x4: dma_[ch].dst = (dma_[ch].dst & 0x0000FFFF) | (static_cast<uint32_t>(merged) << 16); break;
        case 0x6: dma_[ch].dst = (dma_[ch].dst & 0xFFFF0000) | merged; break;
        case 0x8: dma_[ch].count = merged; break;
        case 0xA:
            dma_[ch].ctrl = merged;
            // A control write triggers only when its low byte is written, so
            // a high-byte write followed by a low-byte write starts one burst.
            if (odd && (merged & 0x8800) && !dma_busy())
                start_host_dma(ch);
            break;
        default: break;
        }
    }
}

uint16_t Bus::read_video_word(uint32_t index) {
    return ppu_.read_reg(index);
}

void Bus::write_video_word(uint32_t index, uint16_t value) {
    ppu_.write_reg(index, value);
    if (index != 0x0F || !(value & 0x8000))
        return;
    if (dma_busy()) {
        // A host transfer writing the eight sprite-DMA registers ends with
        // $F0001E.  Snapshot them now; the sprite command runs under the
        // same grant before the next host unit can overwrite the registers.
        // A trigger during an active sprite command is also remembered; the
        // UM6619 keeps one pending command and takes the latest registers.
        pending_video_.valid = true;
        for (uint32_t i = 0; i < 8; ++i)
            pending_video_.regs[i] = ppu_.read_reg(0x08u + i);
        return;
    }
    start_video_dma();
}

uint8_t Bus::read8(uint32_t addr) {
    addr &= 0x00FFFFFF;

    if (low_overlay() && addr < 0x1000)
        return boot68k_[addr];
    if (high_overlay() && addr >= kHighCart && addr < 0xF81000)
        return boot68k_[addr - kHighCart];

    // Work RAM is the most frequent 68000 target and has no other region
    // above it.  Keep it ahead of the peripheral and VRAM decode chains.
    if (addr >= kWorkRamBase)
        return wram_[addr & 0xFFFF];

    if (addr < 0x400000 || (addr >= kHighCart && addr < 0xFC0000))
        return cart_read8(addr);

    if (addr >= kSramBase && addr < kSramBase + 0x10000) {
        if (!cart_present_ || (addr & 1) == 0)
            return 0xFF;
        const uint32_t index = ((addr - kSramBase) >> 1) & 0x7FFF;
        return sram_[index];
    }

    if (addr >= kSoundBase && addr < kSoundBase + 0x10000) {
        stall_cpu(3);
        const uint16_t off = static_cast<uint16_t>(addr - kSoundBase);
        // $0200-$0203 are RAM too: retail 6502 drivers poll $0402/$0403,
        // invert the serial bytes and store them here for the 68000.
        return apu_.host_read(off);
    }

    if (addr >= kHostBase && addr < kHostBase + 0x40) {
        const uint16_t word = read_host_word(addr - kHostBase);
        return (addr & 1) ? static_cast<uint8_t>(word & 0xFF)
                          : static_cast<uint8_t>(word >> 8);
    }

    if ((addr & 0xFFFFFFFCu) == 0xEB0D00u)
        return (addr & 1) ? read_lockout(addr - 0xEB0D00) : 0xFF;

    if (addr == 0xE90B3C || addr == 0xE90B3D) {
        const uint16_t v = egg_;
        return (addr & 1) ? static_cast<uint8_t>(v & 0xFF)
                          : static_cast<uint8_t>(v >> 8);
    }

    if (addr >= kVideoRegs && addr < 0xF00200) {
        const uint32_t index = (addr - kVideoRegs) >> 1;
        if (index == 0x02)
            update_hpos();   // derived from the elapsed machine phase
        const uint16_t v = read_video_word(index);
        return static_cast<uint8_t>((addr & 1) ? v : v >> 8);
    }

    if (addr >= kPalette && addr < kPalette + 0x200) {
        const uint16_t v = ppu_.read_palette((addr - kPalette) >> 1);
        return static_cast<uint8_t>((addr & 1) ? v : v >> 8);
    }

    if (addr >= kVram && addr < kVram + 0x20000)
        return ppu_.read_vram_byte(addr - kVram);

    return 0xFF;
}

uint16_t Bus::read16(uint32_t addr) {
    // A word cycle puts A[23:1] on the bus and uses both byte lanes.
    // Musashi checks odd CPU operands before issuing a cycle; DMA's full
    // programmed pointers still drive stepping, wrap tests and writeback.
    addr &= 0x00FFFFFE;

    if (low_overlay() && addr < 0x1000)
        return static_cast<uint16_t>((boot68k_[addr] << 8) | boot68k_[addr + 1]);
    if (high_overlay() && addr >= kHighCart && addr < 0xF81000)
        return static_cast<uint16_t>((boot68k_[addr - kHighCart] << 8) |
                                     boot68k_[addr - kHighCart + 1]);

    if (addr >= kWorkRamBase) {
        const uint32_t off = addr & 0xFFFF;
        return static_cast<uint16_t>((wram_[off] << 8) | wram_[(off + 1) & 0xFFFF]);
    }

    if (addr < 0x400000 || (addr >= kHighCart && addr < 0xFC0000))
        return cart_read16(addr);

    if (addr >= kSramBase && addr < kSramBase + 0x10000) {
        if (!cart_present_)
            return 0xFFFF;
        const uint32_t index = ((addr - kSramBase) >> 1) & 0x7FFF;
        return static_cast<uint16_t>(0xFF00 | sram_[index]);
    }

    if (addr >= kSoundBase && addr < kSoundBase + 0x10000) {
        stall_cpu(6);
        const uint16_t off = static_cast<uint16_t>(addr - kSoundBase);
        return static_cast<uint16_t>((apu_.host_read(off) << 8) |
                                     apu_.host_read(static_cast<uint16_t>(off + 1)));
    }

    if (addr >= kHostBase && addr < kHostBase + 0x40)
        return read_host_word(addr - kHostBase);

    if ((addr & 0xFFFFFFFCu) == 0xEB0D00u)
        return static_cast<uint16_t>(0xFF00 | read_lockout(addr - 0xEB0D00));

    if (addr == 0xE90B3C)
        return egg_;

    if (addr >= kVideoRegs && addr < 0xF00200) {
        const uint32_t index = (addr - kVideoRegs) >> 1;
        if (index == 0x02)
            update_hpos();
        return read_video_word(index);
    }

    if (addr >= kPalette && addr < kPalette + 0x200)
        return ppu_.read_palette((addr - kPalette) >> 1);

    if (addr >= kVram && addr < kVram + 0x20000)
        return ppu_.read_vram(addr - kVram);

    return 0xFFFF;
}

uint32_t Bus::read32(uint32_t addr) {
    const uint32_t hi = read16(addr);
    const uint32_t lo = read16(addr + 2);
    return (hi << 16) | lo;
}

void Bus::write8(uint32_t addr, uint8_t value) {
    addr &= 0x00FFFFFF;

    if (addr >= kWorkRamBase) {
        wram_[addr & 0xFFFF] = value;
        return;
    }

    if (addr < 0x400000 || (addr >= kHighCart && addr < 0xFC0000))
        return;  // mask ROM

    if (addr >= kSramBase && addr < kSramBase + 0x10000) {
        if (cart_present_ && (addr & 1))
            sram_[((addr - kSramBase) >> 1) & 0x7FFF] = value;
        return;
    }

    if (addr >= kSoundBase && addr < kSoundBase + 0x10000) {
        stall_cpu(3);
        apu_.host_write(static_cast<uint16_t>(addr - kSoundBase), value);
        return;
    }

    if (addr >= kHostBase && addr < kHostBase + 0x40) {
        write_host_byte(addr - kHostBase, value, (addr & 1) != 0);
        return;
    }

    if ((addr & 0xFFFFFFFCu) == 0xEB0D00u) {
        if (addr & 1)
            write_lockout(addr - 0xEB0D00, value);
        return;
    }

    if (addr == 0xE90B3C || addr == 0xE90B3D) {
        if (addr & 1)
            egg_ = static_cast<uint16_t>((egg_ & 0xFF00) | value);
        else
            egg_ = static_cast<uint16_t>((egg_ & 0x00FF) | (value << 8));
        return;
    }

    if (addr >= kVideoRegs && addr < 0xF00200) {
        const uint32_t index = (addr - kVideoRegs) >> 1;
        uint16_t v = read_video_word(index);
        if (addr & 1)
            v = static_cast<uint16_t>((v & 0xFF00) | value);
        else
            v = static_cast<uint16_t>((v & 0x00FF) | (value << 8));
        write_video_word(index, v);
        return;
    }

    if (addr >= kPalette && addr < kPalette + 0x200) {
        const uint32_t index = (addr - kPalette) >> 1;
        uint16_t v = ppu_.read_palette(index);
        if (addr & 1)
            v = static_cast<uint16_t>((v & 0xFF00) | value);
        else
            v = static_cast<uint16_t>((v & 0x00FF) | (value << 8));
        ppu_.write_palette(index, v);
        return;
    }

    if (addr >= kVram && addr < kVram + 0x20000) {
        ppu_.write_vram_byte(addr - kVram, value);
        return;
    }

}

void Bus::write16(uint32_t addr, uint16_t value) {
    addr &= 0x00FFFFFE;

    if (addr >= kWorkRamBase) {
        const uint32_t off = addr & 0xFFFF;
        wram_[off] = static_cast<uint8_t>(value >> 8);
        wram_[(off + 1) & 0xFFFF] = static_cast<uint8_t>(value & 0xFF);
        return;
    }

    if (addr < 0x400000 || (addr >= kHighCart && addr < 0xFC0000))
        return;

    if (addr >= kSramBase && addr < kSramBase + 0x10000) {
        if (cart_present_)
            sram_[((addr - kSramBase) >> 1) & 0x7FFF] = static_cast<uint8_t>(value & 0xFF);
        return;
    }

    if (addr >= kSoundBase && addr < kSoundBase + 0x10000) {
        stall_cpu(6);
        const uint16_t off = static_cast<uint16_t>(addr - kSoundBase);
        apu_.host_write(off, static_cast<uint8_t>(value >> 8));
        apu_.host_write(static_cast<uint16_t>(off + 1), static_cast<uint8_t>(value & 0xFF));
        return;
    }

    if (addr >= kHostBase && addr < kHostBase + 0x40) {
        write_host_word(addr - kHostBase, value);
        return;
    }

    if ((addr & 0xFFFFFFFCu) == 0xEB0D00u) {
        write_lockout(addr - 0xEB0D00, static_cast<uint8_t>(value & 0xFF));
        return;
    }

    if (addr == 0xE90B3C) {
        egg_ = value;
        return;
    }

    if (addr >= kVideoRegs && addr < 0xF00200) {
        write_video_word((addr - kVideoRegs) >> 1, value);
        return;
    }

    if (addr >= kPalette && addr < kPalette + 0x200) {
        ppu_.write_palette((addr - kPalette) >> 1, value);
        return;
    }

    if (addr >= kVram && addr < kVram + 0x20000) {
        ppu_.write_vram(addr - kVram, value);
        return;
    }

}

void Bus::write32(uint32_t addr, uint32_t value) {
    write16(addr, static_cast<uint16_t>(value >> 16));
    write16(addr + 2, static_cast<uint16_t>(value & 0xFFFF));
}

void Bus::start_line_events() {
    // Every event here is tied to the instant the beam enters this line.
    // Keeping it separate from begin_line() lets advance_machine() apply
    // the event at the exact machine clock even when an instruction or DMA
    // transfer began on the previous line.
    const int line = line_;
    ppu_.set_vpos(line);
    update_hpos();

    // The beam enters VBlank on line 240 in both display heights.
    ppu_.set_vblank(line >= PPU::SCREEN_HEIGHT);

    if (line == PPU::SCREEN_HEIGHT) {
        vblank_latch_ = true;
        apu_.vblank_nmi((irq_mask_ & 0x80) != 0);
        frc_vblank_tick();
    }

    if (line >= 1 && line < PPU::SCREEN_HEIGHT)
        line_latch_ = true;

    const uint16_t on = ppu_.raster_on();
    const uint16_t off = ppu_.raster_off();
    if ((on & 0x8000) && ((line & 0xFF) == (on & 0xFF)))
        raster_latch_ = true;
    if ((off & 0x8000) && ((line & 0xFF) == (off & 0xFF)))
        raster_latch_ = false;

    update_irq();
}

void Bus::enter_next_line() {
    line_ = (line_ + 1) % PPU::TOTAL_LINES;
    line_cpu_cycles_ = 0;
    start_line_events();
    // The crossing wins ties with a CPU or DMA transfer at this clock.
    // Apply the same ordering on wrap, including frame parity and the ROZ
    // and sprite-mask state that must be ready before rendering line zero.
    if (rendering_) {
        if (line_ == 0) {
            ppu_.end_frame();
            ppu_.capture_frame_start();
        } else if (line_ < PPU::SCREEN_HEIGHT) {
            ppu_.render_line(line_);
        }
    }
}

void Bus::begin_line(int line) {
    // Normally advance_machine() has already entered this line. Preserve
    // any CPU overrun into it. The first line after reset (and direct
    // entry from tests) needs its phase and latches established here.
    if (line_ == line)
        return;
    line_ = line;
    line_cpu_cycles_ = 0;
    start_line_events();
}

void Bus::update_hpos() {
    ppu_.set_hpos(beam_hpos());
}

int Bus::beam_hpos() const {
    // Convert elapsed CPU clocks to the modeled dot counter. H320 keeps
    // its active-dot clock for the first 70 blanking dots, then slows down.
    const int mclk = line_cpu_cycles_ * timing::MASTER_PER_MAIN;
    if (ppu_.video_flags() & 0x0100) {
        if (mclk < timing::H320_FAST_END)
            return mclk / timing::H320_MASTER_PER_FAST_DOT;
        return std::min(timing::H320_DOTS - 1, timing::H320_FAST_DOTS +
            (mclk - timing::H320_FAST_END) / timing::H256_MASTER_PER_DOT);
    }
    return std::min(timing::H256_DOTS - 1, mclk / timing::H256_MASTER_PER_DOT);
}

void Bus::advance_machine(int cycles) {
    // Split at scanline boundaries so the beam, line/IRQ latches and the
    // frame-counter tick become visible when their machine clock elapses,
    // not when the outer render loop next reaches the line.  Almost every
    // instruction advance stays inside one line, so that case is a single
    // branch and two adds; the loop is only for a crossing.
    if (cycles <= 0)
        return;
    const int first_room = CPU_CYCLES_PER_LINE - line_cpu_cycles_;
    if (cycles < first_room) {
        frc_step(cycles);
        apu_.advance_cpu_clocks(cycles);
        service_apu();
        line_cpu_cycles_ += cycles;
        return;
    }
    while (cycles > 0) {
        const int room = CPU_CYCLES_PER_LINE - line_cpu_cycles_;
        const int step = cycles < room ? cycles : room;
        frc_step(step);
        apu_.advance_cpu_clocks(step);
        service_apu();
        line_cpu_cycles_ += step;
        cycles -= step;
        if (line_cpu_cycles_ >= CPU_CYCLES_PER_LINE)
            enter_next_line();
    }
}

void Bus::advance_cpu_cycles(int cycles) {
    if (cycles <= 0)
        return;

    // Without a bus master there is no transfer phase to schedule.
    if (!xfer_.active) {
        advance_machine(cycles);
        return;
    }

    // A bus master owns the machine time in a transfer: the CPU is halted
    // and each read/write phase becomes visible when its clocks elapse.
    while (cycles > 0) {
        if (xfer_.active && xfer_.timer == 0) {
            dma_event();
            continue;
        }
        int step = cycles;
        if (xfer_.active && xfer_.timer < step)
            step = xfer_.timer;
        advance_machine(step);
        cycles -= step;
        if (xfer_.active) {
            xfer_.timer -= step;
            if (xfer_.timer == 0)
                dma_event();
        }
    }
}

void Bus::service_apu() {
    if (apu_.take_mailbox_irq()) {
        mailbox_latch_ = true;
        update_irq();
    }
}

void Bus::stall_cpu(int cycles) {
    // A sound-RAM access waits behind the shared-RAM arbiter.  The wait is
    // elapsed machine time: the beam, free-running counter and sound CPU
    // advance now, before the instruction can observe any of them.  The
    // 68000 loses the same number of clocks from its instruction budget.
    if (cycles <= 0 || xfer_.active)
        return;
    advance_cpu_cycles(cycles);
    m68k_modify_timeslice(-cycles);
}

void Bus::stop_cpu_after_instruction() {
    const int remaining = m68k_cycles_remaining();
    if (remaining > 0)
        m68k_modify_timeslice(-remaining);
}

int Bus::frc_cycles_to_event() const {
    if (!frc_enabled() || frc_ctrl_ == 0xA300)
        return -1;
    const uint8_t mode = frc_ctrl_ & 0x0F;
    const uint32_t unit = frc_unit(mode);
    if (frc_sub_ >= unit)
        return 1;
    return static_cast<int>(unit - frc_sub_);
}

int Bus::next_line_wake_distance() const {
    // Machine time still has to advance through every rendered line, so the
    // next boundary is the useful scheduling point.  start_line_events()
    // decides then whether any source actually raises an interrupt.
    return CPU_CYCLES_PER_LINE - line_cpu_cycles_;
}

int Bus::cycles_to_next_wake_event() const {
    int best = 1 << 30;
    const int frc = frc_cycles_to_event();
    if (frc > 0 && frc < best)
        best = frc;
    const int line = next_line_wake_distance();
    if (line > 0 && line < best)
        best = line;
    // The 65C02 can assert the mailbox interrupt at an arbitrary instruction
    // boundary.  It is not practical to predict that from the 68000 side, so
    // only while the sound CPU is actually able to write do we bound the
    // advance.  This keeps the stopped-CPU path event-driven for the FRC,
    // raster, vblank and timer sources while preserving mailbox latency.
    if (apu_.cpu_running() && !apu_.cpu_stopped())
        best = std::min(best, 16);
    if (best <= 0)
        best = 1;
    return best;
}

bool Bus::frc_enabled() const {
    if (frc_ctrl_ == 0xA300)
        return true;
    const uint8_t mode = frc_ctrl_ & 0x0F;
    return (frc_ctrl_ >> 8) == 0xA2 && (mode == 0x0 || mode == 0x1 || mode == 0xF);
}

void Bus::frc_step(int cycles) {
    if (!frc_enabled() || frc_ctrl_ == 0xA300)
        return;
    const uint8_t mode = frc_ctrl_ & 0x0F;
    const uint32_t unit = frc_unit(mode);
    frc_sub_ += static_cast<uint32_t>(cycles);
    while (frc_sub_ >= unit) {
        frc_sub_ -= unit;
        if (mode == 0x0) {
            frc_latch_ = true;
        } else if (frc_value_ == 0) {
            frc_value_ = frc_reload_;
            frc_latch_ = true;
        } else {
            --frc_value_;
        }
    }
    if (frc_latch_)
        update_irq();
}

void Bus::frc_vblank_tick() {
    if (frc_ctrl_ != 0xA300)
        return;
    if (frc_value_ == 0) {
        frc_value_ = frc_reload_;
        frc_latch_ = true;
    } else {
        --frc_value_;
    }
    if (frc_latch_)
        update_irq();
}

int Bus::pending_irq_level() const {
    if (vblank_latch_ && (irq_mask_ & 0x80))
        return 7;
    if (mailbox_latch_)
        return 6;
    if (raster_latch_)
        return 5;
    if (line_latch_ && (irq_mask_ & 0x10))
        return 4;
    return frc_latch_ ? 3 : 0;
}

void Bus::update_irq() {
    const int level = pending_irq_level();
    if (level != current_irq_level_) {
        current_irq_level_ = level;
        irq_changed_ = true;
        m68k_set_irq(static_cast<unsigned>(level));
    }
}

bool Bus::valid_state() const {
    // States are captured outside m68k_execute(): a grant requested by
    // an instruction has already been promoted to an in-flight transfer.
    if (dma_start_pending_ || line_ < -1 || line_ >= PPU::TOTAL_LINES ||
        line_cpu_cycles_ < 0 || line_cpu_cycles_ >= CPU_CYCLES_PER_LINE ||
        ppu_.vpos() != std::max(line_, 0) || ppu_.hpos() != beam_hpos() ||
        ppu_.in_vblank() != (line_ >= PPU::SCREEN_HEIGHT) ||
        current_irq_level_ != pending_irq_level() ||
        (overlay_ & ~0xFu) != 0 || apu_.cpu_running() != ((overlay_ & 1) != 0) ||
        lock_addr_ >= 0x80 || frc_sub_ >= frc_unit(0))
        return false;
    if (frc_enabled() && frc_ctrl_ != 0xA300) {
        const uint32_t unit = frc_unit(frc_ctrl_ & 0xF);
        if (frc_sub_ >= unit)
            return false;
    }
    if (xfer_.phase < 0 || xfer_.phase > (xfer_.video ? 1 : 2) ||
        xfer_.channel < 0 || xfer_.channel > 1 ||
        xfer_.timer < 0 || xfer_.timer > 4 ||
        xfer_.left > 65536 || xfer_.units > 65536)
        return false;
    if (xfer_.active && (xfer_.left == 0 || xfer_.timer == 0 ||
                         (xfer_.units != 0 && xfer_.left > xfer_.units) ||
                         xfer_.data_valid != (xfer_.phase == 2)))
        return false;
    const auto valid_host = [](const auto& h) {
        return (h.ctrl & 0x8800) && !h.fill &&
               h.src_fixed == ((h.ctrl & 0x1000) == 0) &&
               h.src_down == ((h.ctrl & 0x0200) != 0) &&
               h.dst_down == ((h.ctrl & 0x0400) != 0) &&
               h.wrap16 == ((h.ctrl & 0x0100) != 0);
    };
    if (xfer_.active && (xfer_.video
            ? (!(xfer_.ctrl & 0x8000) || xfer_.units == 0 ||
               xfer_.fill != ((xfer_.ctrl & 0x0100) != 0))
            : !valid_host(xfer_)))
        return false;
    if (suspended_.valid && (!xfer_.active || !xfer_.video ||
                            suspended_.channel < 0 || suspended_.channel > 1 ||
                            suspended_.left == 0 || suspended_.left > 65536 ||
                            !valid_host(suspended_)))
        return false;
    return !pending_video_.valid || (xfer_.active && (pending_video_.regs[7] & 0x8000));
}

void Bus::ack_irq(int level) {
    switch (level) {
    case 7: vblank_latch_ = false; break;
    case 6: mailbox_latch_ = false; break;
    case 5: raster_latch_ = false; break;
    case 4: line_latch_ = false; break;
    case 3: frc_latch_ = false; break;
    default: break;
    }
    update_irq();
}

void Bus::start_host_dma(int channel) {
    DmaChannel& d = dma_[channel];
    xfer_ = DmaTransfer{};
    xfer_.active = true;
    xfer_.channel = channel;
    xfer_.src = d.src;
    xfer_.dst = d.dst;
    xfer_.left = static_cast<uint32_t>(d.count) + 1u;
    xfer_.units = xfer_.left;
    xfer_.ctrl = d.ctrl;
    xfer_.src_fixed = (d.ctrl & 0x1000) == 0;
    xfer_.src_down = (d.ctrl & 0x0200) != 0;
    xfer_.dst_down = (d.ctrl & 0x0400) != 0;
    xfer_.wrap16 = (d.ctrl & 0x0100) != 0;
    // !BR, !BG, bus quiet, then !BGACK: four CPU clocks before the first
    // four-clock source read.
    xfer_.timer = 4;
    xfer_.phase = 0;
    if (cpu_executing_) {
        xfer_.active = false;
        dma_start_pending_ = true;
        stop_cpu_after_instruction();
    } else {
        xfer_.active = true;
    }
}

void Bus::begin_deferred_dma() {
    if (!dma_start_pending_)
        return;
    dma_start_pending_ = false;
    xfer_.active = true;
}

void Bus::start_pending_video() {
    if (!pending_video_.valid) {
        start_video_dma();
        return;
    }
    const uint16_t* r = pending_video_.regs;
    pending_video_.valid = false;

    xfer_ = DmaTransfer{};
    xfer_.active = true;
    xfer_.video = true;
    xfer_.left = static_cast<uint32_t>(r[0]) + 1u;
    xfer_.units = xfer_.left;
    xfer_.dst = (static_cast<uint32_t>(r[1]) << 16) | r[2];
    xfer_.dst_inc = r[3];
    xfer_.src = (static_cast<uint32_t>(r[4]) << 16) | r[5];
    xfer_.src_inc = r[6];
    xfer_.ctrl = r[7];
    if (xfer_.ctrl & 0x6000)
        xfer_.dst |= 0x00F40000;
    xfer_.fill = (xfer_.ctrl & 0x0100) != 0;
    xfer_.timer = 4;
    xfer_.phase = 0;
}

void Bus::start_video_dma() {
    // Snapshot the eight registers at the trigger write, as the hardware
    // copies them into the transfer engine.
    uint16_t r[8];
    for (int i = 0; i < 8; ++i)
        r[i] = ppu_.read_reg(0x08u + static_cast<uint32_t>(i));

    xfer_ = DmaTransfer{};
    xfer_.active = true;
    xfer_.video = true;
    xfer_.left = static_cast<uint32_t>(r[0]) + 1u;
    xfer_.units = xfer_.left;
    xfer_.dst = (static_cast<uint32_t>(r[1]) << 16) | r[2];
    xfer_.dst_inc = r[3];
    xfer_.src = (static_cast<uint32_t>(r[4]) << 16) | r[5];
    xfer_.src_inc = r[6];
    xfer_.ctrl = r[7];
    if (xfer_.ctrl & 0x6000)
        xfer_.dst |= 0x00F40000;
    xfer_.fill = (xfer_.ctrl & 0x0100) != 0;
    xfer_.timer = 4;
    xfer_.phase = 0;
    if (suspended_.valid) {
        xfer_.active = true;
    } else if (cpu_executing_) {
        xfer_.active = false;
        dma_start_pending_ = true;
        stop_cpu_after_instruction();
    } else {
        xfer_.active = true;
    }
}

void Bus::dma_event() {
    if (!xfer_.active)
        return;

    if (xfer_.phase == 0) {
        // Grant has elapsed; the first read cycle starts now.
        xfer_.phase = 1;
        xfer_.timer = 4;
        return;
    }

    if (xfer_.video) {
        // The UM6619 fetches the source word and the UM6618 writes it within
        // the unit's four-clock slot.  VRAM writes become visible at the end
        // of that slot.
        const uint16_t v = xfer_.fill ? 0 : static_cast<uint16_t>(read16(xfer_.src));
        write16(xfer_.dst, v);
        if (!xfer_.fill)
            xfer_.src += static_cast<uint32_t>(xfer_.src_inc) * 2u;
        xfer_.dst += static_cast<uint32_t>(xfer_.dst_inc) * 2u;
        --xfer_.left;
        if (xfer_.left == 0) {
            dma_finish();
            return;
        }
        xfer_.timer = 4;
        return;
    }

    if (xfer_.phase == 1) {
        // A sprite command queued before this host unit starts runs first.
        // This is also the state reached when a host stream resumes after a
        // nested sprite command: it keeps the grant, so no new bus request
        // delay is charged here.
        if (pending_video_.valid) {
            suspended_.valid = true;
            suspended_.channel = xfer_.channel;
            suspended_.src = xfer_.src;
            suspended_.dst = xfer_.dst;
            suspended_.left = xfer_.left;
            suspended_.ctrl = xfer_.ctrl;
            suspended_.fill = xfer_.fill;
            suspended_.src_fixed = xfer_.src_fixed;
            suspended_.src_down = xfer_.src_down;
            suspended_.dst_down = xfer_.dst_down;
            suspended_.wrap16 = xfer_.wrap16;
            start_pending_video();
            return;
        }
        // Source read completes; the destination write cycle follows.
        xfer_.data = static_cast<uint16_t>(read16(xfer_.src));
        xfer_.data_valid = true;
        xfer_.phase = 2;
        xfer_.timer = 4;
        return;
    }

    // Destination write completes.
    write16(xfer_.dst, xfer_.data_valid ? xfer_.data : 0);
    xfer_.data_valid = false;
    if (!xfer_.src_fixed)
        xfer_.src += xfer_.src_down ? static_cast<uint32_t>(-2) : 2u;
    xfer_.dst += xfer_.dst_down ? static_cast<uint32_t>(-2) : 2u;
    if (xfer_.wrap16 && ((xfer_.dst & 0x0000000F) == 0))
        xfer_.dst -= 0x10;

    --xfer_.left;
    if (xfer_.left == 0) {
        dma_finish();
        return;
    }

    // A sprite command programmed through the bus during this host transfer
    // runs before the next host unit can overwrite its registers.  The host
    // stream keeps its pointers and resumes under the same grant.
    if (pending_video_.valid) {
        suspended_.valid = true;
        suspended_.channel = xfer_.channel;
        suspended_.src = xfer_.src;
        suspended_.dst = xfer_.dst;
        suspended_.left = xfer_.left;
        suspended_.ctrl = xfer_.ctrl;
        suspended_.fill = xfer_.fill;
        suspended_.src_fixed = xfer_.src_fixed;
        suspended_.src_down = xfer_.src_down;
        suspended_.dst_down = xfer_.dst_down;
        suspended_.wrap16 = xfer_.wrap16;
        start_pending_video();
        return;
    }

    xfer_.phase = 1;
    xfer_.timer = 4;
}

void Bus::dma_finish() {
    if (!xfer_.active)
        return;

    if (xfer_.video) {
        ppu_.write_reg(0x09, static_cast<uint16_t>(xfer_.dst >> 16));
        ppu_.write_reg(0x0A, static_cast<uint16_t>(xfer_.dst & 0xFFFF));
        ppu_.write_reg(0x0C, static_cast<uint16_t>(xfer_.src >> 16));
        ppu_.write_reg(0x0D, static_cast<uint16_t>(xfer_.src & 0xFFFF));
        xfer_.active = false;

        // The UM6619 resumes a suspended host stream before it starts a
        // second queued sprite command.  The host keeps the grant: its next
        // unit starts with a source read, not another four-clock request.
        if (suspended_.valid) {
            const SuspendedHost h = suspended_;
            suspended_.valid = false;
            xfer_ = DmaTransfer{};
            xfer_.active = true;
            xfer_.channel = h.channel;
            xfer_.src = h.src;
            xfer_.dst = h.dst;
            xfer_.left = h.left;
            xfer_.ctrl = h.ctrl;
            xfer_.src_fixed = h.src_fixed;
            xfer_.src_down = h.src_down;
            xfer_.dst_down = h.dst_down;
            xfer_.wrap16 = h.wrap16;
            xfer_.timer = 4;
            xfer_.phase = 1;      // first resumed host unit: source read
            return;
        }
        // Another sprite command queued while this one ran.
        if (pending_video_.valid) {
            start_pending_video();
            return;
        }
        return;
    }

    dma_[xfer_.channel].src = xfer_.src;
    dma_[xfer_.channel].dst = xfer_.dst;
    xfer_.active = false;

    if (pending_video_.valid) {
        start_pending_video();
        return;
    }
    if (suspended_.valid) {
        const SuspendedHost h = suspended_;
        suspended_.valid = false;
        xfer_ = DmaTransfer{};
        xfer_.active = true;
        xfer_.channel = h.channel;
        xfer_.src = h.src;
        xfer_.dst = h.dst;
        xfer_.left = h.left;
        xfer_.ctrl = h.ctrl;
        xfer_.src_fixed = h.src_fixed;
        xfer_.src_down = h.src_down;
        xfer_.dst_down = h.dst_down;
        xfer_.wrap16 = h.wrap16;
        xfer_.timer = 4;
        xfer_.phase = 0;
    }
}

} // namespace funacan
