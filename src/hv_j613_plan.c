/* SPDX-License-Identifier: MIT */

#include "hv_j613_plan.h"
#include "hv_assisted_layout.h"
#include "hv_guest_memory_map.h"
#include "hv_launch_golden_j613.h"

#include <string.h>

static bool overlaps(uint64_t a, uint64_t as, uint64_t b, uint64_t bs)
{
    return as && bs && a < b + bs && b < a + as;
}

bool hv_j613_plan_ram_maps(uint64_t base, uint64_t end, const struct hv_j613_range *carveouts,
                           size_t carveout_count, const struct hv_j613_range *protected_ranges,
                           size_t protected_count, struct hv_j613_range *out, size_t capacity,
                           size_t *count)
{
    struct hv_j613_range sorted[HV_J613_MAX_CARVEOUTS];
    uint64_t cursor = base;
    size_t n = 0, used = 0;

    if (!out || !count || end <= base || carveout_count > HV_J613_MAX_CARVEOUTS ||
        (carveout_count && !carveouts) || (protected_count && !protected_ranges))
        return false;

    for (size_t i = 0; i < carveout_count; i++) {
        const struct hv_j613_range *c = &carveouts[i];

        if (!c->size || c->base + c->size < c->base)
            return false;
        for (size_t p = 0; p < protected_count; p++)
            if (overlaps(c->base, c->size, protected_ranges[p].base, protected_ranges[p].size))
                return false;
        if (!overlaps(c->base, c->size, base, end - base))
            continue;
        /* insertion sort by base */
        size_t j = n++;
        while (j && sorted[j - 1].base > c->base) {
            sorted[j] = sorted[j - 1];
            j--;
        }
        sorted[j] = *c;
    }

    for (size_t i = 0; i < n; i++) {
        uint64_t hole = sorted[i].base < base ? base : sorted[i].base;
        uint64_t hole_end = sorted[i].base + sorted[i].size;

        if (hole_end > end)
            hole_end = end;
        if (hole > cursor) {
            if (used == capacity)
                return false;
            out[used++] = (struct hv_j613_range){cursor, hole - cursor};
        }
        if (hole_end > cursor)
            cursor = hole_end;
    }
    if (cursor < end) {
        if (used == capacity)
            return false;
        out[used++] = (struct hv_j613_range){cursor, end - cursor};
    }
    *count = used;
    return true;
}

size_t hv_j613_layout_regions(const struct hv_autonomous_layout *layout,
                              struct hv_j613_range out[6])
{
    out[0] = (struct hv_j613_range){layout->firmware_base, layout->firmware_max_size};
    out[1] = (struct hv_j613_range){layout->adt_base, layout->adt_max_size};
    out[2] = (struct hv_j613_range){layout->boot_args_base, layout->boot_args_size};
    out[3] = (struct hv_j613_range){layout->virtual_fb_base,
                                    (uint64_t)layout->virtual_fb_stride *
                                        layout->virtual_fb_height};
    out[4] = (struct hv_j613_range){layout->ramdisk_base, layout->ramdisk_max_size};
    out[5] = (struct hv_j613_range){layout->low_mem_pa, layout->low_mem_size};
    return 6;
}

bool hv_j613_build_base_state(const struct hv_autonomous_layout *layout,
                              const struct hv_contract_snapshot *reference, uint64_t ram_end,
                              uint64_t firmware_size, uint64_t devtree_size,
                              struct hv_launch_j313_host_state *state)
{
    if (!layout || !reference || !state || ram_end <= layout->phys_base ||
        reference->region_count > HV_CONTRACT_MAX_REGIONS ||
        reference->region_count <= HV_CONTRACT_REGION_LOW_MEMORY ||
        reference->cpu_count > HV_CONTRACT_MAX_CPUS)
        return false;

