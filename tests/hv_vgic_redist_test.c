#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "../src/hv_vgic_redist.h"

static void test_decodes_every_redistributor_frame(void)
{
    const uint64_t base = 0xf10000000ULL;
    struct hv_vgic_redist_addr decoded = {0};

    assert(hv_vgic_redist_decode(base + 0x10000, base, 8, &decoded));
    assert(decoded.cpu == 0);
    assert(decoded.reg == 0x10000);

    assert(hv_vgic_redist_decode(base + 3 * HV_VGIC_REDIST_STRIDE + 0x10104,
                                 base, 8, &decoded));
    assert(decoded.cpu == 3);
    assert(decoded.reg == 0x10104);

    assert(hv_vgic_redist_decode(base + 7 * HV_VGIC_REDIST_STRIDE + 0xffd0,
                                 base, 8, &decoded));
    assert(decoded.cpu == 7);
    assert(decoded.reg == 0xffd0);
}

static void test_rejects_addresses_outside_mapped_frames(void)
{
    const uint64_t base = 0xf10000000ULL;
    struct hv_vgic_redist_addr decoded = {99, 99};

    assert(!hv_vgic_redist_decode(base - 1, base, 8, &decoded));
    assert(!hv_vgic_redist_decode(base + 8 * HV_VGIC_REDIST_STRIDE,
                                  base, 8, &decoded));
    assert(!hv_vgic_redist_decode(base, base, 0, &decoded));
    assert(!hv_vgic_redist_decode(base, base, 8, NULL));
}

static void test_gicr_ctlr_write(void)
{
    /* writable bits stick; CES and IR always read as one */
    assert(hv_vgic_redist_ctlr_write(0) == (HV_GICR_CTLR_CES | HV_GICR_CTLR_IR));
    assert(hv_vgic_redist_ctlr_write(HV_GICR_CTLR_DPG1NS) ==
           (HV_GICR_CTLR_DPG1NS | HV_GICR_CTLR_CES | HV_GICR_CTLR_IR));
    assert(hv_vgic_redist_ctlr_write(HV_GICR_CTLR_DPG0 | HV_GICR_CTLR_ENABLE_LPIS) ==
           (HV_GICR_CTLR_DPG0 | HV_GICR_CTLR_ENABLE_LPIS | HV_GICR_CTLR_CES | HV_GICR_CTLR_IR));
    /* a guest that waits for RWP (bit 3, Linux gic_redist_wait_for_rwp) or UWP (bit 31)
       to clear after any write must see them clear: no write is ever pending */
    uint32_t v = hv_vgic_redist_ctlr_write(0xffffffffu);
    assert(!(v & HV_GICR_CTLR_RWP));
    assert(!(v & HV_GICR_CTLR_UWP));
    assert(!(v & HV_GICR_CTLR_DPG1S)); /* RAZ/WI with DS = 1 */
    assert(v == (HV_GICR_CTLR_ENABLE_LPIS | HV_GICR_CTLR_DPG0 | HV_GICR_CTLR_DPG1NS |
                 HV_GICR_CTLR_CES | HV_GICR_CTLR_IR));
    /* toggling DPG1NS back and forth leaves no pending bit behind */
    assert(!(hv_vgic_redist_ctlr_write(0) & (HV_GICR_CTLR_RWP | HV_GICR_CTLR_UWP)));
    /* RES0 fields are dropped */
    assert(hv_vgic_redist_ctlr_write(0x78fffff0u) == (HV_GICR_CTLR_CES | HV_GICR_CTLR_IR));
}

static void test_gicr_waker_write(void)
{
    /* wake: both clear (the value Windows/Linux wait for at CPU bring-up) */
    assert(hv_vgic_redist_waker_write(0) == 0);
    /* sleep: ChildrenAsleep follows ProcessorSleep at once */
    assert(hv_vgic_redist_waker_write(HV_GICR_WAKER_PROCESSOR_SLEEP) ==
           (HV_GICR_WAKER_PROCESSOR_SLEEP | HV_GICR_WAKER_CHILDREN_ASLEEP));
    /* ChildrenAsleep is read-only: writing it alone does not put anything to sleep */
    assert(hv_vgic_redist_waker_write(HV_GICR_WAKER_CHILDREN_ASLEEP) == 0);
    /* IMPDEF bits 0 and 31 and the RES0 field are not stored */
    assert(hv_vgic_redist_waker_write(0xfffffff9u) == 0);
}

int main(void)
{
    test_decodes_every_redistributor_frame();
    test_rejects_addresses_outside_mapped_frames();
    test_gicr_ctlr_write();
    test_gicr_waker_write();
    puts("hv_vgic_redist_test: ok");
    return 0;
}
