/* SPDX-License-Identifier: MIT */

/*
 * `j613 gpu probe`: a read-only identity report of the J613 GPU (T8122, AGX G15G).
 *
 * Ported in spirit from aurora-silicon/aura 416c096b src/kboot_gpu_t8122.c (MIT): the same
 * ADT nodes (sgx, gfx-asc, iop-gfx-nub, mapper-gfx-asc, pmgr) and the same idea of
 * "identity only, never a driver handoff", logged here instead of exported to an FDT. The
 * image-info header read follows aura's firmware_gfx_image_info()/firmware_gfx_rtkit_version()
 * (facts only: DRAM and carveout checks, guarded loads); the parsing is in gpu_facts.c.
 * The power state uses this tree's pmgr_adt_power_is_on() (read-only PS register reads),
 * the same check aura's pmgr_adt_power_is_off() makes before its own (writing) GPU probe.
 * aura's powered identity probe (kboot_gpu_t8122_power.c) powers the GPU on to read the
 * ID registers; that is deliberately NOT done here.
 */

#include "hv_gpu.h"
#include "adt.h"
#include "display_facts.h"
#include "exception.h"
#include "firmware.h"
#include "gpu_facts.h"
#include "heapblock.h"
#include "mcc.h"
#include "memory.h"
#include "pmgr.h"
#include "string.h"
#include "utils.h"
#include "xnuboot.h"

#define SGX_PATH     "/arm-io/sgx"
#define ASC_PATH     "/arm-io/gfx-asc"
#define NUB_PATH     "/arm-io/gfx-asc/iop-gfx-nub"
#define MAPPER_PATH  "/arm-io/mapper-gfx-asc"
#define GPU_SEGS_MAX 4
#define CARVE_MAX    32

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

/* The translated reg windows of a node, and its "interrupts" list */
static void report_node(const char *tag, const char *path)
{
    int trace[8];
    int node = adt_path_offset_trace(adt, path, trace);
    u32 len = 0;

    printf("gpu: %s %s compatible %s\n", tag, path, adt_str(node, "compatible"));
    for (int i = 0; i < 4; i++) {
        u64 base, size;
        if (adt_get_reg(adt, trace, "reg", i, &base, &size) < 0)
            break;
        printf("gpu: %s reg[%d] 0x%lx+0x%lx\n", tag, i, base, size);
    }
    const u32 *irq = adt_getprop(adt, node, "interrupts", &len);
    if (irq && len >= 4 && !(len & 3)) {
        char line[160];
        size_t o = 0;
        u32 n = len / 4;
        for (u32 i = 0; i < n && i < 16 && o + 12 < sizeof(line); i++)
            o += snprintf(line + o, sizeof(line) - o, " %u", irq[i]);
        printf("gpu: %s interrupts (%u):%s\n", tag, n, line);
    }
    const u32 *gates = adt_getprop(adt, node, "clock-gates", &len);
    if (gates && len >= 4 && !(len & 3))
        printf("gpu: %s clock-gates %u entries, first 0x%x\n", tag, len / 4, gates[0]);
}

static void report_place(const char *what, u64 base, u64 size, const struct display_ram_layout *l,
                         bool have_layout, bool *in_guest)
{
    enum display_region r =
        have_layout ? display_region_classify(l, base, size) : DISPLAY_REGION_BAD;
    if (r == DISPLAY_REGION_GUEST || r == DISPLAY_REGION_SPANS)
        *in_guest = true;
    printf("gpu: %s 0x%lx+0x%lx (%s)\n", what, base, size,
           have_layout ? display_region_name(r) : "layout unknown");
}

