/* SPDX-License-Identifier: MIT */
/*
 * J613 CPU clocks for the Windows guest. Off by default (`j613 cpu fixed|auto|off` ->
 * P_HV_CPUFREQ_MODE before run_uefi.py's cpufreq_init()). Every log line starts with
 * "cpufreq:". docs/J613-GLASS-R3-cpufreq.md has the facts and their sources.
 *
 * off   : cpufreq_init() refuses T8122 (cpufreq.c), iBoot's boot clocks stay: as before.
 * fixed : cpufreq_init() sets both clusters once, E 5 (2268 MHz) / P 6 (2172 MHz): the
 *         behaviour of m1n1 364e33d (upstream m1n1 59dd4575 T8122 tables).
 * auto  : fixed, then this governor from the hypervisor tick (interruptible CPU):
 *         - load: every CPU's time in EL2's WFI for the guest (WFI trap, PSCI CPU_SUSPEND,
 *           CPU_OFF) over a 50 ms window; per cluster the busiest started CPU (MPIDR Aff2
 *           = 1 is a P core, as hv_psci.c builds it from the ADT cluster-type);
 *         - temperature: the six CPU die keys from the SMC every 2 s, read-only, through
 *           one SMC session kept booted for the governor's lifetime (smc_keep_open, shared
 *           with `j613 lid on`; released on the next mode change). A read is never left
 *           without a reader (EXP-20261108-045/046): this governor reads every 2 s. Only
 *           the key reads are timed; a slow one, or 30 bad cycles in a row, pauses the
 *           reads (fail safe, 60 s doubling to 10 min) and 3 clean reads lift it again;
 *         - decisions: cpufreq_gov.c (host-tested); the register write is cpufreq.c's
 *           (CLUSTER_PSTATE DESIRED1 + SET, wait BUSY), at most one per cluster per window.
 * Nothing is written to the SMC, NVRAM or firmware. The PMP firmware's own die control
 * (110 C) stays the last line of defence either way.
 */
#include "hv_cpufreq.h"
#include "cpufreq.h"
#include "cpufreq_gov.h"
#include "smc.h"
#include "smp.h"
#include "string.h"
#include "utils.h"

#define CF_SUMMARY_MS     10000
#define CF_SLOW_US        250000 /* six key reads this long: reads pause (fail safe) */
#define CF_LOGGED_CHANGES 16     /* the first P-state writes are logged one by one */

extern bool hv_started_cpus[MAX_CPUS];

struct cf_cpu {
    volatile u64 idle_total; /* ticks in EL2 WFI for the guest, finished periods */
    volatile u64 idle_since; /* tick the current period began, 0 = not idle */
    u64 prev_idle;           /* governor (tick CPU) only */
    bool seen;
} __attribute__((aligned(64)));

static struct cf_cpu cf_cpus[MAX_CPUS];
static volatile bool cf_account;

static u32 cf_mode;
static bool cf_started, cf_gave_up;
static smc_dev_t *cf_smc; /* auto: our reference on the kept SMC session */
static u32 cf_present;
static struct cpufreq_gov gov;
static u64 cf_win_start, cf_win_ticks, cf_next_thermal, cf_next_summary, cf_boot;
static u32 cf_changes, cf_write_fails;
static u64 cf_max_cycle_us;
static bool cf_cluster_dead[CPUFREQ_GOV_CLUSTERS];

static DECLARE_SPINLOCK(cf_lock); /* cf_regs: tick (writer) vs. guest MMIO traps (any CPU) */
static u32 cf_regs[HV_CPUFREQ_NREGS];

static const char *const cf_cluster_names[CPUFREQ_GOV_CLUSTERS] = {"E", "P"};

static unsigned long cf_secs(void)
{
    return (unsigned long)(ticks_to_msecs(get_ticks() - cf_boot) / 1000);
}

/* "%d.%d C" without FP */
#define DC_ARGS(dc) (int)((dc) / 10), (int)((dc) < 0 ? -(dc) % 10 : (dc) % 10)

