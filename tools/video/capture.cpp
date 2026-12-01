// funacan hardware-comparison capture tool.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Loads a core through the public libretro API and writes a numbered PPM
// sequence plus a WAV of the native audio stream.  This is the emulator side
// of tools/video/compare.py; it is not linked into the core.
//
// usage: capture CORE ROM OUTDIR FRAMES [system=DIR] [every=N] [start=N]
//                [input=none|script|all|file:PATH] [wav=FILE] [ppm=0]
//
// PPM files are named frame_%06u.ppm.  The default is every frame.  The
// input script matches tools/perf/diff so gameplay captures are comparable.
#include "libretro.h"

#include <dlfcn.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace {

retro_environment_t env_cb = nullptr;
retro_video_refresh_t video_cb = nullptr;
retro_audio_sample_batch_t audio_batch_cb = nullptr;
retro_input_poll_t input_poll_cb = nullptr;
retro_input_state_t input_state_cb = nullptr;
retro_log_printf_t log_cb = nullptr;

const char* system_dir = nullptr;
int frame_index = 0;
int start_frame = 0;
int every = 1;
bool write_ppm = true;
bool input_all = false;
bool input_script = false;
std::vector<uint8_t> input_frames;
std::string outdir;
std::string wav_path;
FILE* wav = nullptr;
uint32_t wav_bytes = 0;
uint32_t sample_rate = 44744;
double sample_rate_exact = 44744.3125;
long wav_data_offset = 0;
bool output_failed = false;

size_t written = 0;

bool environment(unsigned cmd, void* data) {
    switch (cmd) {
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        return *static_cast<retro_pixel_format*>(data) == RETRO_PIXEL_FORMAT_XRGB8888;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
        *static_cast<const char**>(data) = system_dir;
        return system_dir != nullptr;
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        auto* var = static_cast<retro_variable*>(data);
        var->value = nullptr;
        return false;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        *static_cast<bool*>(data) = false;
        return true;
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        log_cb = static_cast<retro_log_callback*>(data)->log;
        return true;
    case RETRO_ENVIRONMENT_SET_VARIABLES:
    case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
    case RETRO_ENVIRONMENT_SET_CONTROLLER_INFO:
    case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME:
    case RETRO_ENVIRONMENT_SET_GEOMETRY:
    case RETRO_ENVIRONMENT_SET_MESSAGE:
        return true;
    default:
        return false;
    }
}

void put_le16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
}

void put_le32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
    p[2] = static_cast<uint8_t>(v >> 16);
    p[3] = static_cast<uint8_t>(v >> 24);
}

bool rational_approx(double value, int max_den, int64_t& num, int64_t& den) {
    // Continued-fraction approximation, accepted only if it reproduces the
    // double to better than 1 ppm.  The native rate 3579545/80 is found.
    double x = value;
    int64_t p0 = 0, q0 = 1, p1 = 1, q1 = 0;
    for (int i = 0; i < 32; ++i) {
        const double a = std::floor(x);
        const int64_t ai = static_cast<int64_t>(a);
        const int64_t p2 = ai * p1 + p0;
        const int64_t q2 = ai * q1 + q0;
        if (q2 > max_den || q2 <= 0)
            break;
        p0 = p1; q0 = q1; p1 = p2; q1 = q2;
        const double frac = x - a;
        if (frac < 1e-12)
            break;
        x = 1.0 / frac;
        if (std::fabs(value - static_cast<double>(p1) / q1) < 1e-9) {
            num = p1;
            den = q1;
            return true;
        }
    }
    if (q1 > 0 && std::fabs(value - static_cast<double>(p1) / q1) < 1e-9) {
        num = p1;
        den = q1;
        return true;
    }
    return false;
}

bool write_all(FILE* f, const void* data, size_t bytes) {
    return bytes == 0 || std::fwrite(data, 1, bytes, f) == bytes;
}

