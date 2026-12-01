// funacan - C++ side of the SoftFloat ABI probe.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "softfloat_abi.h"

extern "C" SoftFloatAbiInfo softfloat_abi_from_cpp(void) {
    return softfloat_abi_info();
}
