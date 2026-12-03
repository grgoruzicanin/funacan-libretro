// Deterministic differential harness for funacan.
// SPDX-License-Identifier: GPL-3.0-or-later
// Loads a core .so through the public libretro API and writes one fixed-size
// digest record per frame: video (full callback region, row by row), audio
// (ordered stereo samples), serialized state, and geometry callbacks.
#include "libretro.h"

#include <dlfcn.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

retro_environment_t env_cb = nullptr;
retro_video_refresh_t video_cb = nullptr;
retro_audio_sample_batch_t audio_batch_cb = nullptr;
retro_input_poll_t input_poll_cb = nullptr;
retro_input_state_t input_state_cb = nullptr;
retro_log_printf_t log_cb = nullptr;

const char* system_dir = nullptr;
const char* overscan_value = "Hardware";

int frame_index = 0;             // 0-based index of the frame being run
enum class Input { Script, None, All };
Input input_mode = Input::Script;
bool audio_zero = false;
bool reject_pixel = false;

uint64_t fnv_init() { return 1469598103934665603ULL; }
uint64_t fnv_u64(uint64_t h, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        h ^= (v >> (i * 8)) & 0xFF;
        h *= 1099511628211ULL;
    }
    return h;
}
uint64_t fnv_bytes(uint64_t h, const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

// Per-frame accumulators.
struct FrameDigest {
    uint32_t frame;
    uint32_t width;
    uint32_t height;
    uint64_t pitch;
    uint64_t video_hash;
    uint32_t audio_frames;
    uint64_t audio_hash;
    uint32_t state_size;
    uint64_t state_hash;
    uint64_t geom_hash;
};

bool write_record(FILE* out, const FrameDigest& r) {
    // Use fixed-width little-endian fields, not compiler-dependent struct
    // padding (different even on 32-bit and 64-bit x86).
    uint8_t bytes[60];
    size_t i = 0;
    auto put = [&](uint64_t v, unsigned width) {
        for (unsigned j = 0; j < width; ++j)
            bytes[i++] = static_cast<uint8_t>(v >> (j * 8));
    };
    put(r.frame, 4); put(r.width, 4); put(r.height, 4);
    put(r.pitch, 8); put(r.video_hash, 8); put(r.audio_frames, 4);
    put(r.audio_hash, 8); put(r.state_size, 4); put(r.state_hash, 8);
    put(r.geom_hash, 8);
    return std::fwrite(bytes, 1, i, out) == i;
}

FrameDigest current{};
uint32_t cb_width = 0, cb_height = 0;
uint64_t cb_pitch = 0;
uint64_t video_hash = 0;
uint64_t audio_hash = 0;
size_t audio_frames = 0;
uint64_t geom_hash = 0;
bool cb_failed_video = false;
bool cb_failed_audio = false;

// Musashi host-pointer fields inside m68ki_cpu_core (x86-64 layout).
constexpr size_t kCtxPtrFirst = 488;
constexpr size_t kCtxPtrLast = 592;

std::vector<uint8_t> state_buf;
size_t state_size = 0;
uint64_t state_hash_value = 0;

int dump_frame = -1;
std::string dump_prefix;
std::vector<uint8_t> last_video;
std::vector<int16_t> last_audio;

bool environment(unsigned cmd, void* data) {
    switch (cmd) {
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        if (reject_pixel)
            return false;
        return *static_cast<retro_pixel_format*>(data) == RETRO_PIXEL_FORMAT_XRGB8888;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
        *static_cast<const char**>(data) = system_dir;
        return system_dir != nullptr;
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        static_cast<retro_log_callback*>(data)->log = log_cb;
        return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        auto* v = static_cast<retro_variable*>(data);
        if (v->key && std::strcmp(v->key, "funacan_overscan") == 0) {
            v->value = overscan_value;
            return true;
        }
        v->value = nullptr;
        return false;
    }
    case RETRO_ENVIRONMENT_SET_VARIABLES:
    case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
    case RETRO_ENVIRONMENT_SET_CONTROLLER_INFO:
    case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME:
        return true;
    case RETRO_ENVIRONMENT_SET_GEOMETRY: {
        auto* g = static_cast<retro_game_geometry*>(data);
        geom_hash = fnv_u64(geom_hash, g->base_width);
        geom_hash = fnv_u64(geom_hash, g->base_height);
        geom_hash = fnv_u64(geom_hash, static_cast<uint64_t>(g->max_width));
        geom_hash = fnv_u64(geom_hash, static_cast<uint64_t>(g->max_height));
        geom_hash = fnv_u64(geom_hash,
                            static_cast<uint64_t>(static_cast<uint32_t>(
                                *reinterpret_cast<uint32_t*>(&g->aspect_ratio))));
        return true;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        *static_cast<bool*>(data) = false;
        return true;
    case RETRO_ENVIRONMENT_SET_MESSAGE:
        return true;
    default:
        return false;
    }
}

void log_printf(enum retro_log_level, const char* fmt, ...) {
    (void)fmt;
}

void video_refresh(const void* data, unsigned width, unsigned height, size_t pitch) {
    cb_width = width;
    cb_height = height;
    cb_pitch = pitch;
    last_video.clear();
    if (!data) {
        video_hash = fnv_u64(fnv_init(), 0xFFFFFFFFFFFFFFFFULL);
        cb_failed_video = true;
        return;
    }
    cb_failed_video = false;
    uint64_t h = fnv_init();
    h = fnv_u64(h, width);
    h = fnv_u64(h, height);
    h = fnv_u64(h, pitch);
    const auto* base = static_cast<const uint8_t*>(data);
    last_video.resize(static_cast<size_t>(width) * height * 4);
    for (unsigned y = 0; y < height; ++y) {
        const uint8_t* row = base + static_cast<size_t>(y) * pitch;
        h = fnv_bytes(h, row, width * 4);
        std::memcpy(last_video.data() + static_cast<size_t>(y) * width * 4, row,
                    static_cast<size_t>(width) * 4);
    }
    video_hash = h;
}

void input_poll() {}

int16_t input_state(unsigned port, unsigned device, unsigned, unsigned id) {
    if (port != 0 || device != RETRO_DEVICE_JOYPAD)
        return 0;
    if (input_mode == Input::None)
        return 0;
    if (input_mode == Input::All)
        return 1;
    if (id == RETRO_DEVICE_ID_JOYPAD_START &&
        ((frame_index >= 500 && frame_index < 620) ||
         (frame_index >= 1500 && frame_index < 1620)))
        return 1;
    if (id == RETRO_DEVICE_ID_JOYPAD_B &&
        ((frame_index >= 700 && frame_index < 820) ||
         (frame_index >= 1700 && frame_index < 1820)))
        return 1;
    return 0;
}

size_t audio_batch(const int16_t* data, size_t frames) {
    if (!data) {
        cb_failed_audio = true;
        return 0;
    }
    last_audio.insert(last_audio.end(), data, data + frames * 2);
    for (size_t i = 0; i < frames * 2; ++i) {
        const uint16_t s = static_cast<uint16_t>(data[i]);
        audio_hash = fnv_u64(audio_hash, s);
    }
    audio_frames += frames;
    return audio_zero ? 0 : frames;
}

uint64_t hash_state() {
    // Only the historical x86-64 v5 raw context needs ASLR normalization.
    // Architectural states (v6+) have no host pointers; hash every byte,
    // including the header CRC, so changes in that region are not hidden.
    const uint8_t* p = state_buf.data();
    uint32_t version = 0, context_size = 0;
    if (state_size >= 28) {
        std::memcpy(&version, p + 4, sizeof(version));
        std::memcpy(&context_size, p + 24, sizeof(context_size));
    }
    if ((version & 0xffffu) != 5 || sizeof(uintptr_t) != 8 ||
        context_size < kCtxPtrLast || state_size < 24 + 4 + kCtxPtrLast)
        return fnv_bytes(fnv_init(), p, state_size);
    // The payload CRC in the header is a function of the raw context and
    // therefore of host addresses; the rest of the header is semantic.
    uint64_t h = fnv_bytes(fnv_init(), p, 20);
    h = fnv_bytes(h, p + 24, 4 + kCtxPtrFirst);
    for (size_t off = kCtxPtrFirst; off < kCtxPtrLast; off += sizeof(uintptr_t)) {
        uintptr_t v = 0;
        std::memcpy(&v, p + 24 + 4 + off, sizeof(v));
        h = fnv_u64(h, v ? 1 : 0);
        if (v != 0) {
            static bool warned = false;
            Dl_info info{};
            if (!warned && !dladdr(reinterpret_cast<void*>(v), &info)) {
                std::fprintf(stderr,
                             "note: masked context pointer is outside this image\n");
                warned = true;
            }
        }
    }
    h = fnv_bytes(h, p + 24 + 4 + kCtxPtrLast, state_size - (24 + 4 + kCtxPtrLast));
    return h;
}

bool write_file(const std::string& path, const void* data, size_t size) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f)
        return false;
    bool ok = std::fwrite(data, 1, size, f) == size;
    if (std::fclose(f) != 0)
        ok = false;
    return ok;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 5) {
        std::fprintf(stderr,
                     "usage: %s CORE ROM FRAMES OUT [system=DIR] [overscan=VALUE] "
                     "[state=0|1|N] [roundtrip=1] [dump=FRAME:PREFIX] "
                     "[input=none|script|all]\n",
                     argv[0]);
        return 2;
    }
    void* h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!h) {
        std::fprintf(stderr, "%s\n", dlerror());
        return 2;
    }