/* ---------- idle accounting (any CPU, exception context) ---------- */

void hv_cpufreq_idle_enter(void)
{
    if (!cf_account)
        return;
    u64 now = get_ticks();
    cf_cpus[smp_id()].idle_since = now ? now : 1;
}

void hv_cpufreq_idle_exit(void)
{
    if (!cf_account)
        return;
    struct cf_cpu *c = &cf_cpus[smp_id()];
    u64 since = c->idle_since;
    if (!since)
        return;
    u64 now = get_ticks();
    if (now > since)
        c->idle_total += now - since;
    sysop("dmb ishst");
    c->idle_since = 0;
}

/* idle ticks of one CPU up to now, including a period still running */
static u64 cf_idle_now(struct cf_cpu *c, u64 now)
{
    u64 since = c->idle_since;
    sysop("dmb ishld");
    u64 total = c->idle_total;
    return total + (since && now > since ? now - since : 0);
}

/* ---------- status block ---------- */

static void cf_publish(void)
{
    u32 r[HV_CPUFREQ_NREGS];

    memset(r, 0, sizeof(r));
    r[HV_CPUFREQ_R_MAGIC] = HV_CPUFREQ_MAGIC;
    r[HV_CPUFREQ_R_VERSION] = 1;
    u32 flags = cf_mode;
    if (cf_mode == HV_CPUFREQ_AUTO && cf_started && !cf_gave_up) {
        flags |= HV_CPUFREQ_F_RUNNING;
        if (gov.failsafe)
            flags |= HV_CPUFREQ_F_FAILSAFE;
        if (gov.level == CPUFREQ_GOV_CRITICAL)
            flags |= HV_CPUFREQ_F_CRITICAL;
        if (gov.level == CPUFREQ_GOV_CONTROL)
            flags |= HV_CPUFREQ_F_CONTROL;
        if (gov.level == CPUFREQ_GOV_HOLD)
            flags |= HV_CPUFREQ_F_HOLD;
        if (gov.pause || !cf_present)
            flags |= HV_CPUFREQ_F_NO_THERMAL;
    }
    r[HV_CPUFREQ_R_MODE] = flags;
    if (cf_started) {
        r[HV_CPUFREQ_R_E_MHZ] = cpufreq_gov_mhz(&gov, CPUFREQ_GOV_E, gov.cur[CPUFREQ_GOV_E]);
        r[HV_CPUFREQ_R_P_MHZ] = cpufreq_gov_mhz(&gov, CPUFREQ_GOV_P, gov.cur[CPUFREQ_GOV_P]);
    }
    if (cf_mode == HV_CPUFREQ_AUTO && cf_started) {
        r[HV_CPUFREQ_R_E_CAP_MHZ] =
            cpufreq_gov_mhz(&gov, CPUFREQ_GOV_E, cpufreq_gov_cap(&gov, CPUFREQ_GOV_E));
        r[HV_CPUFREQ_R_P_CAP_MHZ] =
            cpufreq_gov_mhz(&gov, CPUFREQ_GOV_P, cpufreq_gov_cap(&gov, CPUFREQ_GOV_P));
        r[HV_CPUFREQ_R_HOT_DC] = gov.hottest_dc > 0 ? (u32)gov.hottest_dc : 0;
        r[HV_CPUFREQ_R_E_LOAD_PM] = gov.load[CPUFREQ_GOV_E];
        r[HV_CPUFREQ_R_P_LOAD_PM] = gov.load[CPUFREQ_GOV_P];
        r[HV_CPUFREQ_R_SENSORS] = gov.ok | (gov.present << 8);
        for (u32 i = 0; i < CPUFREQ_GOV_SENSORS; i++)
            if (gov.ok & (1u << i))
                r[HV_CPUFREQ_R_T0 + i] = (u32)gov.dc[i];
    }
    r[HV_CPUFREQ_R_CHANGES] = cf_changes;

    spin_lock(&cf_lock);
    r[HV_CPUFREQ_R_SEQ] = cf_regs[HV_CPUFREQ_R_SEQ] + 1;
    memcpy(cf_regs, r, sizeof(cf_regs));
    spin_unlock(&cf_lock);
}

