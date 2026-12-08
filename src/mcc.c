/* SPDX-License-Identifier: MIT */

#include "mcc.h"
#include "adt.h"
#include "exception.h"
#include "mcc_check.h"
#include "heapblock.h"
#include "hv.h"
#include "memory.h"
#include "string.h"
#include "utils.h"
#include "xnuboot.h"

static bool mcc_initialized = false;

#define MAX_MCC_INSTANCES 16

#define T8103_PLANES       4
#define T8103_PLANE_STRIDE 0x40000
#define T8103_DCS_STRIDE   0x40000

#define T6000_PLANES        4
#define T6000_PLANE_OFFSET  0
#define T6000_PLANE_STRIDE  0x40000
#define T6000_GLOBAL_OFFSET 0x100000
#define T6000_DCS_OFFSET    0x200000
#define T6000_DCS_STRIDE    0x100000
#define T6000_DCS_COUNT     4

#define T6031_PLANE_OFFSET  0
#define T6031_PLANE_STRIDE  0x40000
#define T6031_GLOBAL_OFFSET 0x100000
#define T6031_DCS_OFFSET    0x400000
#define T6031_DCS_STRIDE    0x200000

#define PLANE_TZ_MAX_REGS 4

struct tz_regs {
    u32 count;
    u32 stride;
    u32 start;
    u32 end;
    u32 enable;
};

struct tz_regs t8103_tz_regs = {
    .count = 4,
    .stride = 0x10,
    .start = 0x6a0,
    .end = 0x6a4,
    .enable = 0x6a8,
};

struct tz_regs t602x_tz_regs = {
    .count = 4,
    .stride = 0x14,
    .start = 0x6bc,
    .end = 0x6c0,
    .enable = 0x6c8,
};

/* upstream m1n1 src/mcc.c t8122_tz_regs */
struct tz_regs t8122_tz_regs = {
    .count = 4,
    .stride = 0x14,
    .start = 0x6cc,
    .end = 0x6d0,
    .enable = 0x6d8,
};

struct tz_regs t603x_tz_regs = {
    .count = 4,
    .stride = 0x14,
    .start = 0x6d8,
    .end = 0x6dc,
    .enable = 0x6e4,
};

#define PLANE_CACHE_ENABLE 0x1c00
#define PLANE_CACHE_STATUS 0x1c04

#define T8103_CACHE_STATUS_DATA_COUNT GENMASK(14, 10)
#define T8103_CACHE_STATUS_TAG_COUNT  GENMASK(9, 5)

#define T6000_CACHE_STATUS_DATA_COUNT GENMASK(13, 9)
#define T6000_CACHE_STATUS_TAG_COUNT  GENMASK(8, 4)

#define T6000_CACHE_WAYS        12
#define T6000_CACHE_STATUS_MASK (T6000_CACHE_STATUS_DATA_COUNT | T6000_CACHE_STATUS_TAG_COUNT)
#define T6000_CACHE_STATUS_VAL                                                                     \
    (FIELD_PREP(T6000_CACHE_STATUS_DATA_COUNT, T6000_CACHE_WAYS) |                                 \
     FIELD_PREP(T6000_CACHE_STATUS_TAG_COUNT, T6000_CACHE_WAYS))

#define T6031_CACHE_WAYS        12
#define T6031_CACHE_STATUS_MASK (T6000_CACHE_STATUS_DATA_COUNT | T6000_CACHE_STATUS_TAG_COUNT)
#define T6031_CACHE_STATUS_VAL                                                                     \
    (FIELD_PREP(T6000_CACHE_STATUS_DATA_COUNT, T6031_CACHE_WAYS) |                                 \
     FIELD_PREP(T6000_CACHE_STATUS_TAG_COUNT, T6031_CACHE_WAYS))

#define T8122_CACHE_WAYS 16
#define T8122_CACHE_STATUS_VAL                                                                     \
    (FIELD_PREP(T6000_CACHE_STATUS_DATA_COUNT, T8122_CACHE_WAYS) |                                 \
     FIELD_PREP(T6000_CACHE_STATUS_TAG_COUNT, T8122_CACHE_WAYS))

