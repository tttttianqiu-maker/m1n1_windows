#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../src/hv_adt_edit.h"
#include "../src/hv_j613_plan.h"

/* Tiny ADT writer: node(props, children), then props, then children. */
static uint8_t tree[8192];
static uint32_t used;

static uint32_t node(uint32_t props, uint32_t children)
{
    uint32_t at = used;
    memcpy(tree + used, &props, 4);
    memcpy(tree + used + 4, &children, 4);
    used += 8;
    return at;
}

static void prop(const char *name, const void *value, uint32_t len)
{
    memset(tree + used, 0, 36 + ((len + 3) & ~3u));
    memcpy(tree + used, name, strlen(name));
    memcpy(tree + used + 32, &len, 4);
    memcpy(tree + used + 36, value, len);
    used += 36 + ((len + 3) & ~3u);
}

static void sprop(const char *name, const char *value)
{
    prop(name, value, (uint32_t)strlen(value) + 1);
}

static void named(const char *name, uint32_t props, uint32_t children)
{
    node(props + 1, children);
    sprop("name", name);
}

static void build_tree(void)
{
    static const uint64_t region[2] = {0x10000001000ULL, 0x2000};
    uint8_t ranges[3 * 32];

    for (unsigned i = 0; i < sizeof(ranges); i++)
        ranges[i] = (uint8_t)i;
    used = 0;
    named("device-tree", 0, 4);
    {
        named("chosen", 1, 1);
        sprop("dram-base", "x");
        {
            named("memory-map", 5, 0);
            prop("SEPFW", region, sizeof(region));
            prop("TrustCache", region, sizeof(region));
            prop("DeviceTree", region, sizeof(region));
            prop("BootArgs", region, sizeof(region));
            prop("preoslog", region, sizeof(region));
        }
        named("product", 3, 0);
        sprop("product-name", "MacBook Air (13-inch, M3, 2024)");
        sprop("product-description", "MacBook Air");
        sprop("product-soc-name", "Apple M3");
        named("arm-io", 0, 5);
        {
            named("usb-drd0", 0, 0);
            named("usb-drd1", 0, 0);
            named("atc-phy0", 0, 0);
            named("ans", 2, 1);
            sprop("segment-names", "__TEXT;__OS_LOG;__DATA");
            prop("segment-ranges", ranges, sizeof(ranges));
            {
                named("iop-ans-nub", 2, 0);
                sprop("segment-names", "__OS_LOG");
                prop("segment-ranges", ranges, 32);
            }
            named("i2c0", 0, 1);
            {
                named("hpmBusManager", 0, 1);
                named("hpm0", 0, 0);
            }
        }
        named("cpus", 0, 0);
    }
}

