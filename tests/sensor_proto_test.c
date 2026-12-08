#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../src/sensor_proto.h"

static u32 fbits(float f)
{
    u32 b;
    memcpy(&b, &f, 4);
    return b;
}

static void test_layout(void)
{
    assert(!memcmp(&(u32){DCHID_SENS_MAGIC}, "SENS", 4));
    /* after the lid block (0x180 + 6 regs), inside 0x200..0x280 (cpufreq owns 0x280) */
    assert(DCHID_SENS_BASE == 0x200);
    assert(DCHID_SENS_BASE + 4 * DCHID_SENS_NREGS <= 0x280);
    assert(DCHID_SENS_NKEYS == 14 && DCHID_SENS_NKEYS <= 32);
    assert(sensor_keys[0].key == (('T' << 24) | ('e' << 16) | ('0' << 8) | '5'));
    assert(SENSOR_TYPE_FLT == (('f' << 24) | ('l' << 16) | ('t' << 8) | ' '));
    assert(SENSOR_TYPE_SI32 == (('s' << 24) | ('i' << 16) | ('3' << 8) | '2'));
    for (u32 n = 0; n < DCHID_SENS_NKEYS; n++) {
        const struct sensor_key *k = &sensor_keys[n];
        char want[5] = {(char)(k->key >> 24), (char)(k->key >> 16), (char)(k->key >> 8),
                        (char)k->key, 0};
        assert(!strcmp(want, k->name));
        /* the CPU die keys come first and are the only ones counted for HOT */
        assert(k->cpu == (n < 6));
    }
}

static void test_float(void)
{
    s32 v;

    assert(sensor_flt_to_milli(fbits(0.0f), &v) && v == 0);
    assert(sensor_flt_to_milli(fbits(1.0f), &v) && v == 1000);
    assert(sensor_flt_to_milli(fbits(45.25f), &v) && v == 45250);
    assert(sensor_flt_to_milli(fbits(-12.5f), &v) && v == -12500);
    assert(sensor_flt_to_milli(fbits(0.0015f), &v) && v == 2);  /* rounded */
    assert(sensor_flt_to_milli(fbits(3.2109f), &v) && v == 3211);
    assert(sensor_flt_to_milli(fbits(1e-30f), &v) && v == 0);
    assert(sensor_flt_to_milli(fbits(2000000.0f), &v) && v == 2000000000);
    assert(!sensor_flt_to_milli(fbits(3e6f), &v));
    assert(!sensor_flt_to_milli(0x7f800000u, &v)); /* +inf */
    assert(!sensor_flt_to_milli(0x7fc00000u, &v)); /* NaN */
    assert(sensor_flt_to_milli(0x00000001u, &v) && v == 0); /* denormal */
}

static void test_kelvin(void)
{
    assert(sensor_mc_to_dk(0) == 2732);      /* 273.15 K -> 2731.5 rounds up */
    assert(sensor_mc_to_dk(45250) == 3184);  /* 318.40 K */
    assert(sensor_mc_to_dk(-40000) == 2332);
    assert(sensor_mc_to_dk(100000) == 3732);
    assert(sensor_mc_to_dk(-300000) == 0);
}

static void test_types(void)
{
    assert(sensor_type_ok(&sensor_keys[0], SENSOR_TYPE_FLT, 4));
    assert(!sensor_type_ok(&sensor_keys[0], SENSOR_TYPE_FLT, 8));
    assert(!sensor_type_ok(&sensor_keys[0], SENSOR_TYPE_SI32, 4));
    assert(!sensor_type_ok(&sensor_keys[0], 0x696f6674u /* ioft */, 8));
    assert(sensor_type_ok(&sensor_keys[13], SENSOR_TYPE_SI32, 4));
    assert(!sensor_type_ok(&sensor_keys[13], SENSOR_TYPE_FLT, 4));
}

