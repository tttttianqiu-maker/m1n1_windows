/* SPDX-License-Identifier: MIT */
/* Host tests for the J613 CPU governor decisions (src/cpufreq_gov.c). */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../src/cpufreq_gov.h"

#define E   CPUFREQ_GOV_E
#define P   CPUFREQ_GOV_P
#define ALL ((1u << CPUFREQ_GOV_SENSORS) - 1)
#define NOL CPUFREQ_GOV_NO_LOAD

/* float bits for a temperature (the host has an FPU; m1n1 does not use it) */
static u32 fbits(float f)
{
    u32 b;
    memcpy(&b, &f, sizeof(b));
    return b;
}

static void all_at(s32 dc_value, s32 dc[CPUFREQ_GOV_SENSORS])
{
    for (int i = 0; i < CPUFREQ_GOV_SENSORS; i++)
        dc[i] = dc_value;
}

/* one load window, applying what the governor asks for like hv_cpufreq.c does */
static u32 window(struct cpufreq_gov *g, u32 le, u32 lp)
{
    u32 load[2] = {le, lp}, t[2];
    u32 ch = cpufreq_gov_load(g, load, t);
    for (u32 c = 0; c < 2; c++) {
        assert((t[c] >= g->cl[c].min_state && t[c] <= cpufreq_gov_cap(g, c)) || t[c] == g->cur[c]);
        if (ch & (1u << c))
            cpufreq_gov_applied(g, c, t[c]);
        else
            assert(t[c] == g->cur[c]);
    }
    return ch;
}

static u32 thermal(struct cpufreq_gov *g, u32 ok, s32 dc_value)
{
    s32 dc[CPUFREQ_GOV_SENSORS];
    u32 t[2];
    all_at(dc_value, dc);
    u32 ev = cpufreq_gov_thermal(g, ok, dc);
    u32 ch = cpufreq_gov_clamp(g, t);
    for (u32 c = 0; c < 2; c++)
        if (ch & (1u << c))
            cpufreq_gov_applied(g, c, t[c]);
    return ev;
}

static void test_tables(void)
{
    struct cpufreq_gov g;
    cpufreq_gov_init_t8122(&g, 5, 6, ALL);
    /* the fixed defaults of `j613 cpu fixed` (m1n1 364e33d) and the ladder tops */
    assert(cpufreq_gov_mhz(&g, E, 5) == 2268);
    assert(cpufreq_gov_mhz(&g, P, 6) == 2172);
    assert(cpufreq_gov_mhz(&g, E, 7) == 2748);
    assert(cpufreq_gov_mhz(&g, P, 20) == 4056);
    assert(cpufreq_gov_mhz(&g, E, 1) == 744);
    assert(cpufreq_gov_mhz(&g, P, 1) == 696);
    assert(cpufreq_gov_mhz(&g, E, 8) == 0);
    assert(cpufreq_gov_mhz(&g, P, 0) == 0);
    assert(cpufreq_gov_mhz(&g, 2, 1) == 0);
    for (u32 s = 2; s <= 7; s++)
        assert(cpufreq_gov_t8122_e_mhz[s] > cpufreq_gov_t8122_e_mhz[s - 1]);
    for (u32 s = 2; s <= 20; s++)
        assert(cpufreq_gov_t8122_p_mhz[s] > cpufreq_gov_t8122_p_mhz[s - 1]);
    assert(cpufreq_gov_key(cpufreq_gov_t8122_keys[0]) ==
           (('T' << 24) | ('e' << 16) | ('0' << 8) | '5'));
    assert(cpufreq_gov_key("Tp0r") == (('T' << 24) | ('p' << 16) | ('0' << 8) | 'r'));
    assert(!strcmp(cpufreq_gov_level_name(CPUFREQ_GOV_CRITICAL), "critical"));
    assert(cpufreq_gov_cap(&g, E) == 7 && cpufreq_gov_cap(&g, P) == 20);
    assert(!g.failsafe);
}

static void test_init_off_ladder_state(void)
{
    struct cpufreq_gov g;
    cpufreq_gov_init_t8122(&g, 0, 31, ALL);
    assert(g.cur[E] == 7 && g.cur[P] == 20);
    /* idle lowers it after the hold */
    for (int i = 0; i < CPUFREQ_GOV_DOWN_HOLD; i++)
        window(&g, 0, 0);
    assert(g.cur[E] == 1 && g.cur[P] == 1);
}

