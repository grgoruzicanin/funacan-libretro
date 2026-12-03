// funacan - Libretro core for the Funtech Super A'Can
// Copyright (C) 2026 Grgo Ružičanin and funacan contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The BIOS directory lookup was adapted from the Super A'Can Emulator's
// Libretro frontend (Copyright (c) 2026 ACR-GD, MIT).
// Funacan adaptation as of 2026-11-30. See NOTICE.md for the full notice.
#include "libretro.h"

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../crc32.h"
#include "../machine.h"
#include "../timing.h"
#include "input_map.h"

extern "C" {
#include "m68k.h"
}

#ifndef CORE_VERSION
#define CORE_VERSION "1.0.3"
#endif
#ifndef CORE_REVISION
#define CORE_REVISION "unknown"
#endif
static const char kLibraryVersion[] = CORE_VERSION " (" CORE_REVISION ")";

using namespace funacan;

namespace {

retro_environment_t env_cb = nullptr;
retro_video_refresh_t video_cb = nullptr;
retro_audio_sample_batch_t audio_batch_cb = nullptr;
retro_input_poll_t input_poll_cb = nullptr;
retro_input_state_t input_state_cb = nullptr;
retro_log_printf_t log_cb = nullptr;

Machine* machine = nullptr;

// The serialized layout is fixed for a given build and machine type: the
// CPU wire fields and every Bus/PPU/APU array have constant sizes, and the
// cartridge only contributes a fingerprint.  Cache the payload size instead
// of traversing the machine on every retro_serialize_size()/unserialize().
size_t cached_payload_size = 0;

int last_width = 0;
int last_height = 0;

enum class Overscan { Hardware, Full, Cropped };
Overscan overscan = Overscan::Hardware;

void log_msg(retro_log_level level, const char* fmt, ...) {
    if (!log_cb)
        return;
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    log_cb(level, "[funacan] %s\n", buf);
}

void show_message(const char* msg) {
    if (!env_cb)
        return;
    retro_message m{msg, 600};
    env_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &m);
}

void apply_options() {
    retro_variable var{"funacan_overscan", nullptr};
    overscan = Overscan::Hardware;
    if (env_cb && env_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value) {
        if (std::strcmp(var.value, "Full 240") == 0)
            overscan = Overscan::Full;
        else if (std::strcmp(var.value, "Cropped 224") == 0)
            overscan = Overscan::Cropped;
    }
}

size_t serialize_payload_size();

void update_cached_payload_size() {
    if (!machine) {
        cached_payload_size = 0;
        return;
    }
    cached_payload_size = serialize_payload_size();
}

void refresh_geometry() {
    if (!machine || !env_cb)
        return;
    const PPU& ppu = machine->bus().ppu();
    int h = ppu.active_height();
    if (overscan == Overscan::Full)
        h = PPU::SCREEN_HEIGHT;
    else if (overscan == Overscan::Cropped)
        h = 224;
    const int w = ppu.active_width();
    if (w == last_width && h == last_height)
        return;
    retro_game_geometry g{};
    g.base_width = static_cast<unsigned>(w);
    g.base_height = static_cast<unsigned>(h);
    g.max_width = PPU::SCREEN_WIDTH;
    g.max_height = PPU::SCREEN_HEIGHT;
    g.aspect_ratio = 4.0f / 3.0f;
    env_cb(RETRO_ENVIRONMENT_SET_GEOMETRY, &g);
    last_width = w;
    last_height = h;
}

constexpr uint32_t STATE_MAGIC = SaveInfo::MAGIC;
constexpr uint32_t STATE_VERSION = SaveInfo::VERSION;

struct StateHeader {
    uint32_t magic;
    uint32_t version;
    uint64_t rom_fingerprint;
    uint32_t payload_size;
    uint32_t payload_crc;
};
static_assert(sizeof(StateHeader) == 24, "save-state header layout");

size_t serialize_payload(std::vector<uint8_t>& payload) {
    StateIO io;
    io.buf.reserve(cached_payload_size);
    machine->serialize(io);
    payload = std::move(io.buf);
    return payload.size();
}

size_t serialize_payload_size() {
    std::vector<uint8_t> payload;
    return serialize_payload(payload);
}

} // namespace

