/* SPDX-License-Identifier: MIT */

#include "hv_guest_memory_map.h"

#ifdef HV_GUEST_MEMORY_MAP_HOST_TEST
#include <stddef.h>
/* As in adt.h, which needs m1n1's types.h. */
int adt_path_offset(const void *adt, const char *path);
const void *adt_getprop(const void *adt, int nodeoffset, const char *name, uint32_t *lenp);
int adt_setprop(void *adt, int nodeoffset, const char *name, void *value, size_t len);
#else
#include "adt.h"
#endif

static bool set_region(void *tree, int node, const char *name, const uint64_t region[2])
{
    uint64_t value[2] = {region[0], region[1]};

    return adt_setprop(tree, node, name, value, sizeof(value)) == (int)sizeof(value);
}

bool hv_guest_memory_map_apply(void *guest_adt, const struct hv_guest_memory_map *map)
{
    int node;

    if (!guest_adt || !map)
        return false;
    node = adt_path_offset(guest_adt, "/chosen/memory-map");
    if (node < 0)
        return false;
    if (!set_region(guest_adt, node, "TrustCache", map->trust_cache) ||
        !set_region(guest_adt, node, "SEPFW", map->sepfw) ||
        !set_region(guest_adt, node, "DeviceTree", map->device_tree) ||
        !set_region(guest_adt, node, "BootArgs", map->boot_args) ||
        (map->preoslog[1] && !set_region(guest_adt, node, "preoslog", map->preoslog)))
        return false;
    /* proxyclient: `if hasattr(..., "Kernel_mach__header")`. */
    if (adt_getprop(guest_adt, node, HV_ADT_PROP_KERNEL_HEADER, NULL) &&
        !set_region(guest_adt, node, HV_ADT_PROP_KERNEL_HEADER, map->kernel_header))
        return false;
    return true;
}
