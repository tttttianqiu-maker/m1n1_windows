/* SPDX-License-Identifier: MIT */
#ifndef CPUFREQ_GOV_H
#define CPUFREQ_GOV_H

#ifdef CPUFREQ_GOV_HOST_TEST
#include <stdbool.h>
#include <stdint.h>
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;
typedef uint64_t u64;
#else
#include "types.h"
#endif

/*
 * J613 (T8122, M3 Air, fanless) CPU governor: the pure decision part, host-tested in
 * tests/cpufreq_gov_test.c. hv_cpufreq.c does the counting, the SMC reads, the cluster
 * register writes (cpufreq.c) and the logging. `j613 cpu auto` (P_HV_CPUFREQ_MODE 2).
 *
 * Facts used (sources and licences: docs/J613-GLASS-R3-cpufreq.md):
 *  - OPP ladders: Asahi/Aurora t8122.dtsi (GPL-2.0+ OR MIT; used under MIT), mu
 *    Silicon/Apple/AppleSiliconPkg/DeviceTree/t8122.dtsi: E (sawtooth) opp-level 1..7 =
 *    744..2748 MHz, P (everest) 1..20 = 696..4056 MHz. opp-level = the value written to
 *    CLUSTER_PSTATE DESIRED1 (Linux apple-soc-cpufreq; m1n1 cpufreq.c).
 *  - J613 thermal: Aurora Linux arch/arm64/boot/dts/apple/t8122-j613-j615.dtsi
 *    (GPL-2.0+ OR MIT; facts): CPU die sensors Te05 Te0P (E) Tp05 Tp0L Tp0b Tp0r (P),
 *    control trip 95 C with 2 C hysteresis, critical 110 C, E capped at state 3 under
 *    control; t8122.dtsi smc hwmon: the PMP firmware holds the hottest die sensor at
 *    110 C on its own (fast-die-ctrl), so this governor is a second, earlier layer.
 *  - SMC temperature keys are IEEE-754 binary32 (Glass AppleCpuFreqPep, MIT; Linux
 *    macsmc-hwmon "flt "). Unverified on J613 until a run logs plausible values.
 *
 * Policy (all numbers are the defines below):
 *  - load: one window per CPUFREQ_GOV_WINDOW_MS; per cluster the busiest online CPU.
 *    >= UP_PM -> straight to the cap; otherwise the lowest state whose MHz covers
 *    cur_MHz * load / TARGET_PM (raised at once, lowered only after DOWN_HOLD windows).
 *  - thermal (every CPUFREQ_GOV_THERMAL_MS): any sensor >= 95 C: P cap -2 states per
 *    sample and E cap <= 3 (E steps down too once P is at its floor); >= 105 C: both
 *    at state 1 until every sensor is < 100 C; 93..95 C: caps held; < 93 C: caps +1.
 *  - fail safe: no sensor at all, or FAIL_CYCLES bad reads in a row (a sensor that
 *    answered at start missing or implausible) -> caps E 3 / P 4 until GOOD_CYCLES
 *    clean reads in a row. A sensor hot enough to trip still counts in a bad cycle.
 *  - read pause: a slow SMC read (the caller times the key reads only) or STOP_BAD_CYCLES
 *    bad cycles in a row -> fail safe at once and no reads for PAUSE_CYCLES thermal
 *    periods (60 s), doubled per stop in a row up to MAX_PAUSE_CYCLES (10 min); then reads
 *    resume and GOOD_CYCLES clean ones lift the fail safe (and reset the doubling).
 */

#define CPUFREQ_GOV_E        0
#define CPUFREQ_GOV_P        1
#define CPUFREQ_GOV_CLUSTERS 2
#define CPUFREQ_GOV_SENSORS  6

#define CPUFREQ_GOV_WINDOW_MS  50
#define CPUFREQ_GOV_THERMAL_MS 2000
#define CPUFREQ_GOV_UP_PM      850         /* per mille busy: go to the cap */
#define CPUFREQ_GOV_TARGET_PM  700         /* per mille busy the proportional step aims at */
#define CPUFREQ_GOV_DOWN_HOLD  3           /* windows that must all want lower before lowering */
#define CPUFREQ_GOV_NO_LOAD    0xffffffffu /* no online CPU in the cluster */

#define CPUFREQ_GOV_CONTROL_DC      950 /* deci-Celsius */
#define CPUFREQ_GOV_RELEASE_DC      930 /* control hysteresis 2 C (Linux trip) */
#define CPUFREQ_GOV_CRITICAL_DC     1050
#define CPUFREQ_GOV_CRIT_RELEASE_DC 1000
#define CPUFREQ_GOV_P_CONTROL_STEP  2
#define CPUFREQ_GOV_E_CONTROL_CAP   3 /* Linux J613 cooling map: E capped at state 3 */
#define CPUFREQ_GOV_FAIL_CYCLES     2
#define CPUFREQ_GOV_GOOD_CYCLES     3
#define CPUFREQ_GOV_STOP_BAD_CYCLES 30  /* bad cycles in a row: pause the reads */
#define CPUFREQ_GOV_PAUSE_CYCLES    30  /* thermal periods without reads after a stop (60 s) */
#define CPUFREQ_GOV_MAX_PAUSE       300 /* longest pause (10 min) */

enum cpufreq_gov_level {
    CPUFREQ_GOV_NORMAL = 0,   /* caps rising or at max */
    CPUFREQ_GOV_HOLD = 1,     /* 93..95 C: caps held */
    CPUFREQ_GOV_CONTROL = 2,  /* >= 95 C: caps stepping down */
    CPUFREQ_GOV_CRITICAL = 3, /* >= 105 C (until < 100 C): lowest state */
};

