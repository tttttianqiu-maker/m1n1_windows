/* SPDX-License-Identifier: MIT */

/*
 * `j613 display`: what iBoot left on the J613's internal display path, for the physical
 * display work, and the notch-safe mirror placement. Facts and their sources are in
 * display_facts.h; nothing here starts, stops, locks or maps anything.
 */

#include "hv_display.h"
#include "adt.h"
#include "display_facts.h"
#include "exception.h"
#include "firmware.h"
#include "heapblock.h"
#include "pmgr.h"
#include "string.h"
#include "utils.h"
#include "xnuboot.h"

#define DCP_PATH  "/arm-io/dcp"
#define DCP_NUB   "/arm-io/dcp/iop-dcp-nub"
#define DART_DCP  "/arm-io/dart-dcp"
#define DART_DISP "/arm-io/dart-disp0"
#define SEGS_MAX  16

static u32 mirror_placement;

u32 hv_display_mirror_placement(void)
{
    return mirror_placement;
}

static bool adt_u32(int node, const char *name, u32 *val)
{
    u32 len = 0;
    const void *p = node < 0 ? NULL : adt_getprop(adt, node, name, &len);
    if (!p || len != sizeof(*val))
        return false;
    memcpy(val, p, sizeof(*val));
    return true;
}

static bool adt_u64(int node, const char *name, u64 *val)
{
    u32 len = 0;
    const void *p = node < 0 ? NULL : adt_getprop(adt, node, name, &len);
    if (!p || len != sizeof(*val))
        return false;
    memcpy(val, p, sizeof(*val));
    return true;
}

/* A printable ADT string (NUL-terminated within len), or "?" */
static const char *adt_str(int node, const char *name)
{
    u32 len = 0;
    const char *p = node < 0 ? NULL : adt_getprop(adt, node, name, &len);
    if (!p || !len || len > 256 || p[len - 1])
        return "?";
    for (u32 i = 0; i + 1 < len; i++)
        if (p[i] < 0x20 || p[i] > 0x7e)
            return "?";
    return p;
}

static bool ram_layout(u64 guest_base, u64 guest_end, struct display_ram_layout *l)
{
    int chosen = adt_path_offset(adt, "/chosen");
    u64 size;

    if (!adt_u64(chosen, "dram-base", &l->dram_base) || !adt_u64(chosen, "dram-size", &size)) {
        printf("display: no /chosen dram-base/dram-size\n");
        return false;
    }
    l->dram_end = l->dram_base + size;
    l->m1n1_base = cur_boot_args.phys_base;
    /* The proxy passes HV.load_raw()'s guest RAM; otherwise m1n1's heap top to the RAM top */
    l->guest_base = guest_base ? guest_base : ALIGN_UP((u64)heapblock_peek(), SZ_16K);
    l->guest_end = guest_end ? guest_end : cur_boot_args.phys_base + cur_boot_args.mem_size;
    return true;
}