static void test_basic_edits(void)
{
    struct hv_adt_edit ed;
    uint32_t len, n, parent;
    const char *s;

    build_tree();
    assert(hv_adt_edit_init(&ed, tree, used, sizeof(tree)));
    assert(!hv_adt_edit_init(&ed, tree, used - 4, sizeof(tree))); /* truncated */
    assert(hv_adt_edit_init(&ed, tree, used, sizeof(tree)));

    assert(hv_adt_edit_find(&ed, "/", NULL) == 0);
    n = hv_adt_edit_find(&ed, "/chosen/memory-map", &parent);
    assert(n != HV_ADT_EDIT_NONE && parent == hv_adt_edit_find(&ed, "/chosen", NULL));
    assert(hv_adt_edit_find(&ed, "/chosen/memory", NULL) == HV_ADT_EDIT_NONE);
    assert(hv_adt_edit_find(&ed, "/arm-io/i2c0/hpmBusManager/hpm0", NULL) != HV_ADT_EDIT_NONE);
    assert(hv_adt_edit_find(&ed, "chosen", NULL) == HV_ADT_EDIT_NONE);

    /* grow, shrink, add */
    n = hv_adt_edit_find(&ed, "/product", NULL);
    assert(hv_adt_edit_append_string(&ed, n, "product-name", NULL, " on m1n1 hypervisor"));
    s = hv_adt_edit_getprop(&ed, n, "product-name", &len);
    assert(s && strcmp(s, "MacBook Air (13-inch, M3, 2024) on m1n1 hypervisor") == 0);
    assert(len == strlen(s) + 1);
    assert(hv_adt_edit_append_string(&ed, n, "product-soc-name", "Virtual ", " on m1n1 hypervisor"));
    s = hv_adt_edit_getprop(&ed, n, "product-soc-name", NULL);
    assert(strcmp(s, "Virtual Apple M3 on m1n1 hypervisor") == 0);
    /* later nodes still parse after the moves */
    assert(hv_adt_edit_find(&ed, "/arm-io/ans/iop-ans-nub", NULL) != HV_ADT_EDIT_NONE);
    assert(hv_adt_edit_setprop(&ed, n, "product-name", "x", 2));
    assert(strcmp(hv_adt_edit_getprop(&ed, n, "product-name", NULL), "x") == 0);

    n = hv_adt_edit_find(&ed, "/chosen", NULL);
    uint32_t one = 1;
    assert(hv_adt_edit_setprop(&ed, n, "wom-avhd-off", &one, 4));
    assert(*(const uint32_t *)hv_adt_edit_getprop(&ed, n, "wom-avhd-off", &len) == 1 && len == 4);
    assert(hv_adt_edit_find(&ed, "/chosen/memory-map", NULL) != HV_ADT_EDIT_NONE);
    assert(hv_adt_edit_find(&ed, "/cpus", NULL) != HV_ADT_EDIT_NONE);

    /* delete, then everything else still reachable */
    assert(hv_adt_edit_delete_node(&ed, "/arm-io/usb-drd0"));
    assert(!hv_adt_edit_delete_node(&ed, "/arm-io/usb-drd0"));
    assert(!hv_adt_edit_delete_node(&ed, "/"));
    assert(hv_adt_edit_find(&ed, "/arm-io/usb-drd1", NULL) != HV_ADT_EDIT_NONE);
    assert(hv_adt_edit_child_count(&ed, hv_adt_edit_find(&ed, "/arm-io", NULL)) == 4);
    assert(hv_adt_edit_init(&ed, tree, ed.size, sizeof(tree)));

    /* capacity: no change on refusal */
    uint32_t before = ed.size;
    ed.capacity = ed.size + 8;
    assert(!hv_adt_edit_setprop(&ed, n, "too-big", tree, 64));
    assert(ed.size == before && hv_adt_edit_getprop(&ed, n, "too-big", NULL) == NULL);
    assert(!hv_adt_edit_setprop(&ed, n, "a-name-that-is-way-too-long-for-adt", &one, 4));
}

static void test_remove_segment(void)
{
    struct hv_adt_edit ed;
    uint32_t len, n;
    const uint8_t *r;

    build_tree();
    assert(hv_adt_edit_init(&ed, tree, used, sizeof(tree)));
    n = hv_adt_edit_find(&ed, "/arm-io/ans", NULL);
    assert(hv_adt_edit_remove_segment(&ed, n, "__OS_LOG") == 1);
    assert(strcmp(hv_adt_edit_getprop(&ed, n, "segment-names", NULL), "__TEXT;__DATA") == 0);
    r = hv_adt_edit_getprop(&ed, n, "segment-ranges", &len);
    assert(len == 64 && r[0] == 0 && r[32] == 64 && r[63] == 95);
    assert(hv_adt_edit_remove_segment(&ed, n, "__OS_LOG") == 0);
    n = hv_adt_edit_find(&ed, "/arm-io/ans/iop-ans-nub", NULL);
    assert(hv_adt_edit_remove_segment(&ed, n, "__OS_LOG") == 1);
    assert(strcmp(hv_adt_edit_getprop(&ed, n, "segment-names", &len), "") == 0 && len == 1);
    hv_adt_edit_getprop(&ed, n, "segment-ranges", &len);
    assert(len == 0);
    n = hv_adt_edit_find(&ed, "/arm-io/usb-drd1", NULL);
    assert(hv_adt_edit_remove_segment(&ed, n, "__OS_LOG") == 0);
}

