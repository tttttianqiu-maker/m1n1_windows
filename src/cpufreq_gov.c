/* SPDX-License-Identifier: MIT */
/* J613 CPU governor: pure decisions (see cpufreq_gov.h). */
#include "cpufreq_gov.h"

/* t8122.dtsi sawtooth_opp / everest_opp opp-hz, by opp-level (= P-state) */
const u16 cpufreq_gov_t8122_e_mhz[8] = {0, 744, 1044, 1476, 2004, 2268, 2556, 2748};
const u16 cpufreq_gov_t8122_p_mhz[21] = {0,    696,  1092, 1356, 1596, 1884, 2172,
                                         2424, 2616, 2808, 2988, 3144, 3288, 3420,
                                         3540, 3636, 3720, 3780, 3864, 3960, 4056};

/* Aurora t8122.dtsi smc_hwmon apple,soc-die-keys, CPU part: E cluster, then P cores 0-3 */
const char cpufreq_gov_t8122_keys[CPUFREQ_GOV_SENSORS][5] = {"Te05", "Te0P", "Tp05",
                                                             "Tp0L", "Tp0b", "Tp0r"};

u32 cpufreq_gov_key(const char name[4])
{
    return ((u32)(unsigned char)name[0] << 24) | ((u32)(unsigned char)name[1] << 16) |
           ((u32)(unsigned char)name[2] << 8) | (u32)(unsigned char)name[3];
}

void cpufreq_gov_init_t8122(struct cpufreq_gov *g, u32 cur_e, u32 cur_p, u32 present)
{
    static const struct cpufreq_gov_cluster t8122[CPUFREQ_GOV_CLUSTERS] = {
        [CPUFREQ_GOV_E] = {"E", cpufreq_gov_t8122_e_mhz, 1, 7, 3},
        [CPUFREQ_GOV_P] = {"P", cpufreq_gov_t8122_p_mhz, 1, 20, 4},
    };
    u32 cur[CPUFREQ_GOV_CLUSTERS] = {cur_e, cur_p};

    *g = (struct cpufreq_gov){0};
    for (u32 c = 0; c < CPUFREQ_GOV_CLUSTERS; c++) {
        g->cl[c] = t8122[c];
        /* a state off the ladder (register unreadable, firmware oddity) counts as the top:
           the first window then lowers it if the load allows */
        g->cur[c] = cur[c] >= g->cl[c].min_state && cur[c] <= g->cl[c].max_state
                        ? cur[c]
                        : g->cl[c].max_state;
        g->cap[c] = g->cl[c].max_state;
        g->load[c] = CPUFREQ_GOV_NO_LOAD;
    }
    g->present = present & ((1u << CPUFREQ_GOV_SENSORS) - 1);
    g->no_sensors = !g->present;
    g->failsafe = g->no_sensors;
    g->level = CPUFREQ_GOV_NORMAL;
}

u32 cpufreq_gov_mhz(const struct cpufreq_gov *g, u32 cluster, u32 state)
{
    if (cluster >= CPUFREQ_GOV_CLUSTERS || !state || state > g->cl[cluster].max_state)
        return 0;
    return g->cl[cluster].mhz[state];
}

u32 cpufreq_gov_cap(const struct cpufreq_gov *g, u32 cluster)
{
    const struct cpufreq_gov_cluster *cl = &g->cl[cluster];
    u32 cap = g->cap[cluster];

    if (g->critical)
        cap = cl->min_state;
    if (g->failsafe && cap > cl->failsafe_state)
        cap = cl->failsafe_state;
    if (cap < cl->min_state)
        cap = cl->min_state;
    if (cap > cl->max_state)
        cap = cl->max_state;
    return cap;
}

/* Lowest state whose frequency covers mhz (the top one if none does). */
static u32 state_for_mhz(const struct cpufreq_gov_cluster *cl, u64 mhz)
{
    for (u32 s = cl->min_state; s <= cl->max_state; s++)
        if (cl->mhz[s] >= mhz)
            return s;
    return cl->max_state;
}

