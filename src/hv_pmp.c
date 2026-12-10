/* SPDX-License-Identifier: MIT */
/*
 * T8122 (J613) PMP start for the assisted hypervisor: `j613 pmp`, P_HV_PMP_MODE (0xc27),
 * off by default. Facts and sources: pmp_t8122.h; write-up: docs/J613-GLASS-R3-pmp.md.
 *
 * Order (Linux pmp-report.c apple_pmp_start_work + pmp.rs probe, reimplemented):
 *   A. read-only: ADT nodes and values, image UUID (ADT == SRAM == a known image), PTD
 *      apertures, DISP/ANS records, boot arguments, PMGR power states up, PMP CPU halted,
 *      PTD idle. Any doubt: refuse, nothing written. Mode 1 (probe) stops here.
 *   B. reversible writes: display power state floors (DCP CPU first: without it the PMP
 *      stops the running DCP CPU), DISP + ANS requests, boot arguments; each read back,
 *      all undone on a refusal. The PMP CPU is still halted.
 *   C. one-way: RTKit boot (CPU_RUN), endpoint 0x20, READY, DISP acknowledged. From here
 *      only a reboot stops the PMP; a failure is logged, never "undone".
 *   D. mode 3: the CPU memory floor on PACC0, confirmed on DVFS-STATE or released.
 */

#include "hv_pmp.h"
#include "adt.h"
#include "asc.h"
#include "dart.h"
#include "exception.h"
#include "iova.h"
#include "malloc.h"
#include "memory.h"
#include "pmgr.h"
#include "pmp_t8122.h"
#include "rtkit.h"
#include "string.h"
#include "utils.h"

#define PMP_PATH      "/arm-io/pmp"
#define PMP_NUB_PATH  "/arm-io/pmp/iop-pmp-nub"
#define PMP_DART_PATH "/arm-io/dart-pmp"
#define PMP_DART_SID  0

/* Linux pmp-report.c PMP_START_*_TIMEOUT_MS / QUIET (its 20 s bind wait is rtkit_boot here) */
#define PMP_SEED_US  (2 * USEC_PER_SEC)
#define PMP_QUIET_US (1 * USEC_PER_SEC)
#define PMP_READY_US (3 * USEC_PER_SEC)
#define PMP_ACK_US   (1 * USEC_PER_SEC)
#define PMP_FLOOR_US (1 * USEC_PER_SEC)
/* Linux waits up to 20 s for the started PMP to bind; rtkit_boot()'s default is 10 s, and
 * a PMP that is merely slow would then be reported FAILED (one-way: only a reboot helps). */
#define PMP_BOOT_US (20 * USEC_PER_SEC)

#define PMP_IOREG_MAX 1024 /* registrations m1n1 keeps (Linux: up to 0xffff) */
#define PMP_BENCH_SZ  (16 * 1024 * 1024)

#define pmp_log(fmt, ...) printf("pmp: " fmt, ##__VA_ARGS__)

enum pmp_state {
    PMP_IDLE,     /* not asked, or not yet run */
    PMP_REFUSED,  /* refused before the start: the PMP stays halted */
    PMP_STARTING, /* CPU_RUN done: one-way */
    PMP_RUNNING,  /* READY and DISP acknowledged */
    PMP_FAILED,   /* started but not ready / crashed: runs (or is dead) until reboot */
};

static u32 pmp_mode;
static enum pmp_state pmp_state;

static struct {
    int nub;
    u64 sram, sram_size, ptd, asc;
    uintptr_t ps[PMP_PS_COUNT];
    u32 ps_val[PMP_PS_COUNT];
    struct pmp_ptd_layout lay;
    struct pmp_seeds seeds;
    u32 ba_off, ba_size;
    u8 ba[PMP_BOOTARGS_MAX];
    struct pmp_bootarg patch[9];
    u32 npatch;
    struct pmp_floor_layout floor;
    u64 floor_word;
    /* Phase B undo */
    u32 ps_orig[PMP_PS_COUNT];
    bool ps_written[PMP_PS_COUNT];
    u64 req_orig;
    bool req_written;
} c;

static asc_dev_t *pmp_asc;
static dart_dev_t *pmp_dart;
static iova_domain_t *pmp_iovad;
static rtkit_dev_t *pmp_rtk;

/* Firmware allocations (MALLOC), its value buffer (SET_BUF) and registrations */
static struct {
    struct rtkit_buffer b;
    u64 size; /* as asked */
} pmp_allocs[PMP_ALLOC_COUNT_MAX];
static struct pmp_budget pmp_budget;
static u64 pmp_value_buf;
static bool pmp_value_buf_set;
static u32 pmp_ioreg[PMP_IOREG_MAX];
static u32 pmp_ioreg_count;
static u32 pmp_msgs;
static bool pmp_crashed;

