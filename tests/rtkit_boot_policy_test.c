#include <assert.h>
#include <stdio.h>

#include "../src/rtkit_boot_policy.h"

int main(void)
{
    /* the round-3 10 s power-on timeout: the coprocessor may still run, keep everything */
    assert(rtkit_boot_fail_keeps_dma(true, true, false));
    /* a recv/send failure in the wait without a crash: buffers may be handed out, keep */
    assert(rtkit_boot_fail_keeps_dma(true, false, false));
    /* crashed in the wait: the firmware stopped, free as before */
    assert(!rtkit_boot_fail_keeps_dma(true, false, true));
    /* no HELLO / endpoint map: no buffer handed out yet, free as before */
    assert(!rtkit_boot_fail_keeps_dma(false, false, false));
    assert(!rtkit_boot_fail_keeps_dma(false, true, false));
    printf("rtkit_boot_policy_test: ok\n");
    return 0;
}
