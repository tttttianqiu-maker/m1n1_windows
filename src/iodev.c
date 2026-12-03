/* SPDX-License-Identifier: MIT */

// #define DEBUG_IODEV

#include "iodev.h"
#include "memory.h"
#include "string.h"

#ifdef DEBUG_IODEV
#define dprintf printf
#else
#define dprintf(...)                                                                               \
    do {                                                                                           \
    } while (0)
#endif

#define CONSOLE_BUFFER_SIZE 8192

extern struct iodev iodev_uart;
extern struct iodev iodev_fb;
extern struct iodev iodev_log;
extern struct iodev iodev_usb_vuart;

struct iodev *iodevs[IODEV_NUM] = {
    [IODEV_UART] = &iodev_uart,
    [IODEV_FB] = &iodev_fb,
    [IODEV_USB_VUART] = &iodev_usb_vuart,
    [IODEV_LOG] = &iodev_log,
};

char con_buf[CONSOLE_BUFFER_SIZE];
size_t con_wp;
size_t con_rp[IODEV_NUM];

void iodev_register_device(iodev_id_t id, struct iodev *dev)
{
    if (id >= IODEV_MAX)
        return;
    iodevs[id] = dev;
}

struct iodev *iodev_unregister_device(iodev_id_t id)
{
    if (id < IODEV_USB0 || id >= IODEV_MAX)
        return NULL;

    struct iodev *dev = iodevs[id];
    iodevs[id] = NULL;
    return dev;
}

ssize_t iodev_can_read(iodev_id_t id)
{
    if (!iodevs[id] || !iodevs[id]->ops->can_read)
        return 0;

    if (mmu_active())
        spin_lock(&iodevs[id]->lock);
    ssize_t ret = iodevs[id]->ops->can_read(iodevs[id]->opaque);
    if (mmu_active())
        spin_unlock(&iodevs[id]->lock);
    return ret;
}

bool iodev_can_write(iodev_id_t id)
{
    if (!iodevs[id] || !iodevs[id]->ops->can_write)
        return false;

    if (mmu_active())
        spin_lock(&iodevs[id]->lock);
    bool ret = iodevs[id]->ops->can_write(iodevs[id]->opaque);
    if (mmu_active())
        spin_unlock(&iodevs[id]->lock);
    return ret;
}

ssize_t iodev_read(iodev_id_t id, void *buf, size_t length)
{
    if (!iodevs[id] || !iodevs[id]->ops->read)
        return -1;

    if (mmu_active())
        spin_lock(&iodevs[id]->lock);
    ssize_t ret = iodevs[id]->ops->read(iodevs[id]->opaque, buf, length);
    if (mmu_active())
        spin_unlock(&iodevs[id]->lock);
    return ret;
}

ssize_t iodev_write(iodev_id_t id, const void *buf, size_t length)
{
    if (!iodevs[id] || !iodevs[id]->ops->write)
        return -1;

    if (mmu_active())
        spin_lock(&iodevs[id]->lock);
    ssize_t ret = iodevs[id]->ops->write(iodevs[id]->opaque, buf, length);
    if (mmu_active())
        spin_unlock(&iodevs[id]->lock);
    return ret;
}

ssize_t iodev_queue(iodev_id_t id, const void *buf, size_t length)
{
    if (!iodevs[id] || !iodevs[id]->ops->queue)
        return iodev_write(id, buf, length);

    if (mmu_active())
        spin_lock(&iodevs[id]->lock);
    ssize_t ret = iodevs[id]->ops->queue(iodevs[id]->opaque, buf, length);
    if (mmu_active())
        spin_unlock(&iodevs[id]->lock);
    return ret;
}

bool iodev_try_writev(iodev_id_t id, const struct iodev_iovec *iov, size_t iov_count,
                      size_t total_size)
{
    if (id >= IODEV_NUM || !iodevs[id] || !iodevs[id]->ops->queue ||
        !iodevs[id]->ops->write_space || !iodevs[id]->ops->write || (!iov && iov_count))
        return false;

    bool locked = false;
    if (mmu_active()) {
        if (!spin_try_lock(&iodevs[id]->lock))
            return false;
        locked = true;
    }

    bool ok = iodevs[id]->ops->write_space(iodevs[id]->opaque) >= total_size;
    if (ok) {
        size_t queued = 0;
        for (size_t i = 0; i < iov_count; i++) {
            ssize_t wrote = iodevs[id]->ops->queue(iodevs[id]->opaque, iov[i].data,
                                                   iov[i].length);
            if (wrote < 0 || (size_t)wrote != iov[i].length) {
                ok = false;
                break;
            }
            queued += iov[i].length;
        }
        if (ok && queued == total_size)
            iodevs[id]->ops->write(iodevs[id]->opaque, NULL, 0);
        else
            ok = false;
    }

    if (locked)
        spin_unlock(&iodevs[id]->lock);
    return ok;
}

