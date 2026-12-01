// Differential fuzz oracle for the PPU.  Loads two test shims (reference and
// candidate) and compares rendered pixels, active geometry and non-derived
// serialized machine state after every line.  The framebuffer is compared
// explicitly because it is no longer serialized in current revisions.
// SPDX-License-Identifier: GPL-3.0-or-later
#include <dlfcn.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

constexpr int kWidth = 320;
constexpr int kHeight = 240;

struct Api {
    void* h = nullptr;
    void* (*create)() = nullptr;
    void (*destroy)(void*) = nullptr;
    void (*reset)(void*) = nullptr;
    void (*start_frame)(void*) = nullptr;
    void (*end_frame)(void*) = nullptr;
    void (*render_line)(void*, int) = nullptr;
    void (*write_reg)(void*, uint32_t, uint16_t) = nullptr;
    void (*write_palette)(void*, uint32_t, uint16_t) = nullptr;
    void (*write_vram)(void*, uint32_t, uint16_t) = nullptr;
    void (*write_vram_byte)(void*, uint32_t, uint8_t) = nullptr;
    uint8_t (*read_vram_byte)(void*, uint32_t) = nullptr;
    uint16_t (*read_reg)(void*, uint32_t) = nullptr;
    size_t (*state)(void*, uint8_t*, size_t) = nullptr;
    size_t (*load_state)(void*, const uint8_t*, size_t) = nullptr;
    void (*state_framebuffer)(void*, size_t*, size_t*) = nullptr;
    const uint32_t* (*framebuffer)(void*) = nullptr;
    unsigned (*active_width)(void*) = nullptr;
    unsigned (*active_height)(void*) = nullptr;
    int (*output_offset)(void*) = nullptr;
    void (*set_corrupt)(void*, int) = nullptr;
};

bool load(const char* path, Api& a) {
    a.h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!a.h) {
        std::fprintf(stderr, "%s\n", dlerror());
        return false;
    }
#define SYM(field, name) \
    a.field = reinterpret_cast<decltype(a.field)>(dlsym(a.h, name)); \
    if (!a.field) { std::fprintf(stderr, "missing %s in %s\n", name, path); return false; }
    SYM(create, "ppu_create")
    SYM(destroy, "ppu_destroy")
    SYM(reset, "ppu_reset")
    SYM(start_frame, "ppu_start_frame")
    SYM(end_frame, "ppu_end_frame")
    SYM(render_line, "ppu_render_line")
    SYM(write_reg, "ppu_write_reg")
    SYM(write_palette, "ppu_write_palette")
    SYM(write_vram, "ppu_write_vram")
    SYM(write_vram_byte, "ppu_write_vram_byte")
    SYM(read_vram_byte, "ppu_read_vram_byte")
    SYM(read_reg, "ppu_read_reg")
    SYM(state, "ppu_state")
    SYM(load_state, "ppu_load_state")
    SYM(state_framebuffer, "ppu_state_framebuffer")
    SYM(framebuffer, "ppu_framebuffer")
    SYM(active_width, "ppu_active_width")
    SYM(active_height, "ppu_active_height")
    SYM(output_offset, "ppu_output_offset")
    SYM(set_corrupt, "ppu_set_corrupt")
#undef SYM
    return true;
}

uint64_t rng = 0x123456789ABCDEF0ULL;
uint32_t rnd() {
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return static_cast<uint32_t>(rng >> 16);
}

// Normalize presentation fields not exercised by this fuzzer. The prefix
// is fixed for the revisions this tool targets:
// 256 registers, 256 palette entries and 64K VRAM words.
std::vector<uint8_t> machine_state(Api& api, void* p, size_t fb_off,
                                   size_t fb_len, size_t* raw_size) {
    std::vector<uint8_t> raw(api.state(p, nullptr, 0));
    api.state(p, raw.data(), raw.size());
    *raw_size = raw.size();
    // The v7 staging row is only sampled by the machine's frame-wrap
    // path; test_bus frame-boundary exercises its save/load behavior.
    constexpr size_t ppu_state_tail = 45; // beam, ROZ, mask, palette dirty
    constexpr size_t pending_row = 2 + 320 * 4; // mode and pixels
    if (raw.size() == fb_off + ppu_state_tail + pending_row)
        raw.resize(fb_off + ppu_state_tail);
    if (raw.size() >= fb_off + fb_len + 44) {
        std::vector<uint8_t> out;
        out.reserve(raw.size() - fb_len);
        out.insert(out.end(), raw.begin(), raw.begin() + fb_off);
        out.insert(out.end(), raw.begin() + fb_off + fb_len, raw.end());
        return out;
    }
    return raw;
}