int hv_pmp_set_mode(u32 mode)
{
    static const char *const names[] = {"off", "probe", "start", "start + CPU memory floor"};

    if (mode > PMP_MODE_MAX) {
        pmp_log("mode %u unknown, staying off\n", mode);
        return 0;
    }
    if (pmp_state != PMP_IDLE) {
        pmp_log("mode %u ignored: the start already ran this boot\n", mode);
        return 0;
    }
    pmp_mode = mode;
    pmp_log("mode %u (%s)\n", mode, names[mode]);
    return 1;
}

/* Guarded MMIO reads: a fault reads as failed instead of rebooting (aura guard_begin) */
static int guard_begin(void)
{
    int before = exc_count;
    exc_guard = GUARD_MARK | GUARD_SILENT;
    return before;
}

static bool guard_end(int before)
{
    sysop("dsb sy");
    sysop("isb");
    exc_guard = GUARD_OFF;
    return exc_count == before;
}

static bool refuse(const char *why)
{
    pmp_log("REFUSED: %s; nothing written, the PMP stays halted\n", why);
    pmp_state = PMP_REFUSED;
    return false;
}

static bool adt_u32(int node, const char *name, u32 *v)
{
    u32 len = 0;
    const void *p = adt_getprop(adt, node, name, &len);
    if (!p || len != 4)
        return false;
    memcpy(v, p, 4);
    return true;
}

static bool adt_u64(int node, const char *name, u64 *v)
{
    u32 len = 0;
    const void *p = adt_getprop(adt, node, name, &len);
    if (!p || len != 8)
        return false;
    memcpy(v, p, 8);
    return true;
}

/* An optional u32: absent is fine, present must be exactly a u32 (aura dt_copy_pmp_u32s strict) */
static bool adt_opt_u32(int node, const char *name, u32 *v, bool *present)
{
    *present = adt_getprop(adt, node, name, NULL) != NULL;
    return !*present || adt_u32(node, name, v);
}

/* Single-thread memcpy rate: only comparable with itself (before/after the floor) */
static void pmp_bench(const char *when)
{
    u8 *a = memalign(SZ_16K, PMP_BENCH_SZ), *b = memalign(SZ_16K, PMP_BENCH_SZ);

    if (!a || !b) {
        pmp_log("bench %s: no memory, skipped\n", when);
        goto out;
    }
    memset(a, 0x5a, PMP_BENCH_SZ);
    memset(b, 0, PMP_BENCH_SZ);
    memcpy(b, a, PMP_BENCH_SZ); /* warm up */
    u64 best = ~0ULL;
    for (int i = 0; i < 4; i++) {
        u64 t0 = get_ticks();
        memcpy(b, a, PMP_BENCH_SZ);
        u64 us = ticks_to_usecs(get_ticks() - t0);
        if (us && us < best)
            best = us;
    }
    if (best == ~0ULL)
        pmp_log("bench %s: timer did not move\n", when);
    else
        pmp_log("bench %s: memcpy 16 MiB best %lu us = %lu MB/s (one core; relative only)\n",
                when, best, (u64)PMP_BENCH_SZ / best);
out:
    free(a);
    free(b);
}

/* ---- Phase A: read-only checks ---- */