static void test_float(void)
{
    s32 dc = 0;
    assert(cpufreq_gov_float_to_dc(fbits(45.0f), &dc) && dc == 450);
    assert(cpufreq_gov_float_to_dc(fbits(95.04f), &dc) && dc == 950);
    assert(cpufreq_gov_float_to_dc(fbits(104.96f), &dc) && dc == 1050);
    assert(cpufreq_gov_float_to_dc(fbits(5.0f), &dc) && dc == 50);
    assert(cpufreq_gov_float_to_dc(fbits(135.0f), &dc) && dc == 1350);
    assert(cpufreq_gov_float_to_dc(fbits(37.25f), &dc) && dc == 373); /* 372.5 rounds up */
    dc = 7;
    assert(!cpufreq_gov_float_to_dc(fbits(4.9f), &dc));
    assert(!cpufreq_gov_float_to_dc(fbits(135.1f), &dc));
    assert(!cpufreq_gov_float_to_dc(fbits(0.0f), &dc));
    assert(!cpufreq_gov_float_to_dc(fbits(-40.0f), &dc));
    assert(!cpufreq_gov_float_to_dc(fbits(300.0f), &dc));
    assert(!cpufreq_gov_float_to_dc(0x7fc00000u, &dc)); /* NaN */
    assert(!cpufreq_gov_float_to_dc(0x7f800000u, &dc)); /* inf */
    assert(!cpufreq_gov_float_to_dc(0x00000001u, &dc)); /* denormal */
    assert(!cpufreq_gov_float_to_dc(0x0000004bu, &dc)); /* an integer key read as float */
    assert(dc == 7);                                    /* untouched on failure */
}

static void test_busy(void)
{
    assert(cpufreq_gov_busy_pm(0, 0, 1000) == 1000);
    assert(cpufreq_gov_busy_pm(100, 600, 1000) == 500);
    assert(cpufreq_gov_busy_pm(100, 1100, 1000) == 0);
    assert(cpufreq_gov_busy_pm(100, 5000, 1000) == 0); /* runs ahead: clamped */
    assert(cpufreq_gov_busy_pm(500, 100, 1000) == 0);  /* backwards: idle */
    assert(cpufreq_gov_busy_pm(0, 0, 0) == 0);
    assert(cpufreq_gov_busy_pm(0, 1, 1000) == 999);
    /* 24 MHz counter, 50 ms window, no overflow on large counters */
    u64 w = 24000000ull / 20, base = 0xffffffff00000000ull;
    assert(cpufreq_gov_busy_pm(base, base + w / 4, w) == 750);
}

static void test_load_up_and_down(void)
{
    struct cpufreq_gov g;
    cpufreq_gov_init_t8122(&g, 5, 6, ALL);

    /* busy P core: straight to the top, E idle drops only after the hold */
    assert(window(&g, 0, 1000) == (1u << P));
    assert(g.cur[P] == 20 && g.cur[E] == 5);
    window(&g, 0, 1000);
    assert(window(&g, 0, 1000) == (1u << E)); /* third low window for E */
    assert(g.cur[E] == 1 && g.cur[P] == 20);

    /* load just under UP at the top: the proportional target stays at the top */
    assert(window(&g, 0, CPUFREQ_GOV_UP_PM - 1) == 0);
    assert(g.cur[P] == 20);

    /* half load at 4056 MHz: 4056 * 500 / 700 = 2898 -> P10 (2988), after the hold */
    assert(window(&g, 0, 500) == 0);
    assert(window(&g, 0, 500) == 0);
    assert(window(&g, 0, 500) == (1u << P));
    assert(g.cur[P] == 10);

    /* a busy window in between resets the hold */
    window(&g, 0, 100);
    window(&g, 0, 100);
    window(&g, 0, 950);
    assert(g.cur[P] == 20);
    window(&g, 0, 100);
    window(&g, 0, 100);
    assert(g.cur[P] == 20);
    window(&g, 0, 100);
    /* 4056 * 100 / 700 = 580 -> P1 */
    assert(g.cur[P] == 1);

    /* moderate rise from the bottom goes up at once, proportionally */
    /* at 696 MHz, 800 per mille: 696 * 800 / 700 = 796 -> P2 (1092) */
    assert(window(&g, 0, 800) == (1u << P));
    assert(g.cur[P] == 2);
    /* E: 744 MHz at 750 per mille -> 798 -> E2 */
    assert(window(&g, 750, 800) & (1u << E));
    assert(g.cur[E] == 2);
}