struct Both {
    Api& a;
    Api& b;
    void* pa;
    void* pb;

    void reset() { a.reset(pa); b.reset(pb); }
    void start() { a.start_frame(pa); b.start_frame(pb); }
    void end() { a.end_frame(pa); b.end_frame(pb); }
    void line(int l) { a.render_line(pa, l); b.render_line(pb, l); }
    void reg(uint32_t i, uint16_t v) {
        a.write_reg(pa, i, v);
        b.write_reg(pb, i, v);
    }
    void pal(uint32_t i, uint16_t v) {
        a.write_palette(pa, i, v);
        b.write_palette(pb, i, v);
    }
    void vram(uint32_t off, uint16_t v) {
        a.write_vram(pa, off, v);
        b.write_vram(pb, off, v);
    }
    void vram_byte(uint32_t off, uint8_t v) {
        a.write_vram_byte(pa, off, v);
        b.write_vram_byte(pb, off, v);
    }
};

size_t g_fb_off = 0;
size_t g_fb_len = 0;
int g_failures = 0;
bool g_quiet = false;

void dump_state(const std::vector<uint8_t>& ref,
                const std::vector<uint8_t>& cand, int scenario, int line) {
    char path[256];
    std::snprintf(path, sizeof(path), "ppu_mismatch_%d_%d.ref", scenario, line);
    if (FILE* f = std::fopen(path, "wb")) {
        std::fwrite(ref.data(), 1, ref.size(), f);
        std::fclose(f);
    }
    std::snprintf(path, sizeof(path), "ppu_mismatch_%d_%d.cand", scenario, line);
    if (FILE* f = std::fopen(path, "wb")) {
        std::fwrite(cand.data(), 1, cand.size(), f);
        std::fclose(f);
    }
}

bool compare_machine(Api& a, Api& b, Both& s, int scenario, int line) {
    size_t raws[2] = {0, 0};
    std::vector<uint8_t> sa =
        machine_state(a, s.pa, g_fb_off, g_fb_len, &raws[0]);
    std::vector<uint8_t> sb =
        machine_state(b, s.pb, g_fb_off, g_fb_len, &raws[1]);
    if (sa.size() != sb.size()) {
        std::fprintf(stderr,
                     "MACHINE STATE SIZE MISMATCH scenario=%d line=%d raw=%zu/%zu "
                     "machine=%zu/%zu\n",
                     scenario, line, raws[0], raws[1], sa.size(), sb.size());
        ++g_failures;
        return false;
    }
    if (std::memcmp(sa.data(), sb.data(), sa.size()) == 0)
        return true;
    size_t off = 0;
    while (off < sa.size() && sa[off] == sb[off])
        ++off;
    if (!g_quiet) {
        std::fprintf(stderr,
                     "MACHINE STATE MISMATCH scenario=%d line=%d offset=%zu "
                     "ref=%02x cand=%02x raw=%zu/%zu\n",
                     scenario, line, off, sa[off], sb[off], raws[0], raws[1]);
        dump_state(sa, sb, scenario, line);
        ++g_failures;
    }
    return false;
}

bool compare_line(Api& a, Api& b, Both& s, int scenario, int line) {
    if (line < 0 || line >= kHeight)
        return true;
    const uint32_t* fa = a.framebuffer(s.pa);
    const uint32_t* fb = b.framebuffer(s.pb);
    const size_t base = static_cast<size_t>(line) * kWidth;
    for (int x = 0; x < kWidth; ++x) {
        if (fa[base + x] == fb[base + x])
            continue;
        if (!g_quiet) {
            std::fprintf(stderr,
                         "PIXEL MISMATCH scenario=%d line=%d x=%d ref=%08x cand=%08x\n",
                         scenario, line, x, fa[base + x], fb[base + x]);
            ++g_failures;
        }
        return false;
    }
    return true;
}

bool compare_frame(Api& a, Api& b, Both& s, int scenario) {
    const uint32_t* fa = a.framebuffer(s.pa);
    const uint32_t* fb = b.framebuffer(s.pb);
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            const size_t i = static_cast<size_t>(y) * kWidth + x;
            if (fa[i] == fb[i])
                continue;
            std::fprintf(stderr,
                         "FRAME PIXEL MISMATCH scenario=%d y=%d x=%d "
                         "ref=%08x cand=%08x\n",
                         scenario, y, x, fa[i], fb[i]);
            ++g_failures;
            return false;
        }
    }
    return true;
}

