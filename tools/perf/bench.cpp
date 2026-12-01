// Frame-time and save-state benchmark for a funacan core .so.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "libretro.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#ifndef _WIN32
#include <sys/resource.h>
#endif

namespace {
#ifdef _WIN32
void* open_core(const char* path) { return reinterpret_cast<void*>(LoadLibraryA(path)); }
void* core_symbol(void* h, const char* name) {
    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(h), name));
}
const char* core_error() { return "LoadLibrary failed"; }
void close_core(void* h) { FreeLibrary(static_cast<HMODULE>(h)); }
#else
void* open_core(const char* path) { return dlopen(path, RTLD_NOW | RTLD_LOCAL); }
void* core_symbol(void* h, const char* name) { return dlsym(h, name); }
const char* core_error() { return dlerror(); }
void close_core(void* h) { dlclose(h); }
#endif
retro_environment_t env_cb;
retro_video_refresh_t video_cb;
retro_audio_sample_batch_t audio_batch_cb;
retro_input_poll_t input_poll_cb;
retro_input_state_t input_state_cb;
const char* system_dir = nullptr;
int frame = 0;
bool environment(unsigned cmd, void* data) {
    switch (cmd) {
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        return *static_cast<retro_pixel_format*>(data) == RETRO_PIXEL_FORMAT_XRGB8888;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
        *static_cast<const char**>(data) = system_dir;
        return system_dir != nullptr;
    case RETRO_ENVIRONMENT_GET_VARIABLE:
        static_cast<retro_variable*>(data)->value = nullptr;
        return false;
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        *static_cast<bool*>(data) = false;
        return true;
    case RETRO_ENVIRONMENT_SET_VARIABLES:
    case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
    case RETRO_ENVIRONMENT_SET_CONTROLLER_INFO:
    case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME:
    case RETRO_ENVIRONMENT_SET_GEOMETRY:
        return true;
    default:
        return false;
    }
}
void video(const void*, unsigned, unsigned, size_t) {}
size_t audio(const int16_t*, size_t n) { return n; }
void poll() {}
int16_t input(unsigned port, unsigned device, unsigned, unsigned id) {
    if (port || device != RETRO_DEVICE_JOYPAD)
        return 0;
    if (id == RETRO_DEVICE_ID_JOYPAD_START &&
        ((frame >= 500 && frame < 620) || (frame >= 1500 && frame < 1620)))
        return 1;
    if (id == RETRO_DEVICE_ID_JOYPAD_B &&
        ((frame >= 700 && frame < 820) || (frame >= 1700 && frame < 1820)))
        return 1;
    return 0;
}
double ms(std::chrono::steady_clock::time_point a, std::chrono::steady_clock::time_point b) {
    return std::chrono::duration<double, std::milli>(b - a).count();
}
double percentile(std::vector<double> v, double p) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    size_t i = static_cast<size_t>(p * (v.size() - 1));
    return v[i];
}
} // namespace

