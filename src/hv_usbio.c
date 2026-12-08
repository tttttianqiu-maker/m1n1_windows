/* SPDX-License-Identifier: MIT */

/*
 * `j613 usbio`: opt-in USB diagnostics, the ADT host-role controller list, and the first,
 * read-only step towards Bluetooth (hv_usbio.h; docs/J613-GLASS-R3-usbio.md).
 */

#include "hv_usbio.h"
#include "adt.h"
#include "bt_pci_probe.h"
#include "string.h"
#include "utils.h"
#include "vsprintf.h"
#include "wlan.h"

u32 hv_usbio_mode;

int hv_usbio_set_mode(u32 mode)
{
    if (mode & ~HV_USBIO_ALL) {
        printf("usbio: unknown mode bits 0x%x, mode stays 0x%x\n", mode, hv_usbio_mode);
        return 0;
    }
    hv_usbio_mode = mode;
    printf("usbio: mode 0x%x:%s%s%s\n", mode, mode ? "" : " off",
           (mode & HV_USBIO_DIAG) ? " diag (read-only USB2 PHY lines)" : "",
           (mode & HV_USBIO_GBL_HOST) ? " gblhost (ADT host-role globals after the defaults)"
                                      : "");
    return 1;
}

/* ---- Bluetooth function probe ---- */

#define BT_PORT_RID2SID    0x3000 /* T8122 port registers (Linux pcie-apple.c PORT_T602X_RID2SID) */
#define BT_RID2SID_ENTRIES 16     /* the table pcie.c clears on T8122 */
#define BT_RID2SID_VALID   BIT(31)
#define BT_RID_FN1         0x101  /* 01:00.1 */

static u64 bt_cfg;

static u32 bt_rd(void *ctx, u32 off)
{
    UNUSED(ctx);
    return read32(bt_cfg + off);
}

static void bt_wr(void *ctx, u32 off, u32 val)
{
    UNUSED(ctx);
    write32(bt_cfg + off, val);
}

static void bt_log_adt(void)
{
    int node = adt_path_offset(adt, "/arm-io/bluetooth");
    if (node < 0) {
        printf("bt: ADT /arm-io/bluetooth: absent\n");
    } else {
        int count = adt_get_property_count(adt, node);
        int offset = adt_first_property_offset(adt, node);
        char line[160];
        size_t used = 0;

        printf("bt: ADT /arm-io/bluetooth: %d properties (name:bytes, values not logged)\n",
               count);
        line[0] = 0;
        for (int i = 0; i < count; i++) {
            const struct adt_property *prop = adt_get_property_by_offset(adt, offset);
            if (!prop)
                break;
            u32 size = prop->size & 0x7fffffff;
            char item[48];
            int n = snprintf(item, sizeof(item), " %.32s:%u", prop->name, size);
            if (n > 0 && used + (size_t)n >= sizeof(line) - 1) {
                printf("bt:  %s\n", line);
                used = 0;
                line[0] = 0;
            }
            if (n > 0 && (size_t)n < sizeof(item)) {
                memcpy(line + used, item, (size_t)n + 1);
                used += (size_t)n;
            }
            offset += sizeof(*prop) + ALIGN_UP(size, 4);
        }
        if (used)
            printf("bt:  %s\n", line);
    }
    int chosen = adt_path_offset(adt, "/chosen");
    u32 len = 0;
    const void *mac =
        chosen >= 0 ? adt_getprop(adt, chosen, "mac-address-bluetooth0", &len) : NULL;
    printf("bt: ADT /chosen mac-address-bluetooth0: %s (%u bytes)\n", mac ? "present" : "absent",
           mac ? len : 0);
}

static void bt_log_rid2sid(u64 port)
{
    int valid = 0, fn1 = -1;

    for (int i = 0; i < BT_RID2SID_ENTRIES; i++) {
        u32 e = read32(port + BT_PORT_RID2SID + 4 * i);
        if (!(e & BT_RID2SID_VALID))
            continue;
        valid++;
        if ((e & 0xffff) == BT_RID_FN1)
            fn1 = i;
        printf("bt: port0 RID2SID[%d] = 0x%08x (requester %02x:%02x.%x -> DART stream %u)\n", i,
               e, (e >> 8) & 0xff, (e >> 3) & 0x1f, e & 7, (e >> 16) & 0xf);
    }
    if (fn1 < 0)
        printf("bt: no RID2SID entry for 01:00.1 (%d valid): DMA from the Bluetooth function "
               "would fault until one is added (Linux pcie-apple maps it to stream 1 too)\n",
               valid);
}

static const char *bt_pm_state(u16 pmcsr)
{
    static const char *const s[] = {"D0", "D1", "D2", "D3hot"};
    return s[pmcsr & 3];
}

