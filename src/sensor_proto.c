/* SPDX-License-Identifier: MIT */
#include "sensor_proto.h"

#ifdef SENSOR_PROTO_HOST_TEST
#include <string.h>
#else
#include "string.h"
#endif

#define K(a, b, c, d) (((u32)(a) << 24) | ((u32)(b) << 16) | ((u32)(c) << 8) | (u32)(d))

/* Order = register order from DCHID_SENS_T0; keep the CPU die keys first (thermal zones). */
const struct sensor_key sensor_keys[DCHID_SENS_NKEYS] = {
    {K('T', 'e', '0', '5'), SENSOR_TEMP, 1, "Te05"},     /* E-cluster 1 */
    {K('T', 'e', '0', 'P'), SENSOR_TEMP, 1, "Te0P"},     /* E-cluster 2 */
    {K('T', 'p', '0', '5'), SENSOR_TEMP, 1, "Tp05"},     /* P-core 0 */
    {K('T', 'p', '0', 'L'), SENSOR_TEMP, 1, "Tp0L"},     /* P-core 1 */
    {K('T', 'p', '0', 'b'), SENSOR_TEMP, 1, "Tp0b"},     /* P-core 2 */
    {K('T', 'p', '0', 'r'), SENSOR_TEMP, 1, "Tp0r"},     /* P-core 3 */
    {K('T', 'B', '0', 'T'), SENSOR_TEMP, 0, "TB0T"},     /* battery hotspot */
    {K('T', 'W', '0', 'P'), SENSOR_TEMP, 0, "TW0P"},     /* Wi-Fi/BT module */
    {K('T', 'C', 'H', 'P'), SENSOR_TEMP, 0, "TCHP"},     /* charge regulator */
    {K('T', 'H', '0', 'x'), SENSOR_TEMP, 0, "TH0x"},     /* NVMe */
    {K('P', 'S', 'T', 'R'), SENSOR_POWER, 0, "PSTR"},    /* system power */
    {K('P', 'D', 'T', 'R'), SENSOR_POWER, 0, "PDTR"},    /* AC input power */
    {K('P', 'H', 'P', 'C'), SENSOR_POWER, 0, "PHPC"},    /* heatpipe power */
    {K('m', 'T', 'P', 'L'), SENSOR_PRESSURE, 0, "mTPL"}, /* thermal pressure level */
};

bool sensor_flt_to_milli(u32 bits, s32 *out)
{
    u32 e = (bits >> 23) & 0xffu;
    u64 mant, scaled;
    int shift;

    if (e == 0xffu)
        return false; /* NaN / infinity */
    if (e == 0) {
        *out = 0; /* zero and denormals */
        return true;
    }
    mant = (u64)((bits & 0x7fffffu) | 0x800000u) * 1000u;
    shift = (int)e - 127 - 23;
    if (shift >= 20)
        return false;
    if (shift >= 0)
        scaled = mant << shift;
    else if (shift <= -60)
        scaled = 0;
    else
        scaled = (mant + (1ull << (-shift - 1))) >> -shift;
    if (scaled > 0x7fffffffull)
        return false;
    *out = (bits & 0x80000000u) ? -(s32)scaled : (s32)scaled;
    return true;
}

u32 sensor_mc_to_dk(s32 mc)
{
    s32 mk = mc + 273150;

    return mk <= 0 ? 0 : (u32)(mk + 50) / 100u;
}

bool sensor_type_ok(const struct sensor_key *k, u32 type, u32 size)
{
    if (size != 4)
        return false;
    return k->kind == SENSOR_PRESSURE ? type == SENSOR_TYPE_SI32 : type == SENSOR_TYPE_FLT;
}

void sensor_init(struct sensor_block *b, u32 present, u32 period_s)
{
    u32 caps = 0;

    memset(b, 0, sizeof(*b));
    present &= (1u << DCHID_SENS_NKEYS) - 1;
    for (u32 n = 0; n < DCHID_SENS_NKEYS; n++) {
        if (!(present & (1u << n)))
            continue;
        caps |= sensor_keys[n].kind == SENSOR_TEMP    ? DCHID_SENS_CAP_TEMP
                : sensor_keys[n].kind == SENSOR_POWER ? DCHID_SENS_CAP_POWER
                                                      : DCHID_SENS_CAP_PRESSURE;
    }
    b->regs[DCHID_SENS_MAG] = DCHID_SENS_MAGIC;
    b->regs[DCHID_SENS_PRESENT] = present;
    b->regs[DCHID_SENS_CAPS] = caps;
    b->regs[DCHID_SENS_PERIOD] = period_s;
}

bool sensor_take(struct sensor_block *b, u32 n, bool ok, u32 raw)
{
    s32 v = 0;
    u32 reg;

    if (n >= DCHID_SENS_NKEYS || !(b->regs[DCHID_SENS_PRESENT] & (1u << n)))
        return false;
    switch (sensor_keys[n].kind) {
        case SENSOR_TEMP:
            ok = ok && sensor_flt_to_milli(raw, &v) && v >= SENSOR_TEMP_MIN_MC &&
                 v <= SENSOR_TEMP_MAX_MC;
            reg = ok ? sensor_mc_to_dk(v) : 0;
            break;
        case SENSOR_POWER:
            ok = ok && sensor_flt_to_milli(raw, &v) && v >= SENSOR_POWER_MIN_MW &&
                 v <= SENSOR_POWER_MAX_MW;
            reg = ok && v > 0 ? (u32)v : 0;
            break;
        default:
            v = (s32)raw;
            ok = ok && v >= 0 && v <= SENSOR_PRESSURE_MAX;
            reg = ok ? (u32)v : 0;
            break;
    }
    if (!ok) {
        b->regs[DCHID_SENS_VALID] &= ~(1u << n);
        b->regs[DCHID_SENS_HELD]++;
        return false;
    }
    b->regs[DCHID_SENS_T0 + n] = reg;
    b->regs[DCHID_SENS_VALID] |= 1u << n;
    return true;
}

void sensor_finish(struct sensor_block *b)
{
    u32 hot = 0;

    for (u32 n = 0; n < DCHID_SENS_NKEYS; n++)
        if (sensor_keys[n].cpu && (b->regs[DCHID_SENS_VALID] & (1u << n)) &&
            b->regs[DCHID_SENS_T0 + n] > hot)
            hot = b->regs[DCHID_SENS_T0 + n];
    b->regs[DCHID_SENS_HOT] = hot;
    b->regs[DCHID_SENS_SEQ]++;
}
