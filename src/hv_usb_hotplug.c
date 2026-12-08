/* SPDX-License-Identifier: MIT */

/*
 * J613 guest-port USB hot-plug under Windows (`j613 usb hotplug`). Experimental, off by
 * default. Every line starts with "usbhp:" (scripts/j613-input.sh reads them).
 *
 * 1. hv_tick (interruptible CPU), every 100 ms: read-only SPMI read of the guest port's
 *    TPS6598x-family controller (hpm1) STATUS + DATA_STATUS, the same registers Linux tipd
 *    reads (it polls every 500 ms when it has no IRQ). m1n1 never writes INT_CLEAR or the
 *    masks here; INT_EVENT1 is only logged.
 * 2. usb_hotplug.c debounces that into attach/detach/replug events (500 ms, Linux
 *    CD321X_DEBOUNCE_DELAY_MS).
 * 3. On an event, while the OS runs the controller: the guest's USBSTS shows HCE
 *    (xHCI 1.2 5.4.2: "requires software to reset and reinitialize the xHC"), USBSTS.EINT
 *    and IMAN0.IP show an interrupt, and the xHCI's vINTID is injected once. No hardware
 *    register changes. After 2 s without a controller reset HSE is added and the IRQ sent
 *    again; after 10 s everything virtual is taken back.
 * 4. Windows' reset (USBCMD.HCRST, hv_vgic.c trap) runs the Linux-ordered PHY + DWC3
 *    sequence (usb_guest_port_reset_ordered, as `j613 usb reset`), then m1n1 watches
 *    PORTSC for 5 s and logs a RESULT line.
 */

#include "hv_usb_hotplug.h"
#include "hv_usbio.h"
#include "hv.h"
#include "hv_vgic.h"
#include "string.h"
#include "usb.h"
#include "usb_hotplug.h"
#include "utils.h"
#include "vsprintf.h"

/* Guest xHCI interrupt (usb-drd1 AIC 1030 -> vINTID 857, hv_exc.c / DSDT). */
#define USBHP_XHCI_VINTID 857
extern u64 hv_xhci_guest_irq_count;

static u32 hp_mode;
static DECLARE_SPINLOCK(hp_lock);
static struct usbhp_det hp_det;
static struct usbhp_sig hp_sig;
static bool hp_signalling; /* fast path for the trap: usbhp_sig_signalling(&hp_sig) */
static u64 hp_next_poll;
static u32 hp_read_fails, hp_busy;
static u32 hp_last_status, hp_last_data;
static bool hp_have_status, hp_have_data;
static u32 hp_raw_logs;
static bool hp_wait_logged;
static u32 hp_inject_retry;
static u32 hp_sts_reads, hp_iman_reads, hp_trap_logs;
static u64 hp_reset_ms;
static enum usbhp_event hp_reset_ev;
static bool hp_stopped; /* PD chip unreadable or too slow: no more samples this run */
static u32 hp_polls, hp_time_logs;

/* Stop sampling after this many failed reads in a row (60 s) ... */
#define USBHP_MAX_READ_FAILS 600
/* ... or when one sample holds hv_tick this long (the SPMI select can spin for seconds). */
#define USBHP_MAX_SAMPLE_US 50000
/* DATA_STATUS is read when STATUS moved and on every 5th poll otherwise (half the SPMI traffic). */
#define USBHP_DATA_EVERY 5

static u64 hp_now_ms(void)
{
    return ticks_to_msecs(get_ticks());
}

static void hp_publish(void)
{
    __atomic_store_n(&hp_signalling, usbhp_sig_signalling(&hp_sig), __ATOMIC_RELEASE);
}

