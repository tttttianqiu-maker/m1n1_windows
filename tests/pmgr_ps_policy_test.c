#include <assert.h>
#include <stdio.h>

#include "../src/pmgr_ps_policy.h"

#define RESET       (1u << 31)
#define AUTO_ENABLE (1u << 28)
#define PS_AUTO     (0xfu << 24)
#define PARENT_OFF  (1u << 11)
#define DEV_DISABLE (1u << 10)
#define WAS_CLK     (1u << 9)
#define WAS_PWR     (1u << 8)
#define ACTUAL(x)   ((unsigned)(x) << 4)

int main(void)
{
    /* iBoot left a device auto-gated and powered down with the sticky flags set */
    unsigned reg = AUTO_ENABLE | PS_AUTO | WAS_CLK | WAS_PWR | ACTUAL(4) | 4;
    unsigned on = pmgr_ps_set_value(reg, 0xf);
    assert((on & 0xf) == 0xf);
    assert(!(on & (AUTO_ENABLE | WAS_CLK | WAS_PWR)));
    /* PS_AUTO and the read-only ACTUAL field are written back unchanged */
    assert((on & PS_AUTO) == PS_AUTO);
    assert((on & ACTUAL(0xf)) == ACTUAL(4));

    /* RESET, DEV_DISABLE and PARENT_OFF are not touched */
    unsigned other = RESET | DEV_DISABLE | PARENT_OFF | 0xf;
    assert(pmgr_ps_set_value(other, 4) == (RESET | DEV_DISABLE | PARENT_OFF | 4));

    /* target is masked to 4 bits */
    assert((pmgr_ps_set_value(0, 0x1f) & 0xff) == 0xf);
    assert(pmgr_ps_set_value(0, 0) == 0);

    puts("pmgr_ps_policy_test: ok");
    return 0;
}
