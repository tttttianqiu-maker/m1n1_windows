/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../src/poweroff_proto.h"

#define KEY(a, b, c, d) (((u32)(a) << 24) | ((u32)(b) << 16) | ((u32)(c) << 8) | (u32)(d))

/* A model of the SMC + PMU that records every access in order. */
struct op {
    char kind; /* 'S' smc write, 'R' pmu read, 'W' pmu write, 'D' delay */
    u32 key;   /* SMC key or PMU register */
    u32 val;   /* SMC value (LE bytes) / PMU byte / delay ms */
    u32 size;
};
struct model {
    struct op ops[32];
    int n;
    u8 pmu[0x10000];
    int fail_at; /* index of the access that fails, -1 none */
};

static int rec(struct model *m, char kind, u32 key, u32 val, u32 size)
{
    assert(m->n < 32);
    m->ops[m->n] = (struct op){kind, key, val, size};
    return m->n++ == m->fail_at ? -1 : 0;
}
static int m_smc_write(void *ctx, u32 key, const void *buf, u32 size)
{
    const u8 *b = buf;
    u32 v = 0;
    for (u32 i = 0; i < size; i++)
        v |= (u32)b[i] << (8 * i);
    return rec(ctx, 'S', key, v, size);
}
static int m_pmu_read(void *ctx, u16 reg, u8 *val)
{
    struct model *m = ctx;
    *val = m->pmu[reg];
    return rec(m, 'R', reg, *val, 1);
}
static int m_pmu_write(void *ctx, u16 reg, u8 val)
{
    struct model *m = ctx;
    int r = rec(m, 'W', reg, val, 1);
    if (!r)
        m->pmu[reg] = val;
    return r;
}
static void m_delay(void *ctx, u32 ms)
{
    rec(ctx, 'D', 0, ms, 0);
}

static struct model model;
static struct poweroff_ops ops = {&model, m_smc_write, m_pmu_read, m_pmu_write, m_delay};

static void reset(int fail_at)
{
    memset(&model, 0, sizeof(model));
    model.fail_at = fail_at;
    model.pmu[POWEROFF_PMU_BOOT_STAGE] = 0x2f; /* BOOT_STAGE_IBOOT_DONE */
    model.pmu[POWEROFF_PMU_SHUTDOWN_FLAG] = 0x41;
}

static void test_constants_are_the_linux_ones(void)
{
    assert(POWEROFF_SMC_KEY_MBSE == KEY('M', 'B', 'S', 'E'));
    assert(POWEROFF_SMC_KEY_NTAP == KEY('N', 'T', 'A', 'P'));
    assert(POWEROFF_MBSE_OFFW == KEY('o', 'f', 'f', 'w'));
    assert(POWEROFF_MBSE_OFF1 == KEY('o', 'f', 'f', '1'));
    /* t8122.dtsi: boot-stage@f701, shutdown-flag@f70f,3 bits <3 1> */
    assert(POWEROFF_PMU_BOOT_STAGE == 0xf701 && POWEROFF_PMU_SHUTDOWN_FLAG == 0xf70f);
    assert(POWEROFF_PMU_SHUTDOWN_FLAG_BIT == 3 && POWEROFF_BOOT_STAGE_SHUTDOWN == 0);
    assert(POWEROFF_OFF1_WAIT_MS == 100);
}