int hv_usb_hotplug_set_mode(u32 mode)
{
    if (mode > HV_USB_HOTPLUG_WATCH)
        return 0;
    spin_lock(&hp_lock);
    hp_mode = mode;
    memset(&hp_det, 0, sizeof(hp_det));
    memset(&hp_sig, 0, sizeof(hp_sig));
    hp_publish();
    hp_next_poll = 0;
    hp_read_fails = hp_busy = hp_raw_logs = hp_inject_retry = 0;
    hp_sts_reads = hp_iman_reads = hp_trap_logs = 0;
    hp_have_status = hp_have_data = hp_wait_logged = false;
    hp_stopped = false;
    hp_polls = hp_time_logs = 0;
    spin_unlock(&hp_lock);

    if (mode == HV_USB_HOTPLUG_ON)
        hv_usb_ordered_reset = true;
    printf("usbhp: mode %s\n",
           mode == HV_USB_HOTPLUG_ON      ? "ON (cable event -> HCE to Windows -> ordered reset at "
                                            "its controller reset; ordered reset ON)"
           : mode == HV_USB_HOTPLUG_WATCH ? "WATCH (log cable events only, Windows untouched)"
                                          : "off");
    return 1;
}

bool hv_usb_hotplug_active(void)
{
    return hp_mode == HV_USB_HOTPLUG_ON;
}

static bool hp_lr_holds(u32 vintid)
{
    for (int lr = 0; lr < hv_vgic3_num_lrs(); lr++) {
        u64 v = hv_vgic3_read_lr(lr);
        if (((v >> ICH_LR_VIRTUAL_SHIFT) & ICH_LR_VIRTUAL_MASK) == vintid &&
            ((v >> ICH_LR_STATE_SHIFT) & ICH_LR_STATE_MASK))
            return true;
    }
    return false;
}

/* 1 injected, 0 retry later, -1 cannot (guest has the interrupt off) */
static int hp_inject(void)
{
    if (!hv_vgic3_irq_enabled(USBHP_XHCI_VINTID))
        return -1;
    if (hp_lr_holds(USBHP_XHCI_VINTID))
        return 1; /* one is pending already: the guest will read USBSTS/IMAN anyway */
    if (hv_vgic3_get_free_lr() < 0)
        return 0;
    hv_vgic3_inject_irq(USBHP_XHCI_VINTID, hv_vgic3_get_priority(USBHP_XHCI_VINTID), false, true,
                        false, 0);
    return 1;
}

static void hp_do_inject(const char *why)
{
    int r = hp_inject();
    if (r > 0) {
        hp_inject_retry = 0;
        printf("usbhp: xHCI interrupt (vINTID %u) sent: %s\n", USBHP_XHCI_VINTID, why);
    } else if (r < 0) {
        hp_inject_retry = 0;
        printf("usbhp: xHCI interrupt NOT sent (%s): Windows has vINTID %u disabled; it only "
               "sees HCE if it reads USBSTS on its own\n",
               why, USBHP_XHCI_VINTID);
    } else {
        hp_inject_retry = 20; /* no free list register: retry on the next polls */
    }
}

/* `j613 usbio diag`: USB2 PHY line plus both guest xHCI PORTSC words (read-only) at each
   hpm1 sample the watch logs, so a plug shows whether PHY and port saw it */
static void hp_usbio_diag(const char *what)
{
    u32 p1, p2;

    if (!(hv_usbio_mode & HV_USBIO_DIAG))
        return;
    usb_guest_port_u2_diag(what);
    if (hv_j313_xhci_port_status(&p1, &p2))
        printf("usb: diag: %s PORTSC1=0x%x (CCS %d PLS %u) PORTSC2=0x%x (CCS %d PLS %u)\n", what,
               p1, !!(p1 & USBHP_XHCI_PORTSC_CCS), (p1 >> 5) & 0xf, p2,
               !!(p2 & USBHP_XHCI_PORTSC_CCS), (p2 >> 5) & 0xf);
    else
        printf("usb: diag: %s xHCI not ready or being reset, PORTSC not read\n", what);
}

