#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../src/hv_autonomous.h"

struct recorder {
    enum hv_autonomous_stage seen[HV_AUTONOMOUS_STAGE_COUNT];
    size_t count;
    enum hv_autonomous_stage fail_at;
    size_t failed_calls;
    enum hv_autonomous_stage failed_stage;
};

static void record_failure(enum hv_autonomous_stage stage, struct hv_autonomous_status *status,
                           void *opaque)
{
    struct recorder *recorder = opaque;

    /* The status already says which stage failed when the runtime cleans up. */
    assert(status->stage == stage);
    assert(status->error == HV_AUTONOMOUS_RESULT_STAGE_FAILED);
    assert(!status->guest_running);
    recorder->failed_calls++;
    recorder->failed_stage = stage;
}

static bool record_stage(enum hv_autonomous_stage stage,
                         const struct hv_autonomous_payload *payload,
                         struct hv_autonomous_status *status, void *opaque)
{
    struct recorder *recorder = opaque;

    assert(payload != NULL);
    assert(status->stage == stage);
    assert(!status->guest_running);
    assert(recorder->count < HV_AUTONOMOUS_STAGE_COUNT);
    recorder->seen[recorder->count++] = stage;
    if (stage == HV_AUTONOMOUS_STAGE_BOOT_DATA)
        status->firmware_entry = 0x8510b4000;
    return stage != recorder->fail_at;
}

static struct hv_autonomous_ops recording_ops(void)
{
    struct hv_autonomous_ops ops = {0};

    for (size_t i = 0; i < HV_AUTONOMOUS_STAGE_COUNT; i++)
        ops.callbacks[i] = record_stage;
    ops.failed = record_failure;
    return ops;
}

int main(void)
{
    const struct hv_autonomous_payload payload = {
        .compressed = "xz",
        .compressed_size = 2,
        .uncompressed_size = 0x1e00000,
        .layout_version = 1,
    };
    const struct hv_autonomous_ops ops = recording_ops();
    struct hv_autonomous_status status;
    struct recorder recorder = {.fail_at = HV_AUTONOMOUS_STAGE_COUNT};

    assert(hv_autonomous_prepare_with_ops(&payload, &status, &ops, &recorder) ==
           HV_AUTONOMOUS_RESULT_OK);
    assert(recorder.count == HV_AUTONOMOUS_STAGE_COUNT);
    for (size_t i = 0; i < recorder.count; i++)
        assert(recorder.seen[i] == (enum hv_autonomous_stage)i);
    assert(recorder.seen[0] == HV_AUTONOMOUS_STAGE_VALIDATE);
    assert(recorder.seen[1] == HV_AUTONOMOUS_STAGE_PLATFORM);
    assert(recorder.seen[2] == HV_AUTONOMOUS_STAGE_DECOMPRESS);
    assert(status.stage == HV_AUTONOMOUS_STAGE_ENTERED);
    assert(status.error == HV_AUTONOMOUS_RESULT_OK);
    assert(status.guest_running);
    assert(status.firmware_entry == 0x8510b4000);
    assert(status.layout_version == 1);
    assert(recorder.failed_calls == 0);

    for (size_t failed = 0; failed < HV_AUTONOMOUS_STAGE_COUNT; failed++) {
        memset(&status, 0xa5, sizeof(status));
        memset(&recorder, 0, sizeof(recorder));
        recorder.fail_at = (enum hv_autonomous_stage)failed;

        assert(hv_autonomous_prepare_with_ops(&payload, &status, &ops, &recorder) ==
               HV_AUTONOMOUS_RESULT_STAGE_FAILED);
        assert(recorder.count == failed + 1);
        assert(status.stage == (enum hv_autonomous_stage)failed);
        assert(status.error == HV_AUTONOMOUS_RESULT_STAGE_FAILED);
        assert(!status.guest_running);
        /* The runtime gets exactly one chance to undo, for the stage that
         * failed, and no later stage runs. */
        assert(recorder.failed_calls == 1);
        assert(recorder.failed_stage == (enum hv_autonomous_stage)failed);
    }

    memset(&status, 0, sizeof(status));
    recorder = (struct recorder){.fail_at = HV_AUTONOMOUS_STAGE_PLATFORM};
    assert(hv_autonomous_prepare_with_ops(&payload, &status, &ops, &recorder) ==
           HV_AUTONOMOUS_RESULT_STAGE_FAILED);
    assert(recorder.count == 2);
    assert(status.stage == HV_AUTONOMOUS_STAGE_PLATFORM);

    assert(hv_autonomous_prepare_with_ops(NULL, &status, &ops, &recorder) ==
           HV_AUTONOMOUS_RESULT_INVALID_ARGUMENT);
    assert(hv_autonomous_prepare_with_ops(&payload, NULL, &ops, &recorder) ==
           HV_AUTONOMOUS_RESULT_INVALID_ARGUMENT);
    assert(hv_autonomous_prepare_with_ops(&payload, &status, NULL, &recorder) ==
           HV_AUTONOMOUS_RESULT_INVALID_ARGUMENT);
    assert(recorder.failed_calls == 1); /* argument errors run no cleanup */

    /* A missing stage callback fails like a failing stage. */
    struct hv_autonomous_ops gap = recording_ops();
    gap.callbacks[HV_AUTONOMOUS_STAGE_VGIC] = NULL;
    recorder = (struct recorder){.fail_at = HV_AUTONOMOUS_STAGE_COUNT};
    assert(hv_autonomous_prepare_with_ops(&payload, &status, &gap, &recorder) ==
           HV_AUTONOMOUS_RESULT_STAGE_FAILED);
    assert(recorder.failed_calls == 1 && recorder.failed_stage == HV_AUTONOMOUS_STAGE_VGIC);

    /* No hook: still just a failure. */
    gap.failed = NULL;
    recorder = (struct recorder){.fail_at = HV_AUTONOMOUS_STAGE_BOOT_DATA};
    assert(hv_autonomous_prepare_with_ops(&payload, &status, &gap, &recorder) ==
           HV_AUTONOMOUS_RESULT_STAGE_FAILED);
    assert(recorder.failed_calls == 0);

    /* Fallback policy: before hv_init() undo NVMe and use the proxy in place;
     * after it, reboot (with NVMe shut down first). */
    struct hv_autonomous_setup setup = {0};
    struct hv_autonomous_fallback plan = hv_autonomous_fallback_plan(&setup);
    assert(!plan.shutdown_nvme && !plan.reboot);
    setup.nvme_up = true;
    plan = hv_autonomous_fallback_plan(&setup);
    assert(plan.shutdown_nvme && !plan.reboot);
    setup.hv_initialised = true;
    plan = hv_autonomous_fallback_plan(&setup);
    assert(plan.shutdown_nvme && plan.reboot);
    setup.nvme_up = false;
    plan = hv_autonomous_fallback_plan(&setup);
    assert(!plan.shutdown_nvme && plan.reboot);
    plan = hv_autonomous_fallback_plan(NULL);
    assert(plan.shutdown_nvme && plan.reboot);

    puts("hv_autonomous_stage_test: ok");
    return 0;
}
