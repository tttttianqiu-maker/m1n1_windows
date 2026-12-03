#include <assert.h>
#include <stdbool.h>
#include <stdio.h>

#include "../src/hv_sgi_pending.h"

#define TEST_SGI_BIT (1u << 3)

struct ipi_state {
    u32 pending_mask;
    bool hardware_pending;
};

static void queue_sgi(struct ipi_state *state)
{
    u32 old = __atomic_fetch_or(&state->pending_mask, TEST_SGI_BIT, __ATOMIC_RELEASE);
    if (!(old & TEST_SGI_BIT))
        state->hardware_pending = true;
}

static void acknowledge_with_racing_sender(void *opaque)
{
    struct ipi_state *state = opaque;

    /* The sender wins immediately before the receiver acknowledges the old IPI. */
    queue_sgi(state);
    state->hardware_pending = false;
}

static void test_sender_before_ack_cannot_leave_pending_sgi_without_wakeup(void)
{
    struct ipi_state state = {
        .pending_mask = TEST_SGI_BIT,
        .hardware_pending = true,
    };

    u32 taken =
        hv_sgi_ack_and_take_pending(&state.pending_mask, acknowledge_with_racing_sender, &state);

    assert(taken == TEST_SGI_BIT);
    assert(state.pending_mask == 0);
    assert(!state.hardware_pending);
}

#define SGI1R(intid, aff3, aff2, aff1, rs, list)                                              \
    (((u64)(aff3) << 48) | ((u64)(rs) << 44) | ((u64)(aff2) << 32) | ((u64)(intid) << 24) | \
     ((u64)(aff1) << 16) | (u64)(list))

static void test_sgi1r_target_decoding(void)
{
    /* J613 P-core 0x10100 (Aff2=1, Aff1=1, Aff0=0) and E-core 0x3 */
    const u64 pcore = 0x10100, ecore = 0x0003;

    assert(hv_sgi1r_targets_pe(SGI1R(1, 0, 1, 1, 0, 1u << 0), pcore, false));
    assert(!hv_sgi1r_targets_pe(SGI1R(1, 0, 1, 1, 0, 1u << 1), pcore, false));
    /* Aff1/Aff2 mismatch */
    assert(!hv_sgi1r_targets_pe(SGI1R(1, 0, 0, 1, 0, 1u << 0), pcore, false));
    assert(!hv_sgi1r_targets_pe(SGI1R(1, 0, 1, 0, 0, 1u << 0), pcore, false));
    assert(hv_sgi1r_targets_pe(SGI1R(1, 0, 0, 0, 0, 1u << 3), ecore, false));
    /* empty TargetList: a valid write that targets nobody (no longer an abort) */
    assert(!hv_sgi1r_targets_pe(SGI1R(1, 0, 0, 0, 0, 0), ecore, false));
    assert(!hv_sgi1r_targets_pe(SGI1R(1, 0, 1, 1, 0, 0), pcore, true));
    /* RS selects Aff0 16..31: bit 1 with RS=1 is Aff0 17, not Aff0 1 */
    assert(hv_sgi1r_targets_pe(SGI1R(1, 0, 0, 0, 1, 1u << 1), 0x11, false));
    assert(!hv_sgi1r_targets_pe(SGI1R(1, 0, 0, 0, 1, 1u << 1), 0x01, false));
    /* Aff3 must match too */
    assert(!hv_sgi1r_targets_pe(SGI1R(1, 1, 0, 0, 0, 1u << 3), ecore, false));
    /* IRM: every PE but the sender */
    assert(hv_sgi1r_targets_pe(1ULL << 40, pcore, false));
    assert(!hv_sgi1r_targets_pe(1ULL << 40, ecore, true));
}

int main(void)
{
    test_sender_before_ack_cannot_leave_pending_sgi_without_wakeup();
    test_sgi1r_target_decoding();
    puts("hv_sgi_pending_test: ok");
    return 0;
}