int hv_usbio_bt_probe(void)
{
    const struct wlan_pci *wp = wlan_pci();

    if (chip_id != T8122) {
        printf("bt: only wired up for T8122 (J613)\n");
        return -1;
    }
    if (!wp->up || !wp->ecam || !wp->port) {
        printf("bt: needs `j613 wifi probe` (or boot) in the same run: the Bluetooth function "
               "sits behind the Wi-Fi function's PCIe link\n");
        return -1;
    }

    u64 rp = wp->ecam;                           /* root port 00:00.0 */
    bt_cfg = wp->ecam + (1UL << 20) + (1UL << 12); /* 01:00.1 */
    const struct bt_cfg_io io = {.read32 = bt_rd, .write32 = bt_wr};
    struct bt_pci_info r;
    int ret = bt_pci_probe(&io, &r);

    if (ret == BT_PCI_ABSENT) {
        printf("bt: 01:00.1 absent (ID 0x%04x%04x)\n", r.device, r.vendor);
        return -1;
    }
    printf("bt: 01:00.1 %04x:%04x class %06x rev %02x header 0x%02x command 0x%04x status "
           "0x%04x\n",
           r.vendor, r.device, r.class_rev >> 8, r.class_rev & 0xff, r.header_type, r.command,
           r.status);
    if (ret == BT_PCI_OTHER) {
        printf("bt: not the BCM4388 Bluetooth function (expected %04x:%04x), stopping\n",
               BT_PCI_VENDOR_BROADCOM, BT_PCI_DEVICE_BCM4388);
        return -1;
    }

    printf("bt: BARs raw %08x %08x %08x %08x %08x %08x\n", r.bar[0], r.bar[1], r.bar[2],
           r.bar[3], r.bar[4], r.bar[5]);
    if (r.bars_sized) {
        bool match = r.bar0_size == 0x10000 && r.bar2_size == 0x1000000;
        printf("bt: BAR0 %lu KiB, BAR2 %lu KiB (64-bit pairs; Glass/hci_bcm4377 BCM4388: 64 KiB + "
               "16384 KiB: %s)\n",
               (unsigned long)(r.bar0_size >> 10), (unsigned long)(r.bar2_size >> 10),
               match ? "match" : "MISMATCH");
    } else {
        printf("bt: memory decoding already on: BARs not sized\n");
    }

    u32 w = read32(rp + 0x20);
    u64 wbase = ((u64)(w & 0xfff0) << 16), wlim = ((u64)(w & 0xfff00000)) | 0xfffff;
    u32 pw = read32(rp + 0x24);
    u64 pbase = ((u64)read32(rp + 0x28) << 32) | ((u64)(pw & 0xfff0) << 16);
    u64 plim = ((u64)read32(rp + 0x2c) << 32) | (u64)(pw & 0xfff00000) | 0xfffff;
    printf("bt: bridge windows PCI mem 0x%lx-0x%lx pref 0x%lx-0x%lx (Wi-Fi BAR0 %lu KiB + "
           "BAR2 %lu KiB in them); the Bluetooth BARs are not assigned (probe only)\n",
           (unsigned long)wbase, (unsigned long)wlim, (unsigned long)pbase, (unsigned long)plim,
           (unsigned long)(wp->bar0_size >> 10), (unsigned long)(wp->bar2_size >> 10));

    if (r.msi_cap)
        printf("bt: MSI@0x%02x ctrl 0x%04x (%s, %u vector(s) capable, %s)\n", r.msi_cap,
               r.msi_ctrl, (r.msi_ctrl & BIT(7)) ? "64-bit" : "32-bit",
               1u << ((r.msi_ctrl >> 1) & 7), (r.msi_ctrl & 1) ? "enabled" : "off");
    else
        printf("bt: no MSI capability (hci_bcm4377 and Glass need MSI: INTx storms)\n");
    printf("bt: PM@0x%02x %s, MSI-X@0x%02x, PCIe@0x%02x devctl 0x%04x link gen%u x%u%s\n",
           r.pm_cap, r.pm_cap ? bt_pm_state(r.pmcsr) : "-", r.msix_cap, r.pcie_cap, r.devctl,
           r.lnksta & 0xf, (r.lnksta >> 4) & 0x3f, r.caps_bad ? " (capability list MALFORMED)" : "");
    if (r.n_ext) {
        char ext[BT_PCI_MAX_EXT * 7 + 1];
        size_t used = 0;
        for (int i = 0; i < r.n_ext && used < sizeof(ext); i++) {
            int n = snprintf(ext + used, sizeof(ext) - used, " 0x%x", r.ext_id[i]);
            if (n < 0)
                break;
            used += (size_t)n;
        }
        printf("bt: extended capabilities:%s\n", ext);
    }
    printf("bt: config windows 0x70=%08x 0x74=%08x 0x78=%08x 0x80=%08x 0x84=%08x ctrl "
           "0x88=%08x\n",
           r.win[0], r.win[1], r.win[2], r.win[3], r.win[4], r.win[5]);

    bt_log_rid2sid(wp->port);
    bt_log_adt();
    printf("bt: probe %s: BCM4388 Bluetooth function present%s\n",
           ret == BT_PCI_OK ? "OK" : "done", r.msi_cap ? ", MSI capable" : ", NO MSI");
    return ret == BT_PCI_OK ? 0 : -1;
}