static u64 report_dcp(const struct display_ram_layout *l, bool have_layout)
{
    u64 flags = 0;
    int nub = adt_path_offset(adt, DCP_NUB);
    u32 len = 0, preloaded = 0, running = 0;

    if (nub < 0) {
        printf("display: no %s in the ADT\n", DCP_NUB);
        return 0;
    }

    const char *uuid = adt_getprop(adt, nub, "uuid", &len);
    const struct display_dcp_image *img = display_dcp_image_lookup(uuid, len);
    adt_u32(nub, "pre-loaded", &preloaded);
    adt_u32(nub, "running", &running);
    if (preloaded == 1 && running == 1)
        flags |= HV_DISPLAY_F_DCP_RUNNING_ADT;
    printf("display: DCP image %s, pre-loaded %u running %u: %s\n", adt_str(nub, "uuid"), preloaded,
           running,
           !img              ? "UNKNOWN image (no facts in this tree)"
           : img->iboot_epic ? "the 14.x image, m1n1's DCP iBoot interface speaks it"
                             : "a 26.x/27.x image, m1n1's DCP iBoot interface does NOT");
    if (img) {
        flags |= HV_DISPLAY_F_IMAGE_KNOWN;
        if (img->iboot_epic)
            flags |= HV_DISPLAY_F_IMAGE_EPIC;
        printf("display: that image is loaded by OS firmware %s\n", img->os);
    }

    u32 seg_len = 0, names_len = 0;
    const void *seg_raw = adt_getprop(adt, nub, "segment-ranges", &seg_len);
    const char *names = adt_getprop(adt, nub, "segment-names", &names_len);
    u32 count = seg_len / sizeof(struct display_seg);
    if (!seg_raw || !count || seg_len % sizeof(struct display_seg) || count > SEGS_MAX) {
        printf("display: DCP segment-ranges absent or malformed (%u bytes)\n", seg_len);
        return flags;
    }

    struct display_seg segs[SEGS_MAX];
    memcpy(segs, seg_raw, count * sizeof(segs[0]));
    int oslog = display_find_oslog(segs, count, names, names_len);

    for (u32 i = 0; i < count; i++) {
        char name[24];
        u64 size = ALIGN_UP((u64)segs[i].size, DISPLAY_PAGE);
        enum display_region r =
            have_layout ? display_region_classify(l, segs[i].phys, size) : DISPLAY_REGION_BAD;

        if (!display_seg_name(names, names_len, i, name, sizeof(name)))
            strcpy(name, "?");
        printf("display: DCP seg %u %s phys 0x%lx iova 0x%lx remap 0x%lx size 0x%x "
               "flags 0x%x: %s\n",
               i, name, segs[i].phys, segs[i].iova, segs[i].remap, segs[i].size, segs[i].flags,
               display_region_name(r));
        if ((int)i == oslog) {
            if (r == DISPLAY_REGION_GUEST)
                flags |= HV_DISPLAY_F_OSLOG_GUEST;
            else if (r == DISPLAY_REGION_M1N1)
                flags |= HV_DISPLAY_F_OSLOG_M1N1;
        } else if (r == DISPLAY_REGION_GUEST || r == DISPLAY_REGION_SPANS) {
            flags |= HV_DISPLAY_F_SEG_GUEST;
        }
    }

    if (oslog < 0) {
        printf("display: DCP __OS_LOG %s\n", oslog == -1 ? "not found" : "ambiguous");
    } else if (flags & HV_DISPLAY_F_OSLOG_GUEST) {
        printf("display: WARNING: the running DCP writes its __OS_LOG (0x%lx+0x%x) inside "
               "the RAM Windows may allocate; it needs a reserved entry in the guest memory "
               "map\n",
               segs[oslog].phys, segs[oslog].size);
    } else if (flags & HV_DISPLAY_F_OSLOG_M1N1) {
        printf("display: WARNING: the running DCP writes its __OS_LOG (0x%lx+0x%x) inside "
               "m1n1's own image/heap\n",
               segs[oslog].phys, segs[oslog].size);
    } else if (segs[oslog].remap != segs[oslog].phys) {
        printf("display: DCP __OS_LOG remap differs from its physical address\n");
    } else {
        printf("display: DCP __OS_LOG is outside m1n1 and the guest's RAM: OK\n");
    }
    if (flags & HV_DISPLAY_F_SEG_GUEST)
        printf("display: WARNING: a DCP firmware segment lies in guest RAM\n");
    return flags;
}