u32 cpufreq_gov_load(struct cpufreq_gov *g, const u32 load_pm[CPUFREQ_GOV_CLUSTERS],
                     u32 target[CPUFREQ_GOV_CLUSTERS])
{
    u32 changed = 0;

    for (u32 c = 0; c < CPUFREQ_GOV_CLUSTERS; c++) {
        const struct cpufreq_gov_cluster *cl = &g->cl[c];
        u32 cap = cpufreq_gov_cap(g, c);
        u32 cur = g->cur[c];
        u32 l = load_pm[c];
        u32 want;

        g->load[c] = l;
        if (l == CPUFREQ_GOV_NO_LOAD) {
            want = cl->min_state;
        } else if (l >= CPUFREQ_GOV_UP_PM) {
            want = cap;
        } else {
            u64 need = ((u64)cl->mhz[cur] * l + CPUFREQ_GOV_TARGET_PM - 1) / CPUFREQ_GOV_TARGET_PM;
            want = state_for_mhz(cl, need);
        }
        if (want > cap)
            want = cap;
        if (want < cl->min_state)
            want = cl->min_state;

        u32 t = cur;
        if (want > cur) {
            t = want;
            g->low[c] = 0;
        } else if (want < cur) {
            if (cur > cap) {
                /* over the cap (thermal, fail safe): no waiting */
                t = want;
                g->low[c] = 0;
            } else if (++g->low[c] >= CPUFREQ_GOV_DOWN_HOLD) {
                t = want;
                g->low[c] = 0;
            }
        } else {
            g->low[c] = 0;
        }
        target[c] = t;
        if (t != cur)
            changed |= 1u << c;
    }
    return changed;
}

u32 cpufreq_gov_clamp(struct cpufreq_gov *g, u32 target[CPUFREQ_GOV_CLUSTERS])
{
    u32 changed = 0;

    for (u32 c = 0; c < CPUFREQ_GOV_CLUSTERS; c++) {
        u32 cap = cpufreq_gov_cap(g, c);
        target[c] = g->cur[c] > cap ? cap : g->cur[c];
        if (target[c] != g->cur[c])
            changed |= 1u << c;
    }
    return changed;
}

void cpufreq_gov_applied(struct cpufreq_gov *g, u32 cluster, u32 state)
{
    if (cluster < CPUFREQ_GOV_CLUSTERS)
        g->cur[cluster] = state;
}

u32 cpufreq_gov_thermal(struct cpufreq_gov *g, u32 ok, const s32 dc[CPUFREQ_GOV_SENSORS])
{
    struct cpufreq_gov_cluster *e = &g->cl[CPUFREQ_GOV_E], *p = &g->cl[CPUFREQ_GOV_P];
    enum cpufreq_gov_level old_level = g->level;
    bool old_failsafe = g->failsafe;
    u32 old_cap_e = cpufreq_gov_cap(g, CPUFREQ_GOV_E),
        old_cap_p = cpufreq_gov_cap(g, CPUFREQ_GOV_P);
    u32 ev = 0;

    g->samples++;
    ok &= g->present;
    g->ok = ok;
    g->hottest_dc = 0;
    g->hottest = 0;
    for (u32 i = 0; i < CPUFREQ_GOV_SENSORS; i++) {
        if (!(ok & (1u << i)))
            continue;
        g->dc[i] = dc[i];
        if (dc[i] > g->hottest_dc) {
            g->hottest_dc = dc[i];
            g->hottest = i;
        }
    }

    /* every sensor that answered at start must answer now */
    bool bad = g->no_sensors || ok != g->present;
    if (bad) {
        g->good_cycles = 0;
        if (++g->bad_cycles >= CPUFREQ_GOV_FAIL_CYCLES)
            g->failsafe = true;
    } else {
        g->bad_cycles = 0;
        if (g->failsafe && ++g->good_cycles >= CPUFREQ_GOV_GOOD_CYCLES) {
            g->failsafe = false;
            g->stop_streak = 0;
        }
    }
    if (g->no_sensors)
        g->failsafe = true;

    s32 hot = g->hottest_dc;
    if (hot >= CPUFREQ_GOV_CRITICAL_DC)
        g->critical = true;
    else if (g->critical && !bad && hot < CPUFREQ_GOV_CRIT_RELEASE_DC)
        g->critical = false; /* a cycle that could not see every sensor never releases */

    if (g->critical) {
        g->level = CPUFREQ_GOV_CRITICAL;
        g->cap[CPUFREQ_GOV_E] = e->min_state;
        g->cap[CPUFREQ_GOV_P] = p->min_state;
    } else if (hot >= CPUFREQ_GOV_CONTROL_DC) {
        g->level = CPUFREQ_GOV_CONTROL;
        u32 *ce = &g->cap[CPUFREQ_GOV_E], *cp = &g->cap[CPUFREQ_GOV_P];
        bool p_at_floor = *cp <= p->min_state;
        *cp = *cp > p->min_state + CPUFREQ_GOV_P_CONTROL_STEP ? *cp - CPUFREQ_GOV_P_CONTROL_STEP
                                                              : p->min_state;
        if (*ce > CPUFREQ_GOV_E_CONTROL_CAP)
            *ce = CPUFREQ_GOV_E_CONTROL_CAP;
        else if (p_at_floor && *ce > e->min_state)
            (*ce)--;
    } else if (hot >= CPUFREQ_GOV_RELEASE_DC || bad) {
        /* inside the hysteresis band, or blind to a sensor: hold */
        g->level = CPUFREQ_GOV_HOLD;
    } else {
        g->level = CPUFREQ_GOV_NORMAL;
        for (u32 c = 0; c < CPUFREQ_GOV_CLUSTERS; c++)
            if (g->cap[c] < g->cl[c].max_state)
                g->cap[c]++;
    }

    if (g->level != old_level)
        ev |= CPUFREQ_GOV_EV_LEVEL;
    if (g->failsafe != old_failsafe)
        ev |= CPUFREQ_GOV_EV_FAILSAFE;
    if (cpufreq_gov_cap(g, CPUFREQ_GOV_E) != old_cap_e ||
        cpufreq_gov_cap(g, CPUFREQ_GOV_P) != old_cap_p)
        ev |= CPUFREQ_GOV_EV_CAP;
    return ev;
}

