// funacan - Libretro core for the Funtech Super A'Can
// Copyright (C) 2026 Grgo Ružičanin and funacan contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace funacan {

namespace detail {

// Slicing-by-8 for reflected IEEE CRC32 (polynomial 0xEDB88320).
// Slice n gives the contribution of one byte followed by n zero bytes.
constexpr std::array<std::array<uint32_t, 256>, 8> make_crc32_tables() {
    std::array<std::array<uint32_t, 256>, 8> tables{};
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t crc = i;
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        tables[0][i] = crc;
    }
    for (size_t slice = 1; slice < tables.size(); ++slice) {
        for (size_t i = 0; i < tables[slice].size(); ++i) {
            const uint32_t crc = tables[slice - 1][i];
            tables[slice][i] = (crc >> 8) ^ tables[0][crc & 0xFF];
        }
    }
    return tables;
}

inline constexpr auto crc32_tables = make_crc32_tables();

} // namespace detail

inline uint32_t crc32(const uint8_t* data, size_t size) {
    const auto& t = detail::crc32_tables;
    uint32_t crc = 0xFFFFFFFFu;
    for (; size >= 8; data += 8, size -= 8) {
        // Fold the current CRC into the first four bytes in stream order.
        // Byte loads permit unaligned input on either host byte order.
        const uint32_t first = crc ^ (uint32_t{data[0]} | (uint32_t{data[1]} << 8) |
                                      (uint32_t{data[2]} << 16) | (uint32_t{data[3]} << 24));
        crc = t[7][first & 0xFF] ^ t[6][(first >> 8) & 0xFF] ^
              t[5][(first >> 16) & 0xFF] ^ t[4][first >> 24] ^
              t[3][data[4]] ^ t[2][data[5]] ^ t[1][data[6]] ^ t[0][data[7]];
    }
    for (size_t i = 0; i < size; ++i)
        crc = (crc >> 8) ^ t[0][(crc ^ data[i]) & 0xFF];
    return ~crc;
}

} // namespace funacan
