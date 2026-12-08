/* SPDX-License-Identifier: MIT */

#include "assert.h"
#include "malloc.h"
#include "smc.h"
#include "string.h"
#include "types.h"
#include "utils.h"

#define SMC_READ_KEY         0x10
#define SMC_WRITE_KEY        0x11
#define SMC_GET_KEY_BY_INDEX 0x12
#define SMC_GET_KEY_INFO     0x13
#define SMC_INITIALIZE       0x17
#define SMC_NOTIFICATION     0x18
#define SMC_RW_KEY           0x20

#define SMC_MSG_TYPE GENMASK(7, 0)
#define SMC_MSG_ID   GENMASK(15, 12)

#define SMC_WRITE_KEY_SIZE GENMASK(23, 16)
#define SMC_READ_KEY_SIZE  GENMASK(23, 16)
#define SMC_WRITE_KEY_KEY  GENMASK(63, 32)

#define SMC_RESULT_RESULT GENMASK(7, 0)
#define SMC_RESULT_ID     GENMASK(15, 12)
#define SMC_RESULT_SIZE   GENMASK(31, 16)
#define SMC_RESULT_VALUE  GENMASK(63, 32)

#define SMC_NUM_IDS 16

/* SMC notifications kept for smc_poll() (hv_lid.c); older ones are dropped when full */
#define SMC_NOTIFY_RING 16

#define SMC_ENDPOINT 0x20

/* Linux macsmc SMC_TIMEOUT_MS: a stuck SMC must not hang the hypervisor tick */
#define SMC_TIMEOUT_MS 500

struct smc_dev {
    asc_dev_t *asc;
    rtkit_dev_t *rtkit;

    void *shmem;
    u32 msgid;

    bool outstanding[SMC_NUM_IDS];
    u64 ret[SMC_NUM_IDS];

    u32 notify[SMC_NOTIFY_RING];
    u32 notify_head, notify_count, notify_drops;
};

/*
 * The one session kept booted (smc_keep_open: `j613 lid on`, `j613 cpu auto`): smc_init()
 * hands it out instead of booting a second RTKit instance on the same mailbox, and
 * smc_shutdown() of it does nothing. Without it every user boots the SMC endpoint,
 * reads/writes and quiesces it again (never left booted without a reader,
 * EXP-20261108-045/046).
 */
static smc_dev_t *smc_kept;
static u32 smc_kept_refs; /* one per smc_keep_open() user (lid events, CPU governor) */
static u32 smc_unexpected_notify_logs;

/*
 * One SMC session at a time on the one mailbox: smc_init() takes this lock and
 * smc_shutdown() drops it, so two CPUs can never boot or drive two RTKit instances
 * at once. It is recursive per CPU (utils.c spin_lock), so a session's own reads and
 * a nested smc_init() of the kept session on the same CPU do not block. Commands and
 * polls on a kept pointer (no smc_init) take it per call.
 */
static DECLARE_SPINLOCK(smc_lock);

/* rtkit_boot() gave up with the SMC possibly running: that session's memory is kept and
 * no second RTKit instance is booted on the mailbox for the rest of this m1n1 run */
static bool smc_boot_stuck;

static void smc_handle_msg(smc_dev_t *smc, u64 msg)
{
    if (!smc->shmem)
        smc->shmem = (void *)msg;
    else {
        u8 result = FIELD_GET(SMC_RESULT_RESULT, msg);
        u8 id = FIELD_GET(SMC_RESULT_ID, msg);
        if (result == SMC_NOTIFICATION) {
            /* Linux macsmc.c: the event is the data word (bits 63:32) */
            u32 ev = FIELD_GET(SMC_RESULT_VALUE, msg);
            if (smc != smc_kept && smc_unexpected_notify_logs++ < 8)
                printf("SMC: Notification: 0x%08x\n", ev);
            if (smc->notify_count == SMC_NOTIFY_RING) {
                smc->notify_head = (smc->notify_head + 1) % SMC_NOTIFY_RING;
                smc->notify_count--;
                smc->notify_drops++;
            }
            smc->notify[(smc->notify_head + smc->notify_count++) % SMC_NOTIFY_RING] = ev;
            return;
        }
        smc->outstanding[id] = false;
        smc->ret[id] = msg;
    }
}

static int smc_work(smc_dev_t *smc)
{
    int ret;
    struct rtkit_message msg;
    u64 start = get_ticks();

    while ((ret = rtkit_recv(smc->rtkit, &msg)) == 0) {
        if (ticks_to_msecs(get_ticks() - start) > SMC_TIMEOUT_MS) {
            printf("SMC: no reply within %d ms\n", SMC_TIMEOUT_MS);
            return -1;
        }
    }

    if (ret < 0) {
        printf("SMC: rtkit_recv failed!\n");
        return ret;
    }

    if (msg.ep != SMC_ENDPOINT) {
        printf("SMC: received message for unexpected endpoint 0x%02x\n", msg.ep);
        return 0;
    }

    smc_handle_msg(smc, msg.msg);

    return 0;
}