#define T8103_CACHE_WAYS        16
#define T8103_CACHE_STATUS_MASK (T8103_CACHE_STATUS_DATA_COUNT | T8103_CACHE_STATUS_TAG_COUNT)
#define T8103_CACHE_STATUS_VAL                                                                     \
    (FIELD_PREP(T8103_CACHE_STATUS_DATA_COUNT, T8103_CACHE_WAYS) |                                 \
     FIELD_PREP(T8103_CACHE_STATUS_TAG_COUNT, T8103_CACHE_WAYS))

#define T8112_CACHE_DISABLE 0x424

#define CACHE_ENABLE_TIMEOUT 10000

#define T8103_DCC_DRAMCFG0         0xdc4
#define T8103_DCC_DRAMCFG1         0xdbc
#define T8103_DCC_DRAMCFG0_DEFAULT 0x813057f
#define T8103_DCC_DRAMCFG1_DEFAULT 0x1800180
#define T8103_DCC_DRAMCFG0_FAST    0x133
#define T8103_DCC_DRAMCFG1_FAST    0x55555340

#define T6000_DCC_DRAMCFG         0x13cc
#define T6000_DCC_DRAMCFG_DEFAULT 0x55551555
#define T6000_DCC_DRAMCFG_FAST    0xffff0000

size_t mcc_carveout_count;
struct mcc_carveout mcc_carveouts[PLANE_TZ_MAX_REGS + 1];

struct mcc_regs {
    u64 plane_base;
    u64 plane_stride;
    int plane_count;

    u64 global_base;

    u64 dcs_base;
    u64 dcs_stride;
    int dcs_count;

    u32 cache_enable_val;
    int cache_ways;
    u32 cache_status_mask;
    u32 cache_status_val;
    u32 cache_disable;

    struct tz_regs *tz;
};

static int mcc_count;
static struct mcc_regs mcc_regs[MAX_MCC_INSTANCES];

static u32 plane_read32(int mcc, int plane, u64 offset)
{
    return read32(mcc_regs[mcc].plane_base + plane * mcc_regs[mcc].plane_stride + offset);
}

static void plane_write32(int mcc, int plane, u64 offset, u32 value)
{
    write32(mcc_regs[mcc].plane_base + plane * mcc_regs[mcc].plane_stride + offset, value);
}

static int plane_poll32(int mcc, int plane, u64 offset, u32 mask, u32 target, u32 timeout)
{
    return poll32(mcc_regs[mcc].plane_base + plane * mcc_regs[mcc].plane_stride + offset, mask,
                  target, timeout);
}

int mcc_enable_cache(void)
{
    int ret = 0;

    if (!mcc_initialized)
        return -1;

    /* The 6030 memory controller supports setting a waymask, but the desktop chips do not appear to
       use it */
    for (int mcc = 0; mcc < mcc_count; mcc++) {
        for (int plane = 0; plane < mcc_regs[mcc].plane_count; plane++) {
            plane_write32(mcc, plane, PLANE_CACHE_ENABLE, mcc_regs[mcc].cache_enable_val);
            if (plane_poll32(mcc, plane, PLANE_CACHE_STATUS, mcc_regs[mcc].cache_status_mask,
                             mcc_regs[mcc].cache_status_val, CACHE_ENABLE_TIMEOUT)) {
                printf("MCC: timeout while enabling cache for MCC %d plane %d: 0x%x\n", mcc, plane,
                       plane_read32(mcc, plane, PLANE_CACHE_STATUS));
                ret = -1;
            } else if (mcc_regs[mcc].cache_disable) {
                plane_write32(mcc, plane, mcc_regs[mcc].cache_disable, 0);
            }
        }
    }

    if (!ret)
        printf("MCC: System level cache enabled\n");

    return ret;
}

/*
 * iBoot's own list of the TrustZone carveouts: region-id-4 and region-id-2 of
 * /chosen/carveout-memory-map (upstream m1n1 names them as the TZ regions; aura
 * 416c096b src/mcc.c uses them as the fallback and the cross-check, facts only).
 * Returns how many usable entries were found (0..2), or -1 without the node.
 * An entry that overlaps the OS RAM [phys_base, phys_base + mem_size) is refused:
 * the TZ carveouts lie above it, and unmapping m1n1's own RAM would kill it.
 */
