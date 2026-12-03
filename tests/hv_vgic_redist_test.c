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

static void test_priority_byte_writes_touch_one_lane(void)
{
    const uint32_t old = 0x44332211u;

    /* strb at lane 0/1/3 (Linux gic_irq_set_prio, Windows HAL) keep the other lanes */
    assert(hv_vgic_prio_reg_write(old, 0, 0, 0xa0) == 0x443322a0u);
    assert(hv_vgic_prio_reg_write(old, 1, 0, 0xa0) == 0x4433a011u);
    assert(hv_vgic_prio_reg_write(old, 3, 0, 0x1a0) == 0xa0332211u);
    /* halfword at lane 2, word at lane 0 */
    assert(hv_vgic_prio_reg_write(old, 2, 1, 0xbbaa) == 0xbbaa2211u);
    assert(hv_vgic_prio_reg_write(old, 0, 2, 0x80808080u) == 0x80808080u);
    /* bad lane: unchanged */
    assert(hv_vgic_prio_reg_write(old, 4, 0, 0xff) == old);
}

static void test_priority_reads_return_the_addressed_lane(void)
{
    const uint32_t reg = 0x44332211u;

    assert(hv_vgic_prio_reg_read(reg, 0, 0) == 0x11);
    assert(hv_vgic_prio_reg_read(reg, 1, 0) == 0x22);
    assert(hv_vgic_prio_reg_read(reg, 3, 0) == 0x44);
    assert(hv_vgic_prio_reg_read(reg, 2, 1) == 0x4433);
    assert(hv_vgic_prio_reg_read(reg, 0, 2) == reg);
    assert(hv_vgic_prio_reg_read(reg, 4, 0) == 0);
}

static void test_spi_priority_slot_matches_the_mmio_layout(void)
{
    uint32_t reg = 99, byte = 99;

    /* GICD_IPRIORITYR<n> at 0x400 + 4n holds INTIDs 4n..4n+3: AVHD (65) is n=16 lane 1,
       not n=8 (the old (intid - 32) / 4 indexing) */
    assert(hv_vgic_dist_prio_slot(65, &reg, &byte));
    assert(reg == 16 && byte == 1);
    assert(hv_vgic_dist_prio_slot(32, &reg, &byte));
    assert(reg == 8 && byte == 0);
    assert(hv_vgic_dist_prio_slot(857, &reg, &byte)); /* guest xHCI */
    assert(reg == 214 && byte == 1);
    assert(hv_vgic_dist_prio_slot(1019, &reg, &byte));
    assert(reg == 254 && byte == 3);
    /* past the 255-register array: rejected, never indexed */
    assert(!hv_vgic_dist_prio_slot(1020, &reg, &byte));
    assert(!hv_vgic_dist_prio_slot(1023, &reg, &byte));
    assert(!hv_vgic_dist_prio_slot(65, NULL, &byte));
}

static void test_icenabler0_clears_only_written_bits(void)
{
    /* timer PPIs 27/30 and SGI 0 enabled; guest disables 27 */
    uint32_t enabled = (1u << 27) | (1u << 30) | 1u;

    assert(hv_vgic_redist_icenabler0_write(enabled, 1u << 27) == ((1u << 30) | 1u));
    /* writing zeros has no effect */
    assert(hv_vgic_redist_icenabler0_write(enabled, 0) == enabled);
    assert(hv_vgic_redist_icenabler0_write(enabled, 0xffffffffu) == 0);
}

int main(void)
{
    test_decodes_every_redistributor_frame();
    test_rejects_addresses_outside_mapped_frames();
    test_gicr_ctlr_write();
    test_gicr_waker_write();
    test_priority_byte_writes_touch_one_lane();
    test_priority_reads_return_the_addressed_lane();
    test_spi_priority_slot_matches_the_mmio_layout();
    test_icenabler0_clears_only_written_bits();
    puts("hv_vgic_redist_test: ok");
    return 0;
}
