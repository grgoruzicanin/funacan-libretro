// funacan - minimal libretro frontend used by the regression tests.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "libretro.h"

#include "../src/crc32.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

using fn_void = void (*)();
using fn_bool = bool (*)();
using fn_uint = unsigned (*)();
using fn_size = size_t (*)();
using fn_serialize = bool (*)(void*, size_t);

retro_environment_t env_cb;
retro_video_refresh_t video_cb;
retro_audio_sample_batch_t audio_batch_cb;
retro_input_poll_t input_poll_cb;
retro_input_state_t input_state_cb;
retro_log_printf_t log_cb;

struct Frame {
    unsigned width = 0;
    unsigned height = 0;
    std::vector<uint32_t> pixels;
};

Frame current_frame;
uint64_t frame_hash = 1469598103934665603ULL;
uint64_t last_frame_hash = 0;
uint64_t audio_hash = 1469598103934665603ULL;
size_t audio_samples = 0;
size_t audio_frames_total = 0;
size_t audio_frame_min = static_cast<size_t>(-1);
size_t audio_frame_max = 0;
size_t audio_this_frame = 0;
int current_frame_index = 0;
bool verbose = false;
int start_frame = 300;
int start_len = 40;
bool press_all = false;
bool replay_phase = false;
const char* wav_path = nullptr;
std::vector<int16_t> wav_data;
struct Press { unsigned id; int start; int len; };
std::vector<Press> presses;
struct Shot { int frame; std::string path; };
std::vector<Shot> shots;
std::string overscan_value = "Hardware";
bool allow_unverified_data = false;
const char* system_dir = nullptr;

void puts_log(enum retro_log_level level, const char* fmt, ...) {
    if (!verbose && level < RETRO_LOG_WARN)
        return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

bool environment(unsigned cmd, void* data) {
    switch (cmd) {
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        return *static_cast<retro_pixel_format*>(data) == RETRO_PIXEL_FORMAT_XRGB8888;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
        *static_cast<const char**>(data) = system_dir;
        return *static_cast<const char**>(data) != nullptr;
    case RETRO_ENVIRONMENT_SET_SERIALIZATION_QUIRKS:
        *static_cast<uint64_t*>(data) &= RETRO_SERIALIZATION_QUIRK_ENDIAN_DEPENDENT;
        return true;
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        static_cast<retro_log_callback*>(data)->log = puts_log;
        return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        auto* v = static_cast<retro_variable*>(data);
        if (v->key && std::strcmp(v->key, "funacan_overscan") == 0) {
            v->value = overscan_value.c_str();
            return true;
        }
        if (v->key && std::strcmp(v->key, "funacan_allow_unverified_data") == 0) {
            v->value = allow_unverified_data ? "Enabled" : "Disabled";
            return true;
        }
        v->value = nullptr;
        return false;
    }
    case RETRO_ENVIRONMENT_SET_VARIABLES:
    case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
    case RETRO_ENVIRONMENT_SET_CONTROLLER_INFO:
    case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME:
    case RETRO_ENVIRONMENT_SET_GEOMETRY:
        return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        *static_cast<bool*>(data) = false;
        return true;
    case RETRO_ENVIRONMENT_SET_MESSAGE: {
        auto* msg = static_cast<retro_message*>(data);
        fprintf(stderr, "[frontend message] %s\n", msg->msg);
        return true;
    }
    default:
        return false;
    }
}

void video_refresh(const void* data, unsigned width, unsigned height, size_t pitch) {
    if (!data)
        return;
    current_frame.width = width;
    current_frame.height = height;
    current_frame.pixels.resize(width * height);
    for (unsigned y = 0; y < height; ++y) {
        const auto* row = static_cast<const uint8_t*>(data) + y * pitch;
        std::memcpy(&current_frame.pixels[y * width], row, width * sizeof(uint32_t));
    }
    uint64_t h = 1469598103934665603ULL;
    for (uint32_t p : current_frame.pixels) {
        h ^= p;
        h *= 1099511628211ULL;
    }
    last_frame_hash = h;
    frame_hash ^= h;
    frame_hash *= 1099511628211ULL;
}

