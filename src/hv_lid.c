/* SPDX-License-Identifier: MIT */
/*
 * J613 lid switch + power button for the Windows guest. Off by default
 * (`j613 lid on|poll` -> P_HV_LID_MODE before the guest starts). Every log line starts
 * with "lid:" (scripts/j613-input.sh reads them).
 *
 * Where the state comes from is Linux drivers/input/misc/macsmc-input.c (lid_proto.h):
 * SMC key MSLD (lid closed), bHLD bit 0 (power button held) and the SMC notifications
 * 0x7203 (lid) / 0x7201 (button), which the SMC only sends after the flag key NTAP is
 * set (drivers/mfd/macsmc.c probe: "Enable notifications").
 *
 * HV_LID_EVENTS (`j613 lid on`): the SMC session stays booted (smc_keep_open; the battery,
 * GPIO and Wi-Fi users share it), NTAP = 1, the mailbox is drained every 10 ms from the
 * hypervisor tick, and MSLD/bHLD are re-read every second (a lost notification, or an SMC
 * that ignores NTAP, still gets through; a polled lid change needs two equal reads).
 * HV_LID_POLL (`j613 lid poll`, fallback if a booted SMC causes trouble): the old
 * pattern, boot/read/quiesce, every 2 s; a power button press shorter than that is missed.
 *
 * The guest sees the state through ACPI (DSDT LID0 PNP0C0D, PWRB PNP0C0C, LGED ACPI0013
 * on edge vSPI HV_IRQ_SYNTHETIC_LID_VINTID): a change raises the GED, whose _EVT reads
 * DCHID_LID_EVT (read-to-clear) and notifies LID0/PWRB (0x80). Nothing here sleeps the
 * machine: what Windows does with a closed lid is its power setting (docs/J613-LID.md).
 */
#include "hv_lid.h"
#include "hv_irq_routes.h"
#include "lid_proto.h"
#include "smc.h"
#include "string.h"
#include "utils.h" /* soc.h -> config.h: ENABLE_VGIC_MODULE, before hv_vgic.h */
#include "hv_vgic.h"

#define LID_MAILBOX_MS 10
#define LID_REREAD_MS  1000   /* HV_LID_EVENTS: safety-net reads over the kept session */
#define LID_POLL_MS    2000   /* HV_LID_POLL: one boot/read/quiesce cycle */
#define LID_MAX_FAILS  30     /* failed read cycles in a row: stop reading, keep the state */
#define LID_SLOW_US    250000 /* one poll cycle holding the tick this long: stop polling */

static u32 lid_mode;
static smc_dev_t *lid_smc; /* HV_LID_EVENTS: the kept session */
static bool lid_notify_on;
/* keys that answered at the start: only those are re-read (a missing key would log an SMC
   error every cycle) */
static bool lid_have_msld, lid_have_bhld;

static DECLARE_SPINLOCK(lid_lock); /* lid: tick (writer) vs. guest MMIO traps (any CPU) */
static struct lid_state lid;
static bool lid_irq_pending, lid_ged_seen;

static u64 lid_next_mailbox, lid_next_read, lid_boot;
static bool lid_reads_stopped, lid_mailbox_dead;
static u32 lid_fails, lid_cycles, lid_injected, lid_evt_reads;
static u32 lid_other_events, lid_other_logs, lid_drops;
static u64 lid_max_cycle_us;
static u32 lid_flag_reads;

static const char *change_name(enum lid_change c)
{
    switch (c) {
        case LID_CH_CLOSED:
            return "lid closed";
        case LID_CH_OPENED:
            return "lid opened";
        case LID_CH_PRESSED:
            return "power button pressed";
        case LID_CH_RELEASED:
            return "power button released";
        case LID_CH_HELD_LONG:
            return "power button held long: the SMC forces power-off next";
        default:
            return NULL;
    }
}

static unsigned long lid_secs(void)
{
    return (unsigned long)(ticks_to_msecs(get_ticks() - lid_boot) / 1000);
}

static void lid_log_change(enum lid_change c, const char *src, u32 raw)
{
    const char *n = change_name(c);

    if (!n)
        return;
    printf("lid: %s (%s 0x%08x) at %lu s, Windows %s\n", n, src, raw, lid_secs(),
           c == LID_CH_RELEASED || c == LID_CH_HELD_LONG ? "not told"
           : lid_ged_seen                                ? "notified via GED"
                                                         : "not listening yet (GED off)");
}

/* Raise the GED interrupt for pending events once Windows has connected it. */
static void lid_kick(void)
{
    u32 vintid = HV_IRQ_SYNTHETIC_LID_VINTID;

    if (!hv_vgic3_irq_enabled(vintid))
        return;
    if (!lid_ged_seen) {
        lid_ged_seen = true;
        printf("lid: Windows connected the lid/button event interrupt (GED, vINTID %u)\n", vintid);
    }
    spin_lock(&lid_lock);
    bool pending = lid.regs[DCHID_LID_EVT] != 0;
    spin_unlock(&lid_lock);
    if (!pending || lid_irq_pending || hv_vgic3_get_free_lr() < 0)
        return;
    lid_irq_pending = true;
    lid_injected++;
    hv_vgic3_inject_irq(vintid, hv_vgic3_get_priority(vintid), false, true, false, 0);
}

