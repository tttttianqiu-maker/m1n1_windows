/* SPDX-License-Identifier: MIT */

/*
 * Standalone J613 wall clock, hardware half: read the RTC the way Asahi Linux
 * does and hand it to Mu as /chosen "wom-wall-clock" (hv_j613_rtc.h).
 *
 * Linux drivers/rtc/rtc-macsmc.c macsmc_rtc_get_time():
 *   apple_smc_read(SMC_KEY(CLKM), &ctr, 6) + nvmem_cell_read("rtc_offset")
 * The "rtc_offset" cell is 6 bytes in the primary PMU's SPMI register space
 * (drivers/nvmem/apple-spmi-nvmem.c: regmap over SPMI extended register
 * reads; above 0xff that is Extended Register Read Long, regmap-spmi.c).
 * Where it lives comes from the Linux device trees, cross-checked against the
 * ADT: the SPMI controller node must have the DT's MMIO base and a child at
 * the DT's PMU address (proxyclient m1n1/hw/pmu.py: ADT reg[0] is the SPMI
 * address).
 */

#include "hv_j613_rtc.h"
#include "hv_poweroff.h"
#include "adt.h"
#include "iodev.h"
#include "smc.h"
#include "soc.h"
#include "spmi.h"
#include "string.h"
#include "types.h"
#include "utils.h"

#define CLOCK_LOG(...)                                                                             \
    do {                                                                                           \
        printf("Standalone J613: clock: " __VA_ARGS__);                                            \
        iodev_console_kick();                                                                      \
    } while (0)

struct pmu_rtc_cell {
    u32 chip;
    u64 spmi_base;  /* DT nub_spmi reg */
    u8 pmu_addr;    /* DT pmic@N reg (SPMI USID) */
    u16 rtc_offset; /* DT rtc-offset@N reg, RTC_BYTES long */
};

static const struct pmu_rtc_cell pmu_rtc_cells[] = {
    /* Linux arch/arm64/boot/dts/apple/t8103.dtsi: spmi@23d0d9300, pmic@f (sera),
     * rtc-offset@d100 */
    {T8103, 0x23d0d9300, 0xf, 0xd100},
    /* t8112.dtsi: spmi@23d714000, pmic@e (stowe), rtc-offset@f900 */
    {T8112, 0x23d714000, 0xe, 0xf900},
    /* AsahiLinux/linux (asahi) t8122.dtsi: spmi@2e4714000, pmic@e (stowe),
     * rtc-offset@f900; smc@2ec400000 has rtc { nvmem-cells = <&rtc_offset> } */
    {T8122, 0x2e4714000, 0xe, 0xf900},
};

static const struct pmu_rtc_cell *cell_for_chip(void)
{
    for (size_t i = 0; i < ARRAY_SIZE(pmu_rtc_cells); i++)
        if (pmu_rtc_cells[i].chip == chip_id)
            return &pmu_rtc_cells[i];
    return NULL;
}

/* /arm-io/{nub-spmi*,spmi*} whose reg[0] is the DT controller base. */
static bool find_spmi_bus(u64 base, char *path, size_t size)
{
    int node = adt_path_offset(adt, "/arm-io");

    if (node < 0)
        return false;
    ADT_FOREACH_CHILD(adt, node)
    {
        const char *name = adt_get_name(adt, node);
        int trace[8];
        u64 reg;

        if (!name || (strncmp(name, "nub-spmi", 8) && strncmp(name, "spmi", 4)))
            continue;
        snprintf(path, size, "/arm-io/%s", name);
        if (adt_path_offset_trace(adt, path, trace) < 0 ||
            adt_get_reg(adt, trace, "reg", 0, &reg, NULL) < 0)
            continue;
        if (reg == base)
            return true;
    }
    return false;
}

static const char *find_pmu(const char *bus_path, u8 addr)
{
    int node = adt_path_offset(adt, bus_path);

    if (node < 0)
        return NULL;
    ADT_FOREACH_CHILD(adt, node)
    {
        u32 len = 0;
        const u32 *reg = adt_getprop(adt, node, "reg", &len);

        if (reg && len >= sizeof(*reg) && reg[0] == addr)
            return adt_get_name(adt, node);
    }
    return NULL;
}

/*
 * The primary PMU (Linux DT pmic@N on nub_spmi, "apple,spmi-nvmem") after the ADT
 * cross-check above. Also used by hv_poweroff.c for the boot_stage / shutdown_flag cells.
 * Fills *addr with the PMU's SPMI address; the caller spmi_shutdown()s the result.
 */
spmi_dev_t *hv_j613_pmu_open(u8 *addr, const char *who)
{
    const struct pmu_rtc_cell *cell = cell_for_chip();
    static char bus[64];
    const char *pmu;

    if (!cell) {
        printf("%s: no PMU known for chip 0x%x\n", who, chip_id);
        return NULL;
    }
    if (!find_spmi_bus(cell->spmi_base, bus, sizeof(bus))) {
        printf("%s: no ADT SPMI controller at 0x%lx (Linux DT nub_spmi)\n", who,
               cell->spmi_base);
        return NULL;
    }
    pmu = find_pmu(bus, cell->pmu_addr);
    if (!pmu) {
        printf("%s: %s has no PMU at SPMI address 0x%x\n", who, bus, cell->pmu_addr);
        return NULL;
    }
    spmi_dev_t *spmi = spmi_init(bus);
    if (!spmi) {
        printf("%s: spmi_init(%s) failed\n", who, bus);
        return NULL;
    }
    *addr = cell->pmu_addr;
    return spmi;
}