void input_poll() {}

int16_t input_state(unsigned port, unsigned device, unsigned, unsigned id) {
    if (port != 0 || device != RETRO_DEVICE_JOYPAD)
        return 0;
    // Hold Start over a configurable window so a game can leave its attract
    // mode without a per-game script.
    for (const auto& p : presses) {
        if (p.id == id && current_frame_index >= p.start &&
            current_frame_index < p.start + p.len)
            return 1;
    }
    if (current_frame_index >= start_frame && current_frame_index < start_frame + start_len) {
        if (press_all)
            return 1;
        if (id == RETRO_DEVICE_ID_JOYPAD_START)
            return 1;
    }
    return 0;
}

size_t audio_batch(const int16_t* data, size_t frames) {
    if (!replay_phase)
        wav_data.insert(wav_data.end(), data, data + frames * 2);
    audio_samples += frames;
    audio_frames_total += frames;
    audio_this_frame += frames;
    for (size_t i = 0; i < frames * 2; ++i) {
        audio_hash ^= static_cast<uint16_t>(data[i]);
        audio_hash *= 1099511628211ULL;
    }
    return frames;
}

bool write_ppm(const char* path, const Frame& f) {
    FILE* out = fopen(path, "wb");
    if (!out)
        return false;
    fprintf(out, "P6 %u %u 255\n", f.width, f.height);
    for (uint32_t p : f.pixels) {
        fputc((p >> 16) & 0xFF, out);
        fputc((p >> 8) & 0xFF, out);
        fputc(p & 0xFF, out);
    }
    fclose(out);
    return true;
}