bool cpufreq_gov_read_due(struct cpufreq_gov *g)
{
    if (!g->pause)
        return true;
    g->pause--;
    return false;
}

bool cpufreq_gov_read_done(struct cpufreq_gov *g, bool slow, u32 *pause_cycles)
{
    if (!slow && g->bad_cycles < CPUFREQ_GOV_STOP_BAD_CYCLES)
        return false;
    u32 pause = CPUFREQ_GOV_PAUSE_CYCLES;
    for (u32 i = 0; i < g->stop_streak && pause < CPUFREQ_GOV_MAX_PAUSE; i++)
        pause *= 2;
    if (pause > CPUFREQ_GOV_MAX_PAUSE)
        pause = CPUFREQ_GOV_MAX_PAUSE;
    g->pause = pause;
    g->stop_streak++;
    g->stops++;
    g->failsafe = true;
    g->good_cycles = 0;
    g->bad_cycles = 0; /* counted afresh once the reads resume */
    if (pause_cycles)
        *pause_cycles = pause;
    return true;
}

u32 cpufreq_gov_busy_pm(u64 idle_prev, u64 idle_now, u64 window)
{
    if (!window || idle_now < idle_prev)
        return 0; /* no window, or a counter that went back: call it idle (lower clocks) */
    u64 idle = idle_now - idle_prev;
    if (idle >= window)
        return 0;
    return (u32)((window - idle) * 1000 / window);
}

/*
 * IEEE-754 binary32 -> deci-Celsius without the FPU (m1n1 EL2 code avoids FP). Same idea
 * as Glass drivers/AppleCpuFreqPep/AppleCpuFreqCore.c AppleCpuFreqSmcFloatBitsToDeciC
 * (aurora-silicon/Glass ba7ea4b, MIT); written here for this range check.
 */
bool cpufreq_gov_float_to_dc(u32 bits, s32 *dc)
{
    u32 exp = (bits >> 23) & 0xff;

    if (bits >> 31 || exp < 127 || exp > 134) /* negative, < 1.0, >= 256.0, NaN/inf */
        return false;
    u64 sig = (1ull << 23) | (bits & 0x7fffffu);
    u64 deci = (((sig * 10) << (exp - 127)) + (1ull << 22)) >> 23; /* rounded */
    if (deci < 50 || deci > 1350)
        return false;
    *dc = (s32)deci;
    return true;
}

const char *cpufreq_gov_level_name(enum cpufreq_gov_level level)
{
    switch (level) {
        case CPUFREQ_GOV_NORMAL:
            return "normal";
        case CPUFREQ_GOV_HOLD:
            return "hold";
        case CPUFREQ_GOV_CONTROL:
            return "control";
        case CPUFREQ_GOV_CRITICAL:
            return "critical";
        default:
            return "?";
    }
}
