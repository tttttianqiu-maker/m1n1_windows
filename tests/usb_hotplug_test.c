#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../src/usb_hotplug.h"

/* Measured on the J613 guest port (EXP-20261107-030): stick plugged, source, DFP, VCONN. */
#define ST_PLUGGED 0x100248fdu
/* The one sample taken during a replug there: PP_HV switch off, plug still reported. */
#define ST_REPLUGGING 0x100240fdu
/* Nothing plugged: plug bit and connection state 0, sink, UFP. */
#define ST_EMPTY 0x10000000u
#define DS_USB2  0x00000011u /* DATA_CONNECTION | USB2_CONNECTION */

static enum usbhp_event feed_for(struct usbhp_det *d, u32 key, u64 *now, u64 ms)
{
    enum usbhp_event last = USBHP_EV_NONE;
    for (u64 end = *now + ms; *now <= end; *now += USBHP_POLL_MS) {
        enum usbhp_event ev = usbhp_det_feed(d, key, *now);
        if (ev != USBHP_EV_NONE) {
            assert(last == USBHP_EV_NONE); /* at most one event per settled change */
            last = ev;
        }
    }
    return last;
}

static void test_key(void)
{
    u32 k = usbhp_key(ST_PLUGGED, DS_USB2, true);
    assert(k & USBHP_KEY_PLUG);
    assert(((k & USBHP_KEY_CONN_MASK) >> 1) == 6); /* CONN_NO_R_A */
    assert(k & USBHP_KEY_DFP);
    assert(k & USBHP_KEY_USB_DATA);
    /* PP switch bits (the only difference in the replug sample) are not part of the key */
    assert(usbhp_key(ST_REPLUGGING, DS_USB2, true) == k);
    assert(usbhp_key(ST_EMPTY, 0, true) == 0);
    /* unknown DATA_STATUS: data follows the plug, so a failed read is never a "change" */
    assert(usbhp_key(ST_PLUGGED, 0, false) == k);
    assert(!(usbhp_key(ST_PLUGGED, 0, true) & USBHP_KEY_USB_DATA));
    assert(usbhp_key(ST_EMPTY, 0, false) == 0);
}

static void test_detector(void)
{
    struct usbhp_det d = {0};
    u64 now = 1000;
    u32 plugged = usbhp_key(ST_PLUGGED, DS_USB2, true), empty = usbhp_key(ST_EMPTY, 0, true);

    assert(usbhp_det_feed(&d, plugged, now) == USBHP_EV_INITIAL);
    assert(!usbhp_event_needs_resync(USBHP_EV_INITIAL));
    assert(feed_for(&d, plugged, &now, 3000) == USBHP_EV_NONE);

    /* unplug: reported once, only after the debounce time */
    u64 t_unplug = now;
    assert(usbhp_det_feed(&d, empty, now) == USBHP_EV_NONE);
    for (now += USBHP_POLL_MS; now - t_unplug < USBHP_DEBOUNCE_MS; now += USBHP_POLL_MS)
        assert(usbhp_det_feed(&d, empty, now) == USBHP_EV_NONE);
    assert(usbhp_det_feed(&d, empty, now) == USBHP_EV_DETACH);
    assert(usbhp_event_needs_resync(USBHP_EV_DETACH));
    assert(feed_for(&d, empty, &now, 3000) == USBHP_EV_NONE);

    /* plug in, with a bouncy contact: one attach */
    now += USBHP_POLL_MS;
    usbhp_det_feed(&d, plugged, now);
    now += USBHP_POLL_MS;
    usbhp_det_feed(&d, empty, now);
    now += USBHP_POLL_MS;
    assert(feed_for(&d, plugged, &now, 2000) == USBHP_EV_ATTACH);

    /* quick replug (unplugged for 2 polls): the end state is the same, the repeater was
       still reset by the PD chip -> resync */
    now += USBHP_POLL_MS;
    usbhp_det_feed(&d, empty, now);
    now += USBHP_POLL_MS;
    usbhp_det_feed(&d, empty, now);
    now += USBHP_POLL_MS;
    assert(feed_for(&d, plugged, &now, 2000) == USBHP_EV_REPLUG);
    assert(usbhp_event_needs_resync(USBHP_EV_REPLUG));

    /* connection state blip without the plug bit dropping: still a CC event */
    u32 blip = (plugged & ~USBHP_KEY_CONN_MASK) | (4u << 1);
    now += USBHP_POLL_MS;
    usbhp_det_feed(&d, blip, now);
    now += USBHP_POLL_MS;
    assert(feed_for(&d, plugged, &now, 2000) == USBHP_EV_REPLUG);

    /* only the USB data bit flickers: no resync */
    now += USBHP_POLL_MS;
    usbhp_det_feed(&d, plugged & ~USBHP_KEY_USB_DATA, now);
    now += USBHP_POLL_MS;
    enum usbhp_event g = feed_for(&d, plugged, &now, 2000);
    assert(g == USBHP_EV_GLITCH);
    assert(!usbhp_event_needs_resync(g));

    /* data role change while plugged (DFP -> UFP): Linux re-inits for a new role */
    assert(feed_for(&d, plugged & ~USBHP_KEY_DFP, &now, 2000) == USBHP_EV_CHANGE);
    assert(usbhp_event_needs_resync(USBHP_EV_CHANGE));

    /* a plug seen briefly while nothing was attached before and after */
    assert(feed_for(&d, empty, &now, 2000) == USBHP_EV_DETACH);
    now += USBHP_POLL_MS;
    usbhp_det_feed(&d, plugged, now);
    now += USBHP_POLL_MS;
    assert(feed_for(&d, empty, &now, 2000) == USBHP_EV_REPLUG);
    assert(d.events == 8);

    assert(!strcmp(usbhp_event_name(USBHP_EV_ATTACH), "attach"));
    assert(!strcmp(usbhp_event_name(USBHP_EV_DETACH), "detach"));
}