int main(int argc, char** argv) {
    if (argc < 5) {
        std::fprintf(stderr, "usage: %s CORE ROM FRAMES system=DIR [warmup=N] [state=1]\n",
                     argv[0]);
        return 2;
    }
    int frames = std::atoi(argv[3]);
    int warmup = 300;
    bool state_bench = false;
    for (int i = 4; i < argc; ++i) {
        if (std::strncmp(argv[i], "system=", 7) == 0)
            system_dir = argv[i] + 7;
        else if (std::strncmp(argv[i], "warmup=", 7) == 0)
            warmup = std::atoi(argv[i] + 7);
        else if (std::strcmp(argv[i], "state=1") == 0)
            state_bench = true;
    }
    void* h = open_core(argv[1]);
    if (!h) { std::fprintf(stderr, "%s\n", core_error()); return 2; }
#define SYM(name) auto name = reinterpret_cast<decltype(&::name)>(core_symbol(h, #name)); \
    if (!name) { std::fprintf(stderr, "missing %s\n", #name); return 2; }
    SYM(retro_set_environment)
    SYM(retro_set_video_refresh)
    SYM(retro_set_audio_sample_batch)
    SYM(retro_set_input_poll)
    SYM(retro_set_input_state)
    SYM(retro_init)
    SYM(retro_load_game)
    SYM(retro_run)
    SYM(retro_serialize_size)
    SYM(retro_serialize)
    SYM(retro_unserialize)
    SYM(retro_unload_game)
    SYM(retro_deinit)
#undef SYM
    retro_set_environment(environment);
    retro_set_video_refresh(video);
    retro_set_audio_sample_batch(audio);
    retro_set_input_poll(poll);
    retro_set_input_state(input);
    retro_init();
    retro_game_info game{};
    game.path = argv[2];
    if (!retro_load_game(&game)) { std::fprintf(stderr, "load failed\n"); return 1; }
    for (frame = 0; frame < warmup; ++frame)
        retro_run();
    std::vector<double> times;
    times.reserve(frames);
    const auto all0 = std::chrono::steady_clock::now();
    for (int i = 0; i < frames; ++i, ++frame) {
        const auto t0 = std::chrono::steady_clock::now();
        retro_run();
        const auto t1 = std::chrono::steady_clock::now();
        times.push_back(ms(t0, t1));
    }
    const auto all1 = std::chrono::steady_clock::now();
    const double total = ms(all0, all1);
    double sum = 0;
    for (double t : times) sum += t;
    std::printf("frames=%d wall_ms=%.3f ms_per_frame=%.6f mean=%.6f median=%.6f "
                "p95=%.6f p99=%.6f min=%.6f max=%.6f",
                frames, total, total / frames, sum / frames,
                percentile(times, 0.5), percentile(times, 0.95),
                percentile(times, 0.99), percentile(times, 0.0),
                percentile(times, 1.0));
    if (state_bench) {
        const size_t size = retro_serialize_size();
        if (size == 0) {
            std::fprintf(stderr, "retro_serialize_size returned 0\n");
            return 1;
        }
        std::vector<uint8_t> buf(size);
        std::vector<double> sz, sv, ld;
        for (int i = 0; i < 10; ++i) {
            volatile size_t s = retro_serialize_size();
            if (static_cast<size_t>(s) != size) {
                std::fprintf(stderr, "warm-up serialize size changed: %zu (expected %zu)\n",
                             static_cast<size_t>(s), size);
                return 1;
            }
            if (!retro_serialize(buf.data(), size)) {
                std::fprintf(stderr, "warm-up retro_serialize failed\n");
                return 1;
            }
            if (!retro_unserialize(buf.data(), size)) {
                std::fprintf(stderr, "warm-up retro_unserialize failed\n");
                return 1;
            }
        }
        for (int i = 0; i < 80; ++i) {
            auto t0 = std::chrono::steady_clock::now();
            volatile size_t s = retro_serialize_size();
            auto t1 = std::chrono::steady_clock::now();
            if (static_cast<size_t>(s) != size) {
                std::fprintf(stderr, "serialize size changed: %zu (expected %zu)\n",
                             static_cast<size_t>(s), size);
                return 1;
            }
            if (!retro_serialize(buf.data(), size)) {
                std::fprintf(stderr, "retro_serialize failed\n");
                return 1;
            }
            auto t2 = std::chrono::steady_clock::now();
            if (!retro_unserialize(buf.data(), size)) {
                std::fprintf(stderr, "retro_unserialize failed\n");
                return 1;
            }
            auto t3 = std::chrono::steady_clock::now();
            sz.push_back(ms(t0, t1) * 1000);
            sv.push_back(ms(t1, t2) * 1000);
            ld.push_back(ms(t2, t3) * 1000);
        }
        std::printf(" state=%zu size_us=%.1f save_us=%.1f load_us=%.1f",
                    size, percentile(sz, 0.5), percentile(sv, 0.5), percentile(ld, 0.5));
    }
#ifndef _WIN32
    struct rusage ru{};
    getrusage(RUSAGE_SELF, &ru);
    std::printf(" maxrss_kb=%ld\n", ru.ru_maxrss);
#else
    std::printf(" maxrss_kb=0\n");
#endif
    retro_unload_game();
    retro_deinit();
    return 0;
}