static const char *const mcc_adt_tz_names[] = {"region-id-4", "region-id-2"};

static int mcc_adt_tz_list(struct mcc_range out[2])
{
    int node = adt_path_offset(adt, "/chosen/carveout-memory-map");
    int n = 0;

    if (node < 0)
        return -1;
    for (size_t i = 0; i < ARRAY_SIZE(mcc_adt_tz_names); i++) {
        u32 len = 0;
        const void *v = adt_getprop(adt, node, mcc_adt_tz_names[i], &len);
        struct mcc_range r;

        if (mcc_check_adt_range(v, len, ram_base, mem_size_actual, get_page_size(), &r)) {
            printf("MCC: ADT %s missing or unusable (not 16 bytes, outside DRAM or unaligned)\n",
                   mcc_adt_tz_names[i]);
            continue;
        }
        if (mcc_check_overlap(r.base, r.size, cur_boot_args.phys_base, cur_boot_args.mem_size)) {
            printf("MCC: ADT %s 0x%lx..0x%lx overlaps OS RAM; not used\n", mcc_adt_tz_names[i],
                   r.base, r.base + r.size);
            continue;
        }
        out[n++] = r;
    }
    return n;
}

static void mcc_unmap_range(u64 start, u64 size)
{
    mmu_rm_mapping(start, size);
    mmu_rm_mapping(start | REGION_RWX_EL0, size);
    mmu_rm_mapping(start | REGION_RW_EL0, size);
    mmu_rm_mapping(start | REGION_RX_EL1, size);
    if (mcc_carveout_count < PLANE_TZ_MAX_REGS) {
        mcc_carveouts[mcc_carveout_count].base = start;
        mcc_carveouts[mcc_carveout_count].size = size;
        mcc_carveout_count++;
    }
}

static int mcc_unmap_adt_list(const struct mcc_range *r, int n, const char *why)
{
    if (n <= 0) {
        printf("MMU: %s and no usable ADT TZ carveout list: TZ carveouts stay mapped\n", why);
        return -1;
    }
    printf("MMU: %s: unmapping iBoot's TZ carveout list instead\n", why);
    for (int i = 0; i < n; i++) {
        printf("MMU: Unmapping ADT TZ carveout at 0x%lx..0x%lx\n", r[i].base, r[i].base + r[i].size);
        mcc_unmap_range(r[i].base, r[i].size);
    }
    return 0;
}

int mcc_unmap_carveouts(void)
{
    struct mcc_range adt_tz[2], tz[PLANE_TZ_MAX_REGS];
    u32 tz_index[PLANE_TZ_MAX_REGS];
    size_t tz_count = 0;
    bool in_ram = true;

    mcc_carveout_count = 0;
    memset(mcc_carveouts, 0, sizeof mcc_carveouts);

    int nadt = mcc_adt_tz_list(adt_tz);

    /*
     * Without the MCC driver the TZ registers are unknown, but iBoot's ADT list still says
     * where the TZ carveouts are. Before, this returned early and left them mapped as normal
     * memory for m1n1 and the guest (the T8122 SError cause found in EXP-20261109-048).
     */
    if (!mcc_initialized || !mcc_regs[0].tz || !mcc_regs[0].tz->count)
        return mcc_unmap_adt_list(adt_tz, nadt, "MCC TZ registers unknown");

    // All MCCs and planes should have identical configs
    // Note: For unhandled machines, the TZ regions can be found (on m1, m2, m3) by looking at
    // region-id-2 and region-id-4 on a booted macos, in the /chosen/carveout-memory-map DT node.
    // This can be used along with dumping the mcc reg space to find the correct start/end/enable
    // above.
    for (u32 i = 0; i < mcc_regs[0].tz->count && i < PLANE_TZ_MAX_REGS; i++) {
        uint64_t off = mcc_regs[0].tz->stride * i;
        u32 start = plane_read32(0, 0, mcc_regs[0].tz->start + off);
        u32 end = plane_read32(0, 0, mcc_regs[0].tz->end + off);
        bool enabled = plane_read32(0, 0, mcc_regs[0].tz->enable + off);

        if (!enabled)
            continue;
        int ret = mcc_check_tz_window(start, end, ram_base, mem_size_actual, &tz[tz_count]);
        if (ret == -1) {
            printf("MMU: TZ%d region has bad bounds 0x%x..0x%x (iBoot bug?)\n", i, start, end);
            continue;
        }
        if (ret) {
            printf("MMU: TZ%d region 0x%x..0x%x is outside DRAM\n", i, start, end);
            in_ram = false;
            continue;
        }
        tz_index[tz_count++] = i;
    }

    /*
     * A TZ register layout that is wrong for this MCC reads windows that miss iBoot's
     * carveouts or lie outside DRAM: then iBoot's list is what gets unmapped, instead of
     * leaving a carveout mapped or unmapping memory that is not one.
     */
    if (nadt > 0) {
        if (!in_ram || !mcc_check_windows_cover(tz, tz_count, adt_tz, nadt))
            return mcc_unmap_adt_list(adt_tz, nadt, "MCC TZ windows do not cover the ADT list");
        printf("MCC: TZ windows cover iBoot's ADT TZ carveouts (%d of %d listed)\n", nadt,
               (int)ARRAY_SIZE(mcc_adt_tz_names));
    } else {
        printf("MCC: no usable ADT TZ carveout list to check the TZ windows against\n");
    }

    for (size_t i = 0; i < tz_count; i++) {
        printf("MMU: Unmapping TZ%d region at 0x%lx..0x%lx\n", tz_index[i], tz[i].base,
               tz[i].base + tz[i].size);
        mcc_unmap_range(tz[i].base, tz[i].size);
    }

    return 0;
}