static void test_load_no_cpus(void)
{
    struct cpufreq_gov g;
    cpufreq_gov_init_t8122(&g, 5, 6, ALL);
    window(&g, NOL, 1000);
    window(&g, NOL, 1000);
    window(&g, NOL, 1000);
    assert(g.cur[E] == 1); /* a cluster with no guest CPU sits at the bottom */
    assert(g.cur[P] == 20);
    assert(g.load[E] == NOL);
}

static void test_thermal_control_and_release(void)
{
    struct cpufreq_gov g;
    cpufreq_gov_init_t8122(&g, 5, 6, ALL);
    window(&g, 1000, 1000);
    assert(g.cur[E] == 7 && g.cur[P] == 20);

    /* cool: nothing changes */
    assert(thermal(&g, ALL, 700) == 0);
    assert(g.level == CPUFREQ_GOV_NORMAL);

    /* 95 C: P cap -2, E cap 3, applied at once by the clamp */
    u32 ev = thermal(&g, ALL, 950);
    assert(ev & CPUFREQ_GOV_EV_LEVEL && ev & CPUFREQ_GOV_EV_CAP);
    assert(g.level == CPUFREQ_GOV_CONTROL);
    assert(cpufreq_gov_cap(&g, P) == 18 && cpufreq_gov_cap(&g, E) == 3);
    assert(g.cur[P] == 18 && g.cur[E] == 3);
    /* full load cannot go over the cap */
    window(&g, 1000, 1000);
    assert(g.cur[P] == 18 && g.cur[E] == 3);

    /* stays hot: P keeps stepping down, E stays at 3 */
    thermal(&g, ALL, 960);
    thermal(&g, ALL, 970);
    assert(cpufreq_gov_cap(&g, P) == 14 && cpufreq_gov_cap(&g, E) == 3);

    /* one sensor alone is enough */
    s32 dc[CPUFREQ_GOV_SENSORS];
    all_at(600, dc);
    dc[4] = 955; /* Tp0b */
    cpufreq_gov_thermal(&g, ALL, dc);
    assert(g.hottest == 4 && g.hottest_dc == 955);
    assert(cpufreq_gov_cap(&g, P) == 12);

    /* hysteresis band 93..95: held */
    assert(thermal(&g, ALL, 940) & CPUFREQ_GOV_EV_LEVEL);
    assert(g.level == CPUFREQ_GOV_HOLD);
    thermal(&g, ALL, 930);
    assert(cpufreq_gov_cap(&g, P) == 12 && cpufreq_gov_cap(&g, E) == 3);

    /* below 93: one state per sample back up */
    thermal(&g, ALL, 929);
    assert(g.level == CPUFREQ_GOV_NORMAL);
    assert(cpufreq_gov_cap(&g, P) == 13 && cpufreq_gov_cap(&g, E) == 4);
    for (int i = 0; i < 20; i++)
        thermal(&g, ALL, 600);
    assert(cpufreq_gov_cap(&g, P) == 20 && cpufreq_gov_cap(&g, E) == 7);
    /* the clocks follow the load again, not the cap */
    assert(g.cur[P] == 12);
    window(&g, 1000, 1000);
    assert(g.cur[P] == 20 && g.cur[E] == 7);
}

static void test_thermal_p_floor_then_e(void)
{
    struct cpufreq_gov g;
    cpufreq_gov_init_t8122(&g, 5, 6, ALL);
    for (int i = 0; i < 10; i++)
        thermal(&g, ALL, 1000);
    assert(cpufreq_gov_cap(&g, P) == 1 && cpufreq_gov_cap(&g, E) == 3);
    thermal(&g, ALL, 1000);
    assert(cpufreq_gov_cap(&g, E) == 2);
    thermal(&g, ALL, 1000);
    thermal(&g, ALL, 1000);
    assert(cpufreq_gov_cap(&g, E) == 1 && cpufreq_gov_cap(&g, P) == 1);
    assert(g.level == CPUFREQ_GOV_CONTROL && !g.critical);
}

