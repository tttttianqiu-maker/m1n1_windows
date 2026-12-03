#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../src/nvme_tcb.h"

/*
 * ANS2 NVMMU TCB contents (m1n1 upstream b0cdce10 / 0e77db5b, Linux nvme-apple
 * 94dd580493 / cc0fec9b42): opcode always 0, DMA direction from the NVMe opcode's
 * transfer bit, none when the command carries no buffer.
 */
int main(void)
{
    struct apple_nvmmu_tcb tcb;

    _Static_assert(sizeof(struct apple_nvmmu_tcb) == 128, "TCB size");

    /* READ (0x02): controller -> host */
    memset(&tcb, 0xa5, sizeof(tcb));
    nvme_tcb_fill(&tcb, 0x02, 0, 7, 0x10000, 0x11000);
    assert(tcb.opcode == 0);
    assert(tcb.dma_flags == NVMMU_TCB_DMA_FROM_DEVICE);
    assert(tcb.slot_id == 0 && tcb.len == 7);
    assert(tcb.prp1 == 0x10000 && tcb.prp2 == 0x11000);
    assert(tcb.unk0 == 0 && tcb.unk1[0] == 0 && tcb.unk2[1] == 0 && tcb.aes_iv[0] == 0 &&
           tcb._aes_unk[63] == 0);

    /* WRITE (0x01): host -> controller */
    nvme_tcb_fill(&tcb, 0x01, 3, 0, 0x20000, 0);
    assert(tcb.opcode == 0);
    assert(tcb.dma_flags == NVMMU_TCB_DMA_TO_DEVICE);
    assert(tcb.slot_id == 3);

    /* FLUSH (0x00) carries no buffer: no DMA direction (was 3 before, the reason for the
       PRP NULL check chicken bit that SErrors on macOS 15+ firmware) */
    nvme_tcb_fill(&tcb, 0x00, 0, 0, 0, 0);
    assert(tcb.dma_flags == 0 && tcb.opcode == 0);

    /* admin IDENTIFY (0x06) with a buffer: controller -> host */
    nvme_tcb_fill(&tcb, 0x06, 0, 0, 0x30000, 0);
    assert(tcb.dma_flags == NVMMU_TCB_DMA_FROM_DEVICE && tcb.opcode == 0);

    /* admin CREATE SQ (0x01) / CREATE CQ (0x05) with a contiguous queue in PRP1 */
    assert(nvme_tcb_dma_flags(0x01, 0x40000) == NVMMU_TCB_DMA_TO_DEVICE);
    assert(nvme_tcb_dma_flags(0x05, 0x40000) == NVMMU_TCB_DMA_TO_DEVICE);
    /* DELETE SQ/CQ: no buffer */
    assert(nvme_tcb_dma_flags(0x00, 0) == 0 && nvme_tcb_dma_flags(0x04, 0) == 0);

    printf("nvme_tcb_test: ok\n");
    return 0;
}
