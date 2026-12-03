/* SPDX-License-Identifier: MIT */
/* J613 lid switch + power button: register model (see lid_proto.h). */
#include "lid_proto.h"

#ifdef LID_PROTO_HOST_TEST
#include <string.h>
#else
#include "string.h"
#endif

static enum lid_change set_lid(struct lid_state *s, bool closed)
{
    u32 *f = &s->regs[DCHID_LID_FLG];
    bool was_open = *f & DCHID_LID_F_LID_OPEN;

    if (was_open == !closed)
        return LID_CH_NONE;
    if (closed)
        *f &= ~DCHID_LID_F_LID_OPEN;
    else
        *f |= DCHID_LID_F_LID_OPEN;
    s->regs[DCHID_LID_EVT] |= DCHID_LID_EVT_LID;
    s->regs[DCHID_LID_LCNT]++;
    return closed ? LID_CH_CLOSED : LID_CH_OPENED;
}

static enum lid_change set_button(struct lid_state *s, bool down)
{
    u32 *f = &s->regs[DCHID_LID_FLG];
    bool was_down = *f & DCHID_LID_F_BTN_DOWN;

    if (was_down == down)
        return LID_CH_NONE;
    if (!down) {
        *f &= ~DCHID_LID_F_BTN_DOWN;
        return LID_CH_RELEASED;
    }
    /* ACPI 6.5 9.5: Notify(PWRB, 0x80) = "pressed while in S0"; once per press */
    *f |= DCHID_LID_F_BTN_DOWN;
    s->regs[DCHID_LID_EVT] |= DCHID_LID_EVT_BTN;
    s->regs[DCHID_LID_PCNT]++;
    return LID_CH_PRESSED;
}

void lid_init(struct lid_state *s, u32 mode, bool ok_msld, u8 msld, bool ok_bhld, u32 bhld)
{
    memset(s, 0, sizeof(*s));
    s->regs[DCHID_LID_MAG] = DCHID_LID_MAGIC;
    s->regs[DCHID_LID_SRC] = mode & 0xff;
    if (ok_msld) {
        s->regs[DCHID_LID_FLG] |= DCHID_LID_F_LID_PRESENT;
        if (!msld)
            s->regs[DCHID_LID_FLG] |= DCHID_LID_F_LID_OPEN;
        s->poll_closed = msld ? 1 : 0;
        s->poll_repeats = LID_POLL_CONFIRM;
    }
    if (ok_bhld) {
        s->regs[DCHID_LID_FLG] |= DCHID_LID_F_BTN_PRESENT;
        /* held at start: no press for Windows (it did not see it go down) */
        if (bhld & 1)
            s->regs[DCHID_LID_FLG] |= DCHID_LID_F_BTN_DOWN;
    }
}

enum lid_change lid_poll_lid(struct lid_state *s, u8 msld)
{
    u8 closed = msld ? 1 : 0;

    if (!(s->regs[DCHID_LID_FLG] & DCHID_LID_F_LID_PRESENT))
        return LID_CH_NONE;
    if (closed != s->poll_closed) {
        s->poll_closed = closed;
        s->poll_repeats = 1;
    } else if (s->poll_repeats < 255) {
        s->poll_repeats++;
    }
    if (s->poll_repeats < LID_POLL_CONFIRM)
        return LID_CH_NONE;
    return set_lid(s, closed);
}

enum lid_change lid_poll_button(struct lid_state *s, u32 bhld)
{
    if (!(s->regs[DCHID_LID_FLG] & DCHID_LID_F_BTN_PRESENT))
        return LID_CH_NONE;
    return set_button(s, bhld & 1);
}

enum lid_change lid_notify(struct lid_state *s, u32 event)
{
    u32 type = event >> 16;
    u8 d1 = (event >> 8) & 0xff;
    bool d2 = event & 0xff;

    if (type == LID_SMC_EV_LID) {
        s->regs[DCHID_LID_SRC] |= DCHID_LID_SRC_NOTIFIED;
        if (!(s->regs[DCHID_LID_FLG] & DCHID_LID_F_LID_PRESENT))
            return LID_CH_IGNORED;
        /* the SMC's own state: also what the poll confirms against from now on */
        s->poll_closed = d1 ? 1 : 0;
        s->poll_repeats = LID_POLL_CONFIRM;
        return set_lid(s, d1 != 0);
    }
    if (type != LID_SMC_EV_BTN)
        return LID_CH_IGNORED;
    s->regs[DCHID_LID_SRC] |= DCHID_LID_SRC_NOTIFIED;
    switch (d1) {
        case LID_SMC_BTN_POWER:
        case LID_SMC_BTN_TOUCHID:
            if (!(s->regs[DCHID_LID_FLG] & DCHID_LID_F_BTN_PRESENT))
                return LID_CH_IGNORED;
            return set_button(s, d2);
        case LID_SMC_BTN_HELD_LONG:
            return LID_CH_HELD_LONG;
        default: /* LID_SMC_BTN_HELD_SHORT and anything newer */
            return LID_CH_IGNORED;
    }
}

u32 lid_take_events(struct lid_state *s)
{
    u32 ev = s->regs[DCHID_LID_EVT];

    s->regs[DCHID_LID_EVT] = 0;
    return ev;
}