int mcc_init_t8103(int node, int *path, bool t8112)
{
    printf("MCC: Initializing T8103 MCC...\n");

    mcc_count = 1;
    mcc_regs[0].plane_stride = T8103_PLANE_STRIDE;
    mcc_regs[0].plane_count = T8103_PLANES;
    mcc_regs[0].dcs_stride = T8103_DCS_STRIDE;

    if (adt_get_reg(adt, path, "reg", 0, &mcc_regs[0].global_base, NULL)) {
        printf("MCC: Failed to get reg property 0!\n");
        return -1;
    }

    if (adt_get_reg(adt, path, "reg", 1, &mcc_regs[0].plane_base, NULL)) {
        printf("MCC: Failed to get reg property 1!\n");
        return -1;
    }

    if (adt_get_reg(adt, path, "reg", 2, &mcc_regs[0].dcs_base, NULL)) {
        printf("MCC: Failed to get reg property 2!\n");
        return -1;
    }

    u32 val;
    if (ADT_GETPROP(adt, node, "dcs_num_channels", &val) < 0) {
        printf("MCC: Failed to get dcs_num_channels property!\n");
        return -1;
    }

    mcc_regs[0].dcs_count = val;
    mcc_regs[0].cache_enable_val = T8103_CACHE_WAYS;
    mcc_regs[0].cache_ways = T8103_CACHE_WAYS;
    mcc_regs[0].cache_status_mask = T8103_CACHE_STATUS_MASK;
    mcc_regs[0].cache_status_val = T8103_CACHE_STATUS_VAL;
    mcc_regs[0].cache_disable = t8112 ? T8112_CACHE_DISABLE : 0;
    mcc_regs[0].tz = &t8103_tz_regs;

    printf("MCC: Initialized T8103 MCC (%d channels)\n", val);

    mcc_initialized = true;

    return 0;
}

