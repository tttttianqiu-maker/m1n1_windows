#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../src/usb_guest_reset_seq.h"

/*
 * Fake MMIO: a small register file plus a write log, so the test can check the Linux order
 * (atc.c / dwc3-apple.c) the sequence promises: DWC3 held in reset with clamps before the
 * USB2 PHY is touched, PHY fully off before it comes back, DWC3 released only after the
 * PHY runs in host mode, and no DWC3 register access while the DWC3 is in reset.
 */
#define PH   0x100000ull
#define U2   0x200000ull
#define CORE 0x300000ull
#define DWC3 0x400000ull

#define NREGS 64
struct fake {
    u64 addr[NREGS];
    u32 val[NREGS];
    int n;
    struct {
        u64 addr;
        u32 val;
    } wlog[256];
    int nw;
    u64 delay_us;
    int dwc3_access_in_reset;
    int evt_calls;
    u32 evt_before, evt_after;
};

static u32 *reg(struct fake *f, u64 a)
{
    for (int i = 0; i < f->n; i++)
        if (f->addr[i] == a)
            return &f->val[i];
    assert(f->n < NREGS);
    f->addr[f->n] = a;
    f->val[f->n] = 0;
    return &f->val[f->n++];
}

static int dwc3_in_reset(struct fake *f)
{
    return !(*reg(f, PH + USBRS_PH_AON_GEN) & USBRS_PH_AON_GEN_DWC3_RESET_N);
}

static u32 f_read(void *ctx, u64 a)
{
    struct fake *f = ctx;
    if (a >= DWC3 && dwc3_in_reset(f))
        f->dwc3_access_in_reset++;
    return *reg(f, a);
}

static void f_write(void *ctx, u64 a, u32 v)
{
    struct fake *f = ctx;
    if (a >= DWC3 && dwc3_in_reset(f))
        f->dwc3_access_in_reset++;
    *reg(f, a) = v;
    assert(f->nw < 256);
    f->wlog[f->nw].addr = a;
    f->wlog[f->nw].val = v;
    f->nw++;
}

static void f_udelay(void *ctx, u32 us)
{
    ((struct fake *)ctx)->delay_us += us;
}

static void f_evt(void *ctx, u32 before, u32 after)
{
    struct fake *f = ctx;
    f->evt_calls++;
    f->evt_before = before;
    f->evt_after = after;
}

/* index of the first write to addr after position `from` whose value matches (v & m) == want */
static int find_write(struct fake *f, int from, u64 a, u32 m, u32 want)
{
    for (int i = from; i < f->nw; i++)
        if (f->wlog[i].addr == a && (f->wlog[i].val & m) == want)
            return i;
    return -1;
}

static void setup(struct fake *f)
{
    memset(f, 0, sizeof(*f));
    /* the state the hardware run starts from: DWC3 out of reset, PHY running in host mode
       (EXP-20261107-034 values) */
    *reg(f, PH + USBRS_PH_AON_GEN) = USBRS_PH_AON_GEN_DWC3_RESET_N;
    *reg(f, U2 + USBRS_U2_USBCTL) = 0x102;
    *reg(f, U2 + USBRS_U2_CTL) = USBRS_U2_CTL_APB_RESETN;
    *reg(f, U2 + USBRS_U2_SIG) = 0x1c1700f;
    *reg(f, U2 + USBRS_U2_MISCTUNE) = 0x8c0813;
    *reg(f, CORE + USBRS_ATC_EVT_USB2_CTL) = 0;
    *reg(f, DWC3 + USBRS_DWC3_GSNPSID) = 0x5533330a;
    *reg(f, DWC3 + USBRS_DWC3_GCTL) = 0x30c11004;
    *reg(f, DWC3 + USBRS_DWC3_GUSB2PHYCFG) = 0x102400;
    *reg(f, DWC3 + USBRS_DWC3_GUSB3PIPECTL) = 0x1021102;
    *reg(f, DWC3 + USBRS_DWC3_GHWPARAMS1) = 0x01000000; /* clock power-opt */
    *reg(f, DWC3 + USBRS_APPLE_CIO_LINK_TIMER) = 0xab000000;
}

