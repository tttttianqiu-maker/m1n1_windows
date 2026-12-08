/* SPDX-License-Identifier: MIT */
#ifndef PMP_T8122_H
#define PMP_T8122_H

/*
 * T8122 (M3, J613) PMP start for the hypervisor: the pure part, host-tested in
 * tests/pmp_t8122_test.c. hv_pmp.c does the hardware access and the logging.
 *
 * iBoot leaves the T8122 PMP (power management processor) loaded but halted. Started, it
 * owns the SoC power states until the next reboot: there is no safe stop. Everything here
 * exists to refuse cleanly before that point, on any value this code was not written for.
 *
 * Facts (reimplemented, no code copied) from Aurora Linux (github.com/aurora-silicon/linux
 * 69fdc851, files dual "GPL-2.0-only OR MIT"; used as facts only):
 *   drivers/pmdomain/apple/pmp-report.c     T8122 PTD apertures, start order and checks
 *   drivers/pmdomain/apple/pmp-report-validation.h  ptd-range / soc-device / boot-args rules
 *   drivers/pmdomain/apple/pmp-floor-gov.h  CPU memory floor word, tables, J613 response
 *   drivers/soc/apple/pmp.rs, pmp_bootargs.rs, pmp_alloc.rs  RTKit endpoint 0x20 protocol,
 *                                           boot-argument patching, allocation bounds
 *   drivers/soc/apple/display-gate.c        T8122 image UUIDs, DISP/ANS seeds, display floor
 *   arch/arm64/boot/dts/apple/t8122.dtsi, t8122-pmgr.dtsi, t8122-j613.dts
 * and aura (github.com/aurora-silicon/aura 877f317a, src/kboot_pmp_t8122.c, MIT): SRAM
 * offsets, ADT sources of the values (iop-pmp-nub, /chosen board-id and dram-vendor-id);
 * pmp_uuid_parse() is adapted from its adt_uuid(), hv_pmp.c's guarded reads from its
 * guard_begin()/guard_end(). The names of the nub properties that are not tunables are a
 * fact taken from aura src/kboot.c (same revision; that file is "MIT AND GPL-2.0-only").
 */

#ifdef PMP_T8122_HOST_TEST
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
#else
#include "types.h"
#endif

/* Modes of `j613 pmp` (P_HV_PMP_MODE) */
#define PMP_MODE_OFF   0 /* default: nothing touched */
#define PMP_MODE_PROBE 1 /* read-only checks and the copy benchmark, nothing written */
#define PMP_MODE_START 2 /* checks, then start the PMP (one-way until reboot) */
#define PMP_MODE_FLOOR 3 /* start, then the CPU memory floor */
#define PMP_MODE_MAX   PMP_MODE_FLOOR

/* SRAM header words (aura kboot_pmp_t8122.c; Linux pmp-report.c) */
#define PMP_SRAM_UUID          0x214
#define PMP_SRAM_BOOTARGS_OFF  0x22c
#define PMP_SRAM_BOOTARGS_SIZE 0x230
#define PMP_SRAM_HEADER_END    0x234
#define PMP_BOOTARGS_MIN       8
#define PMP_BOOTARGS_MAX       4096

/* ASC CPU control (Linux pmp-report.c PMP_ASC_CPU_CONTROL / PMP_ASC_CPU_RUN) */
#define PMP_ASC_CPU_CONTROL 0x44
#define PMP_ASC_CPU_RUN     (1u << 4)

/*
 * T8122 addresses, from Aurora Linux t8122.dtsi (pmp_report, pmp, pmgr): checked against
 * what the ADT says, never used in its place.
 */
#define PMP_T8122_PTD_BASE  0x2d03c0000ULL /* the report (PTD) aperture */
#define PMP_T8122_PTD_SIZE  0x20000ULL
#define PMP_T8122_SRAM_BASE 0x2d0500000ULL
#define PMP_T8122_ASC_BASE  0x2d0c00000ULL
#define PMP_T8122_PMGR_BASE 0x2d0700000ULL
#define PMP_PTD_UPDATE_BASE 0x10000ULL /* update aliases: PTD index * 8 above this */