static bool check_adt(void)
{
    int pmp_path[8], dart_node, chosen, pmgr;
    u64 base = 0, size = 0, rbase = 0, rsize = 0, upd = 0, upd_size = 0;
    u32 idx, len = 0;
    char txt[37];
    u8 uuid[16];

    int pmp = adt_path_offset_trace(adt, PMP_PATH, pmp_path);
    c.nub = adt_path_offset(adt, PMP_NUB_PATH);
    if (pmp < 0 || c.nub < 0)
        return refuse("ADT " PMP_PATH " or its iop-pmp-nub missing");
    if (adt_first_child_offset(adt, pmp) != c.nub)
        return refuse("iop-pmp-nub is not the first child of " PMP_PATH);

    if (adt_get_reg(adt, pmp_path, "reg", 0, &base, &size) < 0 || base != PMP_T8122_ASC_BASE)
        return refuse(PMP_PATH " reg[0] is not the T8122 PMP ASC (0x2d0c00000)");
    c.asc = base;
    if (adt_get_reg(adt, pmp_path, "reg", 2, &c.sram, &c.sram_size) < 0 ||
        c.sram != PMP_T8122_SRAM_BASE || c.sram_size < 0x1000 || c.sram_size > 0x100000)
        return refuse(PMP_PATH " reg[2] is not the T8122 PMP SRAM (0x2d0500000)");
    if (!adt_u64(c.nub, "region-base", &rbase) || !adt_u64(c.nub, "region-size", &rsize) ||
        rbase != c.sram || rsize != c.sram_size)
        return refuse("iop-pmp-nub region-base/size is not " PMP_PATH " reg[2]");
    if (!adt_u32(pmp, "ptd-update-reg-index", &idx) && !adt_u32(c.nub, "ptd-update-reg-index", &idx))
        return refuse("no 4-byte ptd-update-reg-index");
    if (idx > 7 || adt_get_reg(adt, pmp_path, "reg", idx, &upd, &upd_size) < 0 ||
        upd != PMP_T8122_PTD_BASE + PMP_PTD_UPDATE_BASE)
        return refuse("ptd-update reg is not the T8122 PTD aperture (0x2d03c0000 + 0x10000)");
    c.ptd = PMP_T8122_PTD_BASE;
    pmp_log("ADT: ASC 0x%lx, SRAM 0x%lx+0x%lx, PTD 0x%lx (update reg[%u] 0x%lx+0x%lx)\n", c.asc,
            c.sram, c.sram_size, c.ptd, idx, upd, upd_size);

    const char *s = adt_getprop(adt, c.nub, "uuid", &len);
    if (!s || pmp_uuid_parse(s, len, uuid))
        return refuse("iop-pmp-nub uuid missing or malformed");
    pmp_uuid_text(uuid, txt);
    const char *image = pmp_uuid_known(uuid);
    if (!image) {
        pmp_log("image %s is none this code was written for\n", txt);
        return refuse("unknown PMP image UUID");
    }
    pmp_log("ADT image %s = %s\n", txt, image);

    const u8 *rng = adt_getprop(adt, c.nub, "ptd-range", &len);
    const char *why = pmp_check_ranges(rng, rng ? len : 0, &c.lay);
    if (why)
        return refuse(why);
    u32 rlen = len;

    const u8 *dev = adt_getprop(adt, c.nub, "soc-device", &len);
    u32 dlen = dev ? len : 0;
    if (dev && len && !(len % PMP_DEV_SIZE))
        for (u32 i = 0; i < len / PMP_DEV_SIZE; i++) {
            const u8 *r = dev + i * PMP_DEV_SIZE;
            pmp_log("soc-device[%u] id %u flags 0x%x %.8s\n", i, pmp_le32(r),
                    pmp_le32(r + PMP_DEV_FLAGS), (const char *)r + PMP_DEV_NAME);
        }
    why = pmp_check_seeds(dev, dev ? len : 0, &c.seeds);
    if (why)
        return refuse(why);
    pmp_log("seeds: DISP record %d (acked), ANS record %d -> request 0x%lx, startup ack 0x%lx\n",
            c.seeds.disp_record, c.seeds.ans_record, c.seeds.seed, c.seeds.startup_ack);

    if (pmp_mode == PMP_MODE_FLOOR) {
        /* J613 Aurora DT apple,cpu-memory-floor = <0x21 2 0x25 4> */
        static const u32 cells[] = {0x21, 2, 0x25, 4};
        why = pmp_floor_tables(dev, dlen, rng, rlen, &c.floor);
        if (why || !pmp_floor_word(cells, 4, &c.floor_word))
            return refuse(why ? why : "floor word");
        pmp_log("floor: SOC-DEV-DVFS base 0x%x, DVFS-STATE base 0x%x, PACC0 update +0x%lx, "
                "word 0x%lx\n",
                c.floor.cpu_first, c.floor.state_first, pmp_floor_req_update(&c.floor),
                c.floor_word);
    }

    /* Boot-argument values (aura kboot.c dt_fill_pmp_from_node, Linux pmp.rs build_patches) */
    chosen = adt_path_offset(adt, "/chosen");
    pmgr = adt_path_offset(adt, "/arm-io/pmgr");
    u32 bdid, dvid, v;
    bool present;
    if (chosen < 0 || pmgr < 0 || !adt_u32(chosen, "board-id", &bdid) ||
        !adt_u32(chosen, "dram-vendor-id", &dvid))
        return refuse("/chosen board-id or dram-vendor-id missing (not u32)");
    c.npatch = 0;
    c.patch[c.npatch++] = (struct pmp_bootarg){PMP_KEY_BDID, bdid};
    c.patch[c.npatch++] = (struct pmp_bootarg){PMP_KEY_DVID, dvid};
    static const struct {
        u32 key;
        bool nub;
        const char *name;
    } opt[] = {
        {PMP_KEY_DCAP, true, "dram-capacity"},   {PMP_KEY_DCHD, true, "dram-channel-disable"},
        {PMP_KEY_PMC_, false, "pmc"},            {PMP_KEY_PMCX, true, "pmc-msg-disabled"},
        {PMP_KEY_CVAR, true, "soc-chip-variant"},
    };
    for (u32 i = 0; i < sizeof(opt) / sizeof(opt[0]); i++) {
        if (!adt_opt_u32(opt[i].nub ? c.nub : pmgr, opt[i].name, &v, &present)) {
            pmp_log("%s is present but not a u32\n", opt[i].name);
            return refuse("a boot-argument source is not a u32");
        }
        if (present)
            c.patch[c.npatch++] = (struct pmp_bootarg){opt[i].key, v};
    }
    if (!adt_opt_u32(pmgr, "pmc-pmgr", &v, &present))
        return refuse("pmgr pmc-pmgr is present but not a u32");
    if (present) {
        c.patch[c.npatch++] = (struct pmp_bootarg){PMP_KEY_PMCV, v & 1};
        c.patch[c.npatch++] = (struct pmp_bootarg){PMP_KEY_PMCB, (v >> 3) & 1};
    }
    for (u32 i = 0; i < c.npatch; i++)
        pmp_log("boot argument %.4s = 0x%x\n", (const char *)&(u32){__builtin_bswap32(c.patch[i].key)},
                c.patch[i].value);

    dart_node = adt_path_offset(adt, PMP_DART_PATH);
    if (dart_node < 0 || !adt_is_compatible(adt, dart_node, "dart,t8110"))
        return refuse(PMP_DART_PATH " missing or not a t8110 DART");

    /* What the PMP node gates, for the record (names are what the ADT says) */
    const u32 *gates = adt_getprop(adt, pmp, "clock-gates", &len);
    for (u32 i = 0; gates && i < len / 4 && i < 8; i++) {
        uintptr_t a = 0;
        const char *n = pmgr_gate_info(gates[i], &a);
        pmp_log("clock-gates[%u] 0x%x %.16s 0x%lx\n", i, gates[i], n ? n : "?", (u64)a);
    }
    for (int i = 0; i < PMP_PS_COUNT; i++) {
        c.ps[i] = pmgr_device_addr(0, pmp_ps_names[i]);
        if (c.ps[i] != PMP_T8122_PMGR_BASE + pmp_ps_offsets[i]) {
            pmp_log("pmgr %s at 0x%lx, expected 0x%lx\n", pmp_ps_names[i], (u64)c.ps[i],
                    (u64)(PMP_T8122_PMGR_BASE + pmp_ps_offsets[i]));
            return refuse("a power state is not where the T8122 tables put it");
        }
    }
    return true;
}