static u64 report_panel(const struct display_ram_layout *l, bool have_layout)
{
    u64 flags = 0;
    const struct boot_video *v = &cur_boot_args.video;
    u64 size = ALIGN_UP((u64)v->stride * v->height, SZ_16K);
    int product = adt_path_offset(adt, "/product");
    u32 notch = 0;

    adt_u32(product, "partially-occluded-display", &notch);
    if (notch)
        flags |= HV_DISPLAY_F_NOTCH;

    enum display_region r =
        have_layout ? display_region_classify(l, v->base, size) : DISPLAY_REGION_BAD;
    if (r == DISPLAY_REGION_GUEST || r == DISPLAY_REGION_SPANS)
        flags |= HV_DISPLAY_F_BOOTFB_GUEST;
    printf("display: boot framebuffer 0x%lx %lux%lu stride %lu depth %lu: %s\n", v->base, v->width,
           v->height, v->stride, v->depth & 0xff, display_region_name(r));

    u32 safe = display_notch_safe_height((u32)v->width, (u32)v->height);
    printf("display: notch %s; notch-safe guest %lux%u, %lu rows under the notch\n",
           notch ? "yes" : "no", v->width, safe, v->height - safe);

    /* user-accessible-max-nits: 16.16 nits (/backlight-override wins), aura facts */
    const char *paths[] = {"/backlight-override", "/backlight"};
    for (int i = 0; i < 2; i++) {
        u32 nits;
        if (adt_u32(adt_path_offset(adt, paths[i]), "user-accessible-max-nits", &nits)) {
            printf("display: %s user-accessible-max-nits %u\n", paths[i], nits >> 16);
            break;
        }
    }
    return flags;
}

/* GPU metadata, from the property allowlist of aura 416c096b src/kboot_gpu_t8122.c (MIT) */
static void report_gpu(void)
{
    static const char *const scalars[] = {
        "gpu-core-count",   "gpu-num-cores", "gpu-num-clusters",    "gpu-num-mgpus",
        "gpu-num-frags",    "gpu-count",     "gpu-num-perf-states", "gpu-perf-base-pstate",
        "perf-state-count", "chip-revision",
    };
    static const char *const regions[] = {"gfx-handoff", "gfx-shared-region",
                                          "gfx-shared-l2-region", "gpu-region"};
    int sgx = adt_path_offset(adt, "/arm-io/sgx");

    if (sgx < 0) {
        printf("gpu: no /arm-io/sgx in the ADT\n");
        return;
    }
    printf("gpu: sgx compatible %s\n", adt_str(sgx, "compatible"));
    for (size_t i = 0; i < ARRAY_SIZE(scalars); i++) {
        u32 v;
        if (adt_u32(sgx, scalars[i], &v))
            printf("gpu: sgx %s %u\n", scalars[i], v);
    }
    for (size_t i = 0; i < ARRAY_SIZE(regions); i++) {
        char nb[40], ns[40];
        u64 base, size;
        snprintf(nb, sizeof(nb), "%s-base", regions[i]);
        snprintf(ns, sizeof(ns), "%s-size", regions[i]);
        if (adt_u64(sgx, nb, &base) && adt_u64(sgx, ns, &size))
            printf("gpu: sgx %s 0x%lx+0x%lx\n", regions[i], base, size);
    }

    int nub = adt_path_offset(adt, "/arm-io/gfx-asc/iop-gfx-nub");
    u32 preloaded = 0, names_len = 0, seg_len = 0;
    if (nub < 0) {
        printf("gpu: no iop-gfx-nub\n");
        return;
    }
    adt_u32(nub, "pre-loaded", &preloaded);
    const char *names = adt_getprop(adt, nub, "segment-names", &names_len);
    adt_getprop(adt, nub, "segment-ranges", &seg_len);
    printf("gpu: gfx-asc firmware pre-loaded %u, %u segments (%s)\n", preloaded,
           seg_len / (u32)sizeof(struct display_seg),
           names && names_len && names_len < 200 && !names[names_len - 1] ? names : "?");
}

