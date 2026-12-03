#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../src/lid_proto.h"

/* Linux macsmc-input.c event words: type << 16 | d1 << 8 | d2 */
#define EV_LID(closed)        ((LID_SMC_EV_LID << 16) | ((closed) ? 0x100u : 0))
#define EV_BTN(code, pressed) ((LID_SMC_EV_BTN << 16) | ((code) << 8) | ((pressed) ? 1u : 0))

static u32 flg(const struct lid_state *s)
{
    return s->regs[DCHID_LID_FLG];
}

static void test_keys_are_the_linux_ones(void)
{
    /* SMC_KEY(MSLD) etc.: first character in the top byte (include/linux/mfd/macsmc.h) */
    assert(LID_SMC_KEY_MSLD == (('M' << 24) | ('S' << 16) | ('L' << 8) | 'D'));
    assert(LID_SMC_KEY_BHLD == (('b' << 24) | ('H' << 16) | ('L' << 8) | 'D'));
    assert(LID_SMC_KEY_NTAP == (('N' << 24) | ('T' << 16) | ('A' << 8) | 'P'));
    /* the guest reads "LIDS" as bytes */
    assert(!memcmp(&(u32){DCHID_LID_MAGIC}, "LIDS", 4));
    /* inside the AVHD page, after the battery block, before the descriptor window */
    assert(DCHID_LID_BASE >= 0x100 + 0x30 && DCHID_LID_BASE + 4 * DCHID_LID_NREGS <= 0x400);
    assert(DCHID_LID_NREGS == 6);
}

static void test_init(void)
{
    struct lid_state s;

    /* MSLD 0 = open (Linux SW_LID 0), bHLD bit 0 clear = button up */
    lid_init(&s, 1, true, 0, true, 0);
    assert(s.regs[DCHID_LID_MAG] == DCHID_LID_MAGIC);
    assert(flg(&s) == (DCHID_LID_F_LID_PRESENT | DCHID_LID_F_LID_OPEN | DCHID_LID_F_BTN_PRESENT));
    assert(s.regs[DCHID_LID_SRC] == 1 && !s.regs[DCHID_LID_EVT]);

    /* started closed (clamshell): _LID 0, no event (Windows reads _LID itself) */
    lid_init(&s, 2, true, 1, true, 0);
    assert(flg(&s) == (DCHID_LID_F_LID_PRESENT | DCHID_LID_F_BTN_PRESENT));
    assert(!s.regs[DCHID_LID_EVT] && s.regs[DCHID_LID_SRC] == 2);

    /* keys missing: no devices, nothing changes them later */
    lid_init(&s, 1, false, 0, false, 0);
    assert(flg(&s) == 0 && s.regs[DCHID_LID_MAG] == DCHID_LID_MAGIC);
    assert(lid_poll_lid(&s, 1) == LID_CH_NONE && lid_poll_lid(&s, 1) == LID_CH_NONE);
    assert(lid_poll_button(&s, 1) == LID_CH_NONE);
    assert(lid_notify(&s, EV_LID(1)) == LID_CH_IGNORED);
    assert(lid_notify(&s, EV_BTN(LID_SMC_BTN_TOUCHID, 1)) == LID_CH_IGNORED);
    assert(flg(&s) == 0 && !s.regs[DCHID_LID_EVT]);

    /* button held while m1n1 started: no press, the release is not one either */
    lid_init(&s, 1, true, 0, true, 0x1);
    assert(flg(&s) & DCHID_LID_F_BTN_DOWN);
    assert(lid_poll_button(&s, 0) == LID_CH_RELEASED);
    assert(!s.regs[DCHID_LID_EVT] && !s.regs[DCHID_LID_PCNT]);
}

static void test_polled_lid_needs_two_reads(void)
{
    struct lid_state s;

    lid_init(&s, 2, true, 0, true, 0);
    /* one stray "closed" read changes nothing */
    assert(lid_poll_lid(&s, 1) == LID_CH_NONE);
    assert(lid_poll_lid(&s, 0) == LID_CH_NONE);
    assert(flg(&s) & DCHID_LID_F_LID_OPEN && !s.regs[DCHID_LID_EVT]);
    /* two in a row close it, once */
    assert(lid_poll_lid(&s, 1) == LID_CH_NONE);
    assert(lid_poll_lid(&s, 1) == LID_CH_CLOSED);
    assert(lid_poll_lid(&s, 1) == LID_CH_NONE);
    assert(!(flg(&s) & DCHID_LID_F_LID_OPEN));
    assert(s.regs[DCHID_LID_LCNT] == 1);
    assert(lid_take_events(&s) == DCHID_LID_EVT_LID);
    assert(lid_take_events(&s) == 0); /* read-to-clear */
    /* any non-zero MSLD is closed */
    assert(lid_poll_lid(&s, 0) == LID_CH_NONE && lid_poll_lid(&s, 0) == LID_CH_OPENED);
    assert(lid_poll_lid(&s, 0x80) == LID_CH_NONE && lid_poll_lid(&s, 0x80) == LID_CH_CLOSED);
    assert(s.regs[DCHID_LID_LCNT] == 3);
}