static void test_order(void)
{
    struct fake f;
    setup(&f);
    struct usb_reset_io io = {f_read, f_write, f_udelay, f_evt, &f};
    struct usb_reset_regs r = {PH, U2, CORE, DWC3};
    struct usb_reset_result res = {0};

    assert(usb_guest_reset_seq(&io, &r, &res) == 0);
    assert(res.snpsid == 0x5533330a);
    assert(f.dwc3_access_in_reset == 0);

    /* 1. reset asserted, then clamps on, before any PHY write */
    int w_reset = find_write(&f, 0, PH + USBRS_PH_AON_GEN, USBRS_PH_AON_GEN_DWC3_RESET_N, 0);
    int w_clamp = find_write(&f, 0, PH + USBRS_PH_AON_GEN,
                             USBRS_PH_AON_GEN_DWC3_FORCE_CLAMP_EN | USBRS_PH_AON_GEN_DWC3_RESET_N,
                             USBRS_PH_AON_GEN_DWC3_FORCE_CLAMP_EN);
    assert(w_reset == 0 && w_clamp == 1);

    /* 2. PHY off: isolation, SIDDQ, PORT_RESET, RESET, APB reset, gates - in this order */
    int w_iso = find_write(&f, 0, U2 + USBRS_U2_USBCTL, ~0u, USBRS_U2_USBCTL_ISOLATION);
    int w_siddq = find_write(&f, 0, U2 + USBRS_U2_CTL, USBRS_U2_CTL_SIDDQ, USBRS_U2_CTL_SIDDQ);
    int w_preset =
        find_write(&f, 0, U2 + USBRS_U2_CTL, USBRS_U2_CTL_PORT_RESET, USBRS_U2_CTL_PORT_RESET);
    int w_rst = find_write(&f, 0, U2 + USBRS_U2_CTL, USBRS_U2_CTL_RESET, USBRS_U2_CTL_RESET);
    int w_apb = find_write(&f, 0, U2 + USBRS_U2_CTL, USBRS_U2_CTL_APB_RESETN, 0);
    int w_gates =
        find_write(&f, 0, U2 + USBRS_U2_MISCTUNE, USBRS_U2_MISCTUNE_GATES, USBRS_U2_MISCTUNE_GATES);
    assert(w_clamp < w_iso && w_iso < w_siddq && w_siddq < w_preset && w_preset < w_rst &&
           w_rst < w_apb && w_apb < w_gates);

    /* 3. PHY on: VBUS force, SIDDQ off, RESET off, PORT_RESET off, EVT, APB, gates off,
          RUN, host bits */
    int w_vbus = find_write(&f, w_gates, U2 + USBRS_U2_SIG, USBRS_U2_SIG_VBUS_FORCE,
                            USBRS_U2_SIG_VBUS_FORCE);
    int w_siddq0 = find_write(&f, w_gates, U2 + USBRS_U2_CTL, USBRS_U2_CTL_SIDDQ, 0);
    int w_rst0 = find_write(&f, w_siddq0, U2 + USBRS_U2_CTL, USBRS_U2_CTL_RESET, 0);
    int w_preset0 = find_write(&f, w_rst0, U2 + USBRS_U2_CTL, USBRS_U2_CTL_PORT_RESET, 0);
    int w_evt = find_write(&f, w_gates, CORE + USBRS_ATC_EVT_USB2_CTL, 0x9, 0x9);
    int w_apb1 = find_write(&f, w_gates, U2 + USBRS_U2_CTL, USBRS_U2_CTL_APB_RESETN,
                            USBRS_U2_CTL_APB_RESETN);
    int w_gates0 = find_write(&f, w_gates + 1, U2 + USBRS_U2_MISCTUNE, USBRS_U2_MISCTUNE_GATES, 0);
    int w_run = find_write(&f, w_gates, U2 + USBRS_U2_USBCTL, ~0u, USBRS_U2_USBCTL_RUN);
    int w_host = find_write(&f, w_run, U2 + USBRS_U2_SIG, USBRS_U2_SIG_HOST, USBRS_U2_SIG_HOST);
    assert(w_vbus > w_gates && w_vbus < w_siddq0 && w_siddq0 < w_rst0 && w_rst0 < w_preset0 &&
           w_preset0 < w_evt && w_evt < w_apb1 && w_apb1 < w_gates0 && w_gates0 < w_run &&
           w_run < w_host);
    assert(f.evt_calls == 1 && f.evt_before == 0 && f.evt_after == 0x9);

    /* 4. clamps off, then reset released - only after the PHY runs in host mode */
    int w_unclamp =
        find_write(&f, w_host, PH + USBRS_PH_AON_GEN, USBRS_PH_AON_GEN_DWC3_FORCE_CLAMP_EN, 0);
    int w_release = find_write(&f, w_host, PH + USBRS_PH_AON_GEN, USBRS_PH_AON_GEN_DWC3_RESET_N,
                               USBRS_PH_AON_GEN_DWC3_RESET_N);
    assert(w_unclamp > w_host && w_release == w_unclamp + 1);

    /* 5. first DWC3 write comes after the release: core soft reset, PHY soft resets */
    int first_dwc3 = -1;
    for (int i = 0; i < f.nw; i++)
        if (f.wlog[i].addr >= DWC3) {
            first_dwc3 = i;
            break;
        }
    assert(first_dwc3 > w_release);
    assert(f.wlog[first_dwc3].addr == DWC3 + USBRS_DWC3_GCTL &&
           (f.wlog[first_dwc3].val & USBRS_DWC3_GCTL_CORESOFTRESET));

    /* end state: host mode PRTCAPDIR=1, soft resets released, Apple CIO values, PHY host */
    u32 gctl = *reg(&f, DWC3 + USBRS_DWC3_GCTL);
    assert(((gctl >> 12) & 3) == 1);
    assert(!(gctl & USBRS_DWC3_GCTL_CORESOFTRESET));
    assert(!(gctl & BIT(0)));               /* DSBLCLKGTNG cleared with power-opt 1 */
    assert(!(gctl & ((3u << 4) | BIT(3)))); /* SCALEDOWN, DISSCRAMBLE */
    assert(!(*reg(&f, DWC3 + USBRS_DWC3_GUSB2PHYCFG) & USBRS_DWC3_PHYSOFTRST));
    assert(!(*reg(&f, DWC3 + USBRS_DWC3_GUSB3PIPECTL) & USBRS_DWC3_PHYSOFTRST));
    assert(*reg(&f, DWC3 + USBRS_APPLE_CIO_LFPS) == 0x0f800f80);
    assert(*reg(&f, DWC3 + USBRS_APPLE_CIO_BW_NGT) == 0x0fc00fc0);
    assert(*reg(&f, DWC3 + USBRS_APPLE_CIO_LINK_TIMER) == 0xab140a10);
    assert((*reg(&f, DWC3 + USBRS_DWC3_GSBUSCFG0) & 0xff) == 0x0f);
    assert(*reg(&f, PH + USBRS_PH_AON_GEN) == USBRS_PH_AON_GEN_DWC3_RESET_N);
    assert(*reg(&f, U2 + USBRS_U2_USBCTL) == USBRS_U2_USBCTL_RUN);
    assert((*reg(&f, U2 + USBRS_U2_SIG) & USBRS_U2_SIG_HOST) == USBRS_U2_SIG_HOST);
    assert(*reg(&f, U2 + USBRS_U2_CTL) == USBRS_U2_CTL_APB_RESETN);
    assert(!(*reg(&f, U2 + USBRS_U2_MISCTUNE) & USBRS_U2_MISCTUNE_GATES));
    /* the two 100 ms soft-reset holds of Mu's core init plus the short PHY waits */
    assert(f.delay_us >= 200000 && f.delay_us < 201000);
}

