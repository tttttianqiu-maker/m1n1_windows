/* SPDX-License-Identifier: MIT */

#include "usb_hotplug.h"

u32 usbhp_key(u32 status, u32 data_status, bool data_known)
{
    u32 key = status & (USBHP_TPS_STATUS_PLUG_PRESENT | USBHP_TPS_STATUS_CONN_STATE_MASK);

    if (status & USBHP_TPS_STATUS_DATAROLE)
        key |= USBHP_KEY_DFP;
    /*
     * Linux cd321x_update_work() picks the USB role from DATA_STATUS USB2/USB3 connection.
     * Without a DATA_STATUS reading, assume data whenever a plug is present, so a
     * failed read never looks like a data change.
     */
    if (data_known) {
        if (data_status & (USBHP_TPS_DATA_CONNECTION | USBHP_TPS_DATA_USB2_CONNECTION |
                           USBHP_TPS_DATA_USB3_CONNECTION))
            key |= USBHP_KEY_USB_DATA;
    } else if (status & USBHP_TPS_STATUS_PLUG_PRESENT) {
        key |= USBHP_KEY_USB_DATA;
    }
    return key;
}

enum usbhp_event usbhp_det_feed(struct usbhp_det *d, u32 key, u64 now_ms)
{
    if (!d->have) {
        d->have = true;
        d->stable = d->last = key;
        d->dirty = d->saw_unplug = d->saw_plug = d->saw_cc = false;
        return USBHP_EV_INITIAL;
    }

    if (key != d->last) {
        d->last = key;
        d->last_change_ms = now_ms;
        d->dirty = true;
        if (key & USBHP_KEY_PLUG)
            d->saw_plug = true;
        else
            d->saw_unplug = true;
        if ((key ^ d->stable) & USBHP_KEY_CC_MASK)
            d->saw_cc = true;
        return USBHP_EV_NONE;
    }

    if (!d->dirty || now_ms - d->last_change_ms < USBHP_DEBOUNCE_MS)
        return USBHP_EV_NONE;

    /* Stable for the debounce time after a change: commit. */
    u32 old = d->stable;
    bool was = old & USBHP_KEY_PLUG, is = key & USBHP_KEY_PLUG;
    enum usbhp_event ev;

    if (!was && is)
        ev = USBHP_EV_ATTACH;
    else if (was && !is)
        ev = USBHP_EV_DETACH;
    else if (is) /* plugged before and after */
        ev = d->saw_unplug || d->saw_cc ? USBHP_EV_REPLUG
             : key != old               ? USBHP_EV_CHANGE
                                        : USBHP_EV_GLITCH;
    else /* unplugged before and after: only a plug seen in between matters */
        ev = d->saw_plug ? USBHP_EV_REPLUG : USBHP_EV_GLITCH;

    d->stable = key;
    d->dirty = d->saw_unplug = d->saw_plug = d->saw_cc = false;
    d->events++;
    return ev;
}

bool usbhp_event_needs_resync(enum usbhp_event ev)
{
    return ev == USBHP_EV_ATTACH || ev == USBHP_EV_DETACH || ev == USBHP_EV_REPLUG ||
           ev == USBHP_EV_CHANGE;
}

const char *usbhp_event_name(enum usbhp_event ev)
{
    switch (ev) {
        case USBHP_EV_NONE:
            return "none";
        case USBHP_EV_INITIAL:
            return "initial";
        case USBHP_EV_ATTACH:
            return "attach";
        case USBHP_EV_DETACH:
            return "detach";
        case USBHP_EV_REPLUG:
            return "replug";
        case USBHP_EV_CHANGE:
            return "change";
        case USBHP_EV_GLITCH:
            return "glitch";
    }
    return "?";
}

void usbhp_sig_event(struct usbhp_sig *s, enum usbhp_event ev)
{
    if (!usbhp_event_needs_resync(ev))
        return;
    /* While HCE is already shown, the reset it asks for covers this event too. */
    if (s->st == USBHP_SIG_HCE || s->st == USBHP_SIG_HSE) {
        s->ev = ev;
        return;
    }
    s->pending = true;
    s->ev = ev;
}