int mcc_init_t6000(int node, int *path, bool t602x)
{
    u32 reg_len;
    u32 reg_offset = t602x ? 2 : 0;

    if (!adt_getprop(adt, node, "reg", &reg_len)) {
        printf("MCC: Failed to get reg property!\n");
        return -1;
    }

    mcc_count = reg_len / 16 - reg_offset;

    printf("MCC: Initializing T%x MCCs (%d instances)...\n", t602x ? 0x6020 : 0x6000, mcc_count);

    if (mcc_count > MAX_MCC_INSTANCES) {
        printf("MCC: Too many instances, increase MAX_MCC_INSTANCES!\n");
        mcc_count = MAX_MCC_INSTANCES;
    }

    for (int i = 0; i < mcc_count; i++) {
        u64 base;
        if (adt_get_reg(adt, path, "reg", i + reg_offset, &base, NULL)) {
            printf("MCC: Failed to get reg index %d!\n", i + reg_offset);
            return -1;
        }

        mcc_regs[i].plane_base = base + T6000_PLANE_OFFSET;
        mcc_regs[i].plane_stride = T6000_PLANE_STRIDE;
        mcc_regs[i].plane_count = T6000_PLANES;

        mcc_regs[i].global_base = base + T6000_GLOBAL_OFFSET;

        mcc_regs[i].dcs_base = base + T6000_DCS_OFFSET;
        mcc_regs[i].dcs_stride = T6000_DCS_STRIDE;
        mcc_regs[i].dcs_count = T6000_DCS_COUNT;

        mcc_regs[i].cache_enable_val = t602x ? 1 : T6000_CACHE_WAYS;
        mcc_regs[i].cache_ways = T6000_CACHE_WAYS;
        mcc_regs[i].cache_status_mask = T6000_CACHE_STATUS_MASK;
        mcc_regs[i].cache_status_val = T6000_CACHE_STATUS_VAL;
        mcc_regs[i].cache_disable = 0;

        mcc_regs[i].tz = t602x ? &t602x_tz_regs : &t8103_tz_regs;
    }

    printf("MCC: Initialized T%x MCCs (%d instances, %d planes, %d channels)\n",
           t602x ? 0x6020 : 0x6000, mcc_count, mcc_regs[0].plane_count, mcc_regs[0].dcs_count);

    mcc_initialized = true;

    return 0;
}

/*
 * T6031 and T8122 (M3) share the register layout; T8122 differs in the TZ
 * register offsets and has 16 cache ways (upstream m1n1 mcc_init_m3()).
 * Without this, mcc_init() failed on the M3 and mcc_unmap_carveouts() did
 * nothing: the TrustZone carveouts stayed mapped as normal memory for m1n1
 * and in the guest's stage 2, so speculative accesses into them raised
 * SErrors (L2C_ERR_ADR near the top of RAM).
 */
int mcc_init_t6031(int node, int *path, bool t8122)
{
    u32 reg_len;
    u32 reg_offset = 3;
    const char *name = t8122 ? "T8122" : "T6031";

    if (!adt_getprop(adt, node, "reg", &reg_len)) {
        printf("MCC: Failed to get reg property!\n");
        return -1;
    }

    mcc_count = reg_len / 16 - reg_offset;

    printf("MCC: Initializing %s MCCs (%d instances)...\n", name, mcc_count);

    if (mcc_count > MAX_MCC_INSTANCES) {
        printf("MCC: Too many instances, increase MAX_MCC_INSTANCES!\n");
        mcc_count = MAX_MCC_INSTANCES;
    }

    u32 plane_count = 0;
    u32 dcs_count = 0;
    u32 len = 0;
    const void *v;

    /*
     * ADT_GETPROP() returns the length or a negative error, so the old `!ADT_GETPROP()`
     * checks never fired: a missing count, or one stored in 8 bytes (the width differs
     * between boards, aura 95e31266), silently became 0 planes. Take 4 or 8 bytes. A bad
     * count only turns the cache control off (plane_count 0); the TZ registers are read
     * from plane 0 and still unmapped, as before.
     */
    v = adt_getprop(adt, node, "dcs-count-per-amcc", &len);
    if (mcc_check_count(v, len, 0, &dcs_count)) {
        printf("MCC: ADT dcs-count-per-amcc missing, not 4 or 8 bytes, or out of range\n");
        dcs_count = 0;
    }

    v = adt_getprop(adt, node, "plane-count-per-amcc", &len);
    if (mcc_check_count(v, len, 1, &plane_count)) {
        printf("MCC: ADT plane-count-per-amcc missing, not 4 or 8 bytes, or out of range: "
               "no cache control\n");
        plane_count = 0;
    }

    for (int i = 0; i < mcc_count; i++) {
        u64 base;
        if (adt_get_reg(adt, path, "reg", i + reg_offset, &base, NULL)) {
            printf("MCC: Failed to get reg index %d!\n", i + reg_offset);
            return -1;
        }

        mcc_regs[i].plane_base = base + T6031_PLANE_OFFSET;
        mcc_regs[i].plane_stride = T6031_PLANE_STRIDE;
        mcc_regs[i].plane_count = plane_count;

        mcc_regs[i].global_base = base + T6031_GLOBAL_OFFSET;

        mcc_regs[i].dcs_base = base + T6031_DCS_OFFSET;
        mcc_regs[i].dcs_stride = T6031_DCS_STRIDE;
        mcc_regs[i].dcs_count = dcs_count;

        mcc_regs[i].cache_enable_val = 1;
        mcc_regs[i].cache_ways = t8122 ? T8122_CACHE_WAYS : T6031_CACHE_WAYS;
        mcc_regs[i].cache_status_mask = T6031_CACHE_STATUS_MASK;
        mcc_regs[i].cache_status_val = t8122 ? T8122_CACHE_STATUS_VAL : T6031_CACHE_STATUS_VAL;
        mcc_regs[i].cache_disable = 0;

        mcc_regs[i].tz = t8122 ? &t8122_tz_regs : &t603x_tz_regs;
    }

    printf("MCC: Initialized %s MCCs (%d instances, %d planes, %d channels)\n", name, mcc_count,
           mcc_regs[0].plane_count, mcc_regs[0].dcs_count);

    mcc_initialized = true;

    return 0;
}