static void hp_log_sample(const char *what, const struct usb_hpm_sample *s)
{
    struct usb_hpm_sample e = {0};
    usb_guest_port_hpm_sample(&e, USB_HPM_EVENT);
    u32 st = s->status;
    printf("usbhp: %s status=0x%08x data=0x%08x%s int_event=0x%016lx%s plug=%u conn=%u %s %s "
           "usb2=%u usb3=%u\n",
           what, st, s->data_status, s->data_ok ? "" : "(unread)", e.int_event,
           e.event_ok ? "" : "(unread)", st & USBHP_TPS_STATUS_PLUG_PRESENT ? 1 : 0,
           (st & USBHP_TPS_STATUS_CONN_STATE_MASK) >> 1,
           st & USBHP_TPS_STATUS_PORTROLE ? "source" : "sink",
           st & USBHP_TPS_STATUS_DATAROLE ? "DFP(host)" : "UFP(device)",
           s->data_status & USBHP_TPS_DATA_USB2_CONNECTION ? 1 : 0,
           s->data_status & USBHP_TPS_DATA_USB3_CONNECTION ? 1 : 0);
}

/* One timed read; false (and sampling stops for this run) when it held hv_tick too long. */
static bool hp_read(struct usb_hpm_sample *s, u32 what, int *rc)
{
    u64 t = get_ticks();
    *rc = usb_guest_port_hpm_sample(s, what);
    u64 us = ticks_to_usecs(get_ticks() - t);
    if (*rc != -2 && hp_time_logs < 3) {
        hp_time_logs++;
        printf("usbhp: hpm1 sample took %lu us%s\n", (unsigned long)us,
               what & USB_HPM_DATA ? " (STATUS + DATA_STATUS)" : " (STATUS)");
    }
    if (us > USBHP_MAX_SAMPLE_US) {
        hp_stopped = true;
        printf("usbhp: hpm1 sample took %lu ms (limit %u ms): watch stopped for this run, "
               "Windows untouched from here on\n",
               (unsigned long)(us / 1000), USBHP_MAX_SAMPLE_US / 1000);
        return false;
    }
    return true;
}

static void hp_sample(u64 now)
{
    struct usb_hpm_sample s = {0};
    int rc;
    bool data = !hp_have_data || !(hp_polls++ % USBHP_DATA_EVERY);

    if (!hp_read(&s, data ? USB_HPM_DATA : 0, &rc))
        return;
    /* STATUS moved: read it again together with DATA_STATUS so the key sees both */
    if (!rc && !data && hp_have_status && s.status != hp_last_status) {
        struct usb_hpm_sample s2 = {0};
        int rc2;
        if (!hp_read(&s2, USB_HPM_DATA, &rc2))
            return;
        if (!rc2)
            s = s2;
    }

    if (rc == -2) {
        hp_busy++; /* the xHCI trace tick holds the bus: next poll */
        return;
    }
    if (rc < 0) {
        hp_read_fails++;
        if (hp_read_fails == 1 || !(hp_read_fails % 100))
            printf("usbhp: hpm1 STATUS read failed (%u in a row)%s\n", hp_read_fails,
                   s.ok ? "" : " - controller not woken (no 'usbdiag 8' line?)");
        if (hp_read_fails >= USBHP_MAX_READ_FAILS) {
            hp_stopped = true;
            printf("usbhp: hpm1 unreadable for %u reads: watch stopped for this run, Windows "
                   "untouched from here on\n",
                   hp_read_fails);
        }
        return;
    }
    if (hp_read_fails)
        printf("usbhp: hpm1 readable again after %u failed reads\n", hp_read_fails);
    hp_read_fails = 0;

    u32 prev_data = hp_last_data;
    if (s.data_ok) {
        hp_last_data = s.data_status;
        hp_have_data = true;
    } else {
        s.data_status = hp_last_data;
    }

    /* every raw change, also the ones the key ignores (PP switches), for the first 200 */
    if (hp_have_status && (s.status != hp_last_status || s.data_status != prev_data) &&
        hp_raw_logs < 200) {
        hp_raw_logs++;
        printf("usbhp: hpm1 raw status 0x%08x -> 0x%08x data 0x%08x (t=%lu ms)\n", hp_last_status,
               s.status, s.data_status, (unsigned long)now);
    }
    hp_last_status = s.status;
    hp_have_status = true;

    u32 key = usbhp_key(s.status, s.data_status, hp_have_data);
    spin_lock(&hp_lock);
    enum usbhp_event ev = usbhp_det_feed(&hp_det, key, now);
    u32 nev = hp_det.events;
    if (ev != USBHP_EV_NONE && ev != USBHP_EV_INITIAL && hp_mode == HV_USB_HOTPLUG_ON)
        usbhp_sig_event(&hp_sig, ev);
    spin_unlock(&hp_lock);

    if (ev == USBHP_EV_NONE)
        return;
    if (ev == USBHP_EV_INITIAL) {
        hp_log_sample("hpm1 initial", &s);
        hp_usbio_diag("hpm1 initial");
        return;
    }
    char what[48];
    snprintf(what, sizeof(what), "event #%u %s", nev, usbhp_event_name(ev));
    hp_log_sample(what, &s);
    hp_usbio_diag(what);
    if (!usbhp_event_needs_resync(ev))
        printf("usbhp: event #%u: no CC change, nothing to resync\n", nev);
    else if (hp_mode == HV_USB_HOTPLUG_WATCH)
        printf("usbhp: event #%u: watch only, Windows not signalled\n", nev);
}