static void sig_clear_virtual(struct usbhp_sig *s)
{
    s->virt_ip = s->virt_eint = s->virt_hse = false;
}

u32 usbhp_sig_tick(struct usbhp_sig *s, u64 now_ms, bool os_runs_controller)
{
    u32 act = 0;

    switch (s->st) {
        case USBHP_SIG_HCE:
            if (now_ms - s->t0 >= USBHP_ESCALATE_MS) {
                s->st = USBHP_SIG_HSE;
                s->virt_hse = s->virt_ip = s->virt_eint = true;
                act |= USBHP_ACT_ESCALATE | USBHP_ACT_INJECT;
            }
            return act;
        case USBHP_SIG_HSE:
            if (now_ms - s->t0 >= USBHP_GIVEUP_MS) {
                s->st = USBHP_SIG_IDLE;
                sig_clear_virtual(s);
                s->last_end = now_ms;
                s->giveups++;
                act |= USBHP_ACT_GIVEUP;
            }
            return act;
        case USBHP_SIG_VERIFY:
            if (now_ms - s->t0 >= USBHP_VERIFY_MS) {
                s->st = USBHP_SIG_IDLE;
                s->last_end = now_ms;
                act |= USBHP_ACT_VERIFY_TIMEOUT;
            } else if (!s->pending) {
                return act;
            }
            break;
        case USBHP_SIG_IDLE:
            break;
    }

    if (!s->pending)
        return act;
    if (!os_runs_controller)
        return act | USBHP_ACT_WAIT_OS;
    if (s->last_end && now_ms - s->last_end < USBHP_MIN_GAP_MS)
        return act;

    /* Start a cycle (also abandons a VERIFY still running: a new cable event wins). */
    s->pending = false;
    s->st = USBHP_SIG_HCE;
    s->t0 = now_ms;
    s->virt_ip = s->virt_eint = true;
    s->virt_hse = false;
    s->signals++;
    return act | USBHP_ACT_START | USBHP_ACT_INJECT;
}

bool usbhp_sig_guest_hcrst(struct usbhp_sig *s, u64 now_ms)
{
    /* Any OS controller reset runs the ordered PHY + DWC3 sequence: it resyncs a pending
       event as well. */
    bool ours = s->st == USBHP_SIG_HCE || s->st == USBHP_SIG_HSE;

    s->pending = false;
    sig_clear_virtual(s);
    if (!ours)
        return false;
    s->st = USBHP_SIG_VERIFY;
    s->t0 = now_ms;
    s->last_end = now_ms; /* the gap to a next signal counts from this reset */
    s->resets++;
    return true;
}

void usbhp_sig_verify_done(struct usbhp_sig *s, u64 now_ms)
{
    if (s->st != USBHP_SIG_VERIFY)
        return;
    s->st = USBHP_SIG_IDLE;
    s->last_end = now_ms;
}

bool usbhp_sig_signalling(const struct usbhp_sig *s)
{
    return s->st == USBHP_SIG_HCE || s->st == USBHP_SIG_HSE;
}

u32 usbhp_usbsts_view(const struct usbhp_sig *s, u32 hw)
{
    if (!usbhp_sig_signalling(s))
        return hw;
    hw |= USBHP_XHCI_USBSTS_HCE;
    if (s->virt_hse)
        hw |= USBHP_XHCI_USBSTS_HSE;
    if (s->virt_eint)
        hw |= USBHP_XHCI_USBSTS_EINT;
    return hw;
}

u32 usbhp_iman_view(const struct usbhp_sig *s, u32 hw)
{
    if (usbhp_sig_signalling(s) && s->virt_ip)
        hw |= USBHP_XHCI_IMAN_IP;
    return hw;
}

void usbhp_usbsts_written(struct usbhp_sig *s, u32 val)
{
    /* HSE and EINT are RW1C; HCE is RO and only a controller reset clears it. */
    if (val & USBHP_XHCI_USBSTS_HSE)
        s->virt_hse = false;
    if (val & USBHP_XHCI_USBSTS_EINT)
        s->virt_eint = false;
}

void usbhp_iman_written(struct usbhp_sig *s, u32 val)
{
    if (val & USBHP_XHCI_IMAN_IP) /* RW1C */
        s->virt_ip = false;
}