static void test_thermal_critical(void)
{
    struct cpufreq_gov g;
    cpufreq_gov_init_t8122(&g, 5, 6, ALL);
    window(&g, 1000, 1000);

    assert(thermal(&g, ALL, 1050) & CPUFREQ_GOV_EV_LEVEL);
    assert(g.critical && g.level == CPUFREQ_GOV_CRITICAL);
    assert(g.cur[E] == 1 && g.cur[P] == 1);
    window(&g, 1000, 1000);
    assert(g.cur[E] == 1 && g.cur[P] == 1);

    /* 104.9 C .. 100 C: still critical (hysteresis to 100 C) */
    thermal(&g, ALL, 1040);
    thermal(&g, ALL, 1000);
    assert(g.critical);
    /* < 100 C: out of critical, but 99 C is still control (caps at the bottom) */
    thermal(&g, ALL, 990);
    assert(!g.critical && g.level == CPUFREQ_GOV_CONTROL);
    assert(cpufreq_gov_cap(&g, P) == 1 && cpufreq_gov_cap(&g, E) == 1);
    /* cooled: climb back one state per sample */
    thermal(&g, ALL, 800);
    assert(cpufreq_gov_cap(&g, P) == 2 && cpufreq_gov_cap(&g, E) == 2);
}

static void test_failsafe_on_read_failures(void)
{
    struct cpufreq_gov g;
    cpufreq_gov_init_t8122(&g, 5, 6, ALL);
    window(&g, 1000, 1000);

    /* one bad cycle: hold, not yet fail safe */
    u32 ev = thermal(&g, ALL & ~(1u << 2), 600);
    assert(!g.failsafe && g.level == CPUFREQ_GOV_HOLD && !(ev & CPUFREQ_GOV_EV_FAILSAFE));
    assert(g.cur[P] == 20);
    /* second in a row: fail safe -> E 3 / P 4 at once */
    ev = thermal(&g, 0, 0);
    assert(g.failsafe && ev & CPUFREQ_GOV_EV_FAILSAFE);
    assert(g.cur[E] == 3 && g.cur[P] == 4);
    window(&g, 1000, 1000);
    assert(g.cur[E] == 3 && g.cur[P] == 4);
    /* a bad cycle never raises caps */
    thermal(&g, 0, 0);
    assert(g.level == CPUFREQ_GOV_HOLD);

    /* two good cycles are not enough, the third lifts it */
    thermal(&g, ALL, 600);
    thermal(&g, ALL, 600);
    assert(g.failsafe);
    ev = thermal(&g, ALL, 600);
    assert(!g.failsafe && ev & CPUFREQ_GOV_EV_FAILSAFE);
    window(&g, 1000, 1000);
    assert(g.cur[E] == 7 && g.cur[P] == 20);

    /* good / bad alternating never lifts a fail safe once it is on */
    thermal(&g, 0, 0);
    thermal(&g, 0, 0);
    assert(g.failsafe);
    for (int i = 0; i < 10; i++) {
        thermal(&g, ALL, 600);
        thermal(&g, ALL, 600);
        thermal(&g, 0, 0);
    }
    assert(g.failsafe);
}

static void test_failsafe_hot_sensor_in_bad_cycle(void)
{
    struct cpufreq_gov g;
    cpufreq_gov_init_t8122(&g, 5, 6, ALL);
    /* a sensor that answers hot still throttles even when another is missing */
    s32 dc[CPUFREQ_GOV_SENSORS];
    all_at(0, dc);
    dc[3] = 1060;
    cpufreq_gov_thermal(&g, 1u << 3, dc);
    assert(g.critical && cpufreq_gov_cap(&g, P) == 1);
    /* a blind cycle never releases critical, even though what it sees is cool */
    dc[3] = 500;
    cpufreq_gov_thermal(&g, 1u << 3, dc);
    assert(g.critical);
    cpufreq_gov_thermal(&g, ALL, dc);
    all_at(500, dc);
    cpufreq_gov_thermal(&g, ALL, dc);
    assert(!g.critical);
}