/* MSLD (if want_msld) + bHLD (if want_bhld) over `smc`. True when one of them answered. */
static bool lid_read_keys(smc_dev_t *smc, bool want_msld, bool want_bhld, bool *ok_msld, u8 *msld,
                          bool *ok_bhld, u32 *bhld)
{
    *msld = 0;
    *bhld = 0;
    *ok_msld = want_msld && !smc_read(smc, LID_SMC_KEY_MSLD, msld, 1);
    *ok_bhld = want_bhld && !smc_read(smc, LID_SMC_KEY_BHLD, bhld, 4);
    return *ok_msld || *ok_bhld;
}

static void lid_apply_reads(bool ok_msld, u8 msld, bool ok_bhld, u32 bhld)
{
    enum lid_change cl = LID_CH_NONE, cb = LID_CH_NONE;

    spin_lock(&lid_lock);
    if (ok_msld)
        cl = lid_poll_lid(&lid, msld);
    if (ok_bhld)
        cb = lid_poll_button(&lid, bhld);
    spin_unlock(&lid_lock);
    lid_log_change(cl, "MSLD read", msld);
    lid_log_change(cb, "bHLD read", bhld);
}

static void lid_read_cycle(void)
{
    bool ok_msld = false, ok_bhld = false;
    u8 msld = 0;
    u32 bhld = 0;
    bool ok;
    u64 t0 = get_ticks();

    if (lid_mode == HV_LID_EVENTS) {
        ok = lid_read_keys(lid_smc, lid_have_msld, lid_have_bhld, &ok_msld, &msld, &ok_bhld, &bhld);
    } else {
        smc_dev_t *smc = smc_init();
        ok = smc &&
             lid_read_keys(smc, lid_have_msld, lid_have_bhld, &ok_msld, &msld, &ok_bhld, &bhld);
        if (smc)
            smc_shutdown(smc);
    }
    u64 us = ticks_to_usecs(get_ticks() - t0);
    lid_cycles++;
    if (us > lid_max_cycle_us) {
        lid_max_cycle_us = us;
        if (lid_cycles > 1)
            printf("lid: slowest read cycle so far %lu us (#%u)\n", (unsigned long)us, lid_cycles);
    }
    if (lid_mode == HV_LID_POLL && us > LID_SLOW_US) {
        lid_reads_stopped = true;
        printf("lid: one SMC poll took %lu us (> %u): polling stopped, state kept\n",
               (unsigned long)us, LID_SLOW_US);
    }
    if (!ok) {
        if (++lid_fails == LID_MAX_FAILS) {
            lid_reads_stopped = true;
            printf("lid: %u SMC reads failed in a row: reads stopped, state kept\n", lid_fails);
        } else if (lid_fails <= 3) {
            printf("lid: SMC read failed (MSLD %s, bHLD %s)\n",
                   !lid_have_msld ? "absent"
                   : ok_msld      ? "ok"
                                  : "FAILED",
                   !lid_have_bhld ? "absent"
                   : ok_bhld      ? "ok"
                                  : "FAILED");
        }
        return;
    }
    lid_fails = 0;
    lid_apply_reads(ok_msld, msld, ok_bhld, bhld);
}

static void lid_service_mailbox(void)
{
    u32 ev[8], drops = 0;
    int n = smc_poll(lid_smc, ev, ARRAY_SIZE(ev), &drops);

    if (n < 0) {
        lid_mailbox_dead = true;
        printf("lid: SMC mailbox error (RTKit crashed?): no more events; reads go on\n");
        return;
    }
    if (drops) {
        lid_drops += drops;
        printf("lid: %u SMC notification(s) lost (queue full)\n", drops);
    }
    for (int i = 0; i < n; i++) {
        spin_lock(&lid_lock);
        enum lid_change c = lid_notify(&lid, ev[i]);
        spin_unlock(&lid_lock);
        if (c == LID_CH_IGNORED) {
            lid_other_events++;
            if (lid_other_logs++ < 8)
                printf("lid: other SMC event 0x%08x (not lid/button, ignored)\n", ev[i]);
        } else {
            lid_log_change(c, "SMC event", ev[i]);
        }
    }
}

static void lid_stop_events(void)
{
    if (!lid_smc)
        return;
    if (lid_notify_on) {
        u8 off = 0;
        smc_write(lid_smc, LID_SMC_KEY_NTAP, &off, 1);
    }
    smc_close_kept();
    lid_smc = NULL;
    lid_notify_on = false;
}