extern "C" {

RETRO_API unsigned retro_api_version(void) {
    return RETRO_API_VERSION;
}

RETRO_API void retro_set_environment(retro_environment_t cb) {
    env_cb = cb;
    bool no_game = false;
    cb(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME, &no_game);

    retro_log_callback logging{};
    if (cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &logging))
        log_cb = logging.log;

    static const retro_controller_description pads[] = {
        {"Super A'Can Joypad", RETRO_DEVICE_JOYPAD},
    };
    static const retro_controller_info ports[] = {
        {pads, 1},
        {pads, 1},
        {nullptr, 0},
    };
    cb(RETRO_ENVIRONMENT_SET_CONTROLLER_INFO, const_cast<retro_controller_info*>(ports));

    static const retro_variable vars[] = {
        {"funacan_overscan", "Overscan; Hardware|Full 240|Cropped 224"},
        {"funacan_allow_unverified_data", "Allow Unverified Combined ROM Data (Reload Content); Disabled|Enabled"},
        {nullptr, nullptr},
    };
    cb(RETRO_ENVIRONMENT_SET_VARIABLES, const_cast<retro_variable*>(vars));
}

RETRO_API void retro_set_video_refresh(retro_video_refresh_t cb) {
    video_cb = cb;
}

RETRO_API void retro_set_audio_sample(retro_audio_sample_t) {}

RETRO_API void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) {
    audio_batch_cb = cb;
}

RETRO_API void retro_set_input_poll(retro_input_poll_t cb) {
    input_poll_cb = cb;
}

RETRO_API void retro_set_input_state(retro_input_state_t cb) {
    input_state_cb = cb;
}

RETRO_API void retro_init(void) {
    if (env_cb) {
        uint64_t quirks = RETRO_SERIALIZATION_QUIRK_ENDIAN_DEPENDENT;
        env_cb(RETRO_ENVIRONMENT_SET_SERIALIZATION_QUIRKS, &quirks);
    }
    if (!machine) {
        machine = new Machine();
        machine->init();
    }
    update_cached_payload_size();
}

RETRO_API void retro_deinit(void) {
    delete machine;
    machine = nullptr;
    cached_payload_size = 0;
}

RETRO_API void retro_get_system_info(retro_system_info* info) {
    std::memset(info, 0, sizeof(*info));
    info->library_name = "Funacan";
    info->library_version = kLibraryVersion;
    info->valid_extensions = "bin|rom";
    info->need_fullpath = true;
    info->block_extract = false;
}

RETRO_API void retro_get_system_av_info(retro_system_av_info* info) {
    std::memset(info, 0, sizeof(*info));
    info->geometry.base_width = PPU::SCREEN_WIDTH;
    info->geometry.base_height = PPU::SCREEN_HEIGHT;
    info->geometry.max_width = PPU::SCREEN_WIDTH;
    info->geometry.max_height = PPU::SCREEN_HEIGHT;
    info->geometry.aspect_ratio = 4.0f / 3.0f;
    info->timing.fps = funacan::timing::FRAME_HZ;
    info->timing.sample_rate = funacan::timing::SAMPLE_HZ;
}

RETRO_API void retro_set_controller_port_device(unsigned port, unsigned device) {
    if (port > 1)
        return;
    if (device != RETRO_DEVICE_JOYPAD && device != RETRO_DEVICE_NONE)
        log_msg(RETRO_LOG_WARN, "controller port %u: only the standard joypad is supported", port + 1);
}