static u64 report_sgx(const struct display_ram_layout *l, bool have_layout)
{
    static const char *const scalars[] = {
        "gpu-core-count",   "gpu-num-cores", "gpu-num-clusters",    "gpu-num-mgpus",
        "gpu-num-frags",    "gpu-count",     "gpu-num-perf-states", "gpu-perf-base-pstate",
        "perf-state-count", "chip-revision", "perf-state-table-count",
    };
    /* ADT name -> the name the Aurora Linux T8122 node uses (aura kboot_gpu26.c) */
    static const char *const uat[][2] = {
        {"gpu-region", "ttbs"},
        {"gfx-shared-region", "pagetables"},
        {"gfx-handoff", "handoff"},
        {"gfx-shared-l2-region", "pagetables-l2"},
    };
    int sgx = adt_path_offset(adt, SGX_PATH);
    u64 flags = 0;
    bool in_guest = false;
    u32 len = 0;

    if (sgx < 0) {
        printf("gpu: no %s in the ADT\n", SGX_PATH);
        return 0;
    }
    flags |= HV_GPU_F_SGX;
    report_node("sgx", SGX_PATH);
    for (size_t i = 0; i < ARRAY_SIZE(scalars); i++) {
        u32 v;
        if (adt_u32(sgx, scalars[i], &v))
            printf("gpu: sgx %s %u\n", scalars[i], v);
    }
    const u32 *mask = adt_getprop(adt, sgx, "gpu-core-mask", &len);
    if (mask && len >= 4 && len <= 16 && !(len & 3))
        printf("gpu: sgx gpu-core-mask 0x%x (%u words)\n", mask[0], len / 4);
    if (adt_getprop(adt, sgx, "perf-states", &len))
        printf("gpu: sgx perf-states %u bytes\n", len);

    for (size_t i = 0; i < ARRAY_SIZE(uat); i++) {
        char nb[40], ns[40], what[64];
        u64 base, size;
        snprintf(nb, sizeof(nb), "%s-base", uat[i][0]);
        snprintf(ns, sizeof(ns), "%s-size", uat[i][0]);
        if (!adt_u64(sgx, nb, &base) || !adt_u64(sgx, ns, &size)) {
            printf("gpu: uat %s: no %s in the ADT\n", uat[i][1], uat[i][0]);
            continue;
        }
        snprintf(what, sizeof(what), "uat %s (%s)", uat[i][1], uat[i][0]);
        report_place(what, base, size, l, have_layout, &in_guest);
    }
    if (in_guest)
        flags |= HV_GPU_F_UAT_IN_GUEST;
    return flags;
}

/* Guarded 32-bit reads of plain DRAM (the caller checked the range) */
static bool guarded_read_words(u64 addr, u32 *out, u32 words)
{
    exc_count = 0;
    exc_guard = GUARD_MARK | GUARD_SILENT;
    for (u32 i = 0; i < words; i++)
        out[i] = read32(addr + 4 * i);
    sysop("dsb sy");
    sysop("isb");
    exc_guard = GUARD_OFF;
    return !exc_count;
}

static u32 carveout_pairs(u64 *pairs)
{
    u32 n = 0;
    for (size_t i = 0; i < mcc_carveout_count && n < CARVE_MAX; i++) {
        if (!mcc_carveouts[i].base)
            break;
        pairs[2 * n] = mcc_carveouts[i].base;
        pairs[2 * n + 1] = mcc_carveouts[i].size;
        n++;
    }
    return n;
}

