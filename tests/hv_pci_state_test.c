#include <assert.h>
#include <stdio.h>

#include "../src/hv_pci_state.h"

int main(void)
{
    struct hv_pci_state state;

    hv_pci_state_reset(0x690000000ULL, 0x400000000ULL, 64);
    assert(hv_pci_state_get(&state));
    assert(state.ecam_base == 0x690000000ULL);
    assert(state.bar_window_base == 0x400000000ULL);
    assert(state.intx_irq == 64);
    assert(!state.ecam_hooked);
    assert(!state.backend_ready);
    assert(!state.initialized);

    hv_pci_state_record_init(true, true);
    assert(hv_pci_state_get(&state));
    assert(state.ecam_hooked);
    assert(state.backend_ready);
    assert(state.initialized);

    hv_pci_state_record_config(0x6, 0x400000000ULL, true);
    assert(hv_pci_state_get(&state));
    assert(state.command == 0x6);
    assert(state.bar0_base == 0x400000000ULL);
    assert(state.bar_mapped);

    hv_pci_state_record_config(0, 0, false);
    assert(hv_pci_state_get(&state));
    assert(!state.bar_mapped);

    /*
     * BAR0 (64-bit, 16 MiB) programmed-address test. Stored low dwords have the read-only
     * type bits 3:0 dropped, as hv_pci.c cfg_write() keeps them.
     */
    uint64_t addr = 0;
    const uint64_t sz = 0x1000000;
    assert(hv_pci_bar64_programmed(0x00000000, 0x4, sz, &addr) && addr == 0x400000000ULL);
    /* sizing either dword (PCI 3.0 6.2.5.1 writes all-ones) is never an address */
    assert(!hv_pci_bar64_programmed(0xfffffff0, 0x4, sz, &addr));
    assert(!hv_pci_bar64_programmed(0x00000000, 0xffffffff, sz, &addr));
    assert(!hv_pci_bar64_programmed(0xfffffff0, 0xffffffff, sz, &addr));
    /* 0x4_FF000000 is a legal 16 MiB-aligned address; it used to be taken for sizing */
    assert(hv_pci_bar64_programmed(0xff000000, 0x4, sz, &addr) && addr == 0x4ff000000ULL);
    /* not size-aligned, or zero */
    assert(!hv_pci_bar64_programmed(0x00800000, 0x4, sz, &addr));
    assert(!hv_pci_bar64_programmed(0x00000000, 0x0, sz, &addr));
    assert(!hv_pci_bar64_programmed(0x00000000, 0x4, 0x1800000, &addr)); /* size not 2^n */

    /* BAR placement: inside the 512 MiB window at 0x4_0000_0000, clear of another BAR */
    const uint64_t win = 0x400000000ULL;
    assert(hv_pci_bar_placement_ok(0x401000000ULL, 0x4000, win, 0, 0));
    assert(hv_pci_bar_placement_ok(0x41fffc000ULL, 0x4000, win, 0, 0)); /* last page */
    assert(!hv_pci_bar_placement_ok(0x420000000ULL, 0x4000, win, 0, 0)); /* past the end */
    assert(!hv_pci_bar_placement_ok(0x41fffe000ULL, 0x4000, win, 0, 0)); /* straddles it */
    assert(!hv_pci_bar_placement_ok(0x3fffc000ULL, 0x4000, win, 0, 0));  /* guest RAM */
    assert(!hv_pci_bar_placement_ok(0x690000000ULL, 0x4000, win, 0, 0)); /* the ECAM */
    assert(!hv_pci_bar_placement_ok(0xfffffffffffff000ULL, 0x4000, win, 0, 0)); /* wraps */
    assert(!hv_pci_bar_placement_ok(0x401000000ULL, 0, win, 0, 0));
    /* the NVMe BAR0 (16 MiB at the window base) */
    assert(!hv_pci_bar_placement_ok(win, 0x4000, win, win, HV_PCI_NVME_BAR0_SIZE));
    assert(!hv_pci_bar_placement_ok(0x400ffc000ULL, 0x4000, win, win, HV_PCI_NVME_BAR0_SIZE));
    assert(hv_pci_bar_placement_ok(0x401000000ULL, 0x4000, win, win, HV_PCI_NVME_BAR0_SIZE));
    assert(hv_pci_bar_placement_ok(win, HV_PCI_NVME_BAR0_SIZE, win, 0x401000000ULL, 0x4000));

    puts("hv_pci_state_test: ok");
    return 0;
}