u32 hv_cpufreq_reg(u64 offset)
{
    u64 i = offset / 4;
    u32 v;

    if (i >= HV_CPUFREQ_NREGS || !cf_mode)
        return 0;
    spin_lock(&cf_lock);
    v = cf_regs[i];
    spin_unlock(&cf_lock);
    return v;
}

/* ---------- SMC ---------- */

/*
 * Read the sensors in `want` (bits) through the kept session; ok bits and values out.
 * False without a session. No boot here, so the time this takes is the key reads alone.
 */
static bool cf_read_sensors(u32 want, u32 *ok, s32 dc[CPUFREQ_GOV_SENSORS], u32 raw[])
{
    smc_dev_t *smc = cf_smc;

    *ok = 0;
    if (!smc)
        return false;
    for (u32 i = 0; i < CPUFREQ_GOV_SENSORS; i++) {
        u32 bits = 0;
        dc[i] = 0;
        if (!(want & (1u << i)))
            continue;
        if (smc_read_exact(smc, cpufreq_gov_key(cpufreq_gov_t8122_keys[i]), &bits, 4))
            continue;
        if (raw)
            raw[i] = bits;
        if (cpufreq_gov_float_to_dc(bits, &dc[i]))
            *ok |= 1u << i;
    }
    return true;
}

/* ---------- applying states ---------- */

static void cf_apply(const u32 target[CPUFREQ_GOV_CLUSTERS], u32 changed, const char *why)
{
    for (u32 c = 0; c < CPUFREQ_GOV_CLUSTERS; c++) {
        if (!(changed & (1u << c)) || cf_cluster_dead[c])
            continue;
        u32 from = gov.cur[c];
        if (cpufreq_cluster_set_pstate(c, target[c])) {
            cf_cluster_dead[c] = true;
            cf_write_fails++;
            printf("cpufreq: %s cluster P-state %u -> %u FAILED (BUSY stuck): the governor stops "
                   "touching it, its state is unknown\n",
                   cf_cluster_names[c], from, target[c]);
            continue;
        }
        cpufreq_gov_applied(&gov, c, target[c]);
        if (++cf_changes <= CF_LOGGED_CHANGES)
            printf("cpufreq: %s %u -> %u MHz (%s, load %u per mille)%s\n", cf_cluster_names[c],
                   cpufreq_gov_mhz(&gov, c, from), cpufreq_gov_mhz(&gov, c, target[c]), why,
                   gov.load[c] == CPUFREQ_GOV_NO_LOAD ? 0 : gov.load[c],
                   cf_changes == CF_LOGGED_CHANGES ? "; further changes only in the 10 s summary"
                                                   : "");
    }
}

static void cf_log_caps(const char *what)
{
    printf("cpufreq: %s at %lu s: hottest %s %d.%d C, %s%s, caps E %u MHz P %u MHz\n", what,
           cf_secs(), cpufreq_gov_t8122_keys[gov.hottest], DC_ARGS(gov.hottest_dc),
           cpufreq_gov_level_name(gov.level), gov.failsafe ? " + FAIL SAFE" : "",
           cpufreq_gov_mhz(&gov, CPUFREQ_GOV_E, cpufreq_gov_cap(&gov, CPUFREQ_GOV_E)),
           cpufreq_gov_mhz(&gov, CPUFREQ_GOV_P, cpufreq_gov_cap(&gov, CPUFREQ_GOV_P)));
}