static bool check_hw(void)
{
    u32 w[4], cpu;
    u8 uuid[16], want[16];
    char txt[37];
    u32 len = 0;
    int g = guard_begin();

    for (int i = 0; i < PMP_PS_COUNT; i++)
        c.ps_val[i] = read32(c.ps[i]);
    if (!guard_end(g))
        return refuse("reading the PMGR power states faulted");
    for (int i = 0; i < PMP_PS_COUNT; i++) {
        pmp_log("ps %s = 0x%08x (actual %u, min %u)\n", pmp_ps_names[i], c.ps_val[i],
                (c.ps_val[i] >> PMP_PS_ACTUAL_SHIFT) & 0xf, (c.ps_val[i] >> PMP_PS_MIN_SHIFT) & 0xf);
        if (!pmp_ps_active(c.ps_val[i]))
            return refuse("a PMP or display power state is not active");
    }

    g = guard_begin();
    cpu = read32(c.asc + PMP_ASC_CPU_CONTROL);
    for (int i = 0; i < 4; i++)
        w[i] = read32(c.sram + PMP_SRAM_UUID + 4 * i);
    c.ba_off = read32(c.sram + PMP_SRAM_BOOTARGS_OFF);
    c.ba_size = read32(c.sram + PMP_SRAM_BOOTARGS_SIZE);
    if (!guard_end(g))
        return refuse("reading the PMP ASC or SRAM header faulted");
    pmp_log("ASC CPU_CONTROL 0x%x (%s)\n", cpu, cpu & PMP_ASC_CPU_RUN ? "running" : "halted");
    if (cpu & PMP_ASC_CPU_RUN)
        return refuse("the PMP CPU already runs");

    pmp_uuid_from_words(w, uuid);
    pmp_uuid_text(uuid, txt);
    const char *s = adt_getprop(adt, c.nub, "uuid", &len);
    pmp_uuid_parse(s, len, want);
    pmp_log("SRAM image %s\n", txt);
    if (memcmp(uuid, want, 16))
        return refuse("the SRAM image is not the one the ADT names");

    if (!pmp_bootargs_region_ok(c.ba_off, c.ba_size, c.sram_size)) {
        pmp_log("boot arguments at +0x%x, 0x%x bytes\n", c.ba_off, c.ba_size);
        return refuse("boot-argument block out of bounds");
    }
    g = guard_begin();
    for (u32 i = 0; i < c.ba_size; i++)
        c.ba[i] = read8(c.sram + c.ba_off + i);
    if (!guard_end(g))
        return refuse("reading the boot arguments faulted");
    const char *why = pmp_bootargs_check(c.ba, c.ba_size);
    if (why)
        return refuse(why);
    u64 old = 0;
    pmp_bootargs_get(c.ba, c.ba_size, PMP_KEY_BDID, &old);
    pmp_log("boot arguments at +0x%x, 0x%x bytes, BDID now 0x%lx\n", c.ba_off, c.ba_size, old);
    u8 trial[PMP_BOOTARGS_MAX];
    memcpy(trial, c.ba, c.ba_size);
    if (pmp_bootargs_patch(trial, c.ba_size, c.patch, c.npatch))
        return refuse("the boot arguments cannot take the patch");

    g = guard_begin();
    u64 status = read64(c.ptd + c.lay.status);
    u64 req = read64(c.ptd + c.lay.req_read);
    u64 ack = read64(c.ptd + c.lay.ack);
    u64 st[4] = {0, 0, 0, 0};
    if (pmp_mode == PMP_MODE_FLOOR)
        for (int i = 0; i < 4; i++)
            st[i] = read64(c.ptd + pmp_floor_state_read(&c.floor, i));
    if (!guard_end(g))
        return refuse("reading the PTD faulted");
    pmp_log("PTD status 0x%lx request 0x%lx ack 0x%lx\n", status, req, ack);
    if (pmp_mode == PMP_MODE_FLOOR)
        pmp_log("DVFS-STATE 0x%lx 0x%lx 0x%lx 0x%lx\n", st[0], st[1], st[2], st[3]);
    if (status || (req & ~c.seeds.seed))
        return refuse("the PTD is not idle (status or foreign requests set)");
    return true;
}

