/* SPDX-License-Identifier: MIT */

#ifndef HV_PCI_STATE_H
#define HV_PCI_STATE_H

#include <stdbool.h>
#include <stdint.h>

struct hv_pci_state {
    uint64_t ecam_base;
    uint64_t bar_window_base;
    uint64_t bar0_base;
    uint32_t intx_irq;
    uint16_t command;
    bool ecam_hooked;
    bool backend_ready;
    bool initialized;
    bool bar_mapped;
};

void hv_pci_state_reset(uint64_t ecam_base, uint64_t bar_window_base, uint32_t intx_irq);
void hv_pci_state_record_init(bool ecam_hooked, bool backend_ready);
void hv_pci_state_record_config(uint16_t command, uint64_t bar0_base, bool bar_mapped);
bool hv_pci_state_get(struct hv_pci_state *out);

/*
 * A 64-bit memory BAR of `size` bytes (a power of two) holds a programmed address: true and
 * *addr when the stored dwords (low dword with its read-only type bits 3:0 dropped) are a
 * non-zero, size-aligned address and not the all-ones sizing pattern.
 */
bool hv_pci_bar64_programmed(uint32_t lo, uint32_t hi, uint64_t size, uint64_t *addr);

/*
 * The host bridge's MMIO window for downstream BARs starts at hv_pci_init's bar_window and
 * is this long: the DSDT PCI0 _CRS QWordMemory length (Mu PcdPciMmio64Size), what the OS may
 * assign BARs from. The NVMe function's BAR0 is hv_pci.c's BAR0_SIZE.
 */
#define HV_PCI_BAR_WINDOW_SIZE 0x20000000ULL
#define HV_PCI_NVME_BAR0_SIZE  0x1000000ULL

/*
 * [base, base + size) lies inside [window, window + HV_PCI_BAR_WINDOW_SIZE) and does not
 * overlap [other, other + other_size) (other_size 0: no other BAR). For the BAR traps of
 * the emulated functions: a stage-2 hook outside the window or over another function's
 * trap would replace that mapping, and its unmap would leave a hole.
 */
bool hv_pci_bar_placement_ok(uint64_t base, uint64_t size, uint64_t window, uint64_t other,
                             uint64_t other_size);

#endif