static void cf_thermal_cycle(void)
{
    u32 ok = 0;
    s32 dc[CPUFREQ_GOV_SENSORS];
    u64 us = 0;

    if (!cpufreq_gov_read_due(&gov)) {
        if (!gov.pause)
            printf("cpufreq: SMC temperature reads resume at %lu s (fail safe until %u clean "
                   "reads)\n",
                   cf_secs(), CPUFREQ_GOV_GOOD_CYCLES);
        return; /* paused: caps and fail safe hold */
    }
    memset(dc, 0, sizeof(dc));
    if (cf_present) {
        u64 t0 = get_ticks();
        cf_read_sensors(cf_present, &ok, dc, NULL);
        us = ticks_to_usecs(get_ticks() - t0); /* the key reads only: the session stays up */
        if (us > cf_max_cycle_us) {
            cf_max_cycle_us = us;
            if (gov.samples)
                printf("cpufreq: slowest SMC temperature read so far %lu us\n", (unsigned long)us);
        }
    }

    u32 ev = cpufreq_gov_thermal(&gov, ok, dc); /* ok is 0 when nothing was read */
    u32 bad = gov.bad_cycles, pause = 0;
    if (cf_present && cpufreq_gov_read_done(&gov, us > CF_SLOW_US, &pause)) {
        if (us > CF_SLOW_US)
            printf("cpufreq: SMC temperature reads took %lu us (> %u): ", (unsigned long)us,
                   CF_SLOW_US);
        else
            printf("cpufreq: %u bad SMC temperature reads in a row: ", bad);
        printf("FAIL SAFE, reads paused for %u s (stop %u), caps E %u MHz P %u MHz\n",
               pause * CPUFREQ_GOV_THERMAL_MS / 1000, gov.stops,
               cpufreq_gov_mhz(&gov, CPUFREQ_GOV_E, cpufreq_gov_cap(&gov, CPUFREQ_GOV_E)),
               cpufreq_gov_mhz(&gov, CPUFREQ_GOV_P, cpufreq_gov_cap(&gov, CPUFREQ_GOV_P)));
        ev &= ~CPUFREQ_GOV_EV_FAILSAFE; /* logged just now */
    }
    if (ev & CPUFREQ_GOV_EV_FAILSAFE) {
        if (gov.failsafe)
            printf("cpufreq: FAIL SAFE at %lu s: die sensors read 0x%x of 0x%x: caps E %u MHz P "
                   "%u MHz until %u clean reads\n",
                   cf_secs(), gov.ok, gov.present,
                   cpufreq_gov_mhz(&gov, CPUFREQ_GOV_E, cpufreq_gov_cap(&gov, CPUFREQ_GOV_E)),
                   cpufreq_gov_mhz(&gov, CPUFREQ_GOV_P, cpufreq_gov_cap(&gov, CPUFREQ_GOV_P)),
                   CPUFREQ_GOV_GOOD_CYCLES);
        else
            cf_log_caps("fail safe lifted (all die sensors read again)");
    }
    if (ev & CPUFREQ_GOV_EV_LEVEL)
        cf_log_caps(gov.level == CPUFREQ_GOV_CRITICAL  ? "CRITICAL (>= 105 C)"
                    : gov.level == CPUFREQ_GOV_CONTROL ? "thermal control (>= 95 C)"
                    : gov.level == CPUFREQ_GOV_HOLD    ? "thermal hold"
                                                       : "thermal normal");

    u32 target[CPUFREQ_GOV_CLUSTERS];
    u32 changed = cpufreq_gov_clamp(&gov, target);
    if (changed)
        cf_apply(target, changed, "thermal cap");
}

static void cf_summary(void)
{
    printf("cpufreq: %lu s: E %u MHz load %u, P %u MHz load %u (per mille), hottest %s %d.%d C, "
           "%s%s, caps E %u P %u MHz, %u changes, sensors 0x%x/0x%x\n",
           cf_secs(), cpufreq_gov_mhz(&gov, CPUFREQ_GOV_E, gov.cur[CPUFREQ_GOV_E]),
           gov.load[CPUFREQ_GOV_E] == CPUFREQ_GOV_NO_LOAD ? 0 : gov.load[CPUFREQ_GOV_E],
           cpufreq_gov_mhz(&gov, CPUFREQ_GOV_P, gov.cur[CPUFREQ_GOV_P]),
           gov.load[CPUFREQ_GOV_P] == CPUFREQ_GOV_NO_LOAD ? 0 : gov.load[CPUFREQ_GOV_P],
           cpufreq_gov_t8122_keys[gov.hottest], DC_ARGS(gov.hottest_dc),
           cpufreq_gov_level_name(gov.level), gov.failsafe ? " + FAIL SAFE" : "",
           cpufreq_gov_mhz(&gov, CPUFREQ_GOV_E, cpufreq_gov_cap(&gov, CPUFREQ_GOV_E)),
           cpufreq_gov_mhz(&gov, CPUFREQ_GOV_P, cpufreq_gov_cap(&gov, CPUFREQ_GOV_P)), cf_changes,
           gov.ok, gov.present);
}

