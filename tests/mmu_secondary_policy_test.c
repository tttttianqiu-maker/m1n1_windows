#include <assert.h>
#include <stdio.h>

#include "../src/mmu_secondary_policy.h"

int main(void)
{
    static char stack[16];

    /* fresh secondary: MMU and caches off -> invalidate its stack */
    assert(mmu_secondary_stack_needs_invalidate(0, stack));
    assert(mmu_secondary_stack_needs_invalidate(1ULL << 12 /* I */, stack));
    /* already cached (second call): never invalidate the live stack */
    assert(!mmu_secondary_stack_needs_invalidate(1ULL << 0, stack));
    assert(!mmu_secondary_stack_needs_invalidate(1ULL << 2, stack));
    assert(!mmu_secondary_stack_needs_invalidate((1ULL << 0) | (1ULL << 2), stack));
    /* no stack recorded (boot CPU entry): nothing to do */
    assert(!mmu_secondary_stack_needs_invalidate(0, NULL));

    puts("mmu_secondary_policy_test: ok");
    return 0;
}