static void test_block(void)
{
    struct sensor_block b;

    /* nothing present: magic, no caps, every take refused */
    sensor_init(&b, 0, 60);
    assert(b.regs[DCHID_SENS_MAG] == DCHID_SENS_MAGIC && !b.regs[DCHID_SENS_CAPS]);
    assert(b.regs[DCHID_SENS_PERIOD] == 60);
    assert(!sensor_take(&b, 0, true, fbits(40.0f)));
    assert(!b.regs[DCHID_SENS_HELD]);

    /* Te05, Tp05, TB0T, PSTR, mTPL present; bits beyond the keys are dropped */
    u32 present = (1u << 0) | (1u << 2) | (1u << 6) | (1u << 10) | (1u << 13) | (1u << 20);
    sensor_init(&b, present, 60);
    assert(b.regs[DCHID_SENS_PRESENT] == (present & 0x3fffu));
    assert(b.regs[DCHID_SENS_CAPS] ==
           (DCHID_SENS_CAP_TEMP | DCHID_SENS_CAP_POWER | DCHID_SENS_CAP_PRESSURE));
    assert(!(b.regs[DCHID_SENS_CAPS] &
             (DCHID_SENS_CAP_FAN | DCHID_SENS_CAP_ALS | DCHID_SENS_CAP_LID_ANGLE)));
    assert(!sensor_take(&b, 1, true, fbits(40.0f))); /* Te0P absent */
    assert(!sensor_take(&b, DCHID_SENS_NKEYS, true, 0));

    assert(sensor_take(&b, 0, true, fbits(41.0f)));
    assert(sensor_take(&b, 2, true, fbits(55.5f)));
    assert(sensor_take(&b, 6, true, fbits(30.0f)));   /* battery: not a CPU key */
    assert(sensor_take(&b, 10, true, fbits(4.75f)));  /* 4750 mW */
    assert(sensor_take(&b, 13, true, 1));
    sensor_finish(&b);
    assert(b.regs[DCHID_SENS_SEQ] == 1);
    assert(b.regs[DCHID_SENS_T0 + 0] == 3142 && b.regs[DCHID_SENS_T0 + 2] == 3287);
    assert(b.regs[DCHID_SENS_HOT] == 3287);
    assert(b.regs[DCHID_SENS_T0 + 10] == 4750 && b.regs[DCHID_SENS_T0 + 13] == 1);
    assert(b.regs[DCHID_SENS_VALID] == (present & 0x3fffu));

    /* a failed read, an implausible value and a NaN keep the last value, clear VALID */
    assert(!sensor_take(&b, 2, false, fbits(99.0f)));
    assert(!sensor_take(&b, 0, true, fbits(151.0f)));
    assert(!sensor_take(&b, 6, true, 0x7fc00000u));
    assert(!sensor_take(&b, 10, true, fbits(600.0f)));
    assert(!sensor_take(&b, 13, true, 0xffffffffu)); /* -1 */
    assert(b.regs[DCHID_SENS_T0 + 2] == 3287 && b.regs[DCHID_SENS_T0 + 0] == 3142);
    assert(b.regs[DCHID_SENS_HELD] == 5 && b.regs[DCHID_SENS_VALID] == 0);
    sensor_finish(&b);
    assert(b.regs[DCHID_SENS_HOT] == 0 && b.regs[DCHID_SENS_SEQ] == 2);

    /* recovery; small negative power is 0, the hottest CPU key wins */
    assert(sensor_take(&b, 0, true, fbits(70.0f)));
    assert(sensor_take(&b, 2, true, fbits(60.0f)));
    assert(sensor_take(&b, 10, true, fbits(-0.5f)));
    assert(!sensor_take(&b, 10, true, fbits(-2.0f)));
    assert(sensor_take(&b, 6, true, fbits(-41.0f)) == false);
    sensor_finish(&b);
    assert(b.regs[DCHID_SENS_HOT] == 3432);
    assert(b.regs[DCHID_SENS_T0 + 10] == 0);
    assert(b.regs[DCHID_SENS_VALID] == ((1u << 0) | (1u << 2)));
}

int main(void)
{
    test_layout();
    test_float();
    test_kelvin();
    test_types();
    test_block();
    printf("sensor_proto_test: OK\n");
    return 0;
}
