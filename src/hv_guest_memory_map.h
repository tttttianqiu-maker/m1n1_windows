/* SPDX-License-Identifier: MIT */

#ifndef HV_GUEST_MEMORY_MAP_H
#define HV_GUEST_MEMORY_MAP_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Real ADT name of the /chosen/memory-map kernel header entry. proxyclient
 * spells it `Kernel_mach__header` because its ADT attribute access maps "_"
 * to "-" and then "--" to "_" (m1n1/adt.py __getattr__); that spelling is not
 * the property name.
 */
#define HV_ADT_PROP_KERNEL_HEADER "Kernel-mach_header"

/* /chosen/memory-map values for the guest, {base, size}. */
struct hv_guest_memory_map {
    uint64_t trust_cache[2];
    uint64_t sepfw[2];
    uint64_t device_tree[2];
    uint64_t boot_args[2];
    uint64_t preoslog[2];      /* size 0: the host has none, left alone */
    uint64_t kernel_header[2]; /* set only when the ADT has the entry */
};

/*
 * The memory-map half of proxyclient HV.load_raw(), on a guest copy of the
 * boot ADT (the J313 standalone runtime). Every entry is overwritten in place
 * through adt_setprop() on `guest_adt`, never on the global host ADT.
 * Returns false if /chosen/memory-map or a required entry is missing or has
 * another size.
 */
bool hv_guest_memory_map_apply(void *guest_adt, const struct hv_guest_memory_map *map);

#endif