static void test_no_core_and_bad_id(void)
{
    struct fake f;
    setup(&f);
    struct usb_reset_io io = {f_read, f_write, f_udelay, NULL, &f};
    struct usb_reset_regs r = {PH, U2, 0, DWC3};
    struct usb_reset_result res = {0};

    /* T8103: no ATC core block, no EVT write */
    assert(usb_guest_reset_seq(&io, &r, &res) == 0);
    for (int i = 0; i < f.nw; i++)
        assert(f.wlog[i].addr != CORE);

    /* a DWC3 that does not answer after release: stop before touching any DWC3 register */
    setup(&f);
    *reg(&f, DWC3 + USBRS_DWC3_GSNPSID) = 0xffffffff;
    assert(usb_guest_reset_seq(&io, &r, &res) == -1);
    assert(res.snpsid == 0xffffffff);
    for (int i = 0; i < f.nw; i++)
        assert(f.wlog[i].addr < DWC3);
    /* and the port is left with the DWC3 released and the PHY up, as before the change */
    assert(*reg(&f, PH + USBRS_PH_AON_GEN) == USBRS_PH_AON_GEN_DWC3_RESET_N);
}


static void put_tunable(unsigned char *p, u32 offset, u32 size_bits, u32 m, u32 v)
{
    u32 w[3] = {offset | (size_bits << 24), m, v};
    for (int i = 0; i < 3; i++)
        for (int b = 0; b < 4; b++)
            p[i * 4 + b] = (unsigned char)(w[i] >> (8 * b));
}