bool write_wav_header(FILE* f, uint32_t data_bytes, uint32_t rate) {
    uint8_t h[44]{};
    std::memcpy(h, "RIFF", 4);
    put_le32(h + 4, 36 + data_bytes);
    std::memcpy(h + 8, "WAVEfmt ", 8);
    put_le32(h + 16, 16);
    put_le16(h + 20, 1);
    put_le16(h + 22, 2);
    put_le32(h + 24, rate);
    put_le32(h + 28, rate * 4);
    put_le16(h + 32, 4);
    put_le16(h + 34, 16);
    std::memcpy(h + 36, "data", 4);
    put_le32(h + 40, data_bytes);
    return write_all(f, h, sizeof(h));
}

bool write_ixml(FILE* f, uint32_t frames) {
    int64_t num = 0, den = 0;
    const bool rational = rational_approx(sample_rate_exact, 100000, num, den);
    char xml[512];
    const int n = std::snprintf(
        xml, sizeof(xml),
        "<RIFF><INFO><NUM_CHANNELS>2</NUM_CHANNELS>"
        "<BIT_DEPTH>16</BIT_DEPTH>"
        "<SAMPLE_RATE>%.7f</SAMPLE_RATE>"
        "%s%s%s"
        "<TOTAL_SAMPLES>%u</TOTAL_SAMPLES>"
        "<TOTAL_SAMPLES_EXACT>%.9f</TOTAL_SAMPLES_EXACT>"
        "<RECORDER>funacan capture</RECORDER></INFO></RIFF>",
        sample_rate_exact,
        rational ? "<SAMPLE_RATE_NUM>" : "",
        rational ? std::to_string(num).c_str() : "",
        rational ? "</SAMPLE_RATE_NUM>" : "",
        frames,
        sample_rate_exact > 0 ? frames / sample_rate_exact : 0.0);
    if (n <= 0 || n >= static_cast<int>(sizeof(xml))) {
        output_failed = true;
        return false;
    }
    // Add DEN in a second formatted piece to keep snprintf portable.
    std::string body(xml);
    if (rational) {
        const std::string den_tag =
            "<SAMPLE_RATE_DEN>" + std::to_string(den) + "</SAMPLE_RATE_DEN>";
        const std::string num_tag = "<SAMPLE_RATE_NUM>" + std::to_string(num) +
                                    "</SAMPLE_RATE_NUM>";
        const size_t at = body.find(num_tag);
        if (at != std::string::npos)
            body.insert(at + num_tag.size(), den_tag);
    }
    uint8_t h[8];
    std::memcpy(h, "iXML", 4);
    put_le32(h + 4, static_cast<uint32_t>(body.size()));
    if (!write_all(f, h, sizeof(h)) || !write_all(f, body.data(), body.size()))
        return false;
    if (body.size() & 1)
        return write_all(f, "\0", 1);
    return true;
}

bool finalize_wav(FILE* f, const std::string& path, uint32_t data_bytes,
                  uint32_t frames) {
    if (!write_ixml(f, frames))
        return false;
    if (std::fflush(f) != 0)
        return false;
    if (std::fseek(f, 0, SEEK_END) != 0)
        return false;
    const long file_size = std::ftell(f);
    if (file_size < 44)
        return false;
    // Rewrite the RIFF and data sizes after the optional iXML chunk.
    if (std::fseek(f, 4, SEEK_SET) != 0)
        return false;
    uint8_t v[4];
    put_le32(v, static_cast<uint32_t>(file_size - 8));
    if (!write_all(f, v, 4))
        return false;
    if (std::fseek(f, 40, SEEK_SET) != 0)
        return false;
    put_le32(v, data_bytes);
    return write_all(f, v, 4);
}