/* The image-info header and RTKit version of the firmware iBoot left in __TEXT */
static u64 report_image(const struct adt_segment_ranges *text, enum gpu_fw_layout layout)
{
    u64 pairs[2 * CARVE_MAX];
    u32 npairs = carveout_pairs(pairs);
    u64 dram_end = ram_base + mem_size_actual;
    bool v27 = layout == GPU_LAYOUT_TEXT_DATA_SHRO;
    u32 off = v27 ? GPU_FW_HDR_OFFSET_27 : GPU_FW_HDR_OFFSET;
    u32 hdr[GPU_FW_HDR_WORDS];
    struct gpu_fw_image_info info;
    u64 flags = 0;

    if (!text->phys || (text->phys & 3) || text->size < off + GPU_FW_HDR_SIZE) {
        printf("gpu: firmware __TEXT 0x%lx+0x%x too small for the image header\n", text->phys,
               text->size);
        return 0;
    }
    u64 addr = text->phys + off;
    if (!npairs) {
        /* MCC has not listed the TrustZone carveouts: a read could land in one and SError */
        printf("gpu: no carveout list from MCC: firmware header not read\n");
        return HV_GPU_F_NOT_READABLE;
    }
    if (!gpu_range_readable(addr, GPU_FW_HDR_SIZE, ram_base, dram_end, pairs, npairs)) {
        printf("gpu: firmware header 0x%lx not plain DRAM (or in a carveout, %u known): not read\n",
               addr, npairs);
        return HV_GPU_F_NOT_READABLE;
    }
    if (!guarded_read_words(addr, hdr, GPU_FW_HDR_WORDS)) {
        printf("gpu: firmware header read at 0x%lx FAULTED\n", addr);
        return HV_GPU_F_READ_FAULT;
    }
    if (!gpu_fw_parse_image_info(hdr, text->size, v27, &info)) {
        printf("gpu: no image-info header at __TEXT+0x%x (%08x %08x %08x)\n", off, hdr[0], hdr[1],
               hdr[2]);
        return 0;
    }
    flags |= HV_GPU_F_HEADER;

    char uuid[37];
    gpu_uuid_format(info.uuid, uuid);
    const struct gpu_fw_image *img = gpu_fw_image_lookup(&info);
    printf("gpu: firmware image %s patchbay 0x%x+0x%x text 0x%x: %s%s%s\n", uuid,
           info.patchbay_offset, info.patchbay_size, info.text_size,
           img ? img->name : "not in this tree's table", img ? ", OS " : "", img ? img->os : "");
    if (img)
        flags |= HV_GPU_F_IMAGE_KNOWN;

    if (info.rtkit_version_offset > info.text_size ||
        GPU_FW_VERSION_MAX > info.text_size - info.rtkit_version_offset)
        return flags;
    u64 vaddr = text->phys + info.rtkit_version_offset;
    if (!gpu_range_readable(vaddr, GPU_FW_VERSION_MAX, ram_base, dram_end, pairs, npairs))
        return flags | HV_GPU_F_NOT_READABLE;
    u32 words[GPU_FW_VERSION_MAX / 4];
    if (!guarded_read_words(vaddr, words, GPU_FW_VERSION_MAX / 4)) {
        printf("gpu: RTKit version read at 0x%lx FAULTED\n", vaddr);
        return flags | HV_GPU_F_READ_FAULT;
    }
    u8 bytes[GPU_FW_VERSION_MAX];
    char version[GPU_FW_VERSION_MAX];
    memcpy(bytes, words, sizeof(bytes));
    if (gpu_fw_parse_rtkit_version(bytes, version)) {
        printf("gpu: firmware %s\n", version);
        flags |= HV_GPU_F_RTKIT;
    } else {
        printf("gpu: no RTKit version string at __TEXT+0x%x\n", info.rtkit_version_offset);
    }
    return flags;
}

