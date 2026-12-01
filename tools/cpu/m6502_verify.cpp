// SingleStepTests/65x02 verifier for the compact M6502 interpreter.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// usage: m6502_verify TESTS.bin [--trace] [--max-report=N] [--start=N]
//        m6502_verify --selftest
//
// The stream is produced by 65x02_to_bin.py.  Every test is executed once
// and compared with the documented final registers, RAM and cycle count.
// With --trace, the ordered bus accesses are compared as well.  The compact
// interpreter does not model dummy reads, so trace mismatches are reported
// separately from state mismatches.
//
// The verifier treats the stream as untrusted input: it validates the header,
// declared count, every length field and every read.  A truncated, malformed
// or zero-test stream is an error, never a pass.
#include "m6502.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

using funacan::M6502;

namespace {

struct Options {
    bool trace = false;
    int max_report = 8;
    uint64_t start = 0;
};

struct Counters {
    uint64_t tests = 0;
    uint64_t pc = 0, s = 0, a = 0, x = 0, y = 0, p = 0;
    uint64_t cycles = 0, ram = 0, trace = 0;
    int64_t total_cycles_delta = 0;
};

enum class Result { Ok, Failed, Invalid, Usage };

// Bounds-checked little-endian reader.  Any failed read sets ok=false and
// leaves the cursor at the end, so a caller can test once after a group of
// reads.
struct Reader {
    const uint8_t* p;
    const uint8_t* end;
    bool ok = true;

    size_t remaining() const { return ok ? static_cast<size_t>(end - p) : 0; }

    uint8_t u8() {
        if (!ok || p >= end) {
            ok = false;
            return 0;
        }
        return *p++;
    }

    uint16_t u16() {
        const uint8_t lo = u8();
        const uint8_t hi = u8();
        return static_cast<uint16_t>(lo | (hi << 8));
    }

    uint32_t u32() {
        const uint32_t a = u8();
        const uint32_t b = u8();
        const uint32_t c = u8();
        const uint32_t d = u8();
        return a | (b << 8) | (c << 16) | (d << 24);
    }