bool compare_geometry(Api& a, Api& b, Both& s, int scenario, const char* where) {
    const unsigned aw = a.active_width(s.pa);
    const unsigned ah = a.active_height(s.pa);
    const int ao = a.output_offset(s.pa);
    const unsigned bw = b.active_width(s.pb);
    const unsigned bh = b.active_height(s.pb);
    const int bo = b.output_offset(s.pb);
    if (aw == bw && ah == bh && ao == bo)
        return true;
    std::fprintf(stderr,
                 "GEOMETRY MISMATCH scenario=%d %s ref=%ux%u+%d cand=%ux%u+%d\n",
                 scenario, where, aw, ah, ao, bw, bh, bo);
    ++g_failures;
    return false;
}

bool compare(Api& a, Api& b, Both& s, int scenario, int line) {
    bool ok = compare_geometry(a, b, s, scenario, "line");
    ok &= compare_machine(a, b, s, scenario, line);
    ok &= compare_line(a, b, s, scenario, line);
    return ok;
}

void scenario(Both& s, int index) {
    const bool structured = (index % 3) != 0;
    s.reset();
    for (uint32_t i = 0; i < 256; ++i)
        s.reg(i, static_cast<uint16_t>(rnd()));
    for (uint32_t i = 0; i < 256; ++i)
        s.pal(i, static_cast<uint16_t>(rnd()));
    for (uint32_t i = 0; i < 0x10000; ++i)
        s.vram(i * 2, static_cast<uint16_t>(rnd()));

    if (!structured) {
        s.reg(0x04, static_cast<uint16_t>(rnd() | 0x0008));
        s.reg(0x10, static_cast<uint16_t>(rnd() & 0x7F00));
        s.reg(0x11, static_cast<uint16_t>(rnd() & 0x7F));
        s.reg(0x13, static_cast<uint16_t>(rnd()));
        s.reg(0xF8, static_cast<uint16_t>(rnd() & 0x7F));
    } else {
        s.reg(0x04, 0x0008 | 0x0080 | 0x0040 | 0x0020 | 0x0010 | 0x0004);
        s.reg(0x10, 0x0000);
        s.reg(0x11, 127);
        s.reg(0x13, static_cast<uint16_t>(rnd() & 1));
        s.reg(0xF8, static_cast<uint16_t>(rnd() & 7));
        // 128 sprites covering every mask mode, priority, scale and flip.
        for (int i = 0; i < 128; ++i) {
            const uint16_t y = static_cast<uint16_t>((i * 2 + (rnd() & 1)) & 0x1FF);
            const uint16_t w0 = static_cast<uint16_t>(y | ((rnd() & 0xF) << 9) |
                                                       (rnd() & 0x6000));
            const uint16_t w1 = static_cast<uint16_t>((rnd() & 0xFF) |
                                                       ((i & 3) << 8) |
                                                       (((i >> 2) & 3) << 3) |
                                                       ((i & 1) ? 0x0800 : 0) |
                                                       ((i & 2) ? 0x0400 : 0) |
                                                       ((i & 0xF) << 12));
            const uint16_t w2 = static_cast<uint16_t>((rnd() & 0x1FF) |
                                                       (((i >> 3) & 0x1F) << 11) |
                                                       ((i & 3) << 9));
            const uint16_t w3 = static_cast<uint16_t>(((i & 1) ? 0x8000 : 0) |
                                                       (rnd() & 0x7FFF));
            s.vram(static_cast<uint32_t>(i) * 8 + 0, w0);
            s.vram(static_cast<uint32_t>(i) * 8 + 2, w1);
            s.vram(static_cast<uint32_t>(i) * 8 + 4, w2);
            s.vram(static_cast<uint32_t>(i) * 8 + 6, w3);
        }
        // Four tilemaps with every priority/tie/add combination in play.
        for (int layer = 0; layer < 4; ++layer) {
            const uint32_t base = 0x80u + static_cast<uint32_t>(layer) * 0x10u;
            s.reg(base + 0, static_cast<uint16_t>((rnd() & 0x7F) | 0x8000));
            s.reg(base + 1, static_cast<uint16_t>(rnd()));
            s.reg(base + 2, static_cast<uint16_t>(rnd()));
            s.reg(base + 3, static_cast<uint16_t>(rnd()));
            s.reg(base + 4, static_cast<uint16_t>(rnd() & 0x3FFF));
            s.reg(base + 5, static_cast<uint16_t>(rnd() & 0x7FFF));
            s.reg(base + 6, static_cast<uint16_t>(rnd() & 0x3FFF));
            s.reg(base + 7, static_cast<uint16_t>(rnd() & 0x3FFF));
        }
        // Windows and ROZ with random affine coefficients and mosaic.
        s.reg(0xE8, 0x0002);
        s.reg(0xE9, static_cast<uint16_t>(rnd() & 0x3FFF));
        s.reg(0xEA, static_cast<uint16_t>(rnd() & 0x3FF));
        s.reg(0xEC, 0x0002);
        s.reg(0xED, static_cast<uint16_t>(rnd() & 0x3FFF));
        s.reg(0xEE, static_cast<uint16_t>(rnd() & 0x3FF));
        s.reg(0xC0, static_cast<uint16_t>(rnd() | 0x0020));
        s.reg(0xC1, static_cast<uint16_t>(rnd()));
        for (uint32_t r = 0xC2; r <= 0xCF; ++r)
            s.reg(r, static_cast<uint16_t>(rnd()));
    }
}