/* ptd-range records (iop-pmp-nub): id, base (PTD index), count, -, name[16] */
#define PMP_RANGE_SIZE   32
#define PMP_RANGE_BASE   4
#define PMP_RANGE_COUNT  8
#define PMP_RANGE_NAME   16
#define PMP_RANGE_STATUS 2  /* PMP-STATUS */
#define PMP_RANGE_STATE  3  /* DVFS-STATE */
#define PMP_RANGE_REQ    10 /* SOC-DEV-PS-REQ */
#define PMP_RANGE_ACK    11 /* SOC-DEV-PS-ACK */
#define PMP_RANGE_DVFS   12 /* SOC-DEV-DVFS */

/* T8122 PTD apertures (Linux apple_pmp_offsets_t8122) */
#define PMP_T8122_STATUS    0x10
#define PMP_T8122_REQ_READ  0x1000
#define PMP_T8122_REQ_WRITE 0x10800
#define PMP_T8122_ACK       0x1080
#define PMP_STATUS_READY    1

/* soc-device records (iop-pmp-nub): id at 0, flags at 8 (bit 1: acknowledged), name at 0x74 */
#define PMP_DEV_SIZE  0x7c
#define PMP_DEV_FLAGS 8
#define PMP_DEV_ACK   (1u << 1)
#define PMP_DEV_NAME  0x74

/* The requests set before the start (display-gate.c gate_t8122: report@7, report@11) */
#define PMP_DEV_ID_DISP 8  /* acknowledged: the DCP keeps running */
#define PMP_DEV_ID_ANS  18 /* not acknowledged: the PMP keeps NVMe up only if set at start */

/* PMGR power state register fields (Linux pmgr-pwrstate.c) */
#define PMP_PS_TARGET_MASK 0xfu
#define PMP_PS_ACTUAL_SHIFT 4
#define PMP_PS_MIN_SHIFT    16
#define PMP_PS_MIN_MASK     (0xfu << 16)
#define PMP_PS_FLAGS        ((1u << 9) | (1u << 8)) /* WAS_CLKGATED | WAS_PWRGATED, W1C */
#define PMP_PS_ACTIVE       0xfu

/* The power states the start needs, by ADT pmgr device name, and their T8122 offsets */
enum {
    PMP_PS_PMP,
    PMP_PS_PMS_SRAM,
    PMP_PS_DISP_SYS,
    PMP_PS_DISP_FE,
    PMP_PS_DISP_CPU,
    PMP_PS_COUNT,
};
extern const char *const pmp_ps_names[PMP_PS_COUNT];
extern const u32 pmp_ps_offsets[PMP_PS_COUNT];

/* RTKit endpoint 0x20 (Linux pmp.rs) */
#define PMP_EP              0x20
#define PMP_OPC_SHIFT       48
#define PMP_OPC_GET_IOVA    0x10
#define PMP_OPC_MALLOC      0x12
#define PMP_OPC_FREE        0x14
#define PMP_OPC_SET_BUF     0x30
#define PMP_OPC_REGISTER    0x32
#define PMP_OPC_SET_IOREG   0x34
#define PMP_OPC_UPDATE      0x36
#define PMP_OPC_CONFIRM     0x37
#define PMP_MSG_IOVA_MASK   0xffffffffffffULL
#define PMP_MALLOC_MAX      0xffffffULL
#define PMP_IOREG_INDEX_MAX 0xffffu
#define PMP_PM_MARKER       (1ULL << 53)
#define PMP_REGISTER_MIN    0x44 /* name[0x30], -, size u32 at 0x40 */
#define PMP_REGISTER_NAME   0x30
#define PMP_REGISTER_SIZE   0x40
#define PMP_REGISTER_ID     0x48

/* What m1n1 holds for the firmware (Linux pmp_alloc.rs bounds, total lowered for m1n1's heap) */
#define PMP_ALLOC_COUNT_MAX 64
#define PMP_ALLOC_BYTES_MAX (2 * PMP_MALLOC_MAX + 2)

/* CPU memory floor (Linux pmp-floor-gov.h; J613 DT apple,cpu-memory-floor = <0x21 2 0x25 4>) */
#define PMP_FLOOR_VALID       (1ULL << 61)
#define PMP_FLOOR_CLASS_FIRST 0x21
#define PMP_FLOOR_CLASS_LAST  0x25
#define PMP_FLOOR_PACC0       1 /* the floor goes to the second CPU client entry */
#define PMP_FLOOR_CLIENTS     2

struct pmp_ptd_layout {
    u32 status, req_read, req_write, ack; /* offsets in the PTD aperture */
};

struct pmp_seeds {
    int disp_record, ans_record; /* request bit = soc-device record index */
    u64 seed;                    /* bits set before the start */
    u64 startup_ack;             /* bits that must be acknowledged once READY */
};