void video_refresh(const void* data, unsigned width, unsigned height, size_t pitch) {
    if (!write_ppm)
        return;
    if (frame_index < start_frame)
        return;
    if (every > 1 && (frame_index - start_frame) % every != 0)
        return;
    if (!data || width == 0 || height == 0 || width > 4096 || height > 4096 ||
        pitch < static_cast<size_t>(width) * 4) {
        std::fprintf(stderr, "invalid video frame %ux%u pitch %zu\n", width,
                     height, pitch);
        output_failed = true;
        return;
    }

    char path[1024];
    std::snprintf(path, sizeof(path), "%s/frame_%06d.ppm", outdir.c_str(), frame_index);
    FILE* f = std::fopen(path, "wb");
    if (!f) {
        std::fprintf(stderr, "cannot write %s\n", path);
        output_failed = true;
        return;
    }
    bool ok = std::fprintf(f, "P6\n%u %u\n255\n", width, height) > 0;
    const auto* base = static_cast<const uint8_t*>(data);
    std::vector<uint8_t> row(static_cast<size_t>(width) * 3);
    for (unsigned y = 0; y < height && ok; ++y) {
        const auto* p = reinterpret_cast<const uint32_t*>(base + static_cast<size_t>(y) * pitch);
        for (unsigned x = 0; x < width; ++x) {
            const uint32_t c = p[x];
            row[x * 3 + 0] = static_cast<uint8_t>(c >> 16);
            row[x * 3 + 1] = static_cast<uint8_t>(c >> 8);
            row[x * 3 + 2] = static_cast<uint8_t>(c);
        }
        ok = write_all(f, row.data(), row.size());
    }
    if (std::fclose(f) != 0)
        ok = false;
    if (!ok) {
        std::fprintf(stderr, "short write to %s\n", path);
        output_failed = true;
        return;
    }
    ++written;
}

size_t audio_batch(const int16_t* data, size_t frames) {
    if (wav && data && frames) {
        const size_t bytes = frames * 4;
        if (!write_all(wav, data, bytes)) {
            std::fprintf(stderr, "short write to WAV\n");
            output_failed = true;
            return 0;
        }
        wav_bytes += static_cast<uint32_t>(bytes);
    }
    return output_failed ? 0 : frames;
}

void input_poll() {}