int mcc_init(void)
{
    int path[8];
    int node = adt_path_offset_trace(adt, "/arm-io/mcc", path);

    if (node < 0) {
        printf("MCC: MCC node not found!\n");
        return -1;
    }

    if (adt_is_compatible(adt, node, "mcc,t8103")) {
        return mcc_init_t8103(node, path, false);
    } else if (adt_is_compatible(adt, node, "mcc,t8112")) {
        return mcc_init_t8103(node, path, true);
    } else if (adt_is_compatible(adt, node, "mcc,t6000")) {
        return mcc_init_t6000(node, path, false);
    } else if (adt_is_compatible(adt, node, "mcc,t6020")) {
        return mcc_init_t6000(node, path, true);
    } else if (adt_is_compatible(adt, node, "mcc,t6031")) {
        return mcc_init_t6031(node, path, false);
    } else if (adt_is_compatible(adt, node, "mcc,t8122")) {
        return mcc_init_t6031(node, path, true);
    } else {
        printf("MCC: Unsupported version:%s\n", adt_get_property(adt, node, "compatible")->value);
        return -1;
    }
}

/*
 * Read-only T8122 memory diagnostics for the SError hunt, printed once at hv_init():
 *
 * 1. The AMCC read-only region registers that /chosen/lock-regs/amcc names (on J613
 *    macOS 25G83: lower 0x690, upper 0x694, enable 0x698, lock 0x69c, write-disable 0x6a0,
 *    two apertures of two planes; aura diag/j613-sleep-commit-state, facts only). XNU/SPTM
 *    arm this region over the kernel text; if iBoot left it enabled, a CPU write into it
 *    is refused by the memory controller (an asynchronous error).
 * 2. Every coprocessor log segment iBoot left running (segment-ranges flag 0xa, __OS_LOG)
 *    and where it lies: on J613 the DCP and DCPEXT logs start 0x120000 / 0x140000 above the
 *    base iBoot loaded stage 1 at (aura dda282e6), which is where m1n1 runs after the
 *    chainload; the coprocessors keep writing them.
 */
static const char *const mcc_lock_reg_names[] = {
    "lower-limit-reg-offset", "upper-limit-reg-offset", "enable-reg-offset",
    "lock-reg-offset",        "write-disable-reg-offset",
};

/*
 * mcc_report() runs on every T8122 boot with no switch, so its register reads are guarded
 * like hv_display.c's: a synchronous abort reads as "faulted" instead of rebooting m1n1.
 */
static bool mcc_guarded_plane_read32(int mcc, int plane, u64 offset, u32 *val)
{
    exc_count = 0;
    exc_guard = GUARD_MARK | GUARD_SILENT;
    u32 v = plane_read32(mcc, plane, offset);
    sysop("dsb sy");
    sysop("isb");
    exc_guard = GUARD_OFF;
    if (exc_count)
        return false;
    *val = v;
    return true;
}

