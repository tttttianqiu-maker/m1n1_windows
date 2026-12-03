/* SPDX-License-Identifier: MIT */

#ifndef HV_AUTONOMOUS_H
#define HV_AUTONOMOUS_H

#include "hv_autonomous_manifest.h"

#include <stdbool.h>
#include <stdint.h>

enum hv_autonomous_stage {
    HV_AUTONOMOUS_STAGE_VALIDATE = 0,
    HV_AUTONOMOUS_STAGE_PLATFORM,
    HV_AUTONOMOUS_STAGE_DECOMPRESS,
    HV_AUTONOMOUS_STAGE_BOOT_DATA,
    HV_AUTONOMOUS_STAGE_STAGE2,
    HV_AUTONOMOUS_STAGE_VGIC,
    HV_AUTONOMOUS_STAGE_PCI_NVME,
    HV_AUTONOMOUS_STAGE_XHCI,
    HV_AUTONOMOUS_STAGE_VUART,
    HV_AUTONOMOUS_STAGE_READY,
    HV_AUTONOMOUS_STAGE_ENTERED,
    HV_AUTONOMOUS_STAGE_COUNT,
};

enum hv_autonomous_result {
    HV_AUTONOMOUS_RESULT_OK = 0,
    HV_AUTONOMOUS_RESULT_INVALID_ARGUMENT,
    HV_AUTONOMOUS_RESULT_STAGE_FAILED,
};

struct hv_autonomous_status {
    enum hv_autonomous_stage stage;
    enum hv_autonomous_result error;
    bool guest_running;
    uint64_t firmware_entry;
    uint32_t layout_version;
};

typedef bool (*hv_autonomous_stage_fn)(enum hv_autonomous_stage stage,
                                       const struct hv_autonomous_payload *payload,
                                       struct hv_autonomous_status *status, void *opaque);

/* Called once, after the stage that failed and before
 * hv_autonomous_prepare_with_ops() returns STAGE_FAILED, so the runtime can
 * undo what it set up before m1n1 falls back to the proxy. It may not return
 * (see hv_autonomous_fallback_plan()). */
typedef void (*hv_autonomous_failed_fn)(enum hv_autonomous_stage stage,
                                        struct hv_autonomous_status *status, void *opaque);

struct hv_autonomous_ops {
    hv_autonomous_stage_fn callbacks[HV_AUTONOMOUS_STAGE_COUNT];
    hv_autonomous_failed_fn failed; /* optional */
};

/* What a runtime has set up so far that the in-place proxy fallback (main.c
 * proxy_fallback) would inherit. */
struct hv_autonomous_setup {
    bool nvme_up;        /* m1n1's own NVMe driver is up (nvme_init()) */
    bool hv_initialised; /* hv_init() has been entered */
};

struct hv_autonomous_fallback {
    bool shutdown_nvme; /* nvme_shutdown() first, as main.c does before any next stage */
    bool reboot;        /* the proxy cannot safely run in place: reset instead */
};

/*
 * After hv_init() the machine cannot be handed to the proxy in place:
 * m1n1 (like upstream) has no inverse of hv_init(). It started the
 * secondary CPUs in m1n1's own spin loop, shut PCIe down, programmed
 * HCR_EL2/VTTBR_EL2, vGIC/PSCI state and IRQ routes, and the later stages
 * take the vUART iodev away from the proxy (hv_map_vuart()). The assisted
 * workflow then chainloads a new m1n1 over the running image, which the
 * still-running secondaries execute. Upstream ends a hypervisor session by
 * resetting (proxyclient HV.reboot() -> P_REBOOT) or by stopping the CPUs
 * for good (tools/run_guest.py: smp_stop_secondaries + sleep), never by
 * reusing the machine. So: reboot. The next boot's USB window hands an
 * attached host a clean proxy. Before hv_init() only NVMe is left up, and
 * nvme_shutdown() undoes it (main.c calls it before every next stage).
 */
struct hv_autonomous_fallback hv_autonomous_fallback_plan(const struct hv_autonomous_setup *setup);

enum hv_autonomous_result hv_autonomous_prepare_with_ops(
    const struct hv_autonomous_payload *payload, struct hv_autonomous_status *status,
    const struct hv_autonomous_ops *ops, void *opaque);

enum hv_autonomous_result hv_autonomous_prepare(const struct hv_autonomous_payload *payload,
                                                struct hv_autonomous_status *status);

#endif