// Candidate-only self-checks: sprite-cache invalidation, save-state restore
// and a deliberately corrupted pixel.  These establish the oracle itself
// works; they are not hardware-accuracy evidence.
struct Scene {
    void* p = nullptr;
    Api* api = nullptr;
};

void put_sprite(Api& a, void* p, uint16_t desc_word, uint16_t x, uint16_t y,
                uint16_t tile) {
    const uint16_t w0 = static_cast<uint16_t>(y | (1u << 9) | (3u << 13));
    const uint16_t w1 = static_cast<uint16_t>(0x0000);
    const uint16_t w2 = static_cast<uint16_t>(x | (5u << 11));
    const uint16_t w3 = static_cast<uint16_t>(0x8000 | tile);
    a.write_vram(p, desc_word * 2u + 0u, w0);
    a.write_vram(p, desc_word * 2u + 2u, w1);
    a.write_vram(p, desc_word * 2u + 4u, w2);
    a.write_vram(p, desc_word * 2u + 6u, w3);
}

void fill_tile(Api& a, void* p, uint16_t tile, uint16_t word) {
    for (int row = 0; row < 8; ++row) {
        a.write_vram(p, tile * 32u + row * 4u, word);
        a.write_vram(p, tile * 32u + row * 4u + 2u, word);
    }
}

void set_scene(Scene& sc, uint16_t table_base_reg, uint16_t table_word,
               uint16_t count_reg, uint16_t x, uint16_t y, bool wrapped = false) {
    Api& a = *sc.api;
    a.write_reg(sc.p, 0x04, 0x0008);       // H256, sprites enabled
    a.write_reg(sc.p, 0x10, table_base_reg);
    a.write_reg(sc.p, 0x11, count_reg);
    a.write_reg(sc.p, 0x13, 0);
    a.write_palette(sc.p, 1, 0x7FFF);   // white
    a.write_palette(sc.p, 2, 0x03E0);   // green
    a.write_palette(sc.p, 3, 0x7C00);   // blue
    a.write_palette(sc.p, 0x11, 0x7FFF);
    a.write_palette(sc.p, 0x22, 0x03E0);
    a.write_palette(sc.p, 0x33, 0x7C00);
    // These 4bpp direct descriptors use bank 8: descriptor bit 15 also
    // belongs to the bank nibble. It is not bit 15 of a palette word.
    a.write_palette(sc.p, 0x81, 0x7FFF);
    a.write_palette(sc.p, 0x82, 0x03E0);
    a.write_palette(sc.p, 0x83, 0x7C00);
    fill_tile(a, sc.p, 1, 0x1111);
    fill_tile(a, sc.p, 2, 0x2222);
    fill_tile(a, sc.p, 3, 0x3333);
    put_sprite(a, sc.p, table_word, x, y, 1);
    if (wrapped)
        put_sprite(a, sc.p, 0x0000, 100, 0, 2);
    a.start_frame(sc.p);
}