static void mcc_report_lock_regs(void)
{
    int node = adt_path_offset(adt, "/chosen/lock-regs/amcc");
    u32 off[ARRAY_SIZE(mcc_lock_reg_names)];

    if (node < 0) {
        printf("MCC: no /chosen/lock-regs/amcc in the ADT\n");
        return;
    }
    for (size_t i = 0; i < ARRAY_SIZE(mcc_lock_reg_names); i++) {
        u32 len = 0;
        const void *v = adt_getprop(adt, node, mcc_lock_reg_names[i], &len);
        if (mcc_check_count(v, len, 0, &off[i]) || (off[i] & 3) || off[i] >= T6031_PLANE_STRIDE) {
            printf("MCC: lock-regs %s missing or unusable; RO region not read\n",
                   mcc_lock_reg_names[i]);
            return;
        }
    }
    if (!mcc_initialized) {
        printf("MCC: lock-regs present, but the MCC is not driven; RO region not read\n");
        return;
    }
    /* The apertures are the AMCC plane bases (aura: aperture[i] == mcc plane base i). */
    u32 alen = 0;
    const u8 *ap = adt_getprop(adt, node, "aperture-phys-addr", &alen);
    int planes = mcc_regs[0].plane_count ? mcc_regs[0].plane_count : 1;
    for (int mcc = 0; mcc < mcc_count && mcc < 4; mcc++) {
        u64 aperture = 0;
        if (!ap || alen < (u32)(mcc + 1) * sizeof(u64)) {
            printf("MCC: lock-regs has no aperture for AMCC%d; RO region not read\n", mcc);
            continue;
        }
        memcpy(&aperture, ap + mcc * sizeof(u64), sizeof(aperture));
        if (aperture != mcc_regs[mcc].plane_base) {
            printf("MCC: lock-regs aperture 0x%lx != AMCC%d plane base 0x%lx; RO region not read\n",
                   aperture, mcc, mcc_regs[mcc].plane_base);
            continue;
        }
        for (int plane = 0; plane < planes && plane < 4; plane++) {
            u32 r[ARRAY_SIZE(mcc_lock_reg_names)];
            for (size_t i = 0; i < ARRAY_SIZE(r); i++) {
                if (!mcc_guarded_plane_read32(mcc, plane, off[i], &r[i])) {
                    printf("MCC: AMCC%d plane %d %s read faulted; RO region not read further\n",
                           mcc, plane, mcc_lock_reg_names[i]);
                    return;
                }
            }
            printf("MCC: AMCC%d plane %d RO region lower 0x%x upper 0x%x enable 0x%x lock 0x%x "
                   "wdis 0x%x%s\n",
                   mcc, plane, r[0], r[1], r[2], r[3], r[4],
                   r[2] ? " (ENABLED: CPU writes inside are refused)" : "");
        }
    }
}

extern char _bss_start[], _bss_end[];

#define MCC_LOG_MAX 24

static void mcc_report_one_log(const char *dev, const char *nub, u64 phys, u64 size)
{
    const u64 base = (u64)_base;
    const u64 os_end = cur_boot_args.phys_base + cur_boot_args.mem_size;
    const u64 heap = (u64)heapblock_peek();
    const struct mcc_range areas[] = {
        {base, (u64)_rodata_end - base},
        {(u64)_rodata_end, (u64)_bss_start - (u64)_rodata_end},
        {(u64)_bss_start, (u64)_bss_end - (u64)_bss_start},
        {(u64)_bss_end, (u64)_end - (u64)_bss_end},
        {(u64)_end, heap > (u64)_end ? heap - (u64)_end : 0},
        {heap, os_end > heap ? os_end - heap : 0},
    };
    static const char *const names[] = {
        "m1n1 code/rodata", "m1n1 data", "m1n1 bss", "m1n1 stacks", "m1n1 heap",
        "OS RAM (guest)",
    };
    int hit = mcc_check_first_overlap(areas, ARRAY_SIZE(areas), phys, size);

    printf("MCC: live log %s%s%s 0x%lx+0x%lx: ", dev, nub ? "/" : "", nub ? nub : "", phys, size);
    if (hit < 0)
        printf("outside m1n1 and OS RAM\n");
    else if (hit <= 3)
        printf("OVERLAPS %s (m1n1 base + 0x%lx)\n", names[hit], phys - base);
    else
        printf("inside %s\n", names[hit]);
}