RETRO_API bool retro_load_game(const retro_game_info* game) {
    if (!game || !game->path) {
        log_msg(RETRO_LOG_ERROR, "no content path supplied");
        return false;
    }

    if (!machine) {
        machine = new Machine();
        machine->init();
    }

    retro_pixel_format fmt = RETRO_PIXEL_FORMAT_XRGB8888;
    if (env_cb && !env_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &fmt)) {
        log_msg(RETRO_LOG_ERROR, "frontend does not support XRGB8888");
        delete machine;
        machine = nullptr;
        return false;
    }

    const char* system_dir = nullptr;
    if (!env_cb || !env_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &system_dir) || !system_dir) {
        log_msg(RETRO_LOG_ERROR, "no system directory available; BIOS files are required");
        delete machine;
        machine = nullptr;
        return false;
    }

    std::string bios_dir = std::string(system_dir) + "/funacan";
    std::string error;
    if (!machine->load_bios(bios_dir, &error)) {
        // Accept the common flat layout too, while documenting the
        // firmware-managed funacan/ subdirectory as canonical.
        std::string fallback_error;
        std::string root(system_dir);
        if (!machine->load_bios(root, &fallback_error)) {
            const std::string msg = error + " (also tried " + root + ")";
            log_msg(RETRO_LOG_ERROR, "%s", msg.c_str());
            show_message(msg.c_str());
            delete machine;
            machine = nullptr;
            return false;
        }
        bios_dir = root;
        log_msg(RETRO_LOG_WARN, "using BIOS files from the system root");
    }
    log_msg(RETRO_LOG_INFO, "BIOS loaded from %s", bios_dir.c_str());

    retro_variable allow_data{"funacan_allow_unverified_data", nullptr};
    const auto data_policy =
        env_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &allow_data) && allow_data.value &&
        std::strcmp(allow_data.value, "Enabled") == 0
            ? funacan::CartDataPolicy::AllowUnverifiedCombined : funacan::CartDataPolicy::Verify;
    std::string warning;
    if (!machine->load_cart(game->path, &error, data_policy, &warning)) {
        log_msg(RETRO_LOG_ERROR, "%s", error.c_str());
        show_message(error.c_str());
        delete machine;
        machine = nullptr;
        return false;
    }
    if (!warning.empty()) {
        log_msg(RETRO_LOG_WARN, "%s", warning.c_str());
        show_message(warning.c_str());
    }
    // The A'Can diamond is A bottom, X left, B right, Y top, while the
    // RetroPad diamond is B bottom, Y left, A right, X top.  The face buttons
    // are therefore mapped by physical position, not by label, so the pad
    // feels the same as the original controller.
    static const retro_input_descriptor descriptors[] = {
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B, "A"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y, "X"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "Select"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "Start"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP, "D-Pad Up"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN, "D-Pad Down"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT, "D-Pad Left"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "D-Pad Right"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A, "B"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X, "Y"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L, "L"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R, "R"},
        {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B, "A"},
        {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y, "X"},
        {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "Select"},
        {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "Start"},
        {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP, "D-Pad Up"},
        {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN, "D-Pad Down"},
        {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT, "D-Pad Left"},
        {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "D-Pad Right"},
        {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A, "B"},
        {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X, "Y"},
        {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L, "L"},
        {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R, "R"},
        {0, 0, 0, 0, nullptr},
    };
    env_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS,
            const_cast<retro_input_descriptor*>(descriptors));

    apply_options();
    last_width = last_height = 0;
    update_cached_payload_size();
    refresh_geometry();
    return true;
}

RETRO_API bool retro_load_game_special(unsigned, const retro_game_info*, size_t) {
    return false;
}

RETRO_API void retro_unload_game(void) {
    delete machine;
    machine = nullptr;
    cached_payload_size = 0;
}

RETRO_API unsigned retro_get_region(void) {
    return RETRO_REGION_NTSC;
}

RETRO_API void retro_reset(void) {
    if (machine)
        machine->reset();
}

RETRO_API void retro_run(void) {
    if (!machine)
        return;

    bool updated = false;
    if (env_cb && env_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated)
        apply_options();

    input_poll_cb();

    for (int port = 0; port < 2; ++port) {
        for (const auto& m : kRetropadBindings) {
            const bool pressed = input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, m.id) != 0;
            machine->bus().joypad().set_button(port, m.button, pressed);
        }
    }

    machine->run_frame();

    const PPU& ppu = machine->bus().ppu();
    const uint32_t* fb = ppu.framebuffer();
    int width = ppu.active_width();
    int height = ppu.active_height();
    int offset = ppu.output_offset();
    if (overscan == Overscan::Full) {
        height = PPU::SCREEN_HEIGHT;
        offset = 0;
    } else if (overscan == Overscan::Cropped) {
        height = 224;
        offset = 8 * PPU::SCREEN_WIDTH;
    }

    refresh_geometry();
    video_cb(fb + offset, static_cast<unsigned>(width), static_cast<unsigned>(height),
             PPU::SCREEN_WIDTH * sizeof(uint32_t));

    const auto& audio = machine->bus().apu().audio();
    size_t frames = audio.size() / 2;
    size_t done = 0;
    while (done < frames) {
        const size_t n = audio_batch_cb(audio.data() + done * 2, frames - done);
        if (n == 0)
            break;
        done += n;
    }
    machine->bus().apu().clear_audio();
}

RETRO_API size_t retro_serialize_size(void) {
    if (!machine)
        return 0;
    if (cached_payload_size == 0)
        update_cached_payload_size();
    return sizeof(StateHeader) + cached_payload_size;
}