/* ---- Phase B: reversible writes, all read back ---- */

static void undo(void)
{
    if (c.req_written) {
        write64(c.ptd + c.lay.req_write, c.req_orig);
        c.req_written = false;
    }
    for (int i = PMP_PS_COUNT - 1; i >= 0; i--)
        if (c.ps_written[i]) {
            write32(c.ps[i], c.ps_orig[i] & ~PMP_PS_FLAGS);
            c.ps_written[i] = false;
        }
    pmp_log("undone: requests and power state floors back as they were\n");
}

static bool refuse_undo(const char *why)
{
    undo();
    pmp_log("REFUSED before the start: %s; the PMP stays halted\n", why);
    pmp_state = PMP_REFUSED;
    return false;
}

static bool set_floors(void)
{
    /* DCP CPU first (Linux: "without this floor the PMP stops the running DCP CPU") */
    static const int order[] = {PMP_PS_DISP_CPU, PMP_PS_DISP_SYS, PMP_PS_DISP_FE};

    for (u32 k = 0; k < 3; k++) {
        int i = order[k];
        u32 v = read32(c.ps[i]);
        if (pmp_ps_min_active(v)) {
            pmp_log("ps %s min already active\n", pmp_ps_names[i]);
            continue;
        }
        c.ps_orig[i] = v;
        c.ps_written[i] = true;
        write32(c.ps[i], pmp_ps_with_min_active(v));
        v = read32(c.ps[i]);
        pmp_log("ps %s min -> active: 0x%08x\n", pmp_ps_names[i], v);
        if (!pmp_ps_min_active(v) || !pmp_ps_active(v))
            return refuse_undo("a display power state floor did not read back");
    }
    return true;
}