int16_t input_state(unsigned port, unsigned device, unsigned, unsigned id) {
    if (port != 0 || device != RETRO_DEVICE_JOYPAD)
        return 0;
    if (!input_frames.empty()) {
        const auto i = static_cast<size_t>(frame_index) * 2;
        const unsigned buttons = input_frames[i] | (input_frames[i + 1] << 8);
        return id < 16 ? ((buttons >> id) & 1) : 0;
    }
    if (input_all)
        return 1;
    if (input_script) {
        if (id == RETRO_DEVICE_ID_JOYPAD_START &&
            ((frame_index >= 500 && frame_index < 620) ||
             (frame_index >= 1500 && frame_index < 1620)))
            return 1;
        if (id == RETRO_DEVICE_ID_JOYPAD_B &&
            ((frame_index >= 700 && frame_index < 820) ||
             (frame_index >= 1700 && frame_index < 1820)))
            return 1;
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 5) {
        std::fprintf(stderr,
                     "usage: %s CORE ROM OUTDIR FRAMES [system=DIR] [every=N] "
                     "[start=N] [input=none|script|all|file:PATH] [wav=FILE] [ppm=0]\n",
                     argv[0]);
        return 2;
    }
    const char* core_path = argv[1];
    const char* rom_path = argv[2];
    outdir = argv[3];
    const int frames = std::atoi(argv[4]);
    std::string input_mode;
    std::error_code dir_error;
    if (!outdir.empty())
        std::filesystem::create_directories(outdir, dir_error);
    if (dir_error) {
        std::fprintf(stderr, "cannot create %s: %s\n", outdir.c_str(),
                     dir_error.message().c_str());
        return 2;
    }
    for (int i = 5; i < argc; ++i) {
        if (std::strncmp(argv[i], "system=", 7) == 0)
            system_dir = argv[i] + 7;
        else if (std::strncmp(argv[i], "every=", 6) == 0)
            every = std::max(1, std::atoi(argv[i] + 6));
        else if (std::strncmp(argv[i], "start=", 6) == 0)
            start_frame = std::max(0, std::atoi(argv[i] + 6));
        else if (std::strncmp(argv[i], "wav=", 4) == 0)
            wav_path = argv[i] + 4;
        else if (std::strncmp(argv[i], "input=", 6) == 0 && input_mode.empty() && argv[i][6])
            input_mode = argv[i] + 6;
        else if (std::strcmp(argv[i], "ppm=0") == 0)
            write_ppm = false;
        else {
            std::fprintf(stderr, "unknown option %s\n", argv[i]);
            return 2;
        }
    }
    if (frames <= 0 || start_frame >= frames) {
        std::fprintf(stderr, "invalid frame range\n");
        return 2;
    }
    if (input_mode == "all")
        input_all = true;
    else if (input_mode == "script")
        input_script = true;
    else if (input_mode.rfind("file:", 0) == 0) {
        const char* path = input_mode.c_str() + 5;
        std::error_code ec;
        const auto bytes = static_cast<uint64_t>(frames) * 2;
        if (std::filesystem::file_size(path, ec) != bytes || ec ||
            bytes > input_frames.max_size()) {
            std::fprintf(stderr, "input replay needs exactly two bytes per frame: %s\n", path);
            return 2;
        }
        FILE* file = std::fopen(path, "rb");
        if (!file) {
            std::fprintf(stderr, "cannot open input replay: %s\n", path);
            return 2;
        }
        input_frames.resize(static_cast<size_t>(bytes));
        const bool ok = std::fread(input_frames.data(), 1, input_frames.size(), file) ==
                        input_frames.size() && std::fgetc(file) == EOF && !std::ferror(file);
        std::fclose(file);
        if (!ok) {
            std::fprintf(stderr, "cannot read input replay: %s\n", path);
            return 2;
        }
    } else if (!input_mode.empty() && input_mode != "none") {
        std::fprintf(stderr, "unknown input mode: %s\n", input_mode.c_str());
        return 2;
    }

    void* h = dlopen(core_path, RTLD_NOW | RTLD_LOCAL);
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
    SYM(retro_get_system_av_info)
    SYM(retro_run)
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
        std::fprintf(stderr, "retro_load_game failed\n");
        return 1;
    }
    retro_system_av_info av{};
    retro_get_system_av_info(&av);
    sample_rate_exact = av.timing.sample_rate;
    if (sample_rate_exact <= 0) {
        std::fprintf(stderr, "core reported an invalid sample rate\n");
        return 2;
    }
    sample_rate = static_cast<uint32_t>(std::lround(sample_rate_exact));
    std::string wav_tmp;
    if (!wav_path.empty()) {
        const std::filesystem::path wav_parent =
            std::filesystem::path(wav_path).parent_path();
        if (!wav_parent.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(wav_parent, ec);
            if (ec) {
                std::fprintf(stderr, "cannot create %s: %s\n",
                             wav_parent.string().c_str(), ec.message().c_str());
                return 2;
            }
        }
        wav_tmp = wav_path + ".part";
        wav = std::fopen(wav_tmp.c_str(), "wb");
        if (!wav) {
            std::fprintf(stderr, "cannot write %s\n", wav_tmp.c_str());
            return 2;
        }
        if (!write_wav_header(wav, 0, sample_rate)) {
            std::fprintf(stderr, "cannot write WAV header\n");
            std::fclose(wav);
            std::remove(wav_tmp.c_str());
            return 2;
        }
    }

    for (frame_index = 0; frame_index < frames && !output_failed; ++frame_index)
        retro_run();

    bool wav_ok = true;
    if (wav) {
        if (output_failed) {
            std::fclose(wav);
            wav_ok = false;
        } else {
            wav_ok = finalize_wav(wav, wav_tmp, wav_bytes,
                                  static_cast<uint32_t>(wav_bytes / 4));
            if (std::fclose(wav) != 0)
                wav_ok = false;
        }
        if (wav_ok) {
            std::remove(wav_path.c_str());
            if (std::rename(wav_tmp.c_str(), wav_path.c_str()) != 0) {
                std::fprintf(stderr, "cannot rename %s to %s\n", wav_tmp.c_str(),
                             wav_path.c_str());
                wav_ok = false;
            }
        }
        if (!wav_ok)
            std::remove(wav_tmp.c_str());
    }
    retro_unload_game();
    retro_deinit();
    dlclose(h);
    if (output_failed || !wav_ok) {
        std::fprintf(stderr, "capture failed; output may be incomplete\n");
        return 1;
    }
    std::printf("frames=%d ppm=%zu audio_frames=%u sample_rate=%.7f\n",
                frames, written, wav_bytes / 4, sample_rate_exact);
    return 0;
}
