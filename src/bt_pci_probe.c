/* SPDX-License-Identifier: MIT */

#include "bt_pci_probe.h"

#ifdef BT_PCI_PROBE_HOST_TEST
#include <string.h>
#else
#include "string.h"
#endif

/* hci_bcm4377.c BCM4377_PCIECFG_BAR0_WINDOW2, _CORE2_WINDOW1/2, _BAR0_WINDOW1, _BAR2_WINDOW,
   _SUBSYSTEM_CTRL */
const u16 bt_pci_win_offsets[BT_PCI_NWIN] = {0x70, 0x74, 0x78, 0x80, 0x84, 0x88};

#define BIT_U32(x)      (1U << (x))
#define PCI_COMMAND_MEM BIT_U32(1)
#define PCI_CAP_LIST    BIT_U32(4) /* status */

#define CAP_PM    0x01
#define CAP_MSI   0x05
#define CAP_PCIE  0x10
#define CAP_MSIX  0x11

static u32 rd32(const struct bt_cfg_io *io, u32 off)
{
    return io->read32(io->ctx, off & 0xffcu);
}

static u32 rd8(const struct bt_cfg_io *io, u32 off)
{
    return (rd32(io, off) >> ((off & 3u) * 8u)) & 0xffu;
}

static u32 rd16(const struct bt_cfg_io *io, u32 off)
{
    return (rd32(io, off) >> ((off & 2u) * 8u)) & 0xffffu;
}

/* A 64-bit memory BAR pair at index bar (0 or 2); its size, or 0. */
static u64 size64(const struct bt_cfg_io *io, struct bt_pci_info *r, int bar)
{
    u32 off = 0x10u + 4u * (u32)bar;
    u32 lo = r->bar[bar], hi = r->bar[bar + 1];

    if ((lo & 0x7u) != 0x4u) /* memory, 64-bit */
        return 0;
    io->write32(io->ctx, off, 0xffffffffu);
    io->write32(io->ctx, off + 4, 0xffffffffu);
    u64 mask = ((u64)rd32(io, off + 4) << 32) | (rd32(io, off) & ~0xfu);
    io->write32(io->ctx, off, lo);
    io->write32(io->ctx, off + 4, hi);
    return mask ? (~mask + 1) : 0;
}

static void walk_caps(const struct bt_cfg_io *io, struct bt_pci_info *r)
{
    u32 seen[2] = {0, 0}; /* one bit per dword in 0x40..0xff */
    u32 ptr = rd8(io, 0x34) & 0xfcu;

    for (int n = 0; ptr; n++) {
        if (ptr < 0x40 || ptr > 0xfc || n >= 48) {
            r->caps_bad = true;
            return;
        }
        u32 slot = (ptr - 0x40) >> 2;
        if (seen[slot >> 5] & BIT_U32(slot & 31)) {
            r->caps_bad = true; /* loop */
            return;
        }
        seen[slot >> 5] |= BIT_U32(slot & 31);

        u32 hdr = rd32(io, ptr);
        switch (hdr & 0xffu) {
            case CAP_PM:
                if (!r->pm_cap) {
                    r->pm_cap = (u8)ptr;
                    r->pmcsr = (u16)rd16(io, ptr + 4);
                }
                break;
            case CAP_MSI:
                if (!r->msi_cap) {
                    r->msi_cap = (u8)ptr;
                    r->msi_ctrl = (u16)(hdr >> 16);
                }
                break;
            case CAP_MSIX:
                if (!r->msix_cap)
                    r->msix_cap = (u8)ptr;
                break;
            case CAP_PCIE:
                if (!r->pcie_cap && ptr <= 0xfc - 0x10) {
                    r->pcie_cap = (u8)ptr;
                    r->devctl = (u16)rd16(io, ptr + 0x08);
                    r->lnksta = (u16)rd16(io, ptr + 0x12);
                }
                break;
            default:
                break;
        }
        ptr = (hdr >> 8) & 0xfcu;
    }
}

static void walk_ext_caps(const struct bt_cfg_io *io, struct bt_pci_info *r)
{
    u32 off = 0x100;

    /* PCIe 5.0 7.6.3: header 0 = no extended capabilities; next pointers stay >= 0x100 */
    for (int n = 0; off; n++) {
        if (off < 0x100 || off > 0xffc || n >= 64) {
            r->caps_bad = true;
            return;
        }
        u32 hdr = rd32(io, off);
        if (hdr == 0 || hdr == 0xffffffffu)
            return;
        if (r->n_ext < BT_PCI_MAX_EXT)
            r->ext_id[r->n_ext++] = (u16)(hdr & 0xffffu);
        u32 next = (hdr >> 20) & 0xffcu;
        if (next && next <= off) {
            r->caps_bad = true; /* backwards or onto itself: would loop */
            return;
        }
        off = next;
    }
}

int bt_pci_probe(const struct bt_cfg_io *io, struct bt_pci_info *r)
{
    memset(r, 0, sizeof(*r));

    u32 id = rd32(io, 0x00);
    r->vendor = (u16)(id & 0xffffu);
    r->device = (u16)(id >> 16);
    if (r->vendor == 0xffff || r->vendor == 0)
        return BT_PCI_ABSENT;
    r->class_rev = rd32(io, 0x08);
    r->header_type = (u8)((rd32(io, 0x0c) >> 16) & 0xffu);
    u32 cs = rd32(io, 0x04);
    r->command = (u16)(cs & 0xffffu);
    r->status = (u16)(cs >> 16);
    if (r->vendor != BT_PCI_VENDOR_BROADCOM || r->device != BT_PCI_DEVICE_BCM4388 ||
        (r->header_type & 0x7fu) != 0)
        return BT_PCI_OTHER;

    for (int i = 0; i < 6; i++)
        r->bar[i] = rd32(io, 0x10u + 4u * (u32)i);
    if (!(r->command & PCI_COMMAND_MEM)) {
        r->bars_sized = true;
        r->bar0_size = size64(io, r, 0);
        r->bar2_size = size64(io, r, 2);
    }

    if (r->status & PCI_CAP_LIST)
        walk_caps(io, r);
    if (r->pcie_cap)
        walk_ext_caps(io, r);

    for (int i = 0; i < BT_PCI_NWIN; i++)
        r->win[i] = rd32(io, bt_pci_win_offsets[i]);

    return r->caps_bad ? BT_PCI_BAD_CAPS : BT_PCI_OK;
}
