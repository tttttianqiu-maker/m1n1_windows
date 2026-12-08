/* SPDX-License-Identifier: MIT */

#include "hv_pci_state.h"

static struct hv_pci_state observed;
static bool observed_valid;

void hv_pci_state_reset(uint64_t ecam_base, uint64_t bar_window_base, uint32_t intx_irq)
{
    observed = (struct hv_pci_state){
        .ecam_base = ecam_base,
        .bar_window_base = bar_window_base,
        .intx_irq = intx_irq,
    };
    observed_valid = true;
}

void hv_pci_state_record_init(bool ecam_hooked, bool backend_ready)
{
    if (!observed_valid)
        return;

    observed.ecam_hooked = ecam_hooked;
    observed.backend_ready = backend_ready;
    observed.initialized = ecam_hooked && backend_ready;
}

void hv_pci_state_record_config(uint16_t command, uint64_t bar0_base, bool bar_mapped)
{
    if (!observed_valid)
        return;

    observed.command = command;
    observed.bar0_base = bar0_base;
    observed.bar_mapped = bar_mapped;
}

bool hv_pci_state_get(struct hv_pci_state *out)
{
    if (!out || !observed_valid)
        return false;

    *out = observed;
    return true;
}

bool hv_pci_bar64_programmed(uint32_t lo, uint32_t hi, uint64_t size, uint64_t *addr)
{
    /*
     * PCI Local Bus 3.0 6.2.5.1: sizing writes all-ones; the device ignores the address bits
     * below its size, but the written value keeps them set. A real address has them clear,
     * so a low dword with any bit in [size-1:4] set is a sizing write (or junk), whatever its
     * upper bits. (The old test, "upper low-dword bits all set", also refused the legal
     * address 0x...FF000000 for a 16 MiB BAR.)
     */
    uint64_t base = ((uint64_t)hi << 32) | (lo & ~(uint32_t)0xf);

    if (!size || (size & (size - 1)) || size < 0x10 || hi == 0xffffffffu)
        return false;
    if (base & (size - 1) || !base)
        return false;
    if (addr)
        *addr = base;
    return true;
}

bool hv_pci_bar_placement_ok(uint64_t base, uint64_t size, uint64_t window, uint64_t other,
                             uint64_t other_size)
{
    if (!size || base < window || base - window > HV_PCI_BAR_WINDOW_SIZE ||
        size > HV_PCI_BAR_WINDOW_SIZE - (base - window))
        return false;
    if (other_size && base < other + other_size && other < base + size)
        return false;
    return true;
}