static void test_linux_order(void)
{
    struct poweroff_result res;

    reset(-1);
    assert(!poweroff_sequence(&ops, &res));
    /* returning at all means the model did not turn off */
    assert(res.failed == POWEROFF_STEP_STILL_RUNNING && res.soft_failures == 0);
    const struct op want[] = {
        {'S', POWEROFF_SMC_KEY_MBSE, POWEROFF_MBSE_OFFW, 4}, /* reboot notifier */
        {'W', 0xf701, 0x00, 1},                              /* boot_stage = shutdown */
        {'R', 0xf70f, 0x41, 1},                              /* bit cell: RMW */
        {'W', 0xf70f, 0x49, 1},                              /* only bit 3 set */
        {'S', POWEROFF_SMC_KEY_NTAP, 0, 1},                  /* apple_smc_enter_atomic */
        {'S', POWEROFF_SMC_KEY_MBSE, POWEROFF_MBSE_OFF1, 4}, /* power_off */
        {'D', 0, 100, 0},
    };
    assert(model.n == (int)(sizeof(want) / sizeof(want[0])));
    for (int i = 0; i < model.n; i++) {
        assert(model.ops[i].kind == want[i].kind && model.ops[i].key == want[i].key);
        assert(model.ops[i].val == want[i].val && model.ops[i].size == want[i].size);
    }
    assert(res.flag_before == 0x41 && res.flag_after == 0x49);
}

static void test_flag_already_set_is_kept(void)
{
    struct poweroff_result res;

    reset(-1);
    model.pmu[POWEROFF_PMU_SHUTDOWN_FLAG] = 0xff;
    poweroff_sequence(&ops, &res);
    assert(res.flag_before == 0xff && res.flag_after == 0xff);
}

static int count(char kind, u32 key, u32 val)
{
    int c = 0;
    for (int i = 0; i < model.n; i++)
        c += model.ops[i].kind == kind && model.ops[i].key == key && model.ops[i].val == val;
    return c;
}

static void test_soft_failures_go_on(void)
{
    struct poweroff_result res;

    /* offw (0), boot_stage (1), NTAP (4) failing are logged only, as in Linux */
    for (int at = 0; at < 5; at++) {
        if (at == 2 || at == 3)
            continue;
        reset(at);
        poweroff_sequence(&ops, &res);
        assert(res.failed == POWEROFF_STEP_STILL_RUNNING);
        assert(res.soft_failures != 0);
        assert(count('S', POWEROFF_SMC_KEY_MBSE, POWEROFF_MBSE_OFF1) == 1);
    }
    reset(0);
    poweroff_sequence(&ops, &res);
    assert(res.soft_failures == 1u << POWEROFF_STEP_OFFW);
    reset(1);
    poweroff_sequence(&ops, &res);
    assert(res.soft_failures == 1u << POWEROFF_STEP_BOOT_STAGE);
    reset(4);
    poweroff_sequence(&ops, &res);
    assert(res.soft_failures == 1u << POWEROFF_STEP_NTAP);
}

static void test_no_off1_without_the_pmu_flag(void)
{
    struct poweroff_result res;

    /* "Without this, the device will just reboot": no off1 unless the flag is written */
    reset(2);
    assert(!poweroff_sequence(&ops, &res));
    assert(res.failed == POWEROFF_STEP_FLAG_READ);
    assert(count('S', POWEROFF_SMC_KEY_MBSE, POWEROFF_MBSE_OFF1) == 0);
    assert(count('S', POWEROFF_SMC_KEY_NTAP, 0) == 0);

    reset(3);
    assert(!poweroff_sequence(&ops, &res));
    assert(res.failed == POWEROFF_STEP_FLAG_WRITE);
    assert(count('S', POWEROFF_SMC_KEY_MBSE, POWEROFF_MBSE_OFF1) == 0);
    assert(model.pmu[POWEROFF_PMU_SHUTDOWN_FLAG] == 0x41);
}

static void test_off1_refused(void)
{
    struct poweroff_result res;

    reset(5);
    assert(!poweroff_sequence(&ops, &res));
    assert(res.failed == POWEROFF_STEP_OFF1);
    assert(model.n == 6); /* no delay after a refused off1 */
    assert(!strcmp(poweroff_step_name(res.failed), "MBSE=off1"));
}

int main(void)
{
    test_constants_are_the_linux_ones();
    test_linux_order();
    test_flag_already_set_is_kept();
    test_soft_failures_go_on();
    test_no_off1_without_the_pmu_flag();
    test_off1_refused();
    printf("poweroff_proto_test: ok\n");
    return 0;
}