RETRO_API bool retro_serialize(void* data, size_t size) {
    if (!machine || !data)
        return false;
    if (cached_payload_size == 0)
        update_cached_payload_size();
    if (size < sizeof(StateHeader) + cached_payload_size)
        return false;
    std::vector<uint8_t> payload;
    serialize_payload(payload);
    if (payload.size() != cached_payload_size)
        return false;
    StateHeader h{};
    h.magic = STATE_MAGIC;
    h.version = STATE_VERSION;
    h.rom_fingerprint = machine->rom_fingerprint();
    h.payload_size = static_cast<uint32_t>(payload.size());
    h.payload_crc = crc32(payload.data(), payload.size());
    std::memcpy(data, &h, sizeof(h));
    std::memcpy(static_cast<uint8_t*>(data) + sizeof(h), payload.data(), payload.size());
    return true;
}

RETRO_API bool retro_unserialize(const void* data, size_t size) {
    if (!machine || !data || size < sizeof(StateHeader))
        return false;

    StateHeader h{};
    std::memcpy(&h, data, sizeof(h));
    if (h.magic != STATE_MAGIC || h.version != STATE_VERSION) {
        if (h.magic == STATE_MAGIC && (h.version & 0xFFFFu) == 4)
            log_msg(RETRO_LOG_ERROR, "version-4 states are incompatible (legacy machine state)");
        else if (h.magic == STATE_MAGIC && (h.version & 0xFFFFu) == 5)
            log_msg(RETRO_LOG_ERROR, "version-5 states are incompatible (legacy CPU and beam state)");
        else if (h.magic == STATE_MAGIC && (h.version & 0xFFFFu) == 6)
            log_msg(RETRO_LOG_ERROR, "version-6 states are incompatible (missing frame-start video)");
        else
            log_msg(RETRO_LOG_ERROR, "unsupported save-state format or byte order");
        return false;
    }
    if (!machine->bus().matches_cart_fingerprint(h.rom_fingerprint)) {
        log_msg(RETRO_LOG_ERROR, "save state belongs to a different cartridge");
        return false;
    }
    if (h.payload_size != size - sizeof(StateHeader)) {
        log_msg(RETRO_LOG_ERROR, "truncated or padded save state");
        return false;
    }
    if (cached_payload_size == 0)
        update_cached_payload_size();
    if (cached_payload_size != h.payload_size) {
        log_msg(RETRO_LOG_ERROR, "save state layout does not match this build");
        return false;
    }
    const uint8_t* payload = static_cast<const uint8_t*>(data) + sizeof(StateHeader);
    if (crc32(payload, h.payload_size) != h.payload_crc) {
        log_msg(RETRO_LOG_ERROR, "save-state payload checksum mismatch");
        return false;
    }

    // Loading mutates the machine as it walks the payload.  Keep a complete
    // pre-load snapshot so a malformed internal payload with a valid header
    // and CRC cannot leave a partially deserialized machine behind.
    std::vector<uint8_t> rollback_payload;
    {
        StateIO backup;
        backup.buf.reserve(cached_payload_size);
        machine->serialize(backup);
        rollback_payload = std::move(backup.buf);
    }
    const std::vector<int16_t> rollback_audio = machine->bus().apu().audio();

    StateIO io(payload, h.payload_size);
    machine->serialize(io);
    if (!io.ok) {
        StateIO restore(rollback_payload.data(), rollback_payload.size());
        machine->serialize(restore);
        machine->bus().apu().replace_audio(rollback_audio);
        if (!restore.ok)
            log_msg(RETRO_LOG_ERROR, "failed to roll back corrupt save state");
        log_msg(RETRO_LOG_ERROR, "corrupt save state; previous state kept");
        return false;
    }
    return true;
}

RETRO_API void retro_cheat_reset(void) {}

RETRO_API void retro_cheat_set(unsigned, bool, const char*) {}

RETRO_API void* retro_get_memory_data(unsigned id) {
    if (id == RETRO_MEMORY_SAVE_RAM && machine && machine->bus().save_ram_size())
        return machine->bus().sram().data();
    return nullptr;
}

RETRO_API size_t retro_get_memory_size(unsigned id) {
    if (id == RETRO_MEMORY_SAVE_RAM && machine)
        return machine->bus().save_ram_size();
    return 0;
}

} // extern "C"