static void test_signal_cycle(void)
{
    struct usbhp_sig s = {0};
    u64 now = 50000;

    /* no event, nothing to do; the guest sees the hardware values */
    assert(usbhp_sig_tick(&s, now, true) == 0);
    assert(usbhp_usbsts_view(&s, 0x0) == 0x0);
    assert(usbhp_iman_view(&s, 0x2) == 0x2);

    /* glitches and the initial state never signal */
    usbhp_sig_event(&s, USBHP_EV_GLITCH);
    usbhp_sig_event(&s, USBHP_EV_INITIAL);
    assert(!s.pending);

    /* an event while Mu (not the OS) runs the controller waits */
    usbhp_sig_event(&s, USBHP_EV_ATTACH);
    assert(usbhp_sig_tick(&s, now, false) == USBHP_ACT_WAIT_OS);
    assert(s.st == USBHP_SIG_IDLE);

    /* OS running: HCE + EINT + IP shown, IRQ asked for */
    u32 act = usbhp_sig_tick(&s, now, true);
    assert(act == (USBHP_ACT_START | USBHP_ACT_INJECT));
    assert(s.st == USBHP_SIG_HCE && s.signals == 1);
    /* Windows' USBSTS while running: 0x0 -> HCE | EINT, no HSE yet, HCH from hardware */
    assert(usbhp_usbsts_view(&s, 0x0) == (USBHP_XHCI_USBSTS_HCE | USBHP_XHCI_USBSTS_EINT));
    assert(usbhp_iman_view(&s, 0x2) == 0x3);

    /* the ISR acknowledges EINT and IP (RW1C); HCE stays until the controller reset */
    usbhp_usbsts_written(&s, USBHP_XHCI_USBSTS_EINT);
    usbhp_iman_written(&s, 0x3);
    assert(usbhp_usbsts_view(&s, 0x0) == USBHP_XHCI_USBSTS_HCE);
    assert(usbhp_iman_view(&s, 0x2) == 0x2);
    /* a write of 0 to IMAN.IP (IE only) acknowledges nothing */
    s.virt_ip = true;
    usbhp_iman_written(&s, 0x2);
    assert(usbhp_iman_view(&s, 0x2) == 0x3);

    /* a second cable event while signalled is covered by the same reset */
    usbhp_sig_event(&s, USBHP_EV_DETACH);
    assert(!s.pending && s.ev == USBHP_EV_DETACH);

    /* no reset within 2 s: HSE added, IRQ again */
    assert(usbhp_sig_tick(&s, now + USBHP_ESCALATE_MS - 1, true) == 0);
    act = usbhp_sig_tick(&s, now + USBHP_ESCALATE_MS, true);
    assert(act == (USBHP_ACT_ESCALATE | USBHP_ACT_INJECT));
    assert(usbhp_usbsts_view(&s, USBHP_XHCI_USBSTS_HCH) ==
           (USBHP_XHCI_USBSTS_HCH | USBHP_XHCI_USBSTS_HSE | USBHP_XHCI_USBSTS_EINT |
            USBHP_XHCI_USBSTS_HCE));
    usbhp_usbsts_written(&s, USBHP_XHCI_USBSTS_HSE);
    assert(!(usbhp_usbsts_view(&s, 0) & USBHP_XHCI_USBSTS_HSE));

    /* Windows resets: the cycle answers, everything virtual is gone */
    u64 t_reset = now + 3000;
    assert(usbhp_sig_guest_hcrst(&s, t_reset));
    assert(s.st == USBHP_SIG_VERIFY && s.resets == 1);
    assert(usbhp_usbsts_view(&s, 0x1) == 0x1);
    assert(usbhp_iman_view(&s, 0x0) == 0x0);

    /* port connect seen: done */
    usbhp_sig_verify_done(&s, t_reset + 800);
    assert(s.st == USBHP_SIG_IDLE);
    assert(usbhp_sig_tick(&s, t_reset + 900, true) == 0);

    /* the next event waits out the gap, then starts a new cycle */
    usbhp_sig_event(&s, USBHP_EV_DETACH);
    assert(usbhp_sig_tick(&s, t_reset + 800 + USBHP_MIN_GAP_MS - 1, true) == 0);
    assert(usbhp_sig_tick(&s, t_reset + 800 + USBHP_MIN_GAP_MS, true) ==
           (USBHP_ACT_START | USBHP_ACT_INJECT));
    assert(s.signals == 2);

    /* Windows ignores everything: give up after 10 s, take the error back */
    u64 t1 = t_reset + 800 + USBHP_MIN_GAP_MS;
    assert(usbhp_sig_tick(&s, t1 + USBHP_ESCALATE_MS, true) & USBHP_ACT_ESCALATE);
    assert(usbhp_sig_tick(&s, t1 + USBHP_GIVEUP_MS - 1, true) == 0);
    assert(usbhp_sig_tick(&s, t1 + USBHP_GIVEUP_MS, true) == USBHP_ACT_GIVEUP);
    assert(s.st == USBHP_SIG_IDLE && s.giveups == 1);
    assert(usbhp_usbsts_view(&s, 0x0) == 0x0);
    assert(usbhp_iman_view(&s, 0x2) == 0x2);
    /* a late reset is the OS's own, not ours */
    assert(!usbhp_sig_guest_hcrst(&s, t1 + USBHP_GIVEUP_MS + 5));
}