static u64 op_report(u64 guest_base, u64 guest_end)
{
    struct display_ram_layout l;
    bool have_layout = ram_layout(guest_base, guest_end, &l);
    u64 flags = HV_DISPLAY_F_DONE;

    printf("display: OS firmware %s (%s), system firmware %s (%s)\n", os_firmware.string,
           os_firmware.iboot, system_firmware.string, system_firmware.iboot);
    if (have_layout)
        printf("display: DRAM 0x%lx..0x%lx, m1n1 from 0x%lx, guest RAM 0x%lx..0x%lx\n", l.dram_base,
               l.dram_end, l.m1n1_base, l.guest_base, l.guest_end);
    flags |= report_dcp(&l, have_layout);
    flags |= report_panel(&l, have_layout);
    report_gpu();
    printf("display: report flags 0x%lx\n", flags);
    return flags;
}

/* ---- op 2: guarded register and page-table reads ---- */

static bool guarded_read32(u64 addr, u32 *val)
{
    exc_count = 0;
    exc_guard = GUARD_MARK | GUARD_SILENT;
    u32 v = read32(addr);
    sysop("dsb sy");
    sysop("isb");
    exc_guard = GUARD_OFF;
    if (exc_count)
        return false;
    *val = v;
    return true;
}

static bool guarded_read64(void *ctx, u64 pa, u64 *val)
{
    UNUSED(ctx);
    if (pa & 7)
        return false;
    exc_count = 0;
    exc_guard = GUARD_MARK | GUARD_SILENT;
    u64 v = read64(pa);
    sysop("dsb sy");
    sysop("isb");
    exc_guard = GUARD_OFF;
    if (exc_count)
        return false;
    *val = v;
    return true;
}

static bool adt_base(const char *path, u64 *base)
{
    int trace[8];
    int node = adt_path_offset_trace(adt, path, trace);
    return node >= 0 && adt_get_reg(adt, trace, "reg", 0, base, NULL) >= 0;
}

/* Logs one DART's lock and each ADT mapper child's stream; returns the first child's TTBR */
static bool dart_report(const char *path, u64 base, bool *locked, u32 *first_ttbr)
{
    u32 prot;
    int node = adt_path_offset(adt, path);
    bool first = true;

    if (!guarded_read32(base + DISPLAY_T8110_PROTECT, &prot)) {
        printf("display: %s PROTECT read faulted\n", path);
        return false;
    }
    *locked = prot & DISPLAY_T8110_PROTECT_TTBR_TCR;
    printf("display: %s 0x%lx PROTECT 0x%x (%s)\n", path, base, prot,
           *locked ? "locked" : "unlocked");

    if (node < 0)
        return false;
    ADT_FOREACH_CHILD(adt, node)
    {
        u32 sid, tcr, ttbr;
        int child = node;
        if (!adt_u32(child, "reg", &sid) || sid >= DISPLAY_T8110_STREAMS)
            continue;
        if (!guarded_read32(base + DISPLAY_T8110_TCR(sid), &tcr) ||
            !guarded_read32(base + DISPLAY_T8110_TTBR(sid), &ttbr)) {
            printf("display: %s stream registers faulted\n", path);
            return false;
        }
        printf("display: %s %s SID %u TCR 0x%x TTBR 0x%x\n", path, adt_get_name(adt, child), sid,
               tcr, ttbr);
        if (first && first_ttbr)
            *first_ttbr = ttbr;
        first = false;
    }
    return true;
}