static u64 report_asc(const struct display_ram_layout *l, bool have_layout)
{
    int asc = adt_path_offset(adt, ASC_PATH);
    int nub = adt_path_offset(adt, NUB_PATH);
    u64 flags = 0;
    u32 seg_len = 0, names_len = 0, preloaded = 0;
    bool in_guest = false;

    if (asc < 0) {
        printf("gpu: no %s in the ADT\n", ASC_PATH);
        return 0;
    }
    flags |= HV_GPU_F_ASC;
    report_node("gfx-asc", ASC_PATH);
    if (adt_path_offset(adt, MAPPER_PATH) >= 0)
        printf("gpu: mapper-gfx-asc compatible %s\n",
               adt_str(adt_path_offset(adt, MAPPER_PATH), "compatible"));
    if (nub >= 0) {
        if (adt_u32(nub, "pre-loaded", &preloaded) && preloaded)
            flags |= HV_GPU_F_PRELOADED;
        printf("gpu: iop-gfx-nub pre-loaded %u, uuid %s\n", preloaded, adt_str(nub, "uuid"));
    } else {
        printf("gpu: no iop-gfx-nub\n");
    }

    /* aura reads the segments from gfx-asc; the nub's copy is reported by `j613 display` */
    const struct adt_segment_ranges *seg = adt_getprop(adt, asc, "segment-ranges", &seg_len);
    const char *names = adt_getprop(adt, asc, "segment-names", &names_len);
    if (!seg || !seg_len || seg_len % sizeof(*seg)) {
        printf("gpu: gfx-asc has no usable segment-ranges (%u bytes)\n", seg_len);
        return flags;
    }
    u32 count = seg_len / sizeof(*seg);
    enum gpu_fw_layout layout = gpu_fw_layout(names, names_len, count);
    printf("gpu: gfx-asc %u segments, layout %s\n", count, gpu_fw_layout_name(layout));
    if (layout == GPU_LAYOUT_TEXT_DATA)
        flags |= HV_GPU_F_LAYOUT_14;
    else if (layout == GPU_LAYOUT_TEXT_DATA_SHRO)
        flags |= HV_GPU_F_LAYOUT_27;

    struct adt_segment_ranges segs[GPU_SEGS_MAX];
    for (u32 i = 0; i < count && i < GPU_SEGS_MAX; i++) {
        char name[24], what[64];
        memcpy(&segs[i], &seg[i], sizeof(segs[i]));
        if (!display_seg_name(names, names_len, i, name, sizeof(name)))
            memcpy(name, "?", 2);
        snprintf(what, sizeof(what), "fw %s iova 0x%lx flags 0x%x", name, segs[i].iova,
                 segs[i].unk);
        report_place(what, segs[i].phys, segs[i].size, l, have_layout, &in_guest);
    }
    if (in_guest)
        flags |= HV_GPU_F_FW_IN_GUEST;

    if (layout != GPU_LAYOUT_UNKNOWN)
        flags |= report_image(&segs[0], layout);
    else
        printf("gpu: unknown segment layout: image header not read\n");
    return flags;
}

static u64 report_power(void)
{
    static const char *const paths[] = {SGX_PATH, ASC_PATH};
    u64 flags = 0;

    for (size_t i = 0; i < ARRAY_SIZE(paths); i++) {
        u32 off_state = 0;
        int on = pmgr_adt_power_is_on(paths[i], &off_state);
        if (on > 0)
            printf("gpu: power %s on\n", paths[i]);
        else if (!on)
            printf("gpu: power %s off (PS 0x%x)\n", paths[i], off_state);
        else
            printf("gpu: power %s unknown (no PMGR devices or PMGR not ready)\n", paths[i]);
        if (i == 0)
            flags |= on > 0 ? HV_GPU_F_POWER_ON : !on ? HV_GPU_F_POWER_OFF : 0;
    }
    return flags;
}

static u64 op_report(u64 guest_base, u64 guest_end)
{
    struct display_ram_layout l = {0};
    int chosen = adt_path_offset(adt, "/chosen");
    u64 dram_size;
    bool have_layout = adt_u64(chosen, "dram-base", &l.dram_base) &&
                       adt_u64(chosen, "dram-size", &dram_size);
    u64 flags = HV_GPU_F_DONE;

    if (have_layout) {
        l.dram_end = l.dram_base + dram_size;
        l.m1n1_base = cur_boot_args.phys_base;
        l.guest_base = guest_base ? guest_base : ALIGN_UP((u64)heapblock_peek(), SZ_16K);
        l.guest_end = guest_end ? guest_end : cur_boot_args.phys_base + cur_boot_args.mem_size;
    }
    printf("gpu: probe (read-only), OS firmware %s (%s)\n", os_firmware.string, os_firmware.iboot);
    flags |= report_sgx(&l, have_layout);
    flags |= report_asc(&l, have_layout);
    flags |= report_power();
    printf("gpu: probe flags 0x%lx\n", flags);
    return flags;
}

u64 hv_gpu_call(u64 op, u64 arg1, u64 arg2)
{
    switch (op) {
        case HV_GPU_OP_REPORT:
            return op_report(arg1, arg2);
        default:
            return 0;
    }
}
