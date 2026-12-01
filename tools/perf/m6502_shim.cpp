// SPDX-License-Identifier: GPL-3.0-or-later
#include "m6502.h"
#include <cstdint>
#include <cstring>
#include <vector>
using funacan::M6502;
struct Ctx {
    M6502 cpu;
    uint8_t mem[65536]{};
    std::vector<uint32_t> log;
    static uint8_t rd(void* c, uint16_t a) {
        Ctx* x = static_cast<Ctx*>(c);
        x->log.push_back(static_cast<uint32_t>(a) << 1);
        return x->mem[a];
    }
    static void wr(void* c, uint16_t a, uint8_t v) {
        Ctx* x = static_cast<Ctx*>(c);
        x->log.push_back((static_cast<uint32_t>(a) << 1) | 1);
        x->log.push_back(v);
        x->mem[a] = v;
    }
    Ctx() {
#ifdef CAND_FAST
        cpu.fast_ctx = this;
        cpu.fast_read = &Ctx::rd;
        cpu.fast_write = &Ctx::wr;
#else
        cpu.read_fn = [this](uint16_t a) {
            log.push_back(static_cast<uint32_t>(a) << 1);
            return mem[a];
        };
        cpu.write_fn = [this](uint16_t a, uint8_t v) {
            log.push_back((static_cast<uint32_t>(a) << 1) | 1);
            log.push_back(v);
            mem[a] = v;
        };
#endif
    }
};
extern "C" {
void* c_create() { return new Ctx(); }
void c_destroy(void* p) { delete static_cast<Ctx*>(p); }
uint8_t* c_mem(void* p) { return static_cast<Ctx*>(p)->mem; }
void c_set(void* p, uint8_t a, uint8_t x, uint8_t y, uint8_t sp, uint8_t f,
           uint16_t pc, bool irq, bool nmi) {
    Ctx* c = static_cast<Ctx*>(p);
    c->cpu.a = a; c->cpu.x = x; c->cpu.y = y; c->cpu.sp = sp; c->cpu.p = f;
    c->cpu.pc = pc; c->cpu.irq_line = irq; c->cpu.nmi_pending = nmi;
    c->cpu.nmi_line = false;
    c->log.clear();
}
int c_step(void* p) { return static_cast<Ctx*>(p)->cpu.step(); }
void c_get(void* p, uint8_t* out) {
    Ctx* c = static_cast<Ctx*>(p);
    out[0]=c->cpu.a; out[1]=c->cpu.x; out[2]=c->cpu.y; out[3]=c->cpu.sp;
    out[4]=c->cpu.p; out[5]=c->cpu.irq_line?1:0; out[6]=c->cpu.nmi_pending?1:0;
    out[7]=c->cpu.pc; out[8]=c->cpu.pc>>8;
}
size_t c_log(void* p, uint32_t* out, size_t cap) {
    Ctx* c = static_cast<Ctx*>(p);
    const size_t n = c->log.size() < cap ? c->log.size() : cap;
    std::memcpy(out, c->log.data(), n * sizeof(uint32_t));
    return c->log.size();
}
}