static void test_failsafe_without_sensors(void)
{
    struct cpufreq_gov g;
    cpufreq_gov_init_t8122(&g, 5, 6, 0);
    assert(g.failsafe && g.no_sensors);
    window(&g, 1000, 1000);
    assert(g.cur[E] == 3 && g.cur[P] == 4);
    for (int i = 0; i < 10; i++)
        thermal(&g, ALL, 500); /* values for sensors that never answered are ignored */
    assert(g.failsafe && g.ok == 0);
    window(&g, 1000, 1000);
    assert(g.cur[E] == 3 && g.cur[P] == 4);
}

static void test_partial_sensor_set(void)
{
    struct cpufreq_gov g;
    /* only the P sensors answered at start: those must keep answering */
    u32 present = 0x3cu;
    cpufreq_gov_init_t8122(&g, 5, 6, present);
    assert(!g.failsafe);
    thermal(&g, present, 600);
    thermal(&g, ALL, 600); /* extra bits are ignored */
    assert(!g.failsafe && g.ok == present);
    thermal(&g, present & ~0x4u, 600);
    thermal(&g, present & ~0x4u, 600);
    assert(g.failsafe);
}

/* one thermal period the way hv_cpufreq.c runs it; returns true when it read */
static bool period(struct cpufreq_gov *g, u32 ok, s32 t, bool slow, bool *stopped)
{
    *stopped = false;
    if (!cpufreq_gov_read_due(g))
        return false;
    thermal(g, ok, t);
    u32 pause = 0;
    *stopped = cpufreq_gov_read_done(g, slow, &pause);
    if (*stopped) {
        u32 target[CPUFREQ_GOV_CLUSTERS];
        u32 changed = cpufreq_gov_clamp(g, target);
        for (u32 c = 0; c < CPUFREQ_GOV_CLUSTERS; c++)
            if (changed & (1u << c))
                cpufreq_gov_applied(g, c, target[c]);
        assert(pause == g->pause);
    }
    return true;
}

static void test_slow_read_pauses_then_recovers(void)
{
    struct cpufreq_gov g;
    bool stopped;
    cpufreq_gov_init_t8122(&g, 5, 6, ALL);
    window(&g, 1000, 1000);
    assert(g.cur[P] == 20);

    /* a fast clean read changes nothing */
    assert(period(&g, ALL, 600, false, &stopped) && !stopped && !g.failsafe);
    /* a slow read with good values: fail safe at once, reads paused 30 periods */
    assert(period(&g, ALL, 600, true, &stopped) && stopped);
    assert(g.failsafe && g.pause == CPUFREQ_GOV_PAUSE_CYCLES && g.stops == 1);
    assert(g.cur[E] == 3 && g.cur[P] == 4);
    for (u32 i = 0; i < CPUFREQ_GOV_PAUSE_CYCLES; i++) {
        assert(!period(&g, ALL, 600, false, &stopped));
        window(&g, 1000, 1000);
        assert(g.cur[E] == 3 && g.cur[P] == 4); /* the pause holds the fail safe */
    }
    /* reads resume: GOOD_CYCLES clean ones lift it */
    for (u32 i = 0; i < CPUFREQ_GOV_GOOD_CYCLES; i++) {
        assert(g.failsafe);
        assert(period(&g, ALL, 600, false, &stopped) && !stopped);
    }
    assert(!g.failsafe && g.stop_streak == 0);
    window(&g, 1000, 1000);
    assert(g.cur[E] == 7 && g.cur[P] == 20);
}

