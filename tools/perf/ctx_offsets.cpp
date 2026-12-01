// SPDX-License-Identifier: GPL-3.0-or-later
// Emit the host-pointer offsets inside Musashi's serialized context.
#include <cstdio>
#include <cstddef>
#include "m68kcpu.h"
int main() {
    printf("size %zu\n", sizeof(m68ki_cpu_core));
    printf("cyc_instruction %zu\n", offsetof(m68ki_cpu_core, cyc_instruction));
    printf("cyc_exception %zu\n", offsetof(m68ki_cpu_core, cyc_exception));
    printf("int_ack_callback %zu\n", offsetof(m68ki_cpu_core, int_ack_callback));
    printf("bkpt_ack_callback %zu\n", offsetof(m68ki_cpu_core, bkpt_ack_callback));
    printf("reset_instr_callback %zu\n", offsetof(m68ki_cpu_core, reset_instr_callback));
    printf("cmpild_instr_callback %zu\n", offsetof(m68ki_cpu_core, cmpild_instr_callback));
    printf("rte_instr_callback %zu\n", offsetof(m68ki_cpu_core, rte_instr_callback));
    printf("tas_instr_callback %zu\n", offsetof(m68ki_cpu_core, tas_instr_callback));
    printf("illg_instr_callback %zu\n", offsetof(m68ki_cpu_core, illg_instr_callback));
    printf("trap_instr_callback %zu\n", offsetof(m68ki_cpu_core, trap_instr_callback));
    printf("pc_changed_callback %zu\n", offsetof(m68ki_cpu_core, pc_changed_callback));
    printf("set_fc_callback %zu\n", offsetof(m68ki_cpu_core, set_fc_callback));
    printf("instr_hook_callback %zu\n", offsetof(m68ki_cpu_core, instr_hook_callback));
    return 0;
}