int hv_lid_set_mode(u32 mode)
{
    bool ok_msld = false, ok_bhld = false;
    u8 msld = 0;
    u32 bhld = 0;

    if (mode > HV_LID_POLL)
        return 0;
    lid_stop_events();
    spin_lock(&lid_lock);
    memset(&lid, 0, sizeof(lid));
    spin_unlock(&lid_lock);
    lid_mode = HV_LID_OFF;
    lid_irq_pending = lid_ged_seen = false;
    lid_reads_stopped = lid_mailbox_dead = false;
    lid_fails = lid_cycles = lid_injected = lid_evt_reads = 0;
    lid_other_events = lid_other_logs = lid_drops = lid_flag_reads = 0;
    lid_max_cycle_us = 0;
    if (mode == HV_LID_OFF) {
        printf("lid: lid switch + power button off\n");
        return 1;
    }

    u64 t0 = get_ticks();
    if (mode == HV_LID_EVENTS) {
        lid_smc = smc_keep_open();
        if (!lid_smc) {
            printf("lid: SMC unavailable: lid switch + power button stay off\n");
            return 0;
        }
        u8 on = 1;
        int ret = smc_write(lid_smc, LID_SMC_KEY_NTAP, &on, 1);
        lid_notify_on = !ret;
        if (ret)
            printf("lid: NTAP write failed (%d): no SMC events, MSLD/bHLD read every %u ms\n", ret,
                   LID_REREAD_MS);
        lid_read_keys(lid_smc, true, true, &ok_msld, &msld, &ok_bhld, &bhld);
    } else {
        smc_dev_t *smc = smc_init();
        if (!smc) {
            printf("lid: SMC unavailable: lid switch + power button stay off\n");
            return 0;
        }
        lid_read_keys(smc, true, true, &ok_msld, &msld, &ok_bhld, &bhld);
        smc_shutdown(smc);
    }
    u64 us = ticks_to_usecs(get_ticks() - t0);
    if (!ok_msld && !ok_bhld) {
        /* Linux macsmc-input: -ENODEV without either key */
        printf("lid: SMC has neither MSLD nor bHLD: lid switch + power button stay off\n");
        lid_stop_events();
        return 0;
    }

    lid_have_msld = ok_msld;
    lid_have_bhld = ok_bhld;
    spin_lock(&lid_lock);
    lid_init(&lid, mode, ok_msld, msld, ok_bhld, bhld);
    spin_unlock(&lid_lock);
    lid_mode = mode;
    lid_boot = get_ticks();
    lid_next_mailbox = 0;
    lid_next_read =
        ticks_to_msecs(lid_boot) + (mode == HV_LID_EVENTS ? LID_REREAD_MS : LID_POLL_MS);
    printf("lid: lid switch + power button ON (%s), setup %lu us\n",
           mode == HV_LID_EVENTS ? (lid_notify_on ? "SMC events (NTAP) + MSLD/bHLD every 1 s"
                                                  : "SMC kept open, MSLD/bHLD every 1 s, no events")
                                 : "SMC polled every 2 s, no events",
           (unsigned long)us);
    printf("lid: start: MSLD %s 0x%x (lid %s), bHLD %s 0x%x (power button %s)\n",
           ok_msld ? "ok" : "FAILED", msld,
           !ok_msld ? "hidden from Windows"
           : msld   ? "closed"
                    : "open",
           ok_bhld ? "ok" : "FAILED", bhld,
           !ok_bhld   ? "hidden from Windows"
           : bhld & 1 ? "held"
                      : "up");
    return 1;
}

void hv_lid_poll(void)
{
    if (!lid_mode)
        return;
    lid_kick();
    u64 now = ticks_to_msecs(get_ticks());
    if (lid_mode == HV_LID_EVENTS && lid_smc && !lid_mailbox_dead && now >= lid_next_mailbox) {
        lid_next_mailbox = now + LID_MAILBOX_MS;
        lid_service_mailbox();
    }
    if (!lid_reads_stopped && now >= lid_next_read) {
        lid_next_read = now + (lid_mode == HV_LID_EVENTS ? LID_REREAD_MS : LID_POLL_MS);
        lid_read_cycle();
    }
    lid_kick();
}

u32 hv_lid_reg(u64 offset)
{
    u64 i = offset / 4;
    u32 v;

    if (i >= DCHID_LID_NREGS)
        return 0;
    spin_lock(&lid_lock);
    if (i == DCHID_LID_EVT) {
        v = lid_take_events(&lid);
        lid_irq_pending = false;
        lid_evt_reads++;
    } else {
        v = lid.regs[i];
    }
    u32 flags = lid.regs[DCHID_LID_FLG];
    u32 n = i == DCHID_LID_FLG ? ++lid_flag_reads : 0;
    u32 evt_reads = lid_evt_reads;
    spin_unlock(&lid_lock);

    if (!lid_mode)
        return 0;
    if (n == 1)
        printf("lid: Windows read the lid/button flags the first time (_STA/_LID: lid %s, power "
               "button %s)\n",
               !(flags & DCHID_LID_F_LID_PRESENT) ? "absent"
               : flags & DCHID_LID_F_LID_OPEN     ? "open"
                                                  : "closed",
               flags & DCHID_LID_F_BTN_PRESENT ? "present" : "absent");
    if (i == DCHID_LID_EVT && v)
        printf("lid: Windows took events 0x%x (_EVT #%u: %s%s)\n", v, evt_reads,
               v & DCHID_LID_EVT_LID ? "Notify LID0 " : "",
               v & DCHID_LID_EVT_BTN ? "Notify PWRB" : "");
    return v;
}