static void test_guest_adt_plan(void)
{
    struct hv_adt_edit ed;
    struct hv_j613_adt_result res;
    struct hv_j613_adt_plan plan = {
        .trust_cache = {0x10051100000ULL, 0x8000},
        .sepfw = {0x10052e94000ULL, 0x500000},
        .device_tree = {0x10051000000ULL, 0xb4000},
        .boot_args = {0x100533e8000ULL, 0x4000},
        .preoslog = {0x10053394000ULL, 0x54000},
        .kernel_header = {0x100510b4000ULL, 0},
        .usb_index = 0,
        .hide_avhd = true,
    };
    const uint64_t *v;
    uint32_t n, len;

    build_tree();
    assert(hv_adt_edit_init(&ed, tree, used, sizeof(tree)));
    assert(hv_j613_edit_guest_adt(&ed, &plan, &res));
    assert(res.product_renamed && res.avhd_hidden && !res.avhd_no_room);
    assert(res.removed_nodes == 3); /* usb-drd0, atc-phy0, hpm0 */
    assert(res.oslog_removed == 2);
    assert(hv_adt_edit_find(&ed, "/arm-io/usb-drd0", NULL) == HV_ADT_EDIT_NONE);
    assert(hv_adt_edit_find(&ed, "/arm-io/usb-drd1", NULL) != HV_ADT_EDIT_NONE);
    assert(hv_adt_edit_find(&ed, "/arm-io/i2c0/hpmBusManager", NULL) != HV_ADT_EDIT_NONE);
    n = hv_adt_edit_find(&ed, "/chosen/memory-map", NULL);
    v = hv_adt_edit_getprop(&ed, n, "TrustCache", &len);
    assert(len == 16 && v[0] == 0x10051100000ULL && v[1] == 0x8000);
    v = hv_adt_edit_getprop(&ed, n, "preoslog", &len);
    assert(v[0] == 0x10053394000ULL);
    /* absent on this tree: not added */
    assert(!hv_adt_edit_getprop(&ed, n, "Kernel-mach_header", NULL));
    assert(hv_adt_edit_init(&ed, tree, ed.size, sizeof(tree)));

    /* no room for the optional property: dropped, launch continues */
    build_tree();
    plan.hide_avhd = false;
    assert(hv_adt_edit_init(&ed, tree, used, sizeof(tree)));
    assert(hv_j613_edit_guest_adt(&ed, &plan, &res));
    uint32_t fitted = ed.size;
    /* Second pass on the edited tree with a full window: the mandatory
     * edits are no-ops, the growing ones are refused without damage. */
    plan.hide_avhd = true;
    assert(hv_adt_edit_init(&ed, tree, fitted, fitted));
    assert(hv_j613_edit_guest_adt(&ed, &plan, &res));
    assert(!res.product_renamed && !res.avhd_hidden && res.avhd_no_room);
    assert(res.removed_nodes == 0 && res.oslog_removed == 0);
    assert(ed.size == fitted && hv_adt_edit_init(&ed, tree, fitted, fitted));
    plan.usb_index = -1;

    /* memory-map missing: hard failure */
    build_tree();
    assert(hv_adt_edit_init(&ed, tree, used, sizeof(tree)));
    assert(hv_adt_edit_delete_node(&ed, "/chosen/memory-map"));
    assert(!hv_j613_edit_guest_adt(&ed, &plan, &res));
}

int main(void)
{
    test_basic_edits();
    test_remove_segment();
    test_guest_adt_plan();
    puts("hv_adt_edit_test: ok");
    return 0;
}
