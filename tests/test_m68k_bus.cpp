// SPDX-License-Identifier: GPL-3.0-or-later
#include <array>
#include <cstdio>
#include <vector>

#include "m68k.h"

namespace {
struct Cycle {
    char kind;
    unsigned address;
    int clock;  // Nominal transfer end offset; -1 for an untimed callback.
    unsigned value;
    bool operator==(const Cycle& other) const {
        return kind == other.kind && address == other.address &&
               clock == other.clock && value == other.value;
    }
};
std::array<unsigned, 0x10000> mem;
std::vector<Cycle> actual;
bool irq_probe;
int failures;
int checks;

void expect(bool pass, const char* test) {
    ++checks;
    if (pass)
        return;
    ++failures;
    std::fprintf(stderr, "FAIL %s\n", test);
    for (const Cycle& cycle : actual)
        std::fprintf(stderr, "  %c %06x %d %04x\n",
                     cycle.kind, cycle.address, cycle.clock, cycle.value);
}

void log(char kind, unsigned address, unsigned clock, unsigned value) {
    // This checks data cycles, not the order of Musashi's logical prefetch.
    if (address >= 0x8000 || (irq_probe && address < 0x100))
        actual.push_back({kind, address, clock == ~0u ? -1 : static_cast<int>(clock), value});
}

int ack(int level) {
    actual.push_back({'I', 0, -1, static_cast<unsigned>(level)});
    return M68K_INT_ACK_AUTOVECTOR;
}

void setup(unsigned op, unsigned extension = 0, unsigned pc = 0x202) {
    irq_probe = false;
    mem.fill(0);
    mem[4] = pc >> 16;
    mem[6] = pc & 0xFFFF;
    mem[2] = 0x9000;
    mem[pc & 0xFFFF] = op;
    mem[(pc + 2) & 0xFFFF] = extension;
    m68k_pulse_reset();
    m68k_execute(40); // Isolate these instruction/interrupt probes from reset.
    m68k_set_reg(M68K_REG_A0, 0x8200);
    m68k_set_reg(M68K_REG_D0, 0x12345678);
    actual.clear();
}
} // namespace

extern "C" {
unsigned m68k_read_memory_8_at(unsigned a, unsigned t) {
    const unsigned v = (mem[(a & 0xFFFF) & ~1u] >> ((a & 1) ? 0 : 8)) & 0xFF;
    log('b', a, t, v);
    return v;
}
unsigned m68k_read_memory_16_at(unsigned a, unsigned t) {
    const unsigned v = mem[a & 0xFFFF];
    log('R', a, t, v);
    return v;
}
unsigned m68k_read_memory_32_at(unsigned a, unsigned t) {
    const unsigned high = m68k_read_memory_16_at(a, t);
    const unsigned low = m68k_read_memory_16_at(a + 2, t + 4);
    return (high << 16) | low;
}
void m68k_write_memory_8_at(unsigned a, unsigned v, unsigned t) {
    log('B', a, t, v & 0xFF);
}
void m68k_write_memory_16_at(unsigned a, unsigned v, unsigned t) {
    log('W', a, t, v & 0xFFFF);
}
void m68k_write_memory_32_at(unsigned a, unsigned v, unsigned t) {
    m68k_write_memory_16_at(a, v >> 16, t);
    m68k_write_memory_16_at(a + 2, v, t + 4);
}
unsigned m68k_read_memory_8(unsigned a) { return m68k_read_memory_8_at(a, -1u); }
unsigned m68k_read_memory_16(unsigned a) { return m68k_read_memory_16_at(a, -1u); }
unsigned m68k_read_memory_32(unsigned a) {
    const unsigned high = m68k_read_memory_16(a);
    const unsigned low = m68k_read_memory_16(a + 2);
    return (high << 16) | low;
}
void m68k_write_memory_8(unsigned a, unsigned v) { m68k_write_memory_8_at(a, v, -1u); }
void m68k_write_memory_16(unsigned a, unsigned v) { m68k_write_memory_16_at(a, v, -1u); }
void m68k_write_memory_32(unsigned a, unsigned v) {
    m68k_write_memory_16(a, v >> 16);
    m68k_write_memory_16(a + 2, v);
}
void m68k_sync_bus() {}
}