/* ADT DRD tunables: 12-byte entries, 32-bit only, aligned, inside the block; RMW with mask */
static void test_drd_tunables(void)
{
    struct fake f;
    setup(&f);
    struct usb_reset_io io = {f_read, f_write, f_udelay, NULL, &f};
    unsigned char t[36];

    assert(usb_drd_tunable_blocks[0].base == 0xc100 && usb_drd_tunable_blocks[0].size == 0x600);
    assert(usb_drd_tunable_blocks[1].base == 0xd800 && usb_drd_tunable_blocks[2].base == 0xd000);

    put_tunable(t, 0x10, 32, 0x0000ff00, 0x00001200);   /* GCTL (0xc110) */
    put_tunable(t + 12, 0x5fc, 32, 0xffffffff, 0x1);    /* last word of the block */
    put_tunable(t + 24, 0x0, 32, 0x0000000f, 0x5);      /* GSBUSCFG0 */
    assert(usb_drd_tunables_check(t, 36, 0x600) == 3);
    *reg(&f, DWC3 + USBRS_DWC3_GCTL) = 0x30c1ab04;
    *reg(&f, DWC3 + USBRS_DWC3_GSBUSCFG0) = 0xf0;
    usb_drd_tunables_apply(&io, DWC3 + 0xc100, t, 36);
    assert(*reg(&f, DWC3 + USBRS_DWC3_GCTL) == 0x30c11204);
    assert(*reg(&f, DWC3 + 0xc100 + 0x5fc) == 0x1);
    assert(*reg(&f, DWC3 + USBRS_DWC3_GSBUSCFG0) == 0xf5);

    /* malformed lists are refused as a whole */
    assert(usb_drd_tunables_check(t, 35, 0x600) == -1);
    assert(usb_drd_tunables_check(t, 0, 0x600) == -1);
    assert(usb_drd_tunables_check(NULL, 12, 0x600) == -1);
    put_tunable(t + 12, 0x600, 32, 1, 1);               /* past the block */
    assert(usb_drd_tunables_check(t, 36, 0x600) == -1);
    put_tunable(t + 12, 0x12, 32, 1, 1);                /* unaligned */
    assert(usb_drd_tunables_check(t, 36, 0x600) == -1);
    put_tunable(t + 12, 0x10, 16, 1, 1);                /* not 32-bit */
    assert(usb_drd_tunables_check(t, 36, 0x600) == -1);
    put_tunable(t + 12, 0x7fc, 32, 1, 1);               /* fits the 0x800 dbg/link blocks */
    assert(usb_drd_tunables_check(t, 36, 0x800) == 3);
}

/* `j613 usbio gblhost`: dwc3-apple order gbl-default, gbl-host, dbg, link; the host list
   writes the same globals block, so a field both lists set ends with the host value */
static void test_drd_tunables_gbl_host(void)
{
    struct fake f;
    setup(&f);
    struct usb_reset_io io = {f_read, f_write, f_udelay, NULL, &f};
    unsigned char gd[12], gh[24], dbg[12], link[12];
    const void *raw[USBRS_DRD_TUNABLE_COUNT] = {gd, dbg, link};
    const u32 len[USBRS_DRD_TUNABLE_COUNT] = {12, 12, 12};

    assert(!strcmp(usb_drd_gbl_host_block.adt_name, "tunable_DRD_USB31_GBL_HOST"));
    assert(usb_drd_gbl_host_block.base == 0xc100 && usb_drd_gbl_host_block.size == 0x600);

    put_tunable(gd, 0x10, 32, 0x0000ff00, 0x00001200);     /* GCTL: default */
    put_tunable(gh, 0x10, 32, 0x0000ff00, 0x00003400);     /* GCTL: host overrides */
    put_tunable(gh + 12, 0x0, 32, 0x0000000f, 0x7);        /* GSBUSCFG0 */
    put_tunable(dbg, 0x4, 32, 0xffffffff, 0xd0);
    put_tunable(link, 0x8, 32, 0xffffffff, 0x11);
    assert(usb_drd_tunables_check(gh, 24, usb_drd_gbl_host_block.size) == 2);

    usb_drd_tunables_apply_all(&io, DWC3, raw, len, gh, 24);
    assert(f.nw == 5);
    assert(f.wlog[0].addr == DWC3 + 0xc110 && (f.wlog[0].val & 0xff00) == 0x1200);
    assert(f.wlog[1].addr == DWC3 + 0xc110 && (f.wlog[1].val & 0xff00) == 0x3400);
    assert(f.wlog[2].addr == DWC3 + 0xc100);
    assert(f.wlog[3].addr == DWC3 + 0xd804 && f.wlog[3].val == 0xd0);
    assert(f.wlog[4].addr == DWC3 + 0xd008 && f.wlog[4].val == 0x11);

    /* without a host list: the three defaults only, in their order */
    setup(&f);
    usb_drd_tunables_apply_all(&io, DWC3, raw, len, NULL, 0);
    assert(f.nw == 3);
    assert(f.wlog[0].addr == DWC3 + 0xc110 && f.wlog[1].addr == DWC3 + 0xd804 &&
           f.wlog[2].addr == DWC3 + 0xd008);

    /* HOSTDISCONNECT is bit 24 of SIG. The EXP-20261107-034 value (host mode, nothing
       plugged in) has it set, so on its own it does not mean a stuck PHY. */
    assert(USBRS_U2_SIG_HOSTDISCONNECT == (1U << 24));
    assert(0x1c1700fU & USBRS_U2_SIG_HOSTDISCONNECT);
}

int main(void)
{
    test_order();
    test_no_core_and_bad_id();
    test_drd_tunables();
    test_drd_tunables_gbl_host();
    printf("usb_guest_reset_seq_test: ok\n");
    return 0;
}