    memset(state, 0, sizeof(*state));
    state->identity = reference->identity;
    state->boot = reference->boot;
    state->boot.ram_base = layout->phys_base;
    state->boot.ram_size = ram_end - layout->phys_base;
    state->boot.guest_entry = layout->firmware_base;
    state->boot.args[0] = layout->boot_args_base;
    state->adt_size = devtree_size;
    state->region_count = reference->region_count;
    for (uint32_t i = 0; i < state->region_count; i++)
        state->regions[i] = reference->regions[i];
    state->regions[HV_CONTRACT_REGION_GUEST_RAM].base = layout->phys_base;
    state->regions[HV_CONTRACT_REGION_GUEST_RAM].size = state->boot.ram_size;
    state->regions[HV_CONTRACT_REGION_HEAP].base = layout->phys_base;
    state->regions[HV_CONTRACT_REGION_FIRMWARE].base = layout->firmware_base;
    state->regions[HV_CONTRACT_REGION_FIRMWARE].size =
        (firmware_size + HV_ASSISTED_ALIGNMENT - 1) & ~(HV_ASSISTED_ALIGNMENT - 1);
    state->regions[HV_CONTRACT_REGION_ADT].base = layout->adt_base;
    state->regions[HV_CONTRACT_REGION_ADT].size =
        (devtree_size + HV_ASSISTED_ALIGNMENT - 1) & ~(HV_ASSISTED_ALIGNMENT - 1);
    state->regions[HV_CONTRACT_REGION_BOOT_ARGS].base = layout->boot_args_base;
    state->regions[HV_CONTRACT_REGION_FRAMEBUFFER].base = layout->virtual_fb_base;
    state->regions[HV_CONTRACT_REGION_FRAMEBUFFER].size =
        (uint64_t)layout->virtual_fb_stride * layout->virtual_fb_height;
    state->regions[HV_CONTRACT_REGION_LOW_MEMORY].base = layout->low_mem_pa;
    state->regions[HV_CONTRACT_REGION_LOW_MEMORY].size = layout->low_mem_size;
    state->regions[HV_CONTRACT_REGION_DART_TABLES].base = layout->phys_base;
    state->devices = reference->devices;
    state->devices.pci_ecam_base = layout->pci_ecam;
    state->devices.xhci_base = layout->xhci_base;
    state->devices.display_base = layout->virtual_fb_base;
    state->devices.display_width = layout->virtual_fb_width;
    state->devices.display_height = layout->virtual_fb_height;
    state->devices.display_stride = layout->virtual_fb_stride;
    state->cpu_count = reference->cpu_count;
    for (uint32_t i = 0; i < state->cpu_count; i++)
        state->cpus[i].mpidr = reference->cpus[i].mpidr;
    return true;
}

/* proxyclient HV.setup_adt(): nodes of the USB debug port (iodev USB0+idx)
 * so the guest leaves the host link alone. */
static const char *const usb_debug_nodes[] = {
    "/arm-io/dart-usb%d",
    "/arm-io/atc-phy%d",
    "/arm-io/usb-drd%d",
    "/arm-io/acio%d",
    "/arm-io/acio-cpu%d",
    "/arm-io/dart-acio%d",
    "/arm-io/apciec%d",
    "/arm-io/dart-apciec%d",
    "/arm-io/apciec%d-piodma",
    "/arm-io/i2c0/hpmBusManager/hpm%d",
    "/arm-io/i2c0/hpmBusManager1/hpm%d",
    "/arm-io/i2c3/hpmBusManager0/hpm%d",
    "/arm-io/nub-spmi-a0/hpm%d",
    "/arm-io/atc%d-dpxbar",
    "/arm-io/atc%d-dpphy",
    "/arm-io/atc%d-dpin0",
    "/arm-io/atc%d-dpin1",
};

static bool set_region(struct hv_adt_edit *ed, const char *name, const uint64_t value[2],
                       bool required)
{
    uint32_t node = hv_adt_edit_find(ed, "/chosen/memory-map", NULL);
    uint32_t len = 0;

    if (node == HV_ADT_EDIT_NONE)
        return false;
    if (!hv_adt_edit_getprop(ed, node, name, &len))
        return !required;
    return hv_adt_edit_setprop(ed, node, name, value, 2 * sizeof(uint64_t));
}