int main() {
    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68000);
    m68k_set_int_ack_callback(ack);

    // MC68000 Technical Manual (Apr 1983) Tables 7-1, 7-4 and Fig. 4-3/4-4:
    // extension refill, write, final refill.
    setup(0x3140, 2); // MOVE.W D0,2(A0)
    int used = m68k_execute(12);
    expect(used == 12 && actual == std::vector<Cycle>{{'W', 0x8202, 8, 0x5678}},
           "MOVE.W with destination displacement");

    // MOVE.L predecrement has the refill before the low-then-high writes
    // (Table 7-5 and Cwik's measured MOVE prefetch ordering).
    setup(0x2100); // MOVE.L D0,-(A0)
    used = m68k_execute(12);
    expect(used == 12 && actual == std::vector<Cycle>{{'W', 0x81FE, 8, 0x5678},
                                                   {'W', 0x81FC, 12, 0x1234}},
           "MOVE.L to predecrement");

    // Table 7-7 plus the read/read/refill/write-low/write-high sequence
    // in the 68000 Yacht bus tables (Line 0100).
    setup(0x4290); // CLR.L (A0)
    used = m68k_execute(20);
    expect(used == 20 && actual == std::vector<Cycle>{{'R', 0x8200, 4, 0},
                                                   {'R', 0x8202, 8, 0},
                                                   {'W', 0x8202, 16, 0},
                                                   {'W', 0x8200, 20, 0}},
           "CLR.L reads and writes two words");

    // Fig. 4-10: the same byte lane is read and written, with a two-clock
    // modify interval in addition to the two transfers; refill follows.
    setup(0x4AD8); // TAS (A0)+
    m68k_set_reg(M68K_REG_A0, 0x8201);
    mem[0x8200] = 0x0523;
    used = m68k_execute(14);
    expect(used == 14 && actual == std::vector<Cycle>{{'b', 0x8201, 4, 0x23},
                                                   {'B', 0x8201, 10, 0xA3}} &&
               m68k_get_reg(nullptr, M68K_REG_A0) == 0x8202,
           "TAS odd byte and no extra transfer clocks");

    for (unsigned opcode : {0xF200u, 0xF300u}) {
        setup(opcode);
        mem[0x2E] = 0x0400; // F-line exception vector 11 at $2C.
        m68k_execute(1);
        expect(m68k_get_reg(nullptr, M68K_REG_PC) == 0x0400,
               opcode == 0xF200 ? "68000 F-line exception for $F200"
                                : "68000 F-line exception for $F300");
    }

    // Fig. 5-7 and Table 7-16: verify ordering separately from timing.
    // The timestamp of IACK is not specified by the A'Can bus model.
    setup(0x4E71, 0, 0x010202);
    irq_probe = true;
    mem[0x6E] = 0x0400; // Autovector 3 at $6C.
    m68k_set_reg(M68K_REG_SR, 0x2000);
    m68k_set_irq(3);
    used = m68k_execute(44);
    expect(used == 44 && actual == std::vector<Cycle>{{'W', 0x8FFE, -1, 0x0202},
                                                   {'I', 0, -1, 3},
                                                   {'W', 0x8FFA, -1, 0x2000},
                                                   {'W', 0x8FFC, -1, 1},
                                                   {'R', 0x6C, -1, 0},
                                                   {'R', 0x6E, -1, 0x0400}} &&
               m68k_get_reg(nullptr, M68K_REG_PC) == 0x0400,
           "68000 interrupt frame and vector ordering");

    if (!failures)
        std::printf("68000 bus tests passed (%d checks)\n", checks);
    return failures != 0;
}