#define SYM(name) auto name = reinterpret_cast<decltype(&::name)>(dlsym(h, #name)); \
    if (!name) { std::fprintf(stderr, "missing symbol %s\n", #name); return 2; }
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
    SYM(retro_unload_game)
    SYM(retro_deinit)
#undef SYM

    int state_every = 1;
    bool roundtrip = false;
    int frames = std::atoi(argv[3]);
    const char* load_state_path = nullptr;
    for (int i = 5; i < argc; ++i) {
        if (std::strncmp(argv[i], "system=", 7) == 0)
            system_dir = argv[i] + 7;
        else if (std::strncmp(argv[i], "overscan=", 9) == 0)
            overscan_value = argv[i] + 9;
        else if (std::strncmp(argv[i], "state=", 6) == 0)
            state_every = std::atoi(argv[i] + 6);
        else if (std::strcmp(argv[i], "roundtrip=1") == 0)
            roundtrip = true;
        else if (std::strncmp(argv[i], "dump=", 5) == 0) {
            const char* colon = std::strchr(argv[i] + 5, ':');
            if (!colon) { std::fprintf(stderr, "bad dump=FRAME:PREFIX\n"); return 2; }
            dump_frame = std::atoi(argv[i] + 5);
            if (dump_frame < 0) { std::fprintf(stderr, "dump frame must be nonnegative\n"); return 2; }
            dump_prefix = colon + 1;
        } else if (std::strncmp(argv[i], "loadstate=", 10) == 0)
            load_state_path = argv[i] + 10;
        else if (std::strcmp(argv[i], "input=none") == 0)
            input_mode = Input::None;
        else if (std::strcmp(argv[i], "input=script") == 0)
            input_mode = Input::Script;
        else if (std::strcmp(argv[i], "input=all") == 0 || std::strcmp(argv[i], "all=1") == 0)
            input_mode = Input::All;
        else if (std::strcmp(argv[i], "audiozero=1") == 0)
            audio_zero = true;
        else if (std::strcmp(argv[i], "rejectpixel=1") == 0)
            reject_pixel = true;
        else {
            std::fprintf(stderr, "unknown option %s\n", argv[i]);
            return 2;
        }
    }
    if (frames <= 0) {
        std::fprintf(stderr, "frame count must be positive\n");
        return 2;
    }
    if (state_every < 0) {
        std::fprintf(stderr, "state interval must be nonnegative\n");
        return 2;
    }
    if (roundtrip && state_every == 0) {
        std::fprintf(stderr, "roundtrip requires state hashing\n");
        return 2;
    }
    if (dump_frame >= frames) {
        std::fprintf(stderr, "dump frame %d is outside the %d-frame run\n",
                     dump_frame, frames);
        return 2;
    }

    retro_set_environment(environment);
    retro_set_video_refresh(video_refresh);
    retro_set_audio_sample_batch(audio_batch);
    retro_set_input_poll(input_poll);
    retro_set_input_state(input_state);
    retro_init();
    retro_game_info game{};
    game.path = argv[2];
    if (!retro_load_game(&game)) {
        std::fprintf(stderr, "retro_load_game failed\n");
        return 1;
    }

    if (load_state_path) {
        FILE* f = std::fopen(load_state_path, "rb");
        if (!f) {
            std::fprintf(stderr, "cannot open state %s\n", load_state_path);
            return 1;
        }
        std::fseek(f, 0, SEEK_END);
        const long n = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        std::vector<uint8_t> st(static_cast<size_t>(n));
        if (std::fread(st.data(), 1, st.size(), f) != st.size()) {
            std::fclose(f);
            return 1;
        }
        std::fclose(f);
        if (!retro_unserialize(st.data(), st.size())) {
            std::fprintf(stderr, "initial retro_unserialize failed\n");
            return 1;
        }
    }

    state_size = retro_serialize_size();
    state_buf.resize(state_size);
    std::vector<uint8_t> restored(roundtrip ? state_size : 0);

    FILE* out = std::fopen(argv[4], "wb");
    if (!out) {
        std::fprintf(stderr, "cannot write %s\n", argv[4]);
        return 2;
    }
    if (std::fwrite("FUNACAN2", 1, 8, out) != 8) {
        std::fprintf(stderr, "cannot write record header\n");
        std::fclose(out);
        return 1;
    }

    uint64_t total_video = fnv_init();
    uint64_t total_audio = fnv_init();
    uint64_t total_state = fnv_init();
    uint64_t total_geom = fnv_init();
    size_t total_audio_frames = 0;
    unsigned roundtrips = 0;

    for (frame_index = 0; frame_index < frames; ++frame_index) {
        video_hash = fnv_init();
        audio_hash = fnv_init();
        audio_frames = 0;
        geom_hash = fnv_init();
        cb_width = cb_height = 0;
        cb_pitch = 0;
        last_audio.clear();

        retro_run();

        FrameDigest rec{};
        rec.frame = static_cast<uint32_t>(frame_index);
        rec.width = cb_width;
        rec.height = cb_height;
        rec.pitch = cb_pitch;
        rec.video_hash = video_hash;
        rec.audio_frames = static_cast<uint32_t>(audio_frames);
        rec.audio_hash = audio_hash;
        rec.geom_hash = geom_hash;

        if (state_every > 0 && (frame_index % state_every) == 0) {
            if (!retro_serialize(state_buf.data(), state_size)) {
                std::fprintf(stderr, "retro_serialize failed at frame %d\n", frame_index);
                return 1;
            }
            rec.state_size = static_cast<uint32_t>(state_size);
            rec.state_hash = hash_state();
            if (roundtrip) {
                if (!retro_unserialize(state_buf.data(), state_size) ||
                    retro_serialize_size() != state_size ||
                    !retro_serialize(restored.data(), state_size) ||
                    restored != state_buf) {
                    std::fprintf(stderr, "state round trip failed at frame %d\n", frame_index);
                    std::fclose(out);
                    return 1;
                }
                ++roundtrips;
            }
        }
        if (!write_record(out, rec)) {
            std::fprintf(stderr, "cannot write record for frame %d\n", frame_index);
            std::fclose(out);
            return 1;
        }

        total_video = fnv_u64(total_video, rec.video_hash);
        total_video = fnv_u64(total_video, rec.width);
        total_video = fnv_u64(total_video, rec.height);
        total_audio = fnv_u64(total_audio, rec.audio_hash);
        total_audio = fnv_u64(total_audio, rec.audio_frames);
        total_state = fnv_u64(total_state, rec.state_hash);
        total_geom = fnv_u64(total_geom, rec.geom_hash);
        total_audio_frames += rec.audio_frames;

        if (frame_index == dump_frame) {
            // Keep the diagnostic state on the same frame as the video and
            // audio dumps, not on the frame where the run happened to stop.
            if (state_every <= 0 || (frame_index % state_every) != 0) {
                if (!retro_serialize(state_buf.data(), state_size)) {
                    std::fprintf(stderr, "retro_serialize failed for dump\n");
                    return 1;
                }
            }
            if (!write_file(dump_prefix + ".video", last_video.data(),
                            last_video.size())) {
                std::fprintf(stderr, "cannot write video dump\n");
                return 1;
            }
            if (!write_file(dump_prefix + ".audio", last_audio.data(),
                            last_audio.size() * sizeof(int16_t))) {
                std::fprintf(stderr, "cannot write audio dump\n");
                return 1;
            }
            if (!write_file(dump_prefix + ".state", state_buf.data(), state_size)) {
                std::fprintf(stderr, "cannot write state dump\n");
                return 1;
            }
            if (!write_file(dump_prefix + ".frame", &rec, sizeof(rec))) {
                std::fprintf(stderr, "cannot write frame dump\n");
                return 1;
            }
        }
    }

    if (std::fclose(out) != 0) {
        std::fprintf(stderr, "cannot finish record stream\n");
        return 1;
    }

    std::printf("frames=%d video=%016llx audio=%016llx state=%016llx geom=%016llx "
                "audio_frames=%zu state_size=%zu cb_fail_video=%d cb_fail_audio=%d\n",
                frames, static_cast<unsigned long long>(total_video),
                static_cast<unsigned long long>(total_audio),
                static_cast<unsigned long long>(total_state),
                static_cast<unsigned long long>(total_geom), total_audio_frames,
                state_size, cb_failed_video ? 1 : 0, cb_failed_audio ? 1 : 0);
    if (roundtrip)
        std::printf("state round trips=%u\n", roundtrips);

    retro_unload_game();
    retro_deinit();
    dlclose(h);
    return 0;
}