static bool read_rtc(struct hv_j613_rtc_sample *sample)
{
    const struct pmu_rtc_cell *cell = cell_for_chip();
    u8 offset[HV_J613_RTC_BYTES], clkm[HV_J613_RTC_BYTES];
    char bus[64];
    const char *pmu;
    int ret;

    if (!cell) {
        CLOCK_LOG("no PMU rtc_offset cell known for chip 0x%x\n", chip_id);
        return false;
    }
    if (!find_spmi_bus(cell->spmi_base, bus, sizeof(bus))) {
        CLOCK_LOG("no ADT SPMI controller at 0x%lx (Linux DT nub_spmi)\n", cell->spmi_base);
        return false;
    }
    pmu = find_pmu(bus, cell->pmu_addr);
    if (!pmu) {
        CLOCK_LOG("%s has no PMU at SPMI address 0x%x\n", bus, cell->pmu_addr);
        return false;
    }

    spmi_dev_t *spmi = spmi_init(bus);
    if (!spmi) {
        CLOCK_LOG("spmi_init(%s) failed\n", bus);
        return false;
    }
    ret = spmi_ext_read_long(spmi, cell->pmu_addr, cell->rtc_offset, offset, sizeof(offset));
    spmi_shutdown(spmi);
    if (ret) {
        CLOCK_LOG("PMU %s rtc_offset 0x%x read failed (%d)\n", pmu, cell->rtc_offset, ret);
        return false;
    }

    smc_dev_t *smc = smc_init();
    if (!smc) {
        CLOCK_LOG("SMC unavailable\n");
        return false;
    }
    ret = smc_read_exact(smc, HV_J613_RTC_SMC_KEY, clkm, sizeof(clkm));
    sample->cntpct = mrs(CNTPCT_EL0);
    smc_shutdown(smc);
    if (ret) {
        CLOCK_LOG("SMC key CLKM read failed (%d)\n", ret);
        return false;
    }

    hv_j613_rtc_decode(clkm, offset, &sample->utc, &sample->frac);
    CLOCK_LOG("CLKM %02x%02x%02x%02x%02x%02x + %s %s@0x%x rtc_offset %02x%02x%02x%02x%02x%02x "
              "= %ld s UTC + %u/32768\n",
              clkm[5], clkm[4], clkm[3], clkm[2], clkm[1], clkm[0], bus, pmu, cell->rtc_offset,
              offset[5], offset[4], offset[3], offset[2], offset[1], offset[0], sample->utc,
              sample->frac);
    return true;
}

static void log_local(const char *what, u64 seconds)
{
    int64_t year;
    unsigned month, day;
    u64 sod = seconds % 86400;

    hv_j613_civil_from_days((int64_t)(seconds / 86400), &year, &month, &day);
    CLOCK_LOG("%s %04ld-%02u-%02u %02lu:%02lu:%02lu", what, year, month, day, sod / 3600,
              sod / 60 % 60, sod % 60);
}

void hv_j613_wall_clock_apply(struct hv_adt_edit *ed, const struct hv_j613_clock_setting *clock,
                              const struct hv_j613_tz *tz)
{
    struct hv_j613_rtc_sample sample;
    struct hv_j613_wall_clock wall;
    bool have_rtc = false;
    enum hv_j613_clock_status status;

    if (clock->mode == HV_J613_CLOCK_ON)
        have_rtc = read_rtc(&sample);
    status = hv_j613_clock_compute(clock, tz, have_rtc ? &sample : NULL, mrs(CNTPCT_EL0),
                                   mrs(CNTFRQ_EL0), &wall);
    if (status != HV_J613_CLOCK_SET) {
        CLOCK_LOG("wom-wall-clock left out (%s): Mu starts at 2019-01\n",
                  hv_j613_clock_status_name(status));
        return;
    }
    if (!hv_j613_adt_set_wall_clock(ed, &wall)) {
        CLOCK_LOG("wom-wall-clock left out (no room in the guest ADT): Mu starts at 2019-01\n");
        return;
    }
    if (clock->mode == HV_J613_CLOCK_FIXED) {
        log_local("wom-wall-clock = fixed start", wall.seconds);
    } else {
        int32_t off = wall.utc_offset, abs_off = off < 0 ? -off : off;

        log_local("wom-wall-clock =", wall.seconds);
        printf(" local (UTC%c%02d:%02d%s)", off < 0 ? '-' : '+', abs_off / 3600, abs_off / 60 % 60,
               tz->set ? "" : ", no tz= set");
    }
    printf(" counter 0x%lx\n", wall.counter);
    iodev_console_kick();
}
