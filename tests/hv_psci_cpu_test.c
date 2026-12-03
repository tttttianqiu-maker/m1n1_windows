#include <assert.h>
#include <stdio.h>

#include "../src/hv_psci_cpu.h"

/* J613-like layout: 4 E-cores (reg 0x0..0x3), 4 P-cores (reg 0x100..0x103), rest empty */
static const unsigned int regs[24] = {0x0, 0x1, 0x2, 0x3, 0x100, 0x101, 0x102, 0x103};
static const int present[24] = {1, 1, 1, 1, 1, 1, 1, 1};

static void test_known_mpidrs_map_to_their_cpu(void)
{
    assert(hv_psci_cpu_from_mpidr(regs, present, 24, 0x0) == 0);
    assert(hv_psci_cpu_from_mpidr(regs, present, 24, 0x3) == 3);
    /* P-core MPIDR carries the cluster in Aff2; only bits 15:0 are compared */
    assert(hv_psci_cpu_from_mpidr(regs, present, 24, 0x10100) == 4);
    assert(hv_psci_cpu_from_mpidr(regs, present, 24, 0x80010103ULL) == 7);
}

static void test_unknown_mpidr_is_an_error_not_a_crash(void)
{
    /* used to panic() the hypervisor; now the caller answers INVALID_PARAMETERS */
    assert(hv_psci_cpu_from_mpidr(regs, present, 24, 0x104) == -1);
    assert(hv_psci_cpu_from_mpidr(regs, present, 24, 0xffff) == -1);
    assert(hv_psci_cpu_from_mpidr(NULL, present, 24, 0x0) == -1);
    assert(hv_psci_cpu_from_mpidr(regs, NULL, 24, 0x0) == -1);
}

static void test_empty_slots_never_match(void)
{
    /* slots 8..23 hold reg 0 but no CPU: MPIDR 0 must still be CPU 0 ... */
    int only_cpu0_missing[24] = {0, 1, 1, 1, 1, 1, 1, 1};

    /* ... and with CPU 0 absent, never an empty slot (EXP-20261107-026) */
    assert(hv_psci_cpu_from_mpidr(regs, only_cpu0_missing, 24, 0x0) == -1);
    assert(hv_psci_cpu_from_mpidr(regs, only_cpu0_missing, 24, 0x1) == 1);
}

int main(void)
{
    test_known_mpidrs_map_to_their_cpu();
    test_unknown_mpidr_is_an_error_not_a_crash();
    test_empty_slots_never_match();
    puts("hv_psci_cpu_test: ok");
    return 0;
}
