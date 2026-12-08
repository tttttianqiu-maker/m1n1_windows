/* SPDX-License-Identifier: MIT */

#include "usb_guest_reset_seq.h"

/*
 * Exactly the order of m1n1 usb_guest_port_reset_ordered() as hardware-run with
 * `j613 usb reset` (build 40+); set/clear/mask are read-modify-write like the m1n1
 * set32/clear32/mask32 helpers.
 */

static u32 rd(const struct usb_reset_io *io, u64 a)
{
    return io->read32(io->ctx, a);
}

static void wr(const struct usb_reset_io *io, u64 a, u32 v)
{
    io->write32(io->ctx, a, v);
}

static void set(const struct usb_reset_io *io, u64 a, u32 bits)
{
    wr(io, a, rd(io, a) | bits);
}

static void clr(const struct usb_reset_io *io, u64 a, u32 bits)
{
    wr(io, a, rd(io, a) & ~bits);
}

static void mask(const struct usb_reset_io *io, u64 a, u32 clear, u32 setbits)
{
    wr(io, a, (rd(io, a) & ~clear) | setbits);
}

static void delay(const struct usb_reset_io *io, u32 us)
{
    io->udelay(io->ctx, us);
}

int usb_guest_reset_seq(const struct usb_reset_io *io, const struct usb_reset_regs *r,
                        struct usb_reset_result *res)
{
    u64 ph = r->ph, u2 = r->u2, core = r->core, dwc3 = r->dwc3;

    /* 1. DWC3 into reset with its clamps on (atcphy_dwc3_reset_assert) */
    clr(io, ph + USBRS_PH_AON_GEN, USBRS_PH_AON_GEN_DWC3_RESET_N);
    set(io, ph + USBRS_PH_AON_GEN, USBRS_PH_AON_GEN_DWC3_FORCE_CLAMP_EN);
    delay(io, 10);

    /* 2. USB2 PHY off (atcphy_usb2_power_off) */
    wr(io, u2 + USBRS_U2_USBCTL, USBRS_U2_USBCTL_ISOLATION);
    delay(io, 10);
    set(io, u2 + USBRS_U2_CTL, USBRS_U2_CTL_SIDDQ);
    delay(io, 10);
    set(io, u2 + USBRS_U2_CTL, USBRS_U2_CTL_PORT_RESET);
    delay(io, 10);
    set(io, u2 + USBRS_U2_CTL, USBRS_U2_CTL_RESET);
    delay(io, 10);
    clr(io, u2 + USBRS_U2_CTL, USBRS_U2_CTL_APB_RESETN);
    delay(io, 10);
    set(io, u2 + USBRS_U2_MISCTUNE, USBRS_U2_MISCTUNE_GATES);
    delay(io, 100);

    /* 3. USB2 PHY on, host mode (atcphy_usb2_power_on) */
    set(io, u2 + USBRS_U2_SIG, USBRS_U2_SIG_VBUS_FORCE);
    delay(io, 10);
    clr(io, u2 + USBRS_U2_CTL, USBRS_U2_CTL_SIDDQ);
    delay(io, 10);
    clr(io, u2 + USBRS_U2_CTL, USBRS_U2_CTL_RESET);
    delay(io, 10);
    clr(io, u2 + USBRS_U2_CTL, USBRS_U2_CTL_PORT_RESET);
    delay(io, 10);
    if (core) {
        u32 evt = rd(io, core + USBRS_ATC_EVT_USB2_CTL);
        set(io, core + USBRS_ATC_EVT_USB2_CTL,
            USBRS_ATC_EVT_USB2_CTL_LOAD_CNT | USBRS_ATC_EVT_USB2_CTL_EVT_EN);
        delay(io, 10);
        if (io->evt_done)
            io->evt_done(io->ctx, evt, rd(io, core + USBRS_ATC_EVT_USB2_CTL));
    }
    set(io, u2 + USBRS_U2_CTL, USBRS_U2_CTL_APB_RESETN);
    delay(io, 10);
    clr(io, u2 + USBRS_U2_MISCTUNE, USBRS_U2_MISCTUNE_GATES);
    wr(io, u2 + USBRS_U2_USBCTL, USBRS_U2_USBCTL_RUN);
    set(io, u2 + USBRS_U2_SIG, USBRS_U2_SIG_HOST);
    delay(io, 50);

    /* 4. DWC3 out of reset (atcphy_dwc3_reset_deassert) */
    clr(io, ph + USBRS_PH_AON_GEN, USBRS_PH_AON_GEN_DWC3_FORCE_CLAMP_EN);
    set(io, ph + USBRS_PH_AON_GEN, USBRS_PH_AON_GEN_DWC3_RESET_N);
    delay(io, 100);

    u32 id = rd(io, dwc3 + USBRS_DWC3_GSNPSID);
    if (res)
        res->snpsid = id;
    if ((id & 0xffff0000) != 0x33310000 && (id & 0xffff0000) != 0x55330000)
        return -1; /* never touch an unknown or still-held core */