bool same_line(Api& api, void* a, void* b, int line) {
    const uint32_t* fa = api.framebuffer(a);
    const uint32_t* fb = api.framebuffer(b);
    const size_t base = static_cast<size_t>(line) * kWidth;
    for (int x = 0; x < kWidth; ++x)
        if (fa[base + x] != fb[base + x])
            return false;
    return true;
}

bool cache_case(Api& api, const char* name, uint16_t table_reg,
                uint16_t table_word, uint16_t desc_word, uint16_t count_reg,
                bool byte_write, bool wrapped) {
    Scene a{api.create(), &api};
    Scene fresh{api.create(), &api};
    set_scene(a, table_reg, table_word, count_reg, 10, 0, wrapped);
    a.api->render_line(a.p, 0);           // populate the descriptor cache
    // Change the direct tile pointer or X position of one descriptor.
    if (byte_write) {
        const uint32_t desc_byte = (desc_word + 3u) * 2u + 1u;
        const uint8_t old = api.read_vram_byte(a.p, desc_byte);
        api.write_vram_byte(a.p, desc_byte, static_cast<uint8_t>(old ^ 1));
    } else {
        api.write_vram(a.p, (desc_word + 2u) * 2u, 50u | (5u << 11));
    }
    a.api->render_line(a.p, 0);
    const size_t n = api.state(a.p, nullptr, 0);
    std::vector<uint8_t> st(n);
    api.state(a.p, st.data(), st.size());
    if (api.load_state(fresh.p, st.data(), st.size()) != st.size()) {
        std::fprintf(stderr, "cache selftest %s: state load failed\n", name);
        return false;
    }
    fresh.api->render_line(fresh.p, 0);
    const bool ok = same_line(api, a.p, fresh.p, 0);
    if (!ok)
        std::fprintf(stderr, "cache selftest %s: stale pixels\n", name);
    api.destroy(a.p);
    api.destroy(fresh.p);
    return ok;
}

bool selftest(Api& api) {
    bool ok = true;
    // Cache invalidation after a descriptor byte write.
    ok &= cache_case(api, "byte write", 0x0100, 0x0200, 0x0200, 0, true, false);
    // Cache invalidation after a descriptor word write.
    ok &= cache_case(api, "word write", 0x0100, 0x0200, 0x0200, 0, false, false);
    // A descriptor table that wraps past $FFFF; modify the wrapped entry.
    ok &= cache_case(api, "wrapped byte write", 0x7FFE, 0xFFFC, 0x0000, 1,
                     true, true);
    ok &= cache_case(api, "wrapped word write", 0x7FFE, 0xFFFC, 0x0000, 1,
                     false, true);
    // Register changes must invalidate the cache too.
    {
        Scene a{api.create(), &api};
        Scene fresh{api.create(), &api};
        set_scene(a, 0x0100, 0x0200, 0, 10, 0);
        api.render_line(a.p, 0);
        api.write_reg(a.p, 0x11, 1);     // count and therefore table size
        api.render_line(a.p, 0);
        const size_t n = api.state(a.p, nullptr, 0);
        std::vector<uint8_t> st(n);
        api.state(a.p, st.data(), st.size());
        api.load_state(fresh.p, st.data(), st.size());
        api.render_line(fresh.p, 0);
        if (!same_line(api, a.p, fresh.p, 0)) {
            std::fprintf(stderr, "cache selftest register write: stale pixels\n");
            ok = false;
        }
        api.destroy(a.p);
        api.destroy(fresh.p);
    }
    // Save-state restoration must render the same remaining lines.
    {
        Scene a{api.create(), &api};
        Scene b{api.create(), &api};
        set_scene(a, 0x0100, 0x0200, 0, 10, 0);
        for (int line = 0; line < 40; ++line)
            api.render_line(a.p, line);
        const size_t n = api.state(a.p, nullptr, 0);
        std::vector<uint8_t> st(n);
        api.state(a.p, st.data(), st.size());
        if (api.load_state(b.p, st.data(), st.size()) != st.size()) {
            std::fprintf(stderr, "restore selftest: state load failed\n");
            ok = false;
        } else {
            for (int line = 40; line < kHeight; ++line) {
                api.render_line(a.p, line);
                api.render_line(b.p, line);
                if (!same_line(api, a.p, b.p, line)) {
                    std::fprintf(stderr, "restore selftest: line %d differs\n", line);
                    ok = false;
                    break;
                }
            }
        }
        api.destroy(a.p);
        api.destroy(b.p);
    }
    // A deliberately wrong pixel must be detected by the same comparison the
    // differential run uses.
    {
        Both s{api, api, api.create(), api.create()};
        s.reset();
        s.reg(0x04, 0x0008);
        s.start();
        api.set_corrupt(s.pb, 1);
        s.line(0);
        g_quiet = true;
        const bool detected = !compare_line(api, api, s, 0, 0);
        g_quiet = false;
        api.set_corrupt(s.pb, 0);
        s.line(0);
        const bool clean = compare_line(api, api, s, 0, 0);
        if (!detected || !clean) {
            std::fprintf(stderr,
                         "mutation selftest: detected=%d clean=%d\n",
                         detected, clean);
            ok = false;
        }
        api.destroy(s.pa);
        api.destroy(s.pb);
    }

    if (!ok) {
        std::fprintf(stderr, "ppu selftest FAILED\n");
        return false;
    }
    std::printf("ppu selftest passed\n");
    return true;
}

} // namespace