uint64_t hash_bytes(const void* data, size_t size) {
    uint64_t h = 1469598103934665603ULL;
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

struct State {
    std::vector<uint8_t> data;
    uint64_t hash = 0;
};

State save_state(fn_size serialize_size, fn_serialize serialize) {
    State s;
    s.data.resize(serialize_size());
    if (!serialize(s.data.data(), s.data.size())) {
        fprintf(stderr, "retro_serialize failed\n");
        exit(2);
    }
    s.hash = hash_bytes(s.data.data(), s.data.size());
    return s;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 4) {
        fprintf(stderr,
                "usage: %s CORE ROM FRAMES [system=DIR] [ppm=OUT] [state=OUT] "
                "[loadstate=FILE] [statecheck=1] [resettest=1] [sramtest=1|absent]"
                " [allow-unverified-data=1]\n",
                argv[0]);
        return 2;
    }

    const char* core_path = argv[1];
    const char* rom_path = argv[2];
    const int frames = std::atoi(argv[3]);
    const char* ppm_path = nullptr;
    const char* state_path = nullptr;
    const char* load_state_path = nullptr;
    bool sram_test = false;
    bool sram_absent = false;
    bool state_check = false;
    bool reset_test = false;
    system_dir = std::getenv("FUNACAN_SYSTEM");
    for (int i = 4; i < argc; ++i) {
        if (std::strncmp(argv[i], "system=", 7) == 0)
            system_dir = argv[i] + 7;
        else if (std::strncmp(argv[i], "ppm=", 4) == 0)
            ppm_path = argv[i] + 4;
        else if (std::strncmp(argv[i], "state=", 6) == 0)
            state_path = argv[i] + 6;
        else if (std::strncmp(argv[i], "loadstate=", 10) == 0)
            load_state_path = argv[i] + 10;
        else if (std::strcmp(argv[i], "statecheck=1") == 0)
            state_check = true;
        else if (std::strncmp(argv[i], "shot=", 5) == 0) {
            char path[512] = {0};
            int sh_frame = 0;
            if (std::sscanf(argv[i] + 5, "%d:%511s", &sh_frame, path) == 2)
                shots.push_back({sh_frame, path});
        }
        else if (std::strncmp(argv[i], "overscan=", 9) == 0)
            overscan_value = argv[i] + 9;
        else if (std::strcmp(argv[i], "allow-unverified-data=1") == 0)
            allow_unverified_data = true;
        else if (std::strncmp(argv[i], "wav=", 4) == 0)
            wav_path = argv[i] + 4;
        else if (std::strncmp(argv[i], "start=", 6) == 0)
            start_frame = std::atoi(argv[i] + 6);
        else if (std::strncmp(argv[i], "startlen=", 9) == 0)
            start_len = std::atoi(argv[i] + 9);
        else if (std::strcmp(argv[i], "all=1") == 0)
            press_all = true;
        else if (std::strncmp(argv[i], "press=", 6) == 0) {
            char name[32] = {0};
            int start = 0, len = 1;
            if (std::sscanf(argv[i] + 6, "%31[^:]:%d:%d", name, &start, &len) >= 2) {
                struct { const char* name; unsigned id; } table[] = {
                    {"A", RETRO_DEVICE_ID_JOYPAD_A}, {"B", RETRO_DEVICE_ID_JOYPAD_B},
                    {"X", RETRO_DEVICE_ID_JOYPAD_X}, {"Y", RETRO_DEVICE_ID_JOYPAD_Y},
                    {"L", RETRO_DEVICE_ID_JOYPAD_L}, {"R", RETRO_DEVICE_ID_JOYPAD_R},
                    {"SELECT", RETRO_DEVICE_ID_JOYPAD_SELECT}, {"START", RETRO_DEVICE_ID_JOYPAD_START},
                    {"UP", RETRO_DEVICE_ID_JOYPAD_UP}, {"DOWN", RETRO_DEVICE_ID_JOYPAD_DOWN},
                    {"LEFT", RETRO_DEVICE_ID_JOYPAD_LEFT}, {"RIGHT", RETRO_DEVICE_ID_JOYPAD_RIGHT},
                };
                for (const auto& t : table)
                    if (std::strcmp(name, t.name) == 0)
                        presses.push_back({t.id, start, len});
            }
        }
        else if (std::strcmp(argv[i], "sramtest=1") == 0)
            sram_test = true;
        else if (std::strcmp(argv[i], "sramtest=absent") == 0)
            sram_absent = true;
        else if (std::strcmp(argv[i], "resettest=1") == 0)
            reset_test = true;
        else if (std::strcmp(argv[i], "verbose") == 0)
            verbose = true;
    }

#ifdef _WIN32
    const auto h = LoadLibraryA(core_path);
    if (!h) {
        fprintf(stderr, "LoadLibrary failed (%lu)\n", GetLastError());
        return 2;
    }
    auto lookup = [&](const char* name) { return GetProcAddress(h, name); };
#else
    void* h = dlopen(core_path, RTLD_NOW);
    if (!h) {
        fprintf(stderr, "%s\n", dlerror());
        return 2;
    }
    auto lookup = [&](const char* name) { return dlsym(h, name); };
#endif

#define SYM(name) auto name = reinterpret_cast<decltype(&::name)>(lookup(#name)); \
    if (!name) { fprintf(stderr, "missing symbol %s\n", #name); return 2; }
    SYM(retro_set_environment)
    SYM(retro_set_video_refresh)
    SYM(retro_set_audio_sample_batch)
    SYM(retro_set_input_poll)
    SYM(retro_set_input_state)
    SYM(retro_init)
    SYM(retro_load_game)
    SYM(retro_run)
    SYM(retro_get_system_av_info)
    SYM(retro_serialize_size)
    SYM(retro_serialize)
    SYM(retro_unserialize)
    SYM(retro_get_memory_data)
    SYM(retro_get_memory_size)
    SYM(retro_reset)
    SYM(retro_unload_game)
    SYM(retro_deinit)
#undef SYM

    retro_set_environment(environment);
    retro_set_video_refresh(video_refresh);
    retro_set_audio_sample_batch(audio_batch);
    retro_set_input_poll(input_poll);
    retro_set_input_state(input_state);
    retro_init();

    retro_game_info game{};
    game.path = rom_path;
    if (!retro_load_game(&game)) {
        fprintf(stderr, "retro_load_game failed\n");
        return 1;
    }

    retro_system_av_info av{};
    retro_get_system_av_info(&av);
    fprintf(stderr, "AV: %.10f fps, %.4f Hz, %ux%u\n", av.timing.fps,
            av.timing.sample_rate, av.geometry.base_width, av.geometry.base_height);

    if (reset_test) {
        // A state captured immediately after reset, before any line has run,
        // must load and replay deterministically in the same process.
        const State reset_state = save_state(retro_serialize_size, retro_serialize);
        const bool immediate = retro_unserialize(reset_state.data.data(),
                                                 reset_state.data.size()) &&
            save_state(retro_serialize_size, retro_serialize).data == reset_state.data;
        uint64_t first = 0;
        for (int i = 0; i < 20; ++i)
            retro_run();
        first = frame_hash;
        const bool reloaded = retro_unserialize(reset_state.data.data(),
                                                reset_state.data.size());
        frame_hash = 1469598103934665603ULL;
        for (int i = 0; i < 20; ++i)
            retro_run();
        const bool replay = frame_hash == first;
        std::printf("resettest immediate=%s replay=%s\n",
                    immediate ? "ok" : "FAIL", replay ? "ok" : "FAIL");
        retro_unload_game();
        retro_deinit();
        return (immediate && reloaded && replay) ? 0 : 1;
    }

    auto no_save_ram = [&] {
        return retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) == 0 &&
               retro_get_memory_data(RETRO_MEMORY_SAVE_RAM) == nullptr;
    };
    if (sram_absent) {
        const bool absent = no_save_ram();
        retro_unload_game();
        retro_deinit();
        std::printf("sramtest absent=%s\n", absent ? "ok" : "FAIL");
        return absent ? 0 : 1;
    }

    if (sram_test) {
        auto* sram = static_cast<uint8_t*>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
        const size_t sram_size = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
        if (!sram || sram_size != 0x8000) {
            std::printf("sramtest=FAIL (expected 32 KiB)\n");
            retro_unload_game();
            retro_deinit();
            return 1;
        }
        std::vector<uint8_t> persisted(sram_size);
        for (size_t i = 0; i < sram_size; ++i)
            persisted[i] = static_cast<uint8_t>(i * 7 + (i >> 8) + 3);
        std::memcpy(sram, persisted.data(), sram_size);
        retro_reset();
        const bool reset_ok = retro_get_memory_data(RETRO_MEMORY_SAVE_RAM) == sram &&
                              std::memcmp(sram, persisted.data(), sram_size) == 0;

        State st = save_state(retro_serialize_size, retro_serialize);
        if (reset_ok)
            std::memset(sram, 0x5A, sram_size);
        const bool load_ok = retro_unserialize(st.data.data(), st.data.size());
        const bool state_ok = reset_ok && load_ok && std::memcmp(sram, persisted.data(), sram_size) == 0;
        retro_unload_game();
        const bool unloaded = no_save_ram();
        bool reinsert_ok = false;
        if (retro_load_game(&game)) {
            auto* fresh = static_cast<uint8_t*>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
            if (fresh && retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) == sram_size) {
                reinsert_ok = std::all_of(fresh, fresh + sram_size,
                                          [](uint8_t b) { return b == 0xFF; }) &&
                              retro_unserialize(st.data.data(), st.data.size()) &&
                              std::memcmp(fresh, persisted.data(), sram_size) == 0;
            }
        }
        std::printf("sramtest reset=%s state=%s reinsert=%s size=%zu\n",
                    reset_ok ? "ok" : "FAIL", state_ok ? "ok" : "FAIL",
                    unloaded && reinsert_ok ? "ok" : "FAIL", sram_size);
        retro_unload_game();
        retro_deinit();
        return (state_ok && unloaded && reinsert_ok) ? 0 : 1;
    }

    if (load_state_path) {
        FILE* f = fopen(load_state_path, "rb");
        if (!f) { fprintf(stderr, "cannot open state %s\n", load_state_path); return 1; }
        fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
        std::vector<uint8_t> st(static_cast<size_t>(n));
        if (fread(st.data(), 1, st.size(), f) != st.size()) { fclose(f); return 1; }
        fclose(f);
        if (!retro_unserialize(st.data(), st.size())) {
            fprintf(stderr, "initial retro_unserialize failed\n");
            return 1;
        }
        fprintf(stderr, "loaded initial state %s (%zu bytes)\n", load_state_path, st.size());
    }

    const int half = frames / 2;
    State mid_state;
    uint64_t mid_frame_hash = 0;
    int mid_width = 0, mid_height = 0;

    for (current_frame_index = 0; current_frame_index < frames; ++current_frame_index) {
        audio_this_frame = 0;
        if (current_frame_index == half) {
            mid_state = save_state(retro_serialize_size, retro_serialize);
            mid_frame_hash = frame_hash;
            mid_width = static_cast<int>(current_frame.width);
            mid_height = static_cast<int>(current_frame.height);
            audio_hash = 1469598103934665603ULL;
        }
        retro_run();
        for (const auto& sh : shots)
            if (sh.frame == current_frame_index + 1)
                write_ppm(sh.path.c_str(), current_frame);
        if (audio_this_frame < audio_frame_min)
            audio_frame_min = audio_this_frame;
        if (audio_this_frame > audio_frame_max)
            audio_frame_max = audio_this_frame;
    }

    const size_t first_audio = audio_frames_total;
    const State end_state = save_state(retro_serialize_size, retro_serialize);

    bool state_rejected = true;
    bool state_preserved = true;
    if (state_check) {
        const size_t header = 24;
        auto check_rejected = [&](std::vector<uint8_t> bad, const char* what) {
            const bool rejected =
                !retro_unserialize(bad.data(), bad.size());
            const State after = save_state(retro_serialize_size, retro_serialize);
            const bool kept = after.data == end_state.data;
            std::printf("statecheck %-12s rejected=%s preserved=%s\n",
                        what, rejected ? "yes" : "NO", kept ? "yes" : "NO");
            if (!kept) {
                size_t d = 0;
                while (d < after.data.size() && d < end_state.data.size() &&
                       after.data[d] == end_state.data[d]) ++d;
                std::printf("  first difference at %zu (%zu/%zu)\n", d,
                            after.data.size(), end_state.data.size());
                size_t p = 24;
                while (p < after.data.size() && p < end_state.data.size() &&
                       after.data[p] == end_state.data[p]) ++p;
                std::printf("  payload first difference at %zu\n", p);
            }
            state_rejected &= rejected;
            state_preserved &= kept;
        };
        // Version 7: 30 fixed-width CPU words, then Bus/PPU/APU.
        const size_t bus = header + 30 * 4;
        const size_t line_phase = bus + 0x18000 + 82 + 4;
        const size_t xfer = line_phase + 5;
        const size_t pending_video = xfer + 44 + 24;
        const size_t ppu_beam = pending_video + 17 + 2 * (256 + 256 + 0x10000);
        uint32_t version = 0;
        if (end_state.data.size() >= header)
            std::memcpy(&version, end_state.data.data() + 4, sizeof(version));
        const size_t next_frame_mode = ppu_beam + 45;
        if (version != 7 || end_state.data.size() < next_frame_mode + 2) {
            std::fprintf(stderr, "statecheck requires the Funacan version-7 layout\n");
            state_rejected = false;
            state_preserved = false;
        } else {
            auto finish_crc = [&](std::vector<uint8_t>& v) {
                const uint32_t c = funacan::crc32(v.data() + header, v.size() - header);
                std::memcpy(v.data() + 20, &c, sizeof(c));
            };
            auto mutate = [&](size_t offset, auto value, const char* name) {
                auto bad = end_state.data;
                std::memcpy(bad.data() + offset, &value, sizeof(value));
                finish_crc(bad);
                check_rejected(std::move(bad), name);
            };

            std::vector<uint8_t> bad_crc = end_state.data;
            bad_crc[header + 4] ^= 0x5A;
            check_rejected(std::move(bad_crc), "bad-crc");

            const auto& saved = end_state.data;
            auto truncated = saved;
            truncated.pop_back();
            check_rejected(std::move(truncated), "truncated");
            mutate(8, static_cast<uint8_t>(saved[8] ^ 1), "wrong-rom");
            const size_t sample_phase = saved.size() - 27;
            mutate(4, uint32_t{4}, "version-4");
            mutate(4, uint32_t{5}, "version-5-header");
            mutate(4, uint32_t{6}, "version-6-header");
            mutate(header + 23 * 4, uint32_t{4}, "68000-stop-bits");
            mutate(header + 28 * 4, uint32_t{0xFFFFFFFF}, "68000-reset-clocks");
            mutate(line_phase, int32_t{684}, "raster-phase");
            // Completed frames have wrapped to line 0. This is raster
            // status, not the independent, possibly still pending IRQ7.
            mutate(ppu_beam + 8, uint8_t{1}, "vblank-at-line-0");
            uint32_t parity = 0;
            std::memcpy(&parity, saved.data() + ppu_beam + 9, sizeof(parity));
            mutate(ppu_beam + 9, parity ^ 1u, "frame-parity");
            mutate(next_frame_mode, uint16_t{1}, "next-frame-mode");
            mutate(xfer + 29, int32_t{-1}, "negative-dma-timer");
            mutate(xfer + 33, int32_t{3}, "bad-dma-phase");
            mutate(xfer + 2, int32_t{2}, "bad-dma-channel");
            mutate(xfer + 14, uint32_t{65537}, "bad-dma-count");
            mutate(sample_phase, uint8_t{80}, "sample-phase");
            mutate(sample_phase + 1, uint8_t{255}, "sample-cursor");
            {
                auto bad = saved;
                const int32_t acc = 1;
                bad[sample_phase + 1] = 0; // no voices mixed in this period
                std::memcpy(bad.data() + sample_phase + 2, &acc, sizeof(acc));
                finish_crc(bad);
                check_rejected(std::move(bad), "unmixed-accumulator");
            }
            mutate(sample_phase - 6, int32_t{-1}, "apu-timer");
            mutate(saved.size() - 13, uint8_t{2}, "late-nonboolean");
            mutate(saved.size() - 12, uint16_t{0x8000}, "late-pad-bits");

            // Deterministic malformed-state fuzzing with valid checksums.
            // Corrupt a late bool or sample cursor, and mutate RAM and CPU
            // bytes too so rollback must actually restore changed data.
            uint32_t rng = 0x06A6A13u;
            auto rand = [&]() {
                rng ^= rng << 13;
                rng ^= rng >> 17;
                return rng ^= rng << 5;
            };
            bool fuzz_ok = true;
            for (int i = 0; i < 128; ++i) {
                auto bad = saved;
                bad[bus + rand() % 0x18000] ^= 0x80;
                bad[header + rand() % 120] ^= 0x40;
                bad[i & 1 ? sample_phase + 1 : saved.size() - 13] = 128 + rand() % 128;
                finish_crc(bad);
                if (retro_unserialize(bad.data(), bad.size()) ||
                    save_state(retro_serialize_size, retro_serialize).data != saved) {
                    fuzz_ok = false;
                    break;
                }
            }
            std::printf("statecheck seeded late mutations: %s\n", fuzz_ok ? "passed" : "FAILED");
            state_rejected &= fuzz_ok;
        }
    }
    const uint64_t end_frame_hash = last_frame_hash;
    const uint64_t second_audio_hash = audio_hash;
    const uint64_t end_width = current_frame.width;
    const uint64_t end_height = current_frame.height;

    if (ppm_path)
        write_ppm(ppm_path, current_frame);
    if (wav_path && !wav_data.empty()) {
        FILE* w = fopen(wav_path, "wb");
        if (w) {
            const uint32_t data_bytes = static_cast<uint32_t>(wav_data.size() * 2);
            const uint32_t rate = 44744;
            auto u32 = [&](uint32_t v) { fwrite(&v, 4, 1, w); };
            auto u16 = [&](uint16_t v) { fwrite(&v, 2, 1, w); };
            fwrite("RIFF", 1, 4, w); u32(36 + data_bytes); fwrite("WAVE", 1, 4, w);
            fwrite("fmt ", 1, 4, w); u32(16); u16(1); u16(2); u32(rate);
            u32(rate * 4); u16(4); u16(16);
            fwrite("data", 1, 4, w); u32(data_bytes);
            fwrite(wav_data.data(), 2, wav_data.size(), w);
            fclose(w);
        }
    }
    if (state_path) {
        FILE* f = fopen(state_path, "wb");
        if (f) {
            fwrite(end_state.data.data(), 1, end_state.data.size(), f);
            fclose(f);
        }
    }

    if (mid_state.data.empty()) {
        fprintf(stderr, "state round trip skipped (no mid-point)\n");
        retro_unload_game();
        retro_deinit();
        return 1;
    }

    if (!retro_unserialize(mid_state.data.data(), mid_state.data.size())) {
        fprintf(stderr, "retro_unserialize failed\n");
        return 1;
    }
    // Discard any audio queued by the load itself.
    replay_phase = true;
    current_frame_index = half;
    frame_hash = 0;
    last_frame_hash = 0;
    audio_hash = 1469598103934665603ULL;
    for (; current_frame_index < frames; ++current_frame_index)
        retro_run();

    const State replay_state = save_state(retro_serialize_size, retro_serialize);
    const bool state_identical = replay_state.data == end_state.data;
    const bool video_identical = last_frame_hash == end_frame_hash;
    const bool audio_identical = audio_hash == second_audio_hash;

    const size_t sram_size = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
    void* sram = retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);

    printf("frames=%d width=%llu height=%llu fps=%.10f rate=%.4f state=%zu "
           "sram=%zu audio_samples=%zu audio_per_frame=%.3f min=%zu max=%zu "
           "first_audio=%zu first_per_frame=%.3f video_replay=%s audio_replay=%s state_replay=%s sram_ptr=%s\n",
           frames, static_cast<unsigned long long>(end_width),
           static_cast<unsigned long long>(end_height), av.timing.fps,
           av.timing.sample_rate, end_state.data.size(), sram_size, audio_samples,
           frames ? static_cast<double>(audio_frames_total) / frames : 0.0,
           audio_frame_min, audio_frame_max, first_audio,
           frames ? static_cast<double>(first_audio) / frames : 0.0,
           video_identical ? "identical" : "DIFFERENT",
           audio_identical ? "identical" : "DIFFERENT",
           state_identical ? "identical" : "DIFFERENT", sram ? "yes" : "no");

    if (state_check && state_rejected && state_preserved && state_identical) {
        // Run directly after a failure (no intervening valid load), then
        // compare with the same input starting from the known-good state.
        auto next_frame = [&]() {
            last_frame_hash = 0;
            audio_hash = 1469598103934665603ULL;
            retro_run();
            return save_state(retro_serialize_size, retro_serialize);
        };
        auto bad = end_state.data;
        bad[24 + 30 * 4] ^= 0xFF; // changed RAM must have reached the decoder
        bad[bad.size() - 13] = 0xFF;
        const uint32_t crc = funacan::crc32(bad.data() + 24, bad.size() - 24);
        std::memcpy(bad.data() + 20, &crc, sizeof(crc));
        state_rejected &= !retro_unserialize(bad.data(), bad.size());
        const auto after_rejection = next_frame();
        const uint64_t v = last_frame_hash, a = audio_hash;
        state_preserved &= retro_unserialize(end_state.data.data(), end_state.data.size());
        const auto after_valid = next_frame();
        state_preserved &= after_rejection.data == after_valid.data &&
                           v == last_frame_hash && a == audio_hash;
        std::printf("statecheck immediate post-failure execution: %s\n",
                    state_preserved ? "identical" : "DIFFERENT");
    }

    retro_unload_game();
    retro_deinit();
    if (state_check && !(state_rejected && state_preserved))
        return 1;
    return (video_identical && audio_identical && state_identical) ? 0 : 1;
}