static void hp_verify(u64 now)
{
    u32 p1, p2;
    if (!hv_j313_xhci_port_status(&p1, &p2))
        return; /* the ordered reset is running on another CPU */
    if (!((p1 | p2) & USBHP_XHCI_PORTSC_CCS))
        return;
    spin_lock(&hp_lock);
    usbhp_sig_verify_done(&hp_sig, now);
    spin_unlock(&hp_lock);
    printf("usbhp: RESULT %s OK: port connected %lu ms after Windows' controller reset "
           "P1=0x%x P2=0x%x irqs=%lu\n",
           hp_reset_ev == USBHP_EV_DETACH ? "detach (device present again)"
                                          : usbhp_event_name(hp_reset_ev),
           (unsigned long)(now - hp_reset_ms), p1, p2, hv_xhci_guest_irq_count);
}

void hv_usb_hotplug_poll(void)
{
    if (!hp_mode)
        return;
    u64 now = hp_now_ms();
    if (now < hp_next_poll)
        return;
    hp_next_poll = now + USBHP_POLL_MS;

    if (!hp_stopped)
        hp_sample(now); /* stopped: a cycle already under way still runs to its end below */
    if (hp_mode != HV_USB_HOTPLUG_ON)
        return;

    bool os = hv_j313_xhci_os_owns();
    spin_lock(&hp_lock);
    u32 act = usbhp_sig_tick(&hp_sig, now, os);
    struct usbhp_sig snap = hp_sig;
    hp_publish();
    spin_unlock(&hp_lock);

    if (act & USBHP_ACT_WAIT_OS) {
        if (!hp_wait_logged)
            printf("usbhp: %s while the OS does not run the controller yet (Mu/boot): its own "
                   "controller reset will resync the port\n",
                   usbhp_event_name(snap.ev));
        hp_wait_logged = true;
    } else {
        hp_wait_logged = false;
    }
    if (act & USBHP_ACT_START) {
        hp_sts_reads = hp_iman_reads = hp_trap_logs = 0;
        printf("usbhp: signal #%u for the %s: USBSTS.HCE + EINT + IMAN0.IP shown to Windows "
               "(asks for a controller reset)\n",
               snap.signals, usbhp_event_name(snap.ev));
    }
    if (act & USBHP_ACT_ESCALATE)
        printf("usbhp: no controller reset %u ms after HCE (Windows read USBSTS %u times, IMAN "
               "%u times): adding USBSTS.HSE\n",
               USBHP_ESCALATE_MS, hp_sts_reads, hp_iman_reads);
    if (act & USBHP_ACT_INJECT)
        hp_do_inject(act & USBHP_ACT_ESCALATE ? "HSE" : "HCE");
    else if (hp_inject_retry && usbhp_sig_signalling(&snap)) {
        hp_inject_retry--;
        hp_do_inject("retry");
    }
    if (act & USBHP_ACT_GIVEUP)
        printf("usbhp: RESULT FAIL: Windows did not reset the controller within %u ms (USBSTS "
               "read %u times, IMAN %u times); HCE/HSE taken back, USB stays as before\n",
               USBHP_GIVEUP_MS, hp_sts_reads, hp_iman_reads);
    if (act & USBHP_ACT_VERIFY_TIMEOUT) {
        u32 p1 = 0, p2 = 0;
        hv_j313_xhci_port_status(&p1, &p2);
        if (hp_reset_ev == USBHP_EV_DETACH)
            printf("usbhp: RESULT detach OK: controller reset, no device on the port P1=0x%x "
                   "P2=0x%x\n",
                   p1, p2);
        else
            printf("usbhp: RESULT FAIL: no port connect within %u ms after Windows' controller "
                   "reset for the %s P1=0x%x P2=0x%x\n",
                   USBHP_VERIFY_MS, usbhp_event_name(hp_reset_ev), p1, p2);
    }
    if (snap.st == USBHP_SIG_VERIFY)
        hp_verify(now);
}