    /* 5. Mu's Dwc3XhciCoreInit + AppleUsbTypeCBringupDxeInitializeUsbController */
    set(io, dwc3 + USBRS_DWC3_GCTL, USBRS_DWC3_GCTL_CORESOFTRESET);
    set(io, dwc3 + USBRS_DWC3_GUSB3PIPECTL, USBRS_DWC3_PHYSOFTRST);
    set(io, dwc3 + USBRS_DWC3_GUSB2PHYCFG, USBRS_DWC3_PHYSOFTRST);
    delay(io, 100000);
    clr(io, dwc3 + USBRS_DWC3_GUSB3PIPECTL, USBRS_DWC3_PHYSOFTRST);
    clr(io, dwc3 + USBRS_DWC3_GUSB2PHYCFG, USBRS_DWC3_PHYSOFTRST);
    delay(io, 100000);
    clr(io, dwc3 + USBRS_DWC3_GCTL, USBRS_DWC3_GCTL_CORESOFTRESET);
    /* SCALEDOWN=0, DISSCRAMBLE=0, PRTCAPDIR=host; DSBLCLKGTNG=0 only with clock power-opt */
    u32 gctl_clear = (3U << 4) | BIT(3) | (3U << 12);
    if (((rd(io, dwc3 + USBRS_DWC3_GHWPARAMS1) >> 24) & 3) == 1)
        gctl_clear |= BIT(0);
    mask(io, dwc3 + USBRS_DWC3_GCTL, gctl_clear, 1U << 12);
    wr(io, dwc3 + USBRS_APPLE_CIO_LFPS, 0x0f800f80);
    wr(io, dwc3 + USBRS_APPLE_CIO_BW_NGT, 0x0fc00fc0);
    mask(io, dwc3 + USBRS_APPLE_CIO_LINK_TIMER, 0x00ffffff, 0x00140a10);
    wr(io, dwc3 + USBRS_DWC3_GUSB2PHYCFG, rd(io, dwc3 + USBRS_DWC3_GUSB2PHYCFG));
    set(io, dwc3 + USBRS_DWC3_GFLADJ, BIT(7) | 0x20);
    mask(io, dwc3 + USBRS_DWC3_GSBUSCFG0, 0xff, 0x0f);
    set(io, dwc3 + USBRS_DWC3_GSBUSCFG1, 0xf00);
    return 0;
}

/* In the order Linux dwc3-apple applies them (gbl-default, dbg, link). */
const struct usb_drd_tunable_block usb_drd_tunable_blocks[USBRS_DRD_TUNABLE_COUNT] = {
    {"tunable_DRD_USB31_GBL_DEFAULT", 0xc100, 0x600},
    {"tunable_DRD_USB31_DBG_DEFAULT", 0xd800, 0x800},
    {"tunable_LINK_REGS_DEFAULT", 0xd000, 0x800},
};

const struct usb_drd_tunable_block usb_drd_gbl_host_block = {"tunable_DRD_USB31_GBL_HOST", 0xc100,
                                                              0x600};

static u32 le32_at(const uint8_t *p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

int usb_drd_tunables_check(const void *raw, u32 len, u32 block_size)
{
    const uint8_t *p = raw;

    if (!raw || !len || len % 12)
        return -1;
    for (u32 i = 0; i < len; i += 12) {
        u32 word = le32_at(p + i);
        u32 offset = word & 0xffffff, size = word >> 24;

        if (size != 32 || offset % 4 || offset > block_size - 4)
            return -1;
    }
    return (int)(len / 12);
}

void usb_drd_tunables_apply(const struct usb_reset_io *io, u64 block_base, const void *raw,
                            u32 len)
{
    const uint8_t *p = raw;

    for (u32 i = 0; i + 12 <= len; i += 12) {
        u32 offset = le32_at(p + i) & 0xffffff;
        u32 m = le32_at(p + i + 4), v = le32_at(p + i + 8);

        mask(io, block_base + offset, m, v);
    }
}

void usb_drd_tunables_apply_all(const struct usb_reset_io *io, u64 dwc3,
                                const void *const raw[USBRS_DRD_TUNABLE_COUNT],
                                const u32 len[USBRS_DRD_TUNABLE_COUNT], const void *host,
                                u32 host_len)
{
    for (int i = 0; i < USBRS_DRD_TUNABLE_COUNT; i++) {
        usb_drd_tunables_apply(io, dwc3 + usb_drd_tunable_blocks[i].base, raw[i], len[i]);
        /* index 0 is tunable_DRD_USB31_GBL_DEFAULT (usb_drd_tunable_blocks) */
        if (i == 0 && host)
            usb_drd_tunables_apply(io, dwc3 + usb_drd_gbl_host_block.base, host, host_len);
    }
}
