/* SPDX-License-Identifier: MIT */

#include "wdt.h"
#include "adt.h"
#include "types.h"
#include "utils.h"
#include "wdt_policy.h"

#define WDT_COUNT 0x10
#define WDT_ALARM 0x14
#define WDT_CTL   0x1c

static u64 wdt_base = 0;

void wdt_disable(void)
{
    int path[8];
    int node = adt_path_offset_trace(adt, "/arm-io/wdt", path);

    if (node < 0) {
        printf("WDT node not found!\n");
        return;
    }

    if (adt_get_reg(adt, path, "reg", 0, &wdt_base, NULL)) {
        printf("Failed to get WDT reg property!\n");
        return;
    }

    printf("Primary WDT register @ 0x%lx\n", wdt_base);
    write32(wdt_base + WDT_CTL, 0);
    printf("Primary WDT disabled\n");

    /*
     * wdt-version 2/3: a second watchdog (reg[2], the register itself is its
     * control word) is armed by newer iBoot and must be disarmed too, or it
     * resets the machine later (upstream m1n1 0e88df7b, ffe667db).
     */
    u32 wdt_version;
    if (ADT_GETPROP(adt, node, "wdt-version", &wdt_version) < 0) {
        printf("WDT: no wdt-version, primary only\n");
        return;
    }

    if (!wdt_version_has_secondary(wdt_version)) {
        printf("WDT: wdt-version %u, primary only\n", wdt_version);
        return;
    }

    u64 wdt_2nd = 0;
    if (adt_get_reg(adt, path, "reg", 2, &wdt_2nd, NULL)) {
        printf("Failed to get WDT reg[2] property!\n");
        return;
    }

    printf("Secondary WDT register @ 0x%lx (wdt-version %u)\n", wdt_2nd, wdt_version);
    write32(wdt_2nd, 0);
    printf("Secondary WDT disabled\n");
}

void wdt_reboot(void)
{
    if (!wdt_base)
        return;

    write32(wdt_base + WDT_ALARM, 0x100000);
    write32(wdt_base + WDT_COUNT, 0);
    write32(wdt_base + WDT_CTL, 4);
}