static bool seed_requests(void)
{
    c.req_orig = read64(c.ptd + c.lay.req_read);
    c.req_written = true;
    write64(c.ptd + c.lay.req_write, c.req_orig | c.seeds.seed);
    u64 t = timeout_calculate(PMP_SEED_US), req, status;
    do {
        req = read64(c.ptd + c.lay.req_read);
        status = read64(c.ptd + c.lay.status);
        if (req == c.seeds.seed)
            break;
        udelay(1000);
    } while (!timeout_expired(t));
    pmp_log("seeded: PTD request 0x%lx status 0x%lx\n", req, status);
    if (req != c.seeds.seed || status)
        return refuse_undo("the PTD did not take exactly the DISP + ANS requests");
    return true;
}

static bool patch_bootargs(void)
{
    u8 want[PMP_BOOTARGS_MAX];

    memcpy(want, c.ba, c.ba_size);
    if (pmp_bootargs_patch(want, c.ba_size, c.patch, c.npatch))
        return refuse_undo("boot-argument patch");
    for (u32 i = 0; i < c.ba_size; i++)
        if (want[i] != c.ba[i])
            write8(c.sram + c.ba_off + i, want[i]);
    bool same = true;
    for (u32 i = 0; i < c.ba_size; i++)
        same = same && read8(c.sram + c.ba_off + i) == want[i];
    if (!same) {
        for (u32 i = 0; i < c.ba_size; i++)
            write8(c.sram + c.ba_off + i, c.ba[i]);
        return refuse_undo("the patched boot arguments did not read back");
    }
    for (u32 i = 0; i < c.npatch; i++) {
        u64 v;
        if (!pmp_bootargs_get(want, c.ba_size, c.patch[i].key, &v))
            pmp_log("boot argument %.4s written 0x%lx\n",
                    (const char *)&(u32){__builtin_bswap32(c.patch[i].key)}, v);
    }
    return true;
}

static bool init_rtkit(void)
{
    pmp_asc = asc_init(PMP_PATH);
    if (!pmp_asc)
        return refuse_undo("asc_init");
    pmp_dart = dart_init_adt(PMP_DART_PATH, 0, PMP_DART_SID, false);
    if (!pmp_dart)
        goto fail;
    u64 vm_base = dart_vm_base(pmp_dart);
    u64 base = ALIGN_UP(vm_base + 0x10000000, SZ_32M);
    pmp_iovad = iovad_init(base, base + 0x10000000);
    if (!pmp_iovad)
        goto fail;
    pmp_log("DART vm_base 0x%lx, iova window 0x%lx..0x%lx\n", vm_base, base, base + 0x10000000);
    pmp_rtk = rtkit_init("pmp", pmp_asc, pmp_dart, pmp_iovad, NULL, false);
    if (!pmp_rtk)
        goto fail;
    return true;
fail:
    if (pmp_iovad)
        iovad_shutdown(pmp_iovad, pmp_dart);
    if (pmp_dart)
        dart_shutdown(pmp_dart);
    asc_free(pmp_asc);
    pmp_asc = NULL, pmp_dart = NULL, pmp_iovad = NULL;
    return refuse_undo("PMP DART / RTKit set-up");
}

/* ---- Endpoint 0x20 (Linux pmp.rs recv_message, T8122 configuration) ---- */

static int alloc_find(u64 dva)
{
    for (int i = PMP_ALLOC_COUNT_MAX - 1; i >= 0; i--)
        if (pmp_allocs[i].b.bfr && pmp_allocs[i].b.dva == dva)
            return i;
    return -1;
}

static bool pmp_reply_send(u32 opc, u64 payload)
{
    struct rtkit_message m = {PMP_EP, pmp_reply(opc, payload)};
    return rtkit_send(pmp_rtk, &m);
}

static bool handle_register(u64 dva)
{
    int i = alloc_find(dva);
    char name[PMP_REGISTER_NAME + 1];

    if (i < 0 || pmp_ioreg_count >= PMP_IOREG_MAX)
        return false;
    u8 *hdr = pmp_allocs[i].b.bfr;
    u32 hlen = pmp_allocs[i].size;
    dc_civac_range(hdr, ALIGN_UP(hlen, 64));
    if (hlen < PMP_REGISTER_MIN)
        return false;
    u32 size = pmp_le32(hdr + PMP_REGISTER_SIZE);
    u32 id = hlen >= PMP_REGISTER_ID + 4 ? pmp_le32(hdr + PMP_REGISTER_ID) : ~0u;
    bool named = pmp_register_name(hdr, hlen, name);
    if (!size) {
        u32 len = 0;
        const void *val = NULL;
        int vi = pmp_value_buf_set ? alloc_find(pmp_value_buf) : -1;
        if (vi < 0) {
            pmp_log("REGISTER_IOREG: no value buffer\n");
            return false;
        }
        if (named && !pmp_tunable_excluded(name))
            val = adt_getprop(adt, c.nub, name, &len);
        if (val && len <= pmp_allocs[vi].size) {
            memcpy(pmp_allocs[vi].b.bfr, val, len);
            dc_civac_range(pmp_allocs[vi].b.bfr, ALIGN_UP(len ? len : 1, 64));
            size = len;
        } else if (val) {
            pmp_log("tunable %s (%u bytes) does not fit the value buffer\n", name, len);
        }
        pmp_log("register %u '%s' id 0x%x: tunable %s, %u bytes\n", pmp_ioreg_count + 1,
                named ? name : "?", id, size ? "given" : "absent", size);
    } else {
        pmp_log("register %u '%s' id 0x%x: %u bytes\n", pmp_ioreg_count + 1, named ? name : "?",
                id, size);
    }
    pmp_ioreg[pmp_ioreg_count++] = size;
    /* register_ack_index: the 1-based count in bits 47:32 */
    return pmp_reply_send(PMP_OPC_REGISTER + 1, ((u64)pmp_ioreg_count << 32) | size);
}

