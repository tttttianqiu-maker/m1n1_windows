#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../src/bt_pci_probe.h"

/*
 * A fake PCI function: 4 KiB of config space, BARs that answer an all-ones write with
 * their size mask, and a count of writes (the probe may write only the BARs, only while
 * memory decoding is off, and must put every BAR back).
 */
struct fn {
    u32 cfg[1024];
    u64 bar_mask[6]; /* per BAR register: the bits that read back after all ones */
    int writes, bad_writes;
};

static u32 f_read(void *ctx, u32 off)
{
    struct fn *f = ctx;
    assert(off % 4 == 0 && off < 0x1000);
    return f->cfg[off / 4];
}

static void f_write(void *ctx, u32 off, u32 v)
{
    struct fn *f = ctx;
    assert(off % 4 == 0 && off < 0x1000);
    f->writes++;
    if (off < 0x10 || off >= 0x28) {
        f->bad_writes++;
        return;
    }
    int bar = (int)(off - 0x10) / 4;
    if (v == 0xffffffffu)
        f->cfg[off / 4] = (u32)f->bar_mask[bar] | (f->cfg[off / 4] & 0xfu);
    else
        f->cfg[off / 4] = v;
}

static void put8(struct fn *f, u32 off, u8 v)
{
    u32 *w = &f->cfg[off / 4];
    *w = (*w & ~(0xffu << ((off & 3) * 8))) | ((u32)v << ((off & 3) * 8));
}

static void put16(struct fn *f, u32 off, u16 v)
{
    put8(f, off, (u8)v);
    put8(f, off + 1, (u8)(v >> 8));
}

/* A BCM4388 Bluetooth function as Glass and hci_bcm4377 describe it. */
static void bcm4388(struct fn *f)
{
    memset(f, 0, sizeof(*f));
    f->cfg[0] = (0x5f72u << 16) | 0x14e4u;
    f->cfg[1] = (0x0010u << 16) | 0x0000u; /* status: capability list; command: all off */
    f->cfg[2] = (0x028000u << 8) | 0x04u;  /* network/other, rev 4 */
    f->cfg[3] = 0x00800000u;               /* header type 0, multi-function */
    f->cfg[4] = 0x00000004u;               /* BAR0: 64-bit memory */
    f->cfg[5] = 0;
    f->cfg[6] = 0x00000004u;               /* BAR2: 64-bit memory */
    f->cfg[7] = 0;
    f->bar_mask[0] = 0xffff0000u;          /* 64 KiB */
    f->bar_mask[1] = 0xffffffffu;
    f->bar_mask[2] = 0xff000000u;          /* 16 MiB */
    f->bar_mask[3] = 0xffffffffu;
    put8(f, 0x34, 0x48);
    /* PM at 0x48 -> MSI at 0x58 -> PCIe at 0x68 -> end */
    put8(f, 0x48, 0x01);
    put8(f, 0x49, 0x58);
    put16(f, 0x4c, 0x0003); /* D3hot */
    put8(f, 0x58, 0x05);
    put8(f, 0x59, 0x68);
    put16(f, 0x5a, 0x0080); /* 64-bit, MSI off */
    put8(f, 0x68, 0x10);
    put8(f, 0x69, 0x00);
    put16(f, 0x70, 0x2810); /* devctl (overlaps the 0x70 window dword, as in the fake only) */
    put16(f, 0x7a, 0x1012); /* lnksta: gen2 x1 */
    /* extended: AER 0x100 -> LTR 0x140 -> L1SS 0x150 -> end */
    f->cfg[0x100 / 4] = (0x140u << 20) | (1u << 16) | 0x0001u;
    f->cfg[0x140 / 4] = (0x150u << 20) | (1u << 16) | 0x0018u;
    f->cfg[0x150 / 4] = (0u << 20) | (1u << 16) | 0x001eu;
    f->cfg[0x80 / 4] = 0x18000000u;
    f->cfg[0x88 / 4] = 0x00080000u;
}

static struct bt_cfg_io io_of(struct fn *f)
{
    struct bt_cfg_io io = {.read32 = f_read, .write32 = f_write, .ctx = f};
    return io;
}

