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

int main(void)
{
    test_order();
    test_no_core_and_bad_id();
    printf("usb_guest_reset_seq_test: ok\n");
    return 0;
}
