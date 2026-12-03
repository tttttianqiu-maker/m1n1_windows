/* SPDX-License-Identifier: MIT */

#ifndef HV_PSCI_CPU_H
#define HV_PSCI_CPU_H

#ifdef HV_PSCI_CPU_HOST_TEST
#include <stdint.h>
typedef uint64_t u64;
#else
#include "types.h"
#endif

/*
 * PSCI target_cpu (an MPIDR the guest chose, e.g. CPU_ON's x1) -> m1n1 CPU index.
 * `reg_values[i]` is the ADT "reg" of CPU i (MPIDR bits 15:0) and `present[i]` is
 * non-zero for CPUs the ADT lists; slots without a CPU never match, whatever their
 * reg_values holds. Returns -1 for an MPIDR no CPU has: PSCI (Arm DEN 0022, CPU_ON)
 * answers that with INVALID_PARAMETERS, it is not a reason to stop the hypervisor.
 */
int hv_psci_cpu_from_mpidr(const unsigned int *reg_values, const int *present, int count,
                           u64 mpidr);

#endif