static void test_notifications(void)
{
    struct lid_state s;

    lid_init(&s, 1, true, 0, true, 0);
    /* lid: SMC state counts at once */
    assert(lid_notify(&s, EV_LID(1)) == LID_CH_CLOSED);
    assert(!(flg(&s) & DCHID_LID_F_LID_OPEN));
    assert(s.regs[DCHID_LID_SRC] == (1 | DCHID_LID_SRC_NOTIFIED));
    assert(lid_notify(&s, EV_LID(1)) == LID_CH_NONE);
    /* the poll agrees: nothing; a single stale "open" poll does not undo it */
    assert(lid_poll_lid(&s, 1) == LID_CH_NONE);
    assert(lid_poll_lid(&s, 0) == LID_CH_NONE && !(flg(&s) & DCHID_LID_F_LID_OPEN));
    assert(lid_notify(&s, EV_LID(0)) == LID_CH_OPENED);
    assert(lid_take_events(&s) == DCHID_LID_EVT_LID && s.regs[DCHID_LID_LCNT] == 2);

    /* Touch ID / power button press + release: one Notify per press */
    assert(lid_notify(&s, EV_BTN(LID_SMC_BTN_TOUCHID, 1)) == LID_CH_PRESSED);
    assert(lid_notify(&s, EV_BTN(LID_SMC_BTN_TOUCHID, 1)) == LID_CH_NONE);
    assert(lid_notify(&s, EV_BTN(LID_SMC_BTN_TOUCHID, 0)) == LID_CH_RELEASED);
    assert(lid_take_events(&s) == DCHID_LID_EVT_BTN && s.regs[DCHID_LID_PCNT] == 1);
    assert(lid_notify(&s, EV_BTN(LID_SMC_BTN_POWER, 1)) == LID_CH_PRESSED);
    /* a lost release notification: the 1 s bHLD poll releases it */
    assert(lid_poll_button(&s, 0) == LID_CH_RELEASED);
    assert(lid_notify(&s, EV_BTN(LID_SMC_BTN_POWER, 1)) == LID_CH_PRESSED);
    assert(s.regs[DCHID_LID_PCNT] == 3);
    assert(lid_take_events(&s) == DCHID_LID_EVT_BTN);

    /* held: brief = ignored, long = forced power-off warning, neither is a press */
    assert(lid_notify(&s, EV_BTN(LID_SMC_BTN_HELD_SHORT, 1)) == LID_CH_IGNORED);
    assert(lid_notify(&s, EV_BTN(LID_SMC_BTN_HELD_LONG, 1)) == LID_CH_HELD_LONG);
    assert(!lid_take_events(&s));
    /* other SMC events (battery, thermal, ...) are not ours */
    assert(lid_notify(&s, 0x71010000) == LID_CH_IGNORED);
    assert(lid_notify(&s, 0) == LID_CH_IGNORED);
    assert(!lid_take_events(&s));
}

static void test_polled_button(void)
{
    struct lid_state s;

    lid_init(&s, 2, true, 0, true, 0);
    assert(lid_poll_button(&s, 0) == LID_CH_NONE);
    assert(lid_poll_button(&s, 0x1) == LID_CH_PRESSED);
    assert(lid_poll_button(&s, 0x1) == LID_CH_NONE);     /* still held: still one press */
    assert(lid_poll_button(&s, 0x2) == LID_CH_RELEASED); /* only bit 0 counts (val & 1) */
    assert(s.regs[DCHID_LID_PCNT] == 1);
    /* lid and button events accumulate until the guest reads them */
    assert(lid_poll_lid(&s, 1) == LID_CH_NONE && lid_poll_lid(&s, 1) == LID_CH_CLOSED);
    assert(lid_take_events(&s) == (DCHID_LID_EVT_LID | DCHID_LID_EVT_BTN));
}

int main(void)
{
    test_keys_are_the_linux_ones();
    test_init();
    test_polled_lid_needs_two_reads();
    test_notifications();
    test_polled_button();
    printf("lid_proto_test: ok\n");
    return 0;
}
