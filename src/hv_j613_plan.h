/* SPDX-License-Identifier: MIT */

#ifndef HV_J613_PLAN_H
#define HV_J613_PLAN_H

#include "hv_adt_edit.h"
#include "hv_autonomous_layout.generated.h"
#include "hv_launch_j313.h"

/*
 * Pure (host-tested) parts of the J613 standalone launch: the run_uefi.py /
 * proxyclient HV steps expressed as data transformations, so the hardware
 * glue in hv_autonomous_runtime_j613.c only reads inputs and applies results.
 */

struct hv_j613_range {
    uint64_t base;
    uint64_t size;
};

#define HV_J613_MAX_CARVEOUTS  16
#define HV_J613_MAX_RAM_RANGES (HV_J613_MAX_CARVEOUTS + 1)

/* HV.load_raw() "RAM-HIGH" + unmap_carveouts(): the guest RAM window
 * [base, end) as identity mappings with every TrustZone carveout punched
 * out. Fails if a carveout overlaps one of the protected ranges (the fixed
 * guest layout regions: firmware, ADT, boot args, framebuffer, RAM disk,
 * low-memory backing), because Mu/Windows would then touch secure memory. */
bool hv_j613_plan_ram_maps(uint64_t base, uint64_t end, const struct hv_j613_range *carveouts,
                           size_t carveout_count, const struct hv_j613_range *protected_ranges,
                           size_t protected_count, struct hv_j613_range *out, size_t capacity,
                           size_t *count);

/* The fixed layout regions above, in a stable order. Returns the count. */
size_t hv_j613_layout_regions(const struct hv_autonomous_layout *layout,
                              struct hv_j613_range out[6]);

/* Launch-contract base state for the J613 identity, from the layout, the
 * golden reference (regions, CPUs, devices) and the live sizes. */
bool hv_j613_build_base_state(const struct hv_autonomous_layout *layout,
                              const struct hv_contract_snapshot *reference, uint64_t ram_end,
                              uint64_t firmware_size, uint64_t devtree_size,
                              struct hv_launch_j313_host_state *state);

struct hv_j613_adt_plan {
    /* /chosen/memory-map values, {base, size}; preoslog size 0 = absent. */
    uint64_t trust_cache[2];
    uint64_t sepfw[2];
    uint64_t device_tree[2];
    uint64_t boot_args[2];
    uint64_t preoslog[2];
    uint64_t kernel_header[2];
    /* USB iodev index whose debug-port nodes setup_adt() removes, or -1. */
    int usb_index;
    /* `j613 mtp off`: /chosen wom-avhd-off = <1> (Mu hides AVHD). */
    bool hide_avhd;
};

struct hv_j613_adt_result {
    uint32_t removed_nodes;
    uint32_t oslog_removed;
    bool product_renamed;
    bool avhd_hidden;
    bool avhd_no_room;
};

/* HV.setup_adt() + the ADT part of HV.load_raw() + run_uefi.py's /chosen
 * additions, applied to the guest ADT copy. Mandatory edits (memory-map,
 * __OS_LOG) fail the call; the optional wom-avhd-off is dropped with
 * avhd_no_room when it does not fit, as run_uefi.py does. */
bool hv_j613_edit_guest_adt(struct hv_adt_edit *ed, const struct hv_j613_adt_plan *plan,
                            struct hv_j613_adt_result *result);

#endif