static void test_bad_cycles_pause_with_backoff(void)
{
    struct cpufreq_gov g;
    bool stopped;
    u32 expect = CPUFREQ_GOV_PAUSE_CYCLES;
    cpufreq_gov_init_t8122(&g, 5, 6, ALL);

    for (u32 stop = 1; stop <= 6; stop++) {
        /* STOP_BAD_CYCLES failed reads in a row -> a pause */
        for (u32 i = 1; i <= CPUFREQ_GOV_STOP_BAD_CYCLES; i++) {
            assert(period(&g, 0, 0, false, &stopped));
            assert(stopped == (i == CPUFREQ_GOV_STOP_BAD_CYCLES));
            assert(g.failsafe || i < CPUFREQ_GOV_FAIL_CYCLES);
        }
        assert(g.pause == expect && g.stops == stop && g.bad_cycles == 0);
        while (g.pause)
            assert(!period(&g, ALL, 600, false, &stopped));
        expect = expect * 2 > CPUFREQ_GOV_MAX_PAUSE ? CPUFREQ_GOV_MAX_PAUSE : expect * 2;
    }
    assert(g.pause == 0 && expect == CPUFREQ_GOV_MAX_PAUSE);

    /* sensors back: the fail safe lifts and the back-off starts over */
    for (u32 i = 0; i < CPUFREQ_GOV_GOOD_CYCLES; i++)
        period(&g, ALL, 600, false, &stopped);
    assert(!g.failsafe && g.stop_streak == 0);
    period(&g, ALL, 600, true, &stopped);
    assert(stopped && g.pause == CPUFREQ_GOV_PAUSE_CYCLES);
}

static void test_good_slow_reads_never_lift(void)
{
    struct cpufreq_gov g;
    bool stopped;
    cpufreq_gov_init_t8122(&g, 5, 6, ALL);
    /* every read clean but slow: fail safe on through every pause */
    for (int i = 0; i < 2000; i++) {
        period(&g, ALL, 600, true, &stopped);
        assert(g.failsafe);
        assert(cpufreq_gov_cap(&g, E) <= 3 && cpufreq_gov_cap(&g, P) <= 4);
    }
    assert(g.stops > 1 && g.stop_streak == g.stops);
}

static void test_hot_read_while_stopping(void)
{
    struct cpufreq_gov g;
    bool stopped;
    cpufreq_gov_init_t8122(&g, 5, 6, ALL);
    window(&g, 1000, 1000);
    /* a slow read that saw >= 105 C still goes critical before the pause */
    period(&g, ALL, 1060, true, &stopped);
    assert(stopped && g.critical && g.cur[E] == 1 && g.cur[P] == 1);
    while (g.pause)
        period(&g, ALL, 500, false, &stopped);
    assert(g.critical); /* nothing read during the pause releases it */
    period(&g, ALL, 500, false, &stopped);
    assert(!g.critical && g.failsafe);
}

/* a long mixed run: the cap is never exceeded after any thermal sample */
static void test_cap_invariant(void)
{
    struct cpufreq_gov g;
    cpufreq_gov_init_t8122(&g, 5, 6, ALL);
    u32 seed = 12345;
    for (int i = 0; i < 20000; i++) {
        seed = seed * 1103515245u + 12345u;
        u32 r = seed >> 8;
        if (i % 40 == 0) {
            s32 t = 600 + (s32)(r % 500); /* 60 .. 110 C */
            u32 ok = (r & 0x700) == 0x700 ? 0 : ALL;
            thermal(&g, ok, t);
            for (u32 c = 0; c < 2; c++)
                assert(g.cur[c] <= cpufreq_gov_cap(&g, c));
            if (t >= 1050 && ok)
                assert(g.cur[E] == 1 && g.cur[P] == 1);
        } else {
            window(&g, r % 1001, (r >> 10) % 1001);
            for (u32 c = 0; c < 2; c++) {
                assert(g.cur[c] >= g.cl[c].min_state);
                assert(g.cur[c] <= cpufreq_gov_cap(&g, c));
            }
        }
    }
}

int main(void)
{
    test_tables();
    test_init_off_ladder_state();
    test_float();
    test_busy();
    test_load_up_and_down();
    test_load_no_cpus();
    test_thermal_control_and_release();
    test_thermal_p_floor_then_e();
    test_thermal_critical();
    test_failsafe_on_read_failures();
    test_failsafe_hot_sensor_in_bad_cycle();
    test_failsafe_without_sensors();
    test_partial_sensor_set();
    test_slow_read_pauses_then_recovers();
    test_bad_cycles_pause_with_backoff();
    test_good_slow_reads_never_lift();
    test_hot_read_while_stopping();
    test_cap_invariant();
    puts("cpufreq_gov_test: ok");
    return 0;
}