int main(int argc, char** argv) {
    const char* ref_path = argc > 1 ? argv[1] : "./libppu_ref.so";
    const char* cand_path = argc > 2 ? argv[2] : "./libppu_cand.so";
    int scenarios = argc > 3 ? std::atoi(argv[3]) : 120;
    if (argc > 4)
        rng = std::strtoull(argv[4], nullptr, 0);

    Api a, b;
    if (!load(ref_path, a) || !load(cand_path, b))
        return 2;

    a.state_framebuffer(nullptr, &g_fb_off, &g_fb_len);
    b.state_framebuffer(nullptr, &g_fb_off, &g_fb_len);

    Both s{a, b, a.create(), b.create()};
    size_t raw_a = 0, raw_b = 0;
    const size_t ma = machine_state(a, s.pa, g_fb_off, g_fb_len, &raw_a).size();
    const size_t mb = machine_state(b, s.pb, g_fb_off, g_fb_len, &raw_b).size();
    std::printf("state_size raw_ref=%zu raw_cand=%zu machine_ref=%zu machine_cand=%zu\n",
                raw_a, raw_b, ma, mb);
    if (ma != mb)
        return 2;

    if (!selftest(b))
        return 1;

    for (int i = 0; i < scenarios; ++i) {
        char sbuf[32];
        std::snprintf(sbuf, sizeof(sbuf), "%d", i);
        setenv("PPU_SCENARIO", sbuf, 1);
        scenario(s, i);
        const bool toggle_layers = (i & 3) == 3;
        if (toggle_layers) {
            // Prime the previous-frame sprite-mask flag with the same
            // populated scene, so transitions also exercise masked blends.
            s.start();
            for (int line = 0; line < 262; ++line)
                s.line(line);
            s.end();
        }
        s.start();
        if (!compare_geometry(a, b, s, i, "start") ||
            !compare_machine(a, b, s, i, -1))
            return 1;
        for (int line = 0; line < 262; ++line) {
            if ((rnd() & 15) == 0)
                s.reg(rnd() & 0xFF, static_cast<uint16_t>(rnd()));
            if (toggle_layers) {
                // Alternate mixed scenes with zero/one background and
                // toggle sprites and width, reusing the same scratch rows.
                constexpr int simple[] = {0, 0x80, 0x40, 0x20, 0x10, 0x04};
                const int flags = (line & 1) ? simple[(line / 2) % 6] : (rnd() & 0xFF);
                s.reg(0x04, static_cast<uint16_t>(flags | (rnd() & 0x108)));
            }
            if ((rnd() & 63) == 0)
                s.pal(rnd() & 0xFF, static_cast<uint16_t>(rnd()));
            if ((rnd() & 63) == 0)
                s.vram((rnd() & 0xFFFF) * 2, static_cast<uint16_t>(rnd()));
            if ((rnd() & 63) == 0)
                s.vram_byte((rnd() & 0x1FFFF), static_cast<uint8_t>(rnd()));
            s.line(line);
            if (!compare(a, b, s, i, line))
                return 1;
        }
        s.end();
        if (!compare_geometry(a, b, s, i, "end") ||
            !compare_machine(a, b, s, i, 262) ||
            !compare_frame(a, b, s, i))
            return 1;
    }

    std::printf("ppu differential fuzz passed: %d scenarios\n", scenarios);
    a.destroy(s.pa);
    b.destroy(s.pb);
    return g_failures ? 1 : 0;
}
