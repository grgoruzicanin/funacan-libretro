// SPDX-License-Identifier: GPL-3.0-or-later
// Minimal frontend for both forms of the Emscripten core.
#include "libretro.h"
#include <string.h>

static bool reported_quirks;

static bool environment(unsigned command, void *data)
{
    (void)data;
    if (command == RETRO_ENVIRONMENT_SET_SERIALIZATION_QUIRKS)
        reported_quirks = true;
    return false;
}

int main(void)
{
    struct retro_system_info info = {0};
    retro_get_system_info(&info);
    if (retro_api_version() != RETRO_API_VERSION || !info.library_name ||
        strcmp(info.library_name, "Funacan") || !info.need_fullpath)
        return 1;

    retro_set_environment(environment);
    retro_init();
    retro_deinit();
    return reported_quirks ? 0 : 1;
}