static int mcc_report_logs_of(int node, const char *dev, const char *nub, struct mcc_range *seen,
                              int nseen)
{
    u32 len = 0;
    const u8 *v = adt_getprop(adt, node, "segment-ranges", &len);

    for (u32 i = 0; v && i + sizeof(struct adt_segment_ranges) <= len;
         i += sizeof(struct adt_segment_ranges)) {
        struct adt_segment_ranges r;
        memcpy(&r, v + i, sizeof(r));
        if (r.unk != 0xa || !r.size)
            continue;
        bool dup = false;
        for (int k = 0; k < nseen && !dup; k++)
            dup = seen[k].base == r.phys && seen[k].size == r.size;
        if (dup || nseen >= MCC_LOG_MAX)
            continue;
        seen[nseen++] = (struct mcc_range){r.phys, r.size};
        mcc_report_one_log(dev, nub, r.phys, r.size);
    }
    return nseen;
}

static void mcc_report_live_logs(void)
{
    struct mcc_range seen[MCC_LOG_MAX];
    int nseen = 0;
    int map = adt_path_offset(adt, "/chosen/memory-map");
    int arm_io = adt_path_offset(adt, "/arm-io");
    u64 rtb[2];

    printf("MCC: m1n1 image 0x%lx..0x%lx (bss +0x%lx..+0x%lx), heap top 0x%lx, OS RAM end 0x%lx\n",
           (u64)_base, (u64)_end, (u64)_bss_start - (u64)_base, (u64)_bss_end - (u64)_base,
           (u64)heapblock_peek(), cur_boot_args.phys_base + cur_boot_args.mem_size);
    if (map >= 0 && ADT_GETPROP_ARRAY(adt, map, "RTBuddySeg", rtb) == sizeof(rtb))
        printf("MCC: RTBuddySeg 0x%lx+0x%lx\n", rtb[0], rtb[1]);
    if (arm_io < 0)
        return;

    int dev = arm_io;
    ADT_FOREACH_CHILD(adt, dev)
    {
        const char *dev_name = adt_get_name(adt, dev);
        nseen = mcc_report_logs_of(dev, dev_name, NULL, seen, nseen);
        int nub = dev;
        ADT_FOREACH_CHILD(adt, nub)
        {
            nseen = mcc_report_logs_of(nub, dev_name, adt_get_name(adt, nub), seen, nseen);
        }
    }
    printf("MCC: %d live coprocessor log segment(s) (flag 0xa) in the ADT\n", nseen);
}

void mcc_report(void)
{
    mcc_report_lock_regs();
    mcc_report_live_logs();
}

/* Name of the /chosen/carveout-memory-map or /chosen/memory-map entry that holds @pa. */
static bool mcc_name_in_map(const char *path, u64 pa)
{
    int node = adt_path_offset(adt, path);
    bool found = false;

    if (node < 0)
        return false;
    int count = adt_get_property_count(adt, node);
    int offset = adt_first_property_offset(adt, node);
    for (int i = 0; i < count; i++) {
        const struct adt_property *prop = adt_get_property_by_offset(adt, offset);
        u64 r[2];

        if (!prop)
            break;
        if (prop->size == sizeof(r)) {
            memcpy(r, prop->value, sizeof(r));
            if (mcc_check_overlap(r[0], r[1], pa, 1)) {
                printf("  0x%lx is inside %s %s (0x%lx+0x%lx)\n", pa, path, prop->name, r[0], r[1]);
                found = true;
            }
        }
        offset += sizeof(*prop) + ALIGN_UP(prop->size, 4);
    }
    return found;
}

void mcc_name_address(u64 pa)
{
    bool a = mcc_name_in_map("/chosen/carveout-memory-map", pa);
    bool b = mcc_name_in_map("/chosen/memory-map", pa);

    if (!a && !b)
        printf("  0x%lx is in no ADT carveout-memory-map / memory-map entry\n", pa);
}
