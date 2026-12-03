/* SPDX-License-Identifier: MIT */

#ifndef NVME_TCB_H
#define NVME_TCB_H

#ifdef NVME_TCB_HOST_TEST
#include <stdint.h>
#include <string.h>
typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
#else
#include "string.h"
#include "types.h"
#endif

/*
 * ANS2 NVMMU transfer control block (TCB), one per queue slot. How it is filled follows
 * m1n1 upstream (MIT, before the 2026-09-30 relicensing) commits b0cdce10 "nvme: Set a
 * DMA direction for commands correctly" and 0e77db5b "nvme: Never set the opcode in the
 * NVMMU TCB" (Sven Peter, 2026-08-06), the same facts as Linux nvme-apple 94dd580493 /
 * cc0fec9b42: macOS always leaves the opcode 0, and a command without a data buffer
 * (PRP1 == 0, e.g. FLUSH) gets no DMA direction. Firmware from macOS 15 on complains
 * about anything else.
 */
struct apple_nvmmu_tcb {
    u8 opcode;
    u8 dma_flags;
    u8 slot_id;
    u8 unk0;
    u32 len;
    u64 unk1[2];
    u64 prp1;
    u64 prp2;
    u64 unk2[2];
    u8 aes_iv[8];
    u8 _aes_unk[64];
};

#define NVMMU_TCB_DMA_FROM_DEVICE 0x01
#define NVMMU_TCB_DMA_TO_DEVICE   0x02

/* NVMe: bit 0 of the opcode set = host-to-controller data transfer (write-like). */
static inline u8 nvme_tcb_dma_flags(u8 opcode, u64 prp1)
{
    if (!prp1)
        return 0;
    return (opcode & 1) ? NVMMU_TCB_DMA_TO_DEVICE : NVMMU_TCB_DMA_FROM_DEVICE;
}

static inline void nvme_tcb_fill(struct apple_nvmmu_tcb *tcb, u8 opcode, u8 tag, u32 cdw12,
                                 u64 prp1, u64 prp2)
{
    memset(tcb, 0, sizeof(*tcb));
    tcb->opcode = 0;
    tcb->dma_flags = nvme_tcb_dma_flags(opcode, prp1);
    tcb->slot_id = tag;
    tcb->len = cdw12;
    tcb->prp1 = prp1;
    tcb->prp2 = prp2;
}

#endif