/* "/arm-io/usb-drd%d" with a single-digit index; no printf in host tests. */
static bool format_index_path(char *out, size_t size, const char *pattern, int index)
{
    size_t used = 0;

    for (const char *p = pattern; *p; p++) {
        if (p[0] == '%' && p[1] == 'd') {
            if (used + 1 >= size)
                return false;
            out[used++] = (char)('0' + index);
            p++;
            continue;
        }
        if (used + 1 >= size)
            return false;
        out[used++] = *p;
    }
    out[used] = '\0';
    return true;
}

static int remove_oslog(struct hv_adt_edit *ed, uint32_t node)
{
    return hv_adt_edit_remove_segment(ed, node, "__OS_LOG");
}

bool hv_j613_edit_guest_adt(struct hv_adt_edit *ed, const struct hv_j613_adt_plan *plan,
                            struct hv_j613_adt_result *result)
{
    uint32_t node;

    if (!ed || !plan || !result)
        return false;
    memset(result, 0, sizeof(*result));

    /* setup_adt(): debug USB port nodes. */
    if (plan->usb_index >= 0 && plan->usb_index < 10) {
        for (size_t i = 0; i < sizeof(usb_debug_nodes) / sizeof(usb_debug_nodes[0]); i++) {
            char path[64];

            if (format_index_path(path, sizeof(path), usb_debug_nodes[i], plan->usb_index) &&
                hv_adt_edit_delete_node(ed, path))
                result->removed_nodes++;
        }
    }

    /* load_raw(): memory-map. */
    if (!set_region(ed, "SEPFW", plan->sepfw, true) ||
        !set_region(ed, "TrustCache", plan->trust_cache, true) ||
        !set_region(ed, "DeviceTree", plan->device_tree, true) ||
        !set_region(ed, "BootArgs", plan->boot_args, true) ||
        (plan->preoslog[1] && !set_region(ed, "preoslog", plan->preoslog, false)) ||
        !set_region(ed, HV_ADT_PROP_KERNEL_HEADER, plan->kernel_header, false))
        return false;

    /* load_raw(): __OS_LOG out of /arm-io children and grandchildren. Node
     * offsets move when an edit shrinks the tree, so walk by index. */
    node = hv_adt_edit_find(ed, "/arm-io", NULL);
    if (node != HV_ADT_EDIT_NONE) {
        uint32_t children = hv_adt_edit_child_count(ed, node);

        for (uint32_t i = 0; i < children; i++) {
            uint32_t child = hv_adt_edit_child(ed, node, i);
            int removed;

            if (child == HV_ADT_EDIT_NONE)
                return false;
            removed = remove_oslog(ed, child);
            if (removed < 0)
                return false;
            result->oslog_removed += (uint32_t)removed;
            uint32_t nubs = hv_adt_edit_child_count(ed, child);
            for (uint32_t j = 0; j < nubs; j++) {
                uint32_t nub = hv_adt_edit_child(ed, child, j);

                if (nub == HV_ADT_EDIT_NONE)
                    return false;
                removed = remove_oslog(ed, nub);
                if (removed < 0)
                    return false;
                result->oslog_removed += (uint32_t)removed;
            }
        }
    }

    /* setup_adt(): product strings. Growing edits come after the shrinking
     * ones: the window is checked per edit, Python checks the final size. */
    node = hv_adt_edit_find(ed, "/product", NULL);
    if (node != HV_ADT_EDIT_NONE &&
        hv_adt_edit_append_string(ed, node, "product-name", NULL, " on m1n1 hypervisor") &&
        hv_adt_edit_append_string(ed, node, "product-description", NULL,
                                  " on m1n1 hypervisor") &&
        hv_adt_edit_append_string(ed, node, "product-soc-name", "Virtual ",
                                  " on m1n1 hypervisor"))
        result->product_renamed = true;

    /* run_uefi.py `j613 mtp off`: hide the AVHD device from Windows. */
    if (plan->hide_avhd) {
        static const uint32_t one = 1;

        node = hv_adt_edit_find(ed, "/chosen", NULL);
        if (node != HV_ADT_EDIT_NONE &&
            hv_adt_edit_setprop(ed, node, "wom-avhd-off", &one, sizeof(one)))
            result->avhd_hidden = true;
        else
            result->avhd_no_room = true;
    }
    return true;
}