struct pmp_floor_layout {
    u32 cpu_first;   /* PTD index of SOC-DEV-DVFS entry 0 (EACC0; PACC0 is the next) */
    u32 state_first; /* PTD index of DVFS-STATE entry 0 */
};

struct pmp_bootarg {
    u32 key; /* little-endian fourcc as stored, e.g. 'BDID' = 0x42444944 */
    u32 value;
};

#define PMP_KEY_BDID 0x42444944u
#define PMP_KEY_DVID 0x44564944u
#define PMP_KEY_DCAP 0x44434150u
#define PMP_KEY_DCHD 0x44434844u
#define PMP_KEY_PMCX 0x504d4358u
#define PMP_KEY_CVAR 0x43564152u
#define PMP_KEY_PMC_ 0x504d435fu
#define PMP_KEY_PMCV 0x504d4356u
#define PMP_KEY_PMCB 0x504d4342u

struct pmp_budget {
    u32 count;
    u64 bytes;
};

u32 pmp_le32(const u8 *p);
u64 pmp_le64(const u8 *p);

/* The ADT uuid string (36 characters, optionally NUL-terminated) as 16 bytes; -1 if malformed */
int pmp_uuid_parse(const char *s, u32 len, u8 out[16]);
/* SRAM words at +0x214 (read as little-endian u32s) as 16 bytes in string order */
void pmp_uuid_from_words(const u32 w[4], u8 out[16]);
void pmp_uuid_text(const u8 b[16], char out[37]);
/* The name of a T8122 PMP image this code was written for, or NULL */
const char *pmp_uuid_known(const u8 b[16]);

/* NULL if the ptd-range table gives the T8122 apertures, else why not */
const char *pmp_check_ranges(const u8 *t, u32 len, struct pmp_ptd_layout *out);
/* The soc-device record holding @id, or -1 if none or more than one does */
int pmp_record_of_id(const u8 *t, u32 len, u32 id);
/* NULL if the DISP and ANS records are where and as the start expects, else why not */
const char *pmp_check_seeds(const u8 *t, u32 len, struct pmp_seeds *out);

/* The boot-argument block at SRAM @off, @size bytes, fits an SRAM of @sram_size bytes */
bool pmp_bootargs_region_ok(u32 off, u32 size, u64 sram_size);
/* NULL if the packed records parse to the end and hold BDID and DVID (1..8 bytes) */
const char *pmp_bootargs_check(const u8 *b, u32 len);
/* Patches the records named in @p (all or nothing); keys that are absent stay so. -1 on error */
int pmp_bootargs_patch(u8 *b, u32 len, const struct pmp_bootarg *p, u32 n);
/* A patched record's value as written, for the read-back check; -1 if absent */
int pmp_bootargs_get(const u8 *b, u32 len, u32 key, u64 *val);

/* iop-pmp-nub properties that are not firmware tunables (aura kboot.c excluded_pmp_props) */
bool pmp_tunable_excluded(const char *name);
/* The register name of a REGISTER_IOREG buffer: printable, NUL-terminated within 0x30 */
bool pmp_register_name(const u8 *hdr, u32 len, char out[PMP_REGISTER_NAME + 1]);

bool pmp_budget_claim(struct pmp_budget *b, u64 size);
void pmp_budget_release(struct pmp_budget *b, u64 size);

/* Replies on endpoint 0x20 */
u64 pmp_reply(u32 opc, u64 payload);
u32 pmp_msg_opc(u64 msg);

/* PMGR power state values */
bool pmp_ps_active(u32 v);
bool pmp_ps_min_active(u32 v);
u32 pmp_ps_with_min_active(u32 v);

/* CPU memory floor */
const char *pmp_floor_tables(const u8 *dev, u32 dlen, const u8 *rng, u32 rlen,
                             struct pmp_floor_layout *out);
u64 pmp_floor_req_read(const struct pmp_floor_layout *l);
u64 pmp_floor_req_update(const struct pmp_floor_layout *l);
u64 pmp_floor_state_read(const struct pmp_floor_layout *l, u32 i);
u64 pmp_floor_end(const struct pmp_floor_layout *l);
bool pmp_floor_word(const u32 *cells, u32 n, u64 *word);
bool pmp_floor_initial_ok(u64 word);
bool pmp_floor_confirmed(u64 resp, u64 word);

#endif