    bool skip(size_t n) {
        if (!ok || n > remaining()) {
            ok = false;
            p = end;
            return false;
        }
        p += n;
        return true;
    }
};

struct TestBus {
    uint8_t mem[0x10000];
    struct Access { uint16_t addr; uint8_t value; bool write; };
    std::vector<Access> trace;
    bool recording = false;
};

uint8_t bus_read(void* ctx, uint16_t addr) {
    TestBus* b = static_cast<TestBus*>(ctx);
    const uint8_t v = b->mem[addr];
    if (b->recording)
        b->trace.push_back({addr, v, false});
    return v;
}

void bus_write(void* ctx, uint16_t addr, uint8_t value) {
    TestBus* b = static_cast<TestBus*>(ctx);
    if (b->recording)
        b->trace.push_back({addr, value, true});
    b->mem[addr] = value;
}

void report(const char* what, uint8_t op, uint64_t index, long got, long want,
            int& shown, int max_report) {
    if (shown >= max_report)
        return;
    std::fprintf(stderr, "op %02x test %llu: %s got %ld want %ld\n", op,
                 static_cast<unsigned long long>(index), what, got, want);
    ++shown;
}

// Parse and run one compact stream.  On an invalid stream, *error names the
// first structural problem.  The counters are still returned for diagnostics.
Result verify_stream(const uint8_t* data, size_t size, const Options& opt,
                     Counters& c, const char** error) {
    static const char* const kBadMagic = "bad test stream magic";
    static const char* const kEmpty = "zero-test stream";
    static const char* const kShort = "short test stream header";
    static const char* const kCount = "declared test count exceeds stream size";
    static const char* const kTruncated = "truncated test record";
    static const char* const kTrailing = "trailing bytes after declared tests";
    static const char* const kStart = "--start is beyond the declared tests";

    if (error)
        *error = "";
    if (size < 8) {
        if (error) *error = kShort;
        return Result::Invalid;
    }
    if (std::memcmp(data, "65T1", 4) != 0) {
        if (error) *error = kBadMagic;
        return Result::Invalid;
    }
    Reader r{data + 8, data + size, true};
    const uint32_t count = static_cast<uint32_t>(data[4]) |
                           (static_cast<uint32_t>(data[5]) << 8) |
                           (static_cast<uint32_t>(data[6]) << 16) |
                           (static_cast<uint32_t>(data[7]) << 24);
    if (count == 0) {
        if (error) *error = kEmpty;
        return Result::Invalid;
    }
    // The smallest possible record is 21 bytes (no RAM and no cycle list).
    if (static_cast<uint64_t>(count) > static_cast<uint64_t>(size - 8) / 21u) {
        if (error) *error = kCount;
        return Result::Invalid;
    }
    if (opt.start >= count) {
        if (error) *error = kStart;
        return Result::Invalid;
    }

    TestBus bus;
    M6502 cpu;
    cpu.fast_ctx = &bus;
    cpu.fast_read = bus_read;
    cpu.fast_write = bus_write;
    uint64_t op_cycles[256] = {};
    uint64_t op_state[256] = {};
    int shown = 0;
    uint64_t index = 0;

    for (uint32_t record = 0; record < count; ++record) {
        const uint8_t op = r.u8();
        const uint16_t init_pc = r.u16();
        const uint8_t init_s = r.u8(), init_a = r.u8(), init_x = r.u8();
        const uint8_t init_y = r.u8(), init_p = r.u8();
        const uint16_t n_init = r.u16();
        if (!r.ok || n_init * 3u > r.remaining()) {
            if (error) *error = kTruncated;
            return Result::Invalid;
        }
        std::memset(bus.mem, 0, sizeof(bus.mem));
        for (uint16_t i = 0; i < n_init; ++i) {
            const uint16_t addr = r.u16();
            const uint8_t value = r.u8();
            if (!r.ok) {
                if (error) *error = kTruncated;
                return Result::Invalid;
            }
            bus.mem[addr] = value;
        }

        const uint16_t want_pc = r.u16();
        const uint8_t want_s = r.u8(), want_a = r.u8(), want_x = r.u8();
        const uint8_t want_y = r.u8(), want_p = r.u8();
        const uint16_t n_final = r.u16();
        if (!r.ok || n_final * 3u > r.remaining()) {
            if (error) *error = kTruncated;
            return Result::Invalid;
        }
        const uint8_t* final_ram = r.p;
        r.skip(static_cast<size_t>(n_final) * 3u);

        const uint16_t n_cycles = r.u16();
        if (!r.ok || n_cycles * 4u > r.remaining()) {
            if (error) *error = kTruncated;
            return Result::Invalid;
        }
        const uint8_t* cycle_data = r.p;
        r.skip(static_cast<size_t>(n_cycles) * 4u);
        if (!r.ok) {
            if (error) *error = kTruncated;
            return Result::Invalid;
        }

        const uint64_t current = index++;
        if (current < opt.start)
            continue;

        cpu.a = init_a;
        cpu.x = init_x;
        cpu.y = init_y;
        cpu.sp = init_s;
        cpu.p = init_p;
        cpu.pc = init_pc;
        cpu.irq_line = false;
        cpu.nmi_pending = false;
        cpu.waiting = false;
        cpu.stopped = false;
        bus.trace.clear();
        bus.recording = opt.trace;
        const int got_cycles = cpu.step();
        bus.recording = false;

        ++c.tests;
        bool state_bad = false;
        auto check = [&](const char* what, long got, long want, uint64_t& bad) {
            if (got == want)
                return;
            ++bad;
            state_bad = true;
            report(what, op, current, got, want, shown, opt.max_report);
        };
        check("pc", cpu.pc, want_pc, c.pc);
        check("sp", cpu.sp, want_s, c.s);
        check("a", cpu.a, want_a, c.a);
        check("x", cpu.x, want_x, c.x);
        check("y", cpu.y, want_y, c.y);
        check("p", cpu.p, want_p, c.p);
        if (got_cycles != n_cycles) {
            ++c.cycles;
            ++op_cycles[op];
            c.total_cycles_delta += static_cast<int64_t>(got_cycles) - n_cycles;
            state_bad = true;
            report("cycles", op, current, got_cycles, n_cycles, shown,
                   opt.max_report);
        }

        bool ram_bad = false;
        const uint8_t* q = final_ram;
        for (uint16_t i = 0; i < n_final; ++i) {
            const uint16_t addr = static_cast<uint16_t>(q[0] | (q[1] << 8));
            const uint8_t want = q[2];
            q += 3;
            if (bus.mem[addr] != want) {
                ram_bad = true;
                if (!state_bad)
                    report("ram", op, current, bus.mem[addr], want, shown,
                           opt.max_report);
                break;
            }
        }
        if (ram_bad)
            ++c.ram;

        if (opt.trace) {
            bool bad = bus.trace.size() != n_cycles;
            if (!bad) {
                const uint8_t* t = cycle_data;
                for (const auto& access : bus.trace) {
                    const uint16_t addr = static_cast<uint16_t>(t[0] | (t[1] << 8));
                    const uint8_t value = t[2];
                    const bool write = t[3] != 0;
                    t += 4;
                    if (addr != access.addr || value != access.value ||
                        write != access.write) {
                        bad = true;
                        break;
                    }
                }
            }
            if (bad)
                ++c.trace;
        }
        if (state_bad)
            ++op_state[op];
    }

    if (r.p != data + size) {
        if (error) *error = kTrailing;
        return Result::Invalid;
    }

    if (opt.max_report >= 0)
        std::printf("tests=%llu pc=%llu sp=%llu a=%llu x=%llu y=%llu p=%llu "
                "cycles=%llu cycles_delta=%lld ram=%llu",
                static_cast<unsigned long long>(c.tests),
                static_cast<unsigned long long>(c.pc),
                static_cast<unsigned long long>(c.s),
                static_cast<unsigned long long>(c.a),
                static_cast<unsigned long long>(c.x),
                static_cast<unsigned long long>(c.y),
                static_cast<unsigned long long>(c.p),
                static_cast<unsigned long long>(c.cycles),
                static_cast<long long>(c.total_cycles_delta),
                static_cast<unsigned long long>(c.ram));
    if (opt.max_report >= 0) {
        if (opt.trace)
            std::printf(" trace=%llu", static_cast<unsigned long long>(c.trace));
        std::printf("\n");
        for (int i = 0; i < 256; ++i) {
            if (op_cycles[i] || op_state[i])
                std::printf("op %02x state=%llu cycles=%llu\n", i,
                            static_cast<unsigned long long>(op_state[i]),
                            static_cast<unsigned long long>(op_cycles[i]));
        }
    }

    return (c.pc || c.s || c.a || c.x || c.y || c.p || c.cycles || c.ram ||
            (opt.trace && c.trace))
               ? Result::Failed
               : Result::Ok;
}

void append8(std::vector<uint8_t>& v, uint8_t x) { v.push_back(x); }
void append16(std::vector<uint8_t>& v, uint16_t x) {
    v.push_back(static_cast<uint8_t>(x));
    v.push_back(static_cast<uint8_t>(x >> 8));
}
void append32(std::vector<uint8_t>& v, uint32_t x) {
    for (int i = 0; i < 4; ++i)
        v.push_back(static_cast<uint8_t>(x >> (8 * i)));
}

// One NOP at $1000 with the correct result.  final_a changes the expected
// accumulator so the same record can double as a deliberate mismatch.
std::vector<uint8_t> make_nop_stream(uint32_t declared_count, uint8_t final_a,
                                     bool include_cycles = true) {
    std::vector<uint8_t> v;
    append8(v, '6'); append8(v, '5'); append8(v, 'T'); append8(v, '1');
    append32(v, declared_count);
    append8(v, 0xEA);
    append16(v, 0x1000);
    append8(v, 0xFD); append8(v, 0x00); append8(v, 0x00);
    append8(v, 0x00); append8(v, 0x24);
    append16(v, 1); append16(v, 0x1000); append8(v, 0xEA);
    append16(v, 0x1001);
    append8(v, 0xFD); append8(v, final_a); append8(v, 0x00);
    append8(v, 0x00); append8(v, 0x24);
    append16(v, 1); append16(v, 0x1000); append8(v, 0xEA);
    append16(v, include_cycles ? 2 : 0);
    if (include_cycles) {
        append16(v, 0x1000); append8(v, 0xEA); append8(v, 0);
        append16(v, 0x1001); append8(v, 0x00); append8(v, 0);
    }
    return v;
}

bool expect_invalid(const std::vector<uint8_t>& v, const char* name) {
    Options opt;
    Counters c;
    const char* error = "";
    const Result r = verify_stream(v.data(), v.size(), opt, c, &error);
    if (r != Result::Invalid) {
        std::fprintf(stderr, "selftest %s: expected Invalid, got %d\n", name,
                     static_cast<int>(r));
        return false;
    }
    return true;
}

bool selftest() {
    bool ok = true;
    {
        std::vector<uint8_t> v = {'6', '5', 'T', '1', 0, 0, 0, 0};
        ok &= expect_invalid(v, "zero tests");
    }
    {
        std::vector<uint8_t> v = {'6', '5', 'T', '1', 1, 0, 0, 0};
        ok &= expect_invalid(v, "declared one, empty");
    }
    {
        std::vector<uint8_t> v = {'6', '5', 'T', '2', 1, 0, 0, 0};
        ok &= expect_invalid(v, "bad magic");
    }
    {
        std::vector<uint8_t> v = {'6', '5', 'T', '1', 0xFF, 0xFF, 0xFF, 0xFF};
        ok &= expect_invalid(v, "huge count");
    }
    {
        std::vector<uint8_t> v = make_nop_stream(2, 0x00);
        ok &= expect_invalid(v, "declared count too large");
    }
    {
        std::vector<uint8_t> v = make_nop_stream(1, 0x00);
        v.push_back(0xAA);  // one trailing byte contradicts the declared count
        ok &= expect_invalid(v, "trailing bytes");
    }
    {
        std::vector<uint8_t> v = make_nop_stream(1, 0x00);
        v.resize(v.size() - 5);  // truncate the cycle list
        ok &= expect_invalid(v, "truncated cycles");
    }
    {
        std::vector<uint8_t> v = make_nop_stream(1, 0x00);
        // Report a longer initial RAM list than the bytes present.
        v[8 + 7] = 0xFF;
        v[8 + 8] = 0x7F;
        ok &= expect_invalid(v, "truncated initial RAM");
    }
    {
        Options opt;
        opt.max_report = -1;
        Counters c;
        const char* error = "";
        std::vector<uint8_t> v = make_nop_stream(1, 0x00);
        const Result r = verify_stream(v.data(), v.size(), opt, c, &error);
        if (r != Result::Ok || c.tests != 1) {
            std::fprintf(stderr, "selftest valid NOP: got %d tests=%llu (%s)\n",
                         static_cast<int>(r),
                         static_cast<unsigned long long>(c.tests), error);
            ok = false;
        }
    }
    {
        Options opt;
        opt.max_report = -1;
        Counters c;
        const char* error = "";
        std::vector<uint8_t> v = make_nop_stream(1, 0x01);
        const Result r = verify_stream(v.data(), v.size(), opt, c, &error);
        if (r != Result::Failed) {
            std::fprintf(stderr, "selftest mismatch: expected Failed, got %d\n",
                         static_cast<int>(r));
            ok = false;
        }
    }
    {
        Options opt;
        opt.max_report = -1;
        opt.start = 1;
        Counters c;
        const char* error = "";
        std::vector<uint8_t> v = make_nop_stream(1, 0x00);
        const Result r = verify_stream(v.data(), v.size(), opt, c, &error);
        if (r != Result::Invalid) {
            std::fprintf(stderr, "selftest start: expected Invalid, got %d\n",
                         static_cast<int>(r));
            ok = false;
        }
    }

    if (!ok) {
        std::fprintf(stderr, "m6502 verifier selftest FAILED\n");
        return false;
    }
    std::printf("m6502 verifier selftest passed\n");
    return true;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr,
                     "usage: %s TESTS.bin [--trace] [--max-report=N] [--start=N]\n"
                     "       %s --selftest\n",
                     argv[0], argv[0]);
        return 2;
    }
    if (std::strcmp(argv[1], "--selftest") == 0)
        return selftest() ? 0 : 1;

    Options opt;
    for (int i = 2; i < argc; ++i) {
        if (std::strcmp(argv[i], "--trace") == 0)
            opt.trace = true;
        else if (std::strncmp(argv[i], "--max-report=", 13) == 0)
            opt.max_report = std::atoi(argv[i] + 13);
        else if (std::strncmp(argv[i], "--start=", 8) == 0)
            opt.start = std::strtoull(argv[i] + 8, nullptr, 0);
        else {
            std::fprintf(stderr, "unknown option %s\n", argv[i]);
            return 2;
        }
    }
    if (opt.max_report < 0)
        opt.max_report = 0;

    FILE* f = std::fopen(argv[1], "rb");
    if (!f) {
        std::perror("open");
        return 2;
    }
    if (std::fseek(f, 0, SEEK_END) != 0) {
        std::perror("seek");
        std::fclose(f);
        return 2;
    }
    const long size = std::ftell(f);
    if (size < 0 || std::fseek(f, 0, SEEK_SET) != 0) {
        std::perror("seek");
        std::fclose(f);
        return 2;
    }
    std::vector<uint8_t> data(static_cast<size_t>(size));
    if (!data.empty() && std::fread(data.data(), 1, data.size(), f) != data.size()) {
        std::fprintf(stderr, "short read\n");
        std::fclose(f);
        return 2;
    }
    if (std::fclose(f) != 0) {
        std::perror("close");
        return 2;
    }

    Counters c;
    const char* error = "";
    const Result r = verify_stream(data.data(), data.size(), opt, c, &error);
    if (r == Result::Invalid || r == Result::Usage) {
        std::fprintf(stderr, "invalid test stream: %s\n", error);
        return 2;
    }
    return r == Result::Ok ? 0 : 1;
}