static u64 op_regs(void)
{
    u64 flags = 0, dcp, dart_dcp, dart_disp;
    u32 off = 0, ctl, status, ttbr = 0;
    bool dcp_locked = false, disp_locked = false;

    if (!adt_base(DCP_PATH, &dcp) || !adt_base(DART_DCP, &dart_dcp) ||
        !adt_base(DART_DISP, &dart_disp) ||
        !adt_is_compatible(adt, adt_path_offset(adt, DART_DCP), "dart,t8110") ||
        !adt_is_compatible(adt, adt_path_offset(adt, DART_DISP), "dart,t8110")) {
        printf("display: probe: ADT dcp/dart-dcp/dart-disp0 not as expected, not touching them\n");
        return 0;
    }
    int on = pmgr_adt_power_is_on(DCP_PATH, &off);
    if (on != 1) {
        printf("display: probe: display power domain %s (0x%x), not touching the DCP\n",
               on < 0 ? "unresolved" : "OFF", off);
        return 0;
    }
    flags |= HV_DISPLAY_F_POWER_ON;

    if (!guarded_read32(dcp + DISPLAY_ASC_CPU_CONTROL, &ctl) ||
        !guarded_read32(dcp + DISPLAY_ASC_CPU_STATUS, &status)) {
        printf("display: probe: DCP CPU registers faulted, stopping\n");
        return flags | HV_DISPLAY_F_FAULT;
    }
    if (ctl & DISPLAY_ASC_CPU_CONTROL_RUN)
        flags |= HV_DISPLAY_F_DCP_RUNNING;
    printf("display: probe: DCP 0x%lx CPU_CONTROL 0x%x (%s) STATUS 0x%x\n", dcp, ctl,
           (ctl & DISPLAY_ASC_CPU_CONTROL_RUN) ? "running" : "NOT running", status);

    if (!dart_report(DART_DCP, dart_dcp, &dcp_locked, &ttbr) ||
        !dart_report(DART_DISP, dart_disp, &disp_locked, NULL))
        return flags | HV_DISPLAY_F_FAULT;
    if (dcp_locked)
        flags |= HV_DISPLAY_F_DART_DCP_LOCKED;
    if (disp_locked)
        flags |= HV_DISPLAY_F_DART_DISP_LOCKED;

    /*
     * Each firmware segment through the live dart-dcp tables, the check m1n1's
     * dcp_create_firmware_mappings() makes before it maps a segment and resets the DCP.
     */
    int nub = adt_path_offset(adt, DCP_NUB);
    u32 seg_len = 0;
    const void *seg_raw = nub < 0 ? NULL : adt_getprop(adt, nub, "segment-ranges", &seg_len);
    u32 count = seg_len / sizeof(struct display_seg);
    u64 mask = 0;
    adt_u64(nub, "asc-dram-mask", &mask);
    if (!seg_raw || !count || count > SEGS_MAX)
        return flags;

    struct display_seg segs[SEGS_MAX];
    memcpy(segs, seg_raw, count * sizeof(segs[0]));
    for (u32 i = 0; i < count; i++) {
        u64 pa = 0, dva = segs[i].remap & ~mask;
        enum display_dart_walk w =
            display_dart_t8110_translate(ttbr, dva, guarded_read64, NULL, &pa);
        if (w == DISPLAY_DART_FAULT) {
            printf("display: probe: dart-dcp table read faulted at seg %u, stopping\n", i);
            return flags | HV_DISPLAY_F_FAULT;
        }
        if (w != DISPLAY_DART_MAPPED) {
            flags |= HV_DISPLAY_F_SEG_UNMAPPED;
            printf("display: probe: seg %u DVA 0x%lx NOT mapped in dart-dcp (%d): m1n1's "
                   "display_start_dcp() would map it and reset the running DCP\n",
                   i, dva, w);
        } else {
            printf("display: probe: seg %u DVA 0x%lx -> 0x%lx (%s)\n", i, dva, pa,
                   pa == segs[i].phys ? "its phys" : "OTHER memory");
        }
    }
    printf("display: probe flags 0x%lx\n", flags);
    return flags;
}

u64 hv_display_call(u64 op, u64 arg1, u64 arg2)
{
    switch (op) {
        case HV_DISPLAY_OP_REPORT:
            return op_report(arg1, arg2);
        case HV_DISPLAY_OP_REGS:
            return op_regs();
        case HV_DISPLAY_OP_PLACEMENT:
            if (arg1 > 1)
                return 0;
            mirror_placement = (u32)arg1;
            printf("display: mirror placement %s\n",
                   arg1 ? "bottom (notch-safe)" : "top (default)");
            return 1;
        default:
            return 0;
    }
}