static bool pmp_handle(u64 msg)
{
    u32 opc = pmp_msg_opc(msg);
    u64 arg = msg & PMP_MSG_IOVA_MASK;

    pmp_msgs++;
    switch (opc) {
        case PMP_OPC_GET_IOVA:
            return pmp_reply_send(opc + 1, 0); /* no apple,pio-ranges on T8122 */
        case PMP_OPC_MALLOC: {
            u64 size = msg & PMP_MALLOC_MAX;
            int i;
            for (i = 0; i < PMP_ALLOC_COUNT_MAX && pmp_allocs[i].b.bfr; i++)
                ;
            if (i == PMP_ALLOC_COUNT_MAX || !pmp_budget_claim(&pmp_budget, size)) {
                pmp_log("MALLOC 0x%lx refused (%u held, 0x%lx bytes)\n", size, pmp_budget.count,
                        pmp_budget.bytes);
                return false;
            }
            size_t sz = ALIGN_UP(size, SZ_16K);
            if (!rtkit_alloc_buffer(pmp_rtk, &pmp_allocs[i].b, sz)) {
                pmp_budget_release(&pmp_budget, size);
                pmp_allocs[i].b.bfr = NULL;
                return false;
            }
            memset(pmp_allocs[i].b.bfr, 0, sz);
            dc_civac_range(pmp_allocs[i].b.bfr, sz);
            pmp_allocs[i].size = size;
            return pmp_reply_send(opc + 1, pmp_allocs[i].b.dva);
        }
        case PMP_OPC_FREE: {
            int i = alloc_find(arg);
            if (i < 0)
                return false;
            rtkit_free_buffer(pmp_rtk, &pmp_allocs[i].b);
            pmp_allocs[i].b.bfr = NULL;
            pmp_budget_release(&pmp_budget, pmp_allocs[i].size);
            return pmp_reply_send(opc + 1, 0);
        }
        case PMP_OPC_SET_BUF: {
            int i = alloc_find(arg);
            if (pmp_value_buf_set || i < 0 || pmp_allocs[i].size < 8)
                return false;
            dc_civac_range(pmp_allocs[i].b.bfr, 64);
            pmp_value_buf = pmp_le64(pmp_allocs[i].b.bfr);
            pmp_value_buf_set = true;
            pmp_log("value buffer 0x%lx\n", pmp_value_buf);
            return pmp_reply_send(opc + 1, 0);
        }
        case PMP_OPC_REGISTER:
            return handle_register(arg);
        case PMP_OPC_SET_IOREG: {
            u32 index = msg & PMP_IOREG_INDEX_MAX;
            if (index >= pmp_ioreg_count)
                return false;
            return pmp_reply_send(opc + 1, pmp_ioreg[index]);
        }
        case PMP_OPC_UPDATE:
            return pmp_reply_send(PMP_OPC_CONFIRM, 0);
        default:
            return false;
    }
}

/* Answers what the firmware sent; false once RTKit reports a crash */
static bool pmp_service(void)
{
    struct rtkit_message m;
    int ret;

    while ((ret = rtkit_recv(pmp_rtk, &m)) == 1) {
        if (m.ep != PMP_EP) {
            pmp_log("message on endpoint 0x%x ignored: 0x%lx\n", m.ep, m.msg);
            continue;
        }
        if (!pmp_handle(m.msg))
            pmp_log("endpoint 0x20 message 0x%lx not handled (no reply)\n", m.msg);
    }
    if (ret < 0) {
        if (!pmp_crashed)
            pmp_log("FAILED: the PMP firmware crashed; reboot to recover (power states frozen)\n");
        pmp_crashed = true;
        pmp_state = PMP_FAILED;
        return false;
    }
    return true;
}