/* ---------- mode + tick ---------- */

static u32 cf_count(u32 bits)
{
    u32 n = 0;
    for (; bits; bits &= bits - 1)
        n++;
    return n;
}

static void cf_reset(void)
{
    cf_account = false;
    sysop("dmb ish");
    if (cf_smc) {
        smc_close_kept(); /* our reference; the last user quiesces the session */
        cf_smc = NULL;
    }
    memset(cf_cpus, 0, sizeof(cf_cpus));
    cf_started = cf_gave_up = false;
    cf_present = 0;
    cf_changes = cf_write_fails = 0;
    cf_max_cycle_us = 0;
    memset(cf_cluster_dead, 0, sizeof(cf_cluster_dead));
    memset(&gov, 0, sizeof(gov));
}

int hv_cpufreq_set_mode(u32 mode)
{
    if (mode > HV_CPUFREQ_AUTO || chip_id != T8122) {
        printf("cpufreq: mode %u refused (%s)\n", mode,
               chip_id != T8122 ? "not a T8122" : "unknown mode");
        return 0;
    }
    cf_reset();
    cf_mode = mode;
    cpufreq_set_t8122_opt_in(mode != HV_CPUFREQ_OFF);
    cf_boot = get_ticks();
    cf_publish();

    if (mode == HV_CPUFREQ_OFF) {
        printf("cpufreq: off: the CPUs keep iBoot's clocks\n");
        return 1;
    }
    if (mode == HV_CPUFREQ_FIXED) {
        printf("cpufreq: fixed: cpufreq_init() sets E 5 (2268 MHz) and P 6 (2172 MHz) once\n");
        return 1;
    }

    /* auto: one SMC session for the governor's lifetime, then which die sensors answer
       (read-only), before the guest exists */
    u32 ok = 0, raw[CPUFREQ_GOV_SENSORS];
    s32 dc[CPUFREQ_GOV_SENSORS];
    u64 t0 = get_ticks();
    cf_smc = smc_keep_open();
    u64 boot_us = ticks_to_usecs(get_ticks() - t0);
    memset(raw, 0, sizeof(raw));
    t0 = get_ticks();
    bool smc = cf_read_sensors((1u << CPUFREQ_GOV_SENSORS) - 1, &ok, dc, raw);
    u64 us = ticks_to_usecs(get_ticks() - t0);
    cf_present = ok;
    if (!smc)
        printf("cpufreq: auto: SMC unavailable\n");
    if (cf_smc && !ok) {
        /* nothing to read: do not keep the endpoint booted for nobody */
        smc_close_kept();
        cf_smc = NULL;
    }
    for (u32 i = 0; i < CPUFREQ_GOV_SENSORS; i++) {
        if (ok & (1u << i))
            printf("cpufreq: sensor %s %d.%d C\n", cpufreq_gov_t8122_keys[i], DC_ARGS(dc[i]));
        else
            printf("cpufreq: sensor %s not usable (raw 0x%08x)\n", cpufreq_gov_t8122_keys[i],
                   raw[i]);
    }
    printf("cpufreq: auto: governor armed (load every %u ms, %u/%u die sensors every %u ms, "
           "SMC read-only, session kept, open %lu us, reads %lu us)%s\n",
           CPUFREQ_GOV_WINDOW_MS, cf_count(ok), CPUFREQ_GOV_SENSORS, CPUFREQ_GOV_THERMAL_MS,
           (unsigned long)boot_us, (unsigned long)us,
           ok ? "" : "; NO sensor: it stays at the fail-safe cap E 1476 / P 1596 MHz");
    return 1;
}

