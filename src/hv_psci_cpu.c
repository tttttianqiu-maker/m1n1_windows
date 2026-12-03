/* SPDX-License-Identifier: MIT */

#include "hv_psci_cpu.h"

int hv_psci_cpu_from_mpidr(const unsigned int *reg_values, const int *present, int count,
                           u64 mpidr)
{
    /* Only the low 16 bits are compared, as before: every ADT "reg" is unique there. */
    unsigned int reg = mpidr & 0xffff;

    if (!reg_values || !present)
        return -1;
    for (int i = 0; i < count; i++) {
        if (present[i] && reg_values[i] == reg)
            return i;
    }
    return -1;
}