static bool service_for(u64 us, bool (*done)(void))
{
    u64 t = timeout_calculate(us);
    while (!timeout_expired(t)) {
        if (!pmp_service())
            return false;
        if (done && done())
            return true;
        udelay(1000);
    }
    return done ? done() : true;
}

static bool ptd_ready(void)
{
    return read64(c.ptd + c.lay.status) == PMP_STATUS_READY;
}

static bool disp_acked(void)
{
    return (read64(c.ptd + c.lay.ack) & c.seeds.startup_ack) == c.seeds.startup_ack;
}

static bool floor_confirmed(void)
{
    return pmp_floor_confirmed(read64(c.ptd + pmp_floor_state_read(&c.floor, 0)), c.floor_word);
}

static void set_cpu_floor(void)
{
    u64 initial = read64(c.ptd + pmp_floor_req_read(&c.floor));
    if (!pmp_floor_initial_ok(initial)) {
        pmp_log("floor REFUSED: PACC0 request 0x%lx held by another producer; nothing written\n",
                initial);
        return;
    }
    write64(c.ptd + pmp_floor_req_update(&c.floor), c.floor_word);
    bool ok = service_for(PMP_FLOOR_US, floor_confirmed);
    u64 st = read64(c.ptd + pmp_floor_state_read(&c.floor, 0));
    if (ok) {
        pmp_log("floor ON: PACC0 0x%lx, DVFS-STATE 0x%lx\n", c.floor_word, st);
        return;
    }
    write64(c.ptd + pmp_floor_req_update(&c.floor), PMP_FLOOR_VALID);
    pmp_log("floor not confirmed (DVFS-STATE 0x%lx): released to level 0\n", st);
}

void hv_pmp_start(void)
{
    if (!pmp_mode || pmp_state != PMP_IDLE)
        return;
    if (chip_id != T8122) {
        pmp_log("not T8122 (chip 0x%x), nothing to do\n", chip_id);
        pmp_state = PMP_REFUSED;
        return;
    }
    pmp_bench("before");
    pmp_log("checks (read-only)\n");
    if (!check_adt() || !check_hw())
        return;
    pmp_log("checks passed\n");
    if (pmp_mode == PMP_MODE_PROBE) {
        pmp_log("probe only: nothing written, the PMP stays halted\n");
        pmp_state = PMP_REFUSED;
        return;
    }

    if (!set_floors() || !seed_requests() || !init_rtkit() || !patch_bootargs())
        return;

    pmp_log("ONE-WAY: starting the PMP CPU; from here only a reboot stops it\n");
    pmp_state = PMP_STARTING;
    if (!rtkit_boot_timeout(pmp_rtk, PMP_BOOT_US) || !rtkit_start_ep(pmp_rtk, PMP_EP)) {
        pmp_log("FAILED after the start: RTKit boot / endpoint 0x20; reboot to recover\n");
        pmp_state = PMP_FAILED;
        return;
    }
    pmp_log("firmware and endpoint 0x20 up\n");
    if (!service_for(PMP_QUIET_US, NULL))
        return;
    if (!service_for(PMP_READY_US, ptd_ready)) {
        if (pmp_state != PMP_FAILED)
            pmp_log("FAILED: started but not READY (status 0x%lx request 0x%lx); reboot to "
                    "recover\n",
                    read64(c.ptd + c.lay.status), read64(c.ptd + c.lay.req_read));
        pmp_state = PMP_FAILED;
        return;
    }
    if (!service_for(PMP_ACK_US, disp_acked)) {
        if (pmp_state != PMP_FAILED)
            pmp_log("FAILED: READY but DISP not acknowledged (ack 0x%lx)\n",
                    read64(c.ptd + c.lay.ack));
        pmp_state = PMP_FAILED;
        return;
    }
    pmp_state = PMP_RUNNING;
    pmp_log("READY: status 0x%lx request 0x%lx ack 0x%lx, %u firmware messages\n",
            read64(c.ptd + c.lay.status), read64(c.ptd + c.lay.req_read),
            read64(c.ptd + c.lay.ack), pmp_msgs);
    if (pmp_mode == PMP_MODE_FLOOR)
        set_cpu_floor();
    pmp_bench("after");
}

void hv_pmp_poll(void)
{
    /* also after a failed start: the firmware may still ask, and only a reboot stops it */
    if (pmp_rtk && pmp_state >= PMP_STARTING && !pmp_crashed)
        pmp_service();
}