static void smc_send(smc_dev_t *smc, u64 message)
{
    struct rtkit_message msg;

    msg.ep = SMC_ENDPOINT;
    msg.msg = message;

    rtkit_send(smc->rtkit, &msg);
}

static int smc_cmd_result_locked(smc_dev_t *smc, u64 message, u64 *result_out)
{
    u8 id = smc->msgid++ & 0xF;
    if (smc->outstanding[id]) {
        printf("SMC: message id %u still outstanding\n", id);
        return -1;
    }
    smc->outstanding[id] = true;

    message |= FIELD_PREP(SMC_MSG_ID, id);

    smc_send(smc, message);
    while (smc->outstanding[id]) {
        if (smc_work(smc) < 0) {
            smc->outstanding[id] = false;
            return -1;
        }
    }

    u64 result = smc->ret[id];
    if (result_out)
        *result_out = result;
    u32 ret = FIELD_GET(SMC_RESULT_RESULT, result);
    if (ret) {
        printf("SMC: smc_cmd[0x%x] failed: %u\n", id, ret);
        return ret;
    }

    return 0;
}

static int smc_cmd_result(smc_dev_t *smc, u64 message, u64 *result_out)
{
    spin_lock(&smc_lock);
    int ret = smc_cmd_result_locked(smc, message, result_out);
    spin_unlock(&smc_lock);
    return ret;
}

static int smc_cmd(smc_dev_t *smc, u64 message)
{
    return smc_cmd_result(smc, message, NULL);
}

static void smc_free(smc_dev_t *smc)
{
    rtkit_quiesce(smc->rtkit);
    rtkit_free(smc->rtkit);
    asc_free(smc->asc);
    free(smc);
}

void smc_shutdown(smc_dev_t *smc)
{
    if (!smc)
        return;
    if (smc != smc_kept)
        smc_free(smc);
    spin_unlock(&smc_lock); /* taken by the smc_init() that returned smc */
}

static smc_dev_t *smc_boot(void)
{
    if (smc_boot_stuck)
        return NULL; /* smc_init() and smc_keep_open() alike; logged once when it happened */
    smc_dev_t *smc = calloc(1, sizeof(smc_dev_t));
    if (!smc)
        return NULL;

    smc->asc = asc_init("/arm-io/smc");
    if (!smc->asc) {
        printf("SMC: failed to initialize ASC\n");
        goto out_free;
    }

    smc->rtkit = rtkit_init("smc", smc->asc, NULL, NULL, NULL, true);
    if (!smc->rtkit) {
        printf("SMC: failed to initialize RTKit\n");
        goto out_asc;
    }

    if (!rtkit_boot(smc->rtkit)) {
        if (rtkit_boot_keeps_dma(smc->rtkit)) {
            printf("SMC: RTKit boot timed out; buffers kept (coprocessor may still run)\n");
            smc_boot_stuck = true;
            return NULL;
        }
        printf("SMC: failed to boot RTKit\n");
        goto out_rtkit;
    }

    if (!rtkit_start_ep(smc->rtkit, SMC_ENDPOINT)) {
        printf("SMC: failed start SMC endpoint\n");
        goto out_rtkit;
    }

    u64 initialize =
        FIELD_PREP(SMC_MSG_TYPE, SMC_INITIALIZE) | FIELD_PREP(SMC_MSG_ID, smc->msgid++);

    smc_send(smc, initialize);

    while (!smc->shmem) {
        int ret = smc_work(smc);
        if (ret < 0)
            goto out_rtkit;
    }

    return smc;

out_rtkit:
    rtkit_free(smc->rtkit);
out_asc:
    asc_free(smc->asc);
out_free:
    free(smc);
    return NULL;
}

smc_dev_t *smc_init(void)
{
    spin_lock(&smc_lock);
    if (smc_kept)
        return smc_kept;
    smc_dev_t *smc = smc_boot();
    if (!smc)
        spin_unlock(&smc_lock);
    return smc;
}

int smc_write(smc_dev_t *smc, u32 key, const void *buf, u32 size)
{
    if (!smc || !buf || !size || size > 4)
        return -1;
    spin_lock(&smc_lock); /* shmem and the command together */
    memcpy(smc->shmem, buf, size);
    u64 msg = FIELD_PREP(SMC_MSG_TYPE, SMC_WRITE_KEY);
    msg |= FIELD_PREP(SMC_WRITE_KEY_SIZE, size);
    msg |= FIELD_PREP(SMC_WRITE_KEY_KEY, key);

    int ret = smc_cmd(smc, msg);
    spin_unlock(&smc_lock);
    return ret;
}

int smc_write_u32(smc_dev_t *smc, u32 key, u32 value)
{
    return smc_write(smc, key, &value, sizeof(value));
}

/* Shared: each smc_keep_open() that returns a session needs one smc_close_kept(). */
smc_dev_t *smc_keep_open(void)
{
    spin_lock(&smc_lock);
    if (!smc_kept)
        smc_kept = smc_boot();
    if (smc_kept)
        smc_kept_refs++;
    smc_dev_t *smc = smc_kept;
    spin_unlock(&smc_lock);
    return smc;
}