static void test_verify_timeout_and_own_resets(void)
{
    struct usbhp_sig s = {0};
    u64 now = 1000;

    /* an OS reset of its own (boot, Windows recovery) clears a waiting event: the ordered
       sequence at that reset resyncs the port anyway */
    usbhp_sig_event(&s, USBHP_EV_ATTACH);
    assert(usbhp_sig_tick(&s, now, false) == USBHP_ACT_WAIT_OS);
    assert(!usbhp_sig_guest_hcrst(&s, now + 10));
    assert(!s.pending);
    assert(usbhp_sig_tick(&s, now + 20, true) == 0);

    /* reset answered, but no port connect within 5 s (expected after a detach) */
    usbhp_sig_event(&s, USBHP_EV_DETACH);
    assert(usbhp_sig_tick(&s, now + 100, true) & USBHP_ACT_START);
    assert(usbhp_sig_guest_hcrst(&s, now + 400));
    assert(usbhp_sig_tick(&s, now + 400 + USBHP_VERIFY_MS - 1, true) == 0);
    assert(usbhp_sig_tick(&s, now + 400 + USBHP_VERIFY_MS, true) == USBHP_ACT_VERIFY_TIMEOUT);
    assert(s.st == USBHP_SIG_IDLE);

    /* a new event during VERIFY starts a new cycle once the gap from the reset is over */
    usbhp_sig_event(&s, USBHP_EV_ATTACH);
    u64 t = now + 20000;
    assert(usbhp_sig_tick(&s, t, true) & USBHP_ACT_START);
    assert(usbhp_sig_guest_hcrst(&s, t + 100));
    usbhp_sig_event(&s, USBHP_EV_DETACH);
    assert(usbhp_sig_tick(&s, t + 100 + USBHP_MIN_GAP_MS - 1, true) == 0);
    assert(s.st == USBHP_SIG_VERIFY);
    assert(usbhp_sig_tick(&s, t + 100 + USBHP_MIN_GAP_MS, true) ==
           (USBHP_ACT_START | USBHP_ACT_INJECT));
    assert(s.st == USBHP_SIG_HCE && s.signals == 3);
}

int main(void)
{
    test_key();
    test_detector();
    test_signal_cycle();
    test_verify_timeout_and_own_resets();
    printf("usb_hotplug_test: ok\n");
    return 0;
}