/* ---- xHCI trap side (any CPU) ---- */

u32 hv_usb_hotplug_usbsts_read(u32 hw)
{
    if (!__atomic_load_n(&hp_signalling, __ATOMIC_ACQUIRE))
        return hw;
    spin_lock(&hp_lock);
    u32 v = usbhp_usbsts_view(&hp_sig, hw);
    hp_sts_reads++;
    bool log = hp_trap_logs < 12;
    if (log)
        hp_trap_logs++;
    spin_unlock(&hp_lock);
    if (log)
        printf("usbhp: Windows read USBSTS hw=0x%x shown=0x%x\n", hw, v);
    return v;
}

u32 hv_usb_hotplug_iman_read(u32 hw)
{
    if (!__atomic_load_n(&hp_signalling, __ATOMIC_ACQUIRE))
        return hw;
    spin_lock(&hp_lock);
    u32 v = usbhp_iman_view(&hp_sig, hw);
    hp_iman_reads++;
    bool log = hp_trap_logs < 12;
    if (log)
        hp_trap_logs++;
    spin_unlock(&hp_lock);
    if (log)
        printf("usbhp: Windows read IMAN0 hw=0x%x shown=0x%x\n", hw, v);
    return v;
}

void hv_usb_hotplug_usbsts_write(u32 val)
{
    if (!__atomic_load_n(&hp_signalling, __ATOMIC_ACQUIRE))
        return;
    spin_lock(&hp_lock);
    usbhp_usbsts_written(&hp_sig, val);
    bool log = hp_trap_logs < 12;
    if (log)
        hp_trap_logs++;
    spin_unlock(&hp_lock);
    if (log)
        printf("usbhp: Windows wrote USBSTS 0x%x\n", val);
}

void hv_usb_hotplug_iman_write(u32 val)
{
    if (!__atomic_load_n(&hp_signalling, __ATOMIC_ACQUIRE))
        return;
    spin_lock(&hp_lock);
    usbhp_iman_written(&hp_sig, val);
    spin_unlock(&hp_lock);
}

void hv_usb_hotplug_guest_hcrst(void)
{
    if (hp_mode != HV_USB_HOTPLUG_ON)
        return;
    u64 now = hp_now_ms();
    spin_lock(&hp_lock);
    u64 t0 = hp_sig.t0;
    enum usbhp_event ev = hp_sig.ev;
    bool hse = hp_sig.st == USBHP_SIG_HSE;
    bool ours = usbhp_sig_guest_hcrst(&hp_sig, now);
    hp_publish();
    if (ours) {
        hp_reset_ms = now;
        hp_reset_ev = ev;
    }
    spin_unlock(&hp_lock);
    if (ours)
        printf("usbhp: Windows reset the controller %lu ms after %s (USBSTS read %u times): "
               "ordered PHY + DWC3 reset follows\n",
               (unsigned long)(now - t0), hse ? "HCE+HSE" : "HCE", hp_sts_reads);
    else
        printf("usbhp: OS/firmware controller reset (not ours)\n");
}
