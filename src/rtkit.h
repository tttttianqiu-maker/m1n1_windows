/* SPDX-License-Identifier: MIT */

#ifndef RTKIT_H
#define RTKIT_H

#include "asc.h"
#include "dart.h"
#include "iova.h"
#include "sart.h"
#include "types.h"

typedef struct rtkit_dev rtkit_dev_t;

struct rtkit_message {
    u8 ep;
    u64 msg;
};

struct rtkit_buffer {
    void *bfr;
    u64 dva;
    size_t sz;
};

rtkit_dev_t *rtkit_init(const char *name, asc_dev_t *asc, dart_dev_t *dart,
                        iova_domain_t *dart_iovad, sart_dev_t *sart, bool sram);
bool rtkit_quiesce(rtkit_dev_t *rtk);
bool rtkit_sleep(rtkit_dev_t *rtk);
void rtkit_free(rtkit_dev_t *rtk);

bool rtkit_start_ep(rtkit_dev_t *rtk, u8 ep);
/* rtkit_boot(): waits at most RTKIT_BOOT_POWER_TIMEOUT_US for the IOP's power-on report */
#define RTKIT_BOOT_POWER_TIMEOUT_US (10 * 1000 * 1000)
bool rtkit_boot(rtkit_dev_t *rtk);
/* same, with the caller's power-on wait (a slow coprocessor such as the PMP) */
bool rtkit_boot_timeout(rtkit_dev_t *rtk, u64 power_timeout_us);
/* after a failed rtkit_boot(): true when the caller must keep (leak) its DMA memory,
 * DART/IOVA/SART mappings and shared memory, because the coprocessor may still run */
bool rtkit_boot_keeps_dma(rtkit_dev_t *rtk);
void rtkit_set_sram_window(rtkit_dev_t *rtk, u64 base, u64 size);

bool rtkit_can_recv(rtkit_dev_t *rtk);

int rtkit_recv(rtkit_dev_t *rtk, struct rtkit_message *msg);
bool rtkit_send(rtkit_dev_t *rtk, const struct rtkit_message *msg);

bool rtkit_map(rtkit_dev_t *rtk, void *phys, size_t sz, u64 *dva);
bool rtkit_unmap(rtkit_dev_t *rtk, u64 dva, size_t sz);

bool rtkit_alloc_buffer(rtkit_dev_t *rtk, struct rtkit_buffer *bfr, size_t sz);
bool rtkit_free_buffer(rtkit_dev_t *rtk, struct rtkit_buffer *bfr);

#endif