struct cpufreq_gov_cluster {
    const char *name;
    const u16 *mhz; /* mhz[state], state 1..max_state; mhz[0] unused */
    u32 min_state, max_state, failsafe_state;
};

struct cpufreq_gov {
    struct cpufreq_gov_cluster cl[CPUFREQ_GOV_CLUSTERS];
    u32 cur[CPUFREQ_GOV_CLUSTERS];  /* state last requested (= in the register) */
    u32 cap[CPUFREQ_GOV_CLUSTERS];  /* thermal cap */
    u32 low[CPUFREQ_GOV_CLUSTERS];  /* windows in a row that wanted a lower state */
    u32 load[CPUFREQ_GOV_CLUSTERS]; /* last window, per mille or CPUFREQ_GOV_NO_LOAD */
    enum cpufreq_gov_level level;
    bool critical;
    bool failsafe;   /* caps limited to failsafe_state */
    bool no_sensors; /* failsafe for good: nothing answered at start */
    u32 bad_cycles, good_cycles;
    u32 pause;       /* thermal periods left without SMC reads */
    u32 stop_streak; /* read stops since the fail safe was last lifted */
    u32 stops;       /* read stops in all (log) */
    u32 present;     /* sensors that answered at start (bit i = sensor i) */
    u32 ok;          /* sensors read plausibly in the last sample */
    s32 dc[CPUFREQ_GOV_SENSORS];
    s32 hottest_dc; /* of the ok ones in the last sample; 0 = none */
    u32 hottest;    /* sensor index of hottest_dc */
    u32 samples;
};

/* What a thermal sample changed (bits), for the log. */
#define CPUFREQ_GOV_EV_LEVEL    (1u << 0)
#define CPUFREQ_GOV_EV_FAILSAFE (1u << 1) /* failsafe switched on or off */
#define CPUFREQ_GOV_EV_CAP      (1u << 2)

extern const u16 cpufreq_gov_t8122_e_mhz[8];
extern const u16 cpufreq_gov_t8122_p_mhz[21];
extern const char cpufreq_gov_t8122_keys[CPUFREQ_GOV_SENSORS][5];

/* SMC key code as smc_read() takes it ("Te05" -> 'T' << 24 | ...). */
u32 cpufreq_gov_key(const char name[4]);

/*
 * Set up for T8122 with the states the clusters are in now (after cpufreq_init(): E 5,
 * P 6). present = sensors that answered at start; 0 = fail safe for good.
 */
void cpufreq_gov_init_t8122(struct cpufreq_gov *g, u32 cur_e, u32 cur_p, u32 present);

u32 cpufreq_gov_mhz(const struct cpufreq_gov *g, u32 cluster, u32 state);
/* The cap in force: thermal cap, failsafe, critical. */
u32 cpufreq_gov_cap(const struct cpufreq_gov *g, u32 cluster);

/*
 * One load window. load_pm[c] = busiest online CPU of cluster c in per mille, or
 * CPUFREQ_GOV_NO_LOAD. Writes the state each cluster should be in to target[]; returns a
 * bit per cluster whose target differs from cur[] (the caller writes the register, then
 * calls cpufreq_gov_applied()).
 */
u32 cpufreq_gov_load(struct cpufreq_gov *g, const u32 load_pm[CPUFREQ_GOV_CLUSTERS],
                     u32 target[CPUFREQ_GOV_CLUSTERS]);
void cpufreq_gov_applied(struct cpufreq_gov *g, u32 cluster, u32 state);

/*
 * One thermal sample. ok bit i = sensor i was read, dc[i] its value in deci-Celsius
 * (ignored without the ok bit). Returns CPUFREQ_GOV_EV_* bits. The caller applies the new
 * caps with cpufreq_gov_load() (or cpufreq_gov_clamp()) right away.
 */
u32 cpufreq_gov_thermal(struct cpufreq_gov *g, u32 ok, const s32 dc[CPUFREQ_GOV_SENSORS]);

/*
 * Before a thermal period: true = read the sensors now and call cpufreq_gov_thermal();
 * false = reads are paused (counts the pause down; the caps and the fail safe hold).
 */
bool cpufreq_gov_read_due(struct cpufreq_gov *g);

/*
 * After cpufreq_gov_thermal() of a read: slow = the key reads took longer than the
 * caller's limit. Returns true when reads now pause (fail safe forced on, *pause_cycles
 * = the pause); the fail safe lifts again only after GOOD_CYCLES clean reads once the
 * pause is over.
 */
bool cpufreq_gov_read_done(struct cpufreq_gov *g, bool slow, u32 *pause_cycles);

/* Targets with only the caps applied (no load decision): for right after a thermal step. */
u32 cpufreq_gov_clamp(struct cpufreq_gov *g, u32 target[CPUFREQ_GOV_CLUSTERS]);

/*
 * Busy per mille of one CPU over a window from its idle-time counter (ticks). The counter
 * may go backwards or run ahead of the window (an unsynchronised read, a CPU that was
 * switched off): clamped to 0..1000.
 */
u32 cpufreq_gov_busy_pm(u64 idle_prev, u64 idle_now, u64 window);

/*
 * SMC float bits -> deci-Celsius. False for anything outside 5.0 .. 135.0 C (NaN,
 * negative, zero, a key of another type read as float).
 */
bool cpufreq_gov_float_to_dc(u32 bits, s32 *dc);

const char *cpufreq_gov_level_name(enum cpufreq_gov_level level);

#endif