static void cf_start(void)
{
    u64 raw_e = 0, raw_p = 0;
    u32 e = cpufreq_cluster_pstate(CPUFREQ_GOV_E, &raw_e);
    u32 p = cpufreq_cluster_pstate(CPUFREQ_GOV_P, &raw_p);

    cf_started = true;
    cpufreq_gov_init_t8122(&gov, e, p, cf_present);
    printf("cpufreq: %s at %lu s: E state %u (raw 0x%lx) %u MHz, P state %u (raw 0x%lx) %u MHz\n",
           cf_mode == HV_CPUFREQ_AUTO ? "governor running" : "fixed clocks", cf_secs(), e, raw_e,
           cpufreq_gov_mhz(&gov, CPUFREQ_GOV_E, e), p, raw_p,
           cpufreq_gov_mhz(&gov, CPUFREQ_GOV_P, p));
    if (cf_mode != HV_CPUFREQ_AUTO) {
        cf_publish();
        return;
    }

    u64 now = get_ticks();
    cf_win_ticks = mrs(CNTFRQ_EL0) / (1000 / CPUFREQ_GOV_WINDOW_MS);
    cf_win_start = now;
    cf_next_thermal = now; /* first sample at once: the caps start from real readings */
    cf_next_summary = now + mrs(CNTFRQ_EL0) * (CF_SUMMARY_MS / 1000);
    cf_account = true;
    cf_publish();
}

static void cf_load_window(u64 now)
{
    u64 win = now - cf_win_start;
    u32 load[CPUFREQ_GOV_CLUSTERS] = {CPUFREQ_GOV_NO_LOAD, CPUFREQ_GOV_NO_LOAD};

    cf_win_start = now;
    for (int i = 0; i < MAX_CPUS; i++) {
        struct cf_cpu *c = &cf_cpus[i];
        if (!hv_started_cpus[i])
            continue;
        u64 idle = cf_idle_now(c, now);
        if (!c->seen) {
            /* first window of this CPU: a base only */
            c->seen = true;
            c->prev_idle = idle;
            continue;
        }
        u32 busy = cpufreq_gov_busy_pm(c->prev_idle, idle, win);
        c->prev_idle = idle;
        u32 cl = MPIDR_AFF2(smp_get_mpidr(i)) ? CPUFREQ_GOV_P : CPUFREQ_GOV_E;
        if (load[cl] == CPUFREQ_GOV_NO_LOAD || busy > load[cl])
            load[cl] = busy;
    }

    u32 target[CPUFREQ_GOV_CLUSTERS];
    u32 changed = cpufreq_gov_load(&gov, load, target);
    if (changed)
        cf_apply(target, changed, "load");
}

void hv_cpufreq_poll(void)
{
    if (cf_mode == HV_CPUFREQ_OFF || cf_gave_up)
        return;
    if (!cf_started) {
        if (!cpufreq_t8122_ready()) {
            cf_gave_up = true;
            printf("cpufreq: clusters were not initialised (cpufreq_init failed, see above): "
                   "%s off, iBoot's clocks or whatever cpufreq_init left\n",
                   cf_mode == HV_CPUFREQ_AUTO ? "governor" : "fixed clocks");
            cf_publish();
            return;
        }
        cf_start();
        return;
    }
    if (cf_mode != HV_CPUFREQ_AUTO)
        return;

    u64 now = get_ticks();
    if (now - cf_win_start < cf_win_ticks)
        return;
    cf_load_window(now);
    if (now >= cf_next_thermal) {
        cf_next_thermal = now + mrs(CNTFRQ_EL0) * CPUFREQ_GOV_THERMAL_MS / 1000;
        cf_thermal_cycle();
    }
    if (now >= cf_next_summary) {
        cf_next_summary = now + mrs(CNTFRQ_EL0) * (CF_SUMMARY_MS / 1000);
        cf_summary();
    }
    cf_publish();
}