static void test_bcm4388(void)
{
    static struct fn f;
    struct bt_pci_info r;
    bcm4388(&f);
    u32 bar0 = f.cfg[4], bar2 = f.cfg[6];
    struct bt_cfg_io io = io_of(&f);

    assert(bt_pci_probe(&io, &r) == BT_PCI_OK);
    assert(r.vendor == 0x14e4 && r.device == 0x5f72);
    assert(r.class_rev >> 8 == 0x028000 && (r.class_rev & 0xff) == 4);
    assert(r.bars_sized && r.bar0_size == 0x10000 && r.bar2_size == 0x1000000);
    assert(f.cfg[4] == bar0 && f.cfg[6] == bar2 && f.cfg[5] == 0 && f.cfg[7] == 0);
    assert(f.writes == 8 && f.bad_writes == 0);
    assert(r.pm_cap == 0x48 && (r.pmcsr & 3) == 3);
    assert(r.msi_cap == 0x58 && r.msi_ctrl == 0x0080);
    assert(r.pcie_cap == 0x68 && r.lnksta == 0x1012);
    assert(!r.msix_cap && !r.caps_bad);
    assert(r.n_ext == 3 && r.ext_id[0] == 1 && r.ext_id[1] == 0x18 && r.ext_id[2] == 0x1e);
    assert(bt_pci_win_offsets[3] == 0x80 && r.win[3] == 0x18000000u && r.win[5] == 0x00080000u);
}

/* Memory decoding on: no write at all, sizes unknown. */
static void test_decoding_on(void)
{
    static struct fn f;
    struct bt_pci_info r;
    bcm4388(&f);
    f.cfg[1] |= 0x2;
    struct bt_cfg_io io = io_of(&f);
    assert(bt_pci_probe(&io, &r) == BT_PCI_OK);
    assert(!r.bars_sized && r.bar0_size == 0 && r.bar2_size == 0 && f.writes == 0);
}

static void test_absent_and_other(void)
{
    static struct fn f;
    struct bt_pci_info r;
    memset(&f, 0xff, sizeof(f.cfg));
    f.writes = 0;
    struct bt_cfg_io io = io_of(&f);
    assert(bt_pci_probe(&io, &r) == BT_PCI_ABSENT && f.writes == 0);

    bcm4388(&f);
    f.cfg[0] = (0x4434u << 16) | 0x14e4u; /* the Wi-Fi function */
    assert(bt_pci_probe(&io, &r) == BT_PCI_OTHER && r.device == 0x4434 && f.writes == 0);
    bcm4388(&f);
    f.cfg[3] = 0x00010000u; /* a bridge header */
    assert(bt_pci_probe(&io, &r) == BT_PCI_OTHER && f.writes == 0);
}

/* Malformed lists end the walk instead of looping or reading outside the space. */
static void test_bad_caps(void)
{
    static struct fn f;
    struct bt_pci_info r;
    struct bt_cfg_io io = io_of(&f);

    bcm4388(&f);
    put8(&f, 0x69, 0x48); /* PCIe -> PM: a loop */
    assert(bt_pci_probe(&io, &r) == BT_PCI_BAD_CAPS && r.caps_bad);
    assert(r.pm_cap == 0x48 && r.msi_cap == 0x58 && r.pcie_cap == 0x68);

    bcm4388(&f);
    put8(&f, 0x34, 0x20); /* inside the header */
    assert(bt_pci_probe(&io, &r) == BT_PCI_BAD_CAPS && !r.pm_cap);

    bcm4388(&f);
    f.cfg[0x150 / 4] = (0x100u << 20) | 0x001eu; /* L1SS -> AER: backwards */
    assert(bt_pci_probe(&io, &r) == BT_PCI_BAD_CAPS && r.n_ext == 3);

    bcm4388(&f);
    f.cfg[0x100 / 4] = 0; /* no extended capabilities */
    assert(bt_pci_probe(&io, &r) == BT_PCI_OK && r.n_ext == 0);

    bcm4388(&f);
    f.cfg[1] &= ~(0x10u << 16); /* no capability list at all */
    assert(bt_pci_probe(&io, &r) == BT_PCI_OK && !r.pm_cap && !r.pcie_cap && r.n_ext == 0);
}

/* A 32-bit BAR is not taken for the 64-bit pair. */
static void test_bar_types(void)
{
    static struct fn f;
    struct bt_pci_info r;
    struct bt_cfg_io io = io_of(&f);
    bcm4388(&f);
    f.cfg[4] = 0x0; /* 32-bit memory */
    assert(bt_pci_probe(&io, &r) == BT_PCI_OK);
    assert(r.bar0_size == 0 && r.bar2_size == 0x1000000 && f.writes == 4);
}

int main(void)
{
    test_bcm4388();
    test_decoding_on();
    test_absent_and_other();
    test_bad_caps();
    test_bar_types();
    printf("bt_pci_probe_test: ok\n");
    return 0;
}