void smc_close_kept(void)
{
    spin_lock(&smc_lock);
    if (smc_kept && smc_kept_refs && !--smc_kept_refs) {
        smc_free(smc_kept);
        smc_kept = NULL;
    }
    spin_unlock(&smc_lock);
}

int smc_poll(smc_dev_t *smc, u32 *events, int max, u32 *drops)
{
    struct rtkit_message msg;
    int ret, n = 0;

    if (!smc)
        return -1;
    spin_lock(&smc_lock);
    /* drain the mailbox without waiting: 0 = nothing queued */
    while ((ret = rtkit_recv(smc->rtkit, &msg)) != 0) {
        if (ret < 0) {
            spin_unlock(&smc_lock);
            return -1;
        }
        if (msg.ep == SMC_ENDPOINT)
            smc_handle_msg(smc, msg.msg);
    }
    while (n < max && smc->notify_count) {
        events[n++] = smc->notify[smc->notify_head];
        smc->notify_head = (smc->notify_head + 1) % SMC_NOTIFY_RING;
        smc->notify_count--;
    }
    if (drops) {
        *drops = smc->notify_drops;
        smc->notify_drops = 0;
    }
    spin_unlock(&smc_lock);
    return n;
}

int smc_read(smc_dev_t *smc, u32 key, void *buf, u32 size)
{
    u64 result;

    if (!smc || !buf || !size || size > 4)
        return -1;
    u64 msg = FIELD_PREP(SMC_MSG_TYPE, SMC_READ_KEY);
    msg |= FIELD_PREP(SMC_READ_KEY_SIZE, size);
    msg |= FIELD_PREP(SMC_WRITE_KEY_KEY, key);

    int ret = smc_cmd_result(smc, msg, &result);
    if (ret)
        return ret;
    /* Up to 4 bytes come back inline in the reply (Linux apple_smc_rw_locked) */
    u32 value = FIELD_GET(SMC_RESULT_VALUE, result);
    memcpy(buf, &value, size);
    return 0;
}

/*
 * Linux drivers/mfd/macsmc.c apple_smc_rw_locked(): data of up to 4 bytes comes
 * back inline in the reply, bigger data is copied from the shared SRAM buffer
 * (Device memory: byte reads). The reply's size field is the key's real size;
 * apple_smc_read() returns it and rtc-macsmc.c rejects a mismatch.
 */
#define SMC_MAX_SIZE 255

/*
 * m1n1 proxyclient/m1n1/fw/smc.py get_key_info() (MIT): message SMC_GET_KEY_INFO with the
 * key in bits 63:32; the reply is 6 bytes in the shared buffer: u8 size, the 4 type
 * characters in order, u8 flags.
 */
int smc_get_key_info(smc_dev_t *smc, u32 key, u32 *size, u32 *type, u32 *flags)
{
    u8 info[6];

    if (!smc || !smc->shmem)
        return -1;
    u64 msg = FIELD_PREP(SMC_MSG_TYPE, SMC_GET_KEY_INFO);
    msg |= FIELD_PREP(SMC_WRITE_KEY_KEY, key);

    spin_lock(&smc_lock); /* the command and the shmem copy together */
    int ret = smc_cmd(smc, msg);
    if (!ret)
        for (u32 i = 0; i < sizeof(info); i++)
            info[i] = read8((u64)smc->shmem + i);
    spin_unlock(&smc_lock);
    if (ret)
        return ret;
    if (size)
        *size = info[0];
    if (type)
        *type = ((u32)info[1] << 24) | ((u32)info[2] << 16) | ((u32)info[3] << 8) | info[4];
    if (flags)
        *flags = info[5];
    return 0;
}

static int smc_read_exact_locked(smc_dev_t *smc, u32 key, void *buf, u32 size)
{
    u64 result;

    u64 msg = FIELD_PREP(SMC_MSG_TYPE, SMC_READ_KEY);
    msg |= FIELD_PREP(SMC_READ_KEY_SIZE, size);
    msg |= FIELD_PREP(SMC_WRITE_KEY_KEY, key);

    int ret = smc_cmd_result(smc, msg, &result);
    if (ret)
        return ret;
    if (FIELD_GET(SMC_RESULT_SIZE, result) != size) {
        printf("SMC: key 0x%08x has %lu bytes, expected %u\n", key,
               FIELD_GET(SMC_RESULT_SIZE, result), size);
        return -1;
    }
    if (size <= 4) {
        u32 value = FIELD_GET(SMC_RESULT_VALUE, result);
        memcpy(buf, &value, size);
    } else {
        for (u32 i = 0; i < size; i++)
            ((u8 *)buf)[i] = read8((u64)smc->shmem + i);
    }
    return 0;
}

int smc_read_exact(smc_dev_t *smc, u32 key, void *buf, u32 size)
{
    if (!smc || !buf || !size || size > SMC_MAX_SIZE || (size > 4 && !smc->shmem))
        return -1;
    spin_lock(&smc_lock); /* the command and the shmem copy together */
    int ret = smc_read_exact_locked(smc, key, buf, size);
    spin_unlock(&smc_lock);
    return ret;
}
