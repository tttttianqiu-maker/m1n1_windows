/* SPDX-License-Identifier: MIT */
#ifndef SENSOR_PROTO_H
#define SENSOR_PROTO_H

#ifdef SENSOR_PROTO_HOST_TEST
#include <stdbool.h>
#include <stdint.h>
typedef uint8_t u8;
typedef uint32_t u32;
typedef int32_t s32;
typedef uint64_t u64;
#else
#include "types.h"
#endif

/*
 * J613 SMC sensors for the Windows guest (`j613 sensors on`, P_HV_SENSORS): the pure part,
 * host-tested in tests/sensor_proto_test.c. hv_sensors.c does the SMC traffic (read-only:
 * get-key-info and read-key, never a write) and the logging.
 *
 * Keys (facts only, no code): Asahi Linux arch/arm64/boot/dts/apple/t8122.dtsi smc_hwmon
 * (CPU die Te05/Te0P/Tp05/Tp0L/Tp0b/Tp0r, thermal-pressure key mTPL, which Linux
 * macsmc-hwmon accepts only as type si32, size 4), hwmon-laptop.dtsi (TB0T, TCHP, TW0P,
 * PHPC), and Glass drivers/AppleSmcSensors/AppleSmcSensors.c (MIT, Glass 337c4c2: PSTR
 * system power and PDTR AC input power as float watts, TH0x NVMe). Temperature and power
 * keys are type 'flt ' (IEEE-754 float32, little-endian as the SMC returns it inline).
 * J613 is fanless (no fan keys) and its lid angle and ambient light belong to the AOP,
 * which m1n1 does not run: CAPS says so to the guest.
 */
#define SENSOR_TYPE_FLT  0x666c7420u /* 'flt ' */
#define SENSOR_TYPE_SI32 0x73693332u /* 'si32' */

enum sensor_kind {
    SENSOR_TEMP,     /* 'flt ' degrees C -> register in deci-Kelvin (ACPI _TMP units) */
    SENSOR_POWER,    /* 'flt ' watts -> register in mW */
    SENSOR_PRESSURE, /* 'si32' thermal pressure level -> register as is */
};

struct sensor_key {
    u32 key;  /* SMC key, first character in the top byte */
    u8 kind;  /* enum sensor_kind */
    u8 cpu;   /* a CPU die key: counts for SENS_HOT */
    char name[5];
};

/*
 * Guest registers on the AVHD page at DCHID_SENS_BASE (after the lid block at 0x180, before
 * the cpufreq block at 0x280), one u32 each, read-only. An m1n1 without the sensors, or with
 * `j613 sensors off`, reads 0 here: no magic, nothing present. AVHD VERSION is not changed:
 * AppleMtpInput never reads this block. Bit n of PRESENT/VALID is register SENS_T0 + n.
 */
#define DCHID_SENS_BASE  0x200
#define DCHID_SENS_MAGIC 0x534e4553u /* "SENS" */
enum {
    DCHID_SENS_MAG,      /* +0x00 "SENS" while the switch is on */
    DCHID_SENS_PRESENT,  /* +0x04 keys the SMC has with the expected type and size */
    DCHID_SENS_VALID,    /* +0x08 keys whose last read was good (else the value is held) */
    DCHID_SENS_SEQ,      /* +0x0c refreshes done */
    DCHID_SENS_CAPS,     /* +0x10 DCHID_SENS_CAP_* */
    DCHID_SENS_PERIOD,   /* +0x14 refresh period in seconds */
    DCHID_SENS_HOT,      /* +0x18 hottest valid CPU die sensor, deci-Kelvin, 0 = none */
    DCHID_SENS_HELD,     /* +0x1c reads rejected (failed or implausible) so far */
    DCHID_SENS_T0,       /* +0x20 first sensor register: sensor_keys[0] */
    DCHID_SENS_NREGS = DCHID_SENS_T0 + 14
};
#define DCHID_SENS_NKEYS          (DCHID_SENS_NREGS - DCHID_SENS_T0)
#define DCHID_SENS_CAP_TEMP       (1u << 0)
#define DCHID_SENS_CAP_POWER      (1u << 1)
#define DCHID_SENS_CAP_PRESSURE   (1u << 2)
#define DCHID_SENS_CAP_FAN        (1u << 3) /* never: J613 is fanless */
#define DCHID_SENS_CAP_ALS        (1u << 4) /* never: AOP service */
#define DCHID_SENS_CAP_LID_ANGLE  (1u << 5) /* never: AOP service */

extern const struct sensor_key sensor_keys[DCHID_SENS_NKEYS];

/* Plausible ranges; anything else is held back (the last good value stays). */
#define SENSOR_TEMP_MIN_MC  (-40000)
#define SENSOR_TEMP_MAX_MC  150000
#define SENSOR_POWER_MIN_MW (-1000) /* a small negative reading is noise: reported as 0 */
#define SENSOR_POWER_MAX_MW 500000
#define SENSOR_PRESSURE_MAX 255

/*
 * IEEE-754 float32 bits -> signed milli-units with integer arithmetic only, rounded to
 * nearest. Adapted from Glass drivers/AppleSmcSensors/AppleSmcSensors.c
 * SmcsFloatBitsToMilli() (MIT, Glass 337c4c2). false for NaN, infinity and |x| >= ~2.1e6.
 */
bool sensor_flt_to_milli(u32 bits, s32 *out);
/* milli-degrees C -> deci-Kelvin (ACPI _TMP), rounded; t >= SENSOR_TEMP_MIN_MC. */
u32 sensor_mc_to_dk(s32 mc);
/* The key's get-key-info type and size are what this file decodes. */
bool sensor_type_ok(const struct sensor_key *k, u32 type, u32 size);

struct sensor_block {
    u32 regs[DCHID_SENS_NREGS];
};

/* Start: magic, CAPS from present (bit n = sensor_keys[n] found), period, all values 0. */
void sensor_init(struct sensor_block *b, u32 present, u32 period_s);
/*
 * One raw reading of sensor_keys[n] (ok: the SMC read succeeded). A good, plausible
 * reading replaces the register and sets VALID bit n; anything else clears VALID bit n,
 * keeps the old value and counts HELD. Returns true when the reading was taken.
 */
bool sensor_take(struct sensor_block *b, u32 n, bool ok, u32 raw);
/* End of one refresh: HOT from the valid CPU keys, SEQ + 1. */
void sensor_finish(struct sensor_block *b);

#endif