void iodev_flush(iodev_id_t id)
{
    if (!iodevs[id] || !iodevs[id]->ops->flush)
        return;

    if (mmu_active())
        spin_lock(&iodevs[id]->lock);
    iodevs[id]->ops->flush(iodevs[id]->opaque);
    if (mmu_active())
        spin_unlock(&iodevs[id]->lock);
}

void iodev_lock(iodev_id_t id)
{
    if (!iodevs[id])
        return;

    if (mmu_active())
        spin_lock(&iodevs[id]->lock);
}

void iodev_unlock(iodev_id_t id)
{
    if (!iodevs[id])
        return;

    if (mmu_active())
        spin_unlock(&iodevs[id]->lock);
}

int in_iodev = 0;

static DECLARE_SPINLOCK(console_lock);

/* Optional copy of every console write (hv_j613_log.c RAM ring). Called with
 * console_lock held when the MMU is on; it must not print. */
static void (*console_tap)(const void *buf, size_t length);

static ssize_t iodev_console_try_write(iodev_id_t id, const void *buf, size_t length)
{
    if (iodevs[id]->ops->queue && iodevs[id]->ops->write_space) {
        const struct iodev_iovec iov = {
            .data = buf,
            .length = length,
        };

        return iodev_try_writev(id, &iov, 1, length) ? (ssize_t)length : 0;
    }

    return iodev_write(id, buf, length);
}

void iodev_console_write(const void *buf, size_t length)
{
    bool do_lock = mmu_active();

    if (!do_lock && !is_boot_cpu()) {
        if (length && iodevs[IODEV_UART]->usage & USAGE_CONSOLE) {
            iodevs[IODEV_UART]->ops->write(iodevs[IODEV_UART]->opaque, "*", 1);
            iodevs[IODEV_UART]->ops->write(iodevs[IODEV_UART]->opaque, buf, length);
        }
        return;
    }

    if (do_lock)
        spin_lock(&console_lock);

    if (console_tap && length)
        console_tap(buf, length);

    if (in_iodev) {
        if (length && iodevs[IODEV_UART]->usage & USAGE_CONSOLE) {
            iodevs[IODEV_UART]->ops->write(iodevs[IODEV_UART]->opaque, "+", 1);
            iodevs[IODEV_UART]->ops->write(iodevs[IODEV_UART]->opaque, buf, length);
        }
        if (do_lock)
            spin_unlock(&console_lock);
        return;
    }
    in_iodev++;

    dprintf("  iodev_console_write() wp=%d\n", con_wp);
    for (iodev_id_t id = 0; id < IODEV_NUM; id++) {
        if (!iodevs[id])
            continue;

        if (!(iodevs[id]->usage & USAGE_CONSOLE)) {
            /* Drop buffer */
            con_rp[id] = con_wp + length;
            continue;
        }

        if (!iodev_can_write(id))
            continue;

        if (con_wp > CONSOLE_BUFFER_SIZE)
            con_rp[id] = max(con_wp - CONSOLE_BUFFER_SIZE, con_rp[id]);

        dprintf("  rp=%d\n", con_rp[id]);
        // Flush existing buffer to device if possible
        while (con_rp[id] < con_wp) {
            size_t buf_rp = con_rp[id] % CONSOLE_BUFFER_SIZE;
            size_t block = min(con_wp - con_rp[id], CONSOLE_BUFFER_SIZE - buf_rp);

            dprintf("  write buf %d\n", block);
            ssize_t ret = iodev_console_try_write(id, &con_buf[buf_rp], block);

            if (ret <= 0)
                goto next_dev;

            con_rp[id] += ret;
        }

        const u8 *p = buf;
        size_t wrote = 0;

        // Write the current buffer
        while (wrote < length) {
            ssize_t ret = iodev_console_try_write(id, p, length - wrote);

            if (ret <= 0)
                goto next_dev;

            con_rp[id] += ret;
            wrote += ret;
            p += ret;
        }

    next_dev:;
    }

    // Update console buffer

    if (length > CONSOLE_BUFFER_SIZE) {
        buf += (length - CONSOLE_BUFFER_SIZE);
        con_wp += (length - CONSOLE_BUFFER_SIZE);
        length = CONSOLE_BUFFER_SIZE;
    }

    while (length) {
        size_t buf_wp = con_wp % CONSOLE_BUFFER_SIZE;
        size_t block = min(length, CONSOLE_BUFFER_SIZE - buf_wp);
        memcpy(&con_buf[buf_wp], buf, block);
        buf += block;
        con_wp += block;
        length -= block;
    }

    in_iodev--;
    if (do_lock)
        spin_unlock(&console_lock);
}

