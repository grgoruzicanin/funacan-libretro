// funacan - CRC32 equivalence test.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The oracle is the original bit-at-a-time reflected IEEE implementation.
// Every candidate byte must produce the same value for every input.
#include "crc32.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

uint32_t crc32_oracle(const uint8_t* data, size_t size) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

uint64_t rng_state = 0x123456789ABCDEF0ULL;
uint8_t next_byte() {
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 7;
    rng_state ^= rng_state << 17;
    return static_cast<uint8_t>(rng_state);
}

int checks = 0;

bool check(const uint8_t* data, size_t size) {
    ++checks;
    const uint32_t got = funacan::crc32(data, size);
    const uint32_t want = crc32_oracle(data, size);
    if (got != want) {
        std::fprintf(stderr, "crc mismatch size=%zu got=%08x want=%08x\n", size,
                     got, want);
        return false;
    }
    return true;
}

} // namespace

int main() {
    bool ok = true;

    ok &= funacan::crc32(reinterpret_cast<const uint8_t*>(""), 0) == 0x00000000u;
    ok &= funacan::crc32(reinterpret_cast<const uint8_t*>("abc"), 3) == 0x352441C2u;
    ok &= funacan::crc32(reinterpret_cast<const uint8_t*>("123456789"), 9) ==
          0xCBF43926u;

    // Every single byte value.
    for (int i = 0; i < 256 && ok; ++i) {
        const uint8_t b = static_cast<uint8_t>(i);
        ok &= check(&b, 1);
    }

    // Random sizes and buffer alignments, plus a state-sized payload.
    std::vector<uint8_t> buf(610000 + 32);
    for (size_t i = 0; i < buf.size(); ++i)
        buf[i] = next_byte();
    for (int trial = 0; trial < 400 && ok; ++trial) {
        const size_t size = static_cast<size_t>(next_byte()) * 977u % 70000u;
        const size_t align = next_byte() & 7;
        ok &= check(buf.data() + align, size);
    }
    // Cover every block tail at each alignment, with no trailing padding.
    for (size_t align = 0; align < 8 && ok; ++align) {
        for (size_t size = 0; size <= 96 && ok; ++size) {
            std::vector<uint8_t> exact(buf.begin(), buf.begin() + align + size);
            ok &= check(exact.empty() ? nullptr : exact.data() + align, size);
        }
    }
    ok &= check(buf.data(), 604954);
    ok &= check(buf.data(), buf.size());

    if (!ok) {
        std::fprintf(stderr, "crc32 tests FAILED\n");
        return 1;
    }
    std::printf("crc32 tests passed (%d checks)\n", checks);
    return 0;
}
