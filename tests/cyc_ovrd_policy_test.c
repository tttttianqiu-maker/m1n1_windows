#include <assert.h>
#include <stdio.h>

#include "../src/cyc_ovrd_policy.h"

#define FIQ_MODE(x) ((uint64_t)(x) << 20)
#define IRQ_MODE(x) ((uint64_t)(x) << 22)
#define WFI_MODE(x) ((uint64_t)(x) << 24)
#define DISABLE_WFI_RET 1ULL
#define OTHER_BITS      ((3ULL << 30) | (1ULL << 40))

int main(void)
{
    /* What cpu_sleep() leaves behind: WFI mode 3, retention disabled, IRQ/FIQ mode 2. */
    uint64_t slept = OTHER_BITS | FIQ_MODE(2) | IRQ_MODE(2) | WFI_MODE(3) | DISABLE_WFI_RET;

    uint64_t init = cyc_ovrd_init_value(slept);
    assert(!(init & DISABLE_WFI_RET));
    assert((init & WFI_MODE(3)) == WFI_MODE(2));
    assert((init & FIQ_MODE(3)) == 0);
    assert((init & IRQ_MODE(3)) == 0);
    assert((init & OTHER_BITS) == OTHER_BITS);
    assert(cyc_ovrd_init_value(0) == WFI_MODE(2));
    assert(cyc_ovrd_init_value(init) == init);

    uint64_t guest = cyc_ovrd_guest_wfi_value(slept);
    assert(!(guest & DISABLE_WFI_RET));
    assert((guest & WFI_MODE(3)) == WFI_MODE(2));
    /* the guest path leaves the IRQ/FIQ modes as they are */
    assert((guest & (FIQ_MODE(3) | IRQ_MODE(3))) == (FIQ_MODE(2) | IRQ_MODE(2)));
    assert((guest & OTHER_BITS) == OTHER_BITS);
    assert(cyc_ovrd_guest_wfi_value(WFI_MODE(2)) == WFI_MODE(2));

    puts("cyc_ovrd_policy_test: ok");
    return 0;
}