void iodev_console_set_tap(void (*tap)(const void *buf, size_t length))
{
    bool do_lock = mmu_active();

    if (do_lock)
        spin_lock(&console_lock);
    /* Replay what con_buf still holds, so the tap starts with the output
     * printed before it was installed; nothing can be printed in between. */
    if (tap) {
        size_t avail = min(con_wp, (size_t)CONSOLE_BUFFER_SIZE);
        size_t start = con_wp - avail;

        while (avail) {
            size_t pos = start % CONSOLE_BUFFER_SIZE;
            size_t block = min(avail, CONSOLE_BUFFER_SIZE - pos);

            tap(&con_buf[pos], block);
            start += block;
            avail -= block;
        }
    }
    console_tap = tap;
    if (do_lock)
        spin_unlock(&console_lock);
}

void iodev_handle_events(iodev_id_t id)
{
    bool do_lock = mmu_active();

    if (do_lock)
        spin_lock(&console_lock);

    if (in_iodev) {
        if (do_lock)
            spin_unlock(&console_lock);
        return;
    }

    in_iodev++;

    /*
     * Device event handlers may report a link or transfer error through printf().  Keep
     * in_iodev set so that nested console output takes the emergency UART path, but do not
     * hold console_lock across the callback: iodev_console_write() acquires that lock before
     * inspecting in_iodev and would otherwise deadlock recursively.
     */
    if (do_lock)
        spin_unlock(&console_lock);

    /*
     * DWC3 event handling consumes the same CDC rings that queue/write fill.
     * Every other ring access is protected by the per-device lock; leaving
     * this callback unlocked lets another CPU update the ring indices while
     * a transfer completion drains them, dropping words from framed proxy
     * events. The lock is recursive on target, which also covers the queue
     * slow path calling handle_events while it already owns the device.
     */
    iodev_lock(id);
    if (iodevs[id]->ops->handle_events)
        iodevs[id]->ops->handle_events(iodevs[id]->opaque);
    iodev_unlock(id);

    if (do_lock)
        spin_lock(&console_lock);
    in_iodev--;

    /*
     * iodev_console_write() acquires console_lock itself.  Calling it while this
     * function still owns console_lock recursively spins forever.  In the HV
     * timer path that also leaves bhl held: CPU0 stops polling USB and CPU1 then
     * blocks behind bhl, making framebuffer, vUART and both FIQ heartbeats vanish
     * at once.  Finish the protected event-handler section before kicking the
     * buffered console output.
     */
    if (do_lock)
        spin_unlock(&console_lock);

    if (iodev_can_write(id))
        iodev_console_write(NULL, 0);
}

void iodev_console_kick(void)
{
    iodev_console_write(NULL, 0);

    for (iodev_id_t id = 0; id < IODEV_NUM; id++) {
        if (!iodevs[id])
            continue;
        if (!(iodevs[id]->usage & USAGE_CONSOLE))
            continue;

        iodev_handle_events(id);
    }
}

void iodev_console_flush(void)
{
    for (iodev_id_t id = 0; id < IODEV_NUM; id++) {
        if (!iodevs[id])
            continue;
        if (!(iodevs[id]->usage & USAGE_CONSOLE))
            continue;

        iodev_flush(id);
    }
}

void iodev_set_usage(iodev_id_t id, iodev_usage_t usage)
{
    if (iodevs[id])
        iodevs[id]->usage = usage;
}

iodev_usage_t iodev_get_usage(iodev_id_t id)
{
    if (iodevs[id])
        return iodevs[id]->usage;
    return 0;
}

void *iodev_get_opaque(iodev_id_t id)
{
    if (id >= IODEV_MAX || !iodevs[id])
        return NULL;

    return iodevs[id]->opaque;
}
