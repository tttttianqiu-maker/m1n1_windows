#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>

/* Compile the real iodev.c with host-side definitions for its tiny platform surface. */
#define IODEV_H
#define MEMORY_H
#define STRING_H
#define BIT(n)              (1UL << (n))
#define min(a, b)           ((a) < (b) ? (a) : (b))
#define max(a, b)           ((a) > (b) ? (a) : (b))
#define ALIGNED(x)          __attribute__((aligned(x)))
#define SPINLOCK_ALIGN      64
#define SPINLOCK_INIT       {-1, 0}
#define DECLARE_SPINLOCK(n) spinlock_t n = SPINLOCK_INIT

typedef int64_t s64;
typedef uint8_t u8;
typedef struct {
    s64 lock;
    int count;
} spinlock_t ALIGNED(SPINLOCK_ALIGN);

typedef enum {
    IODEV_UART,
    IODEV_FB,
    IODEV_USB_VUART,
    IODEV_USB0,
    IODEV_MAX = IODEV_USB0 + 8,
    IODEV_LOG = IODEV_MAX,
    IODEV_NUM,
} iodev_id_t;

typedef enum {
    USAGE_CONSOLE = BIT(0),
    USAGE_UARTPROXY = BIT(1),
} iodev_usage_t;

struct iodev_ops {
    ssize_t (*can_read)(void *opaque);
    bool (*can_write)(void *opaque);
    size_t (*write_space)(void *opaque);
    ssize_t (*read)(void *opaque, void *buf, size_t length);
    ssize_t (*write)(void *opaque, const void *buf, size_t length);
    ssize_t (*queue)(void *opaque, const void *buf, size_t length);
    void (*flush)(void *opaque);
    void (*handle_events)(void *opaque);
};

struct iodev_iovec {
    const void *data;
    size_t length;
};

struct iodev {
    const struct iodev_ops *ops;
    spinlock_t lock;
    iodev_usage_t usage;
    void *opaque;
};

static bool mmu_active(void)
{
    return true;
}

static bool is_boot_cpu(void)
{
    return true;
}

static void spin_lock(spinlock_t *lock)
{
    /* Host-side deadlock detector: these tests execute on one thread. */
    assert(lock->count == 0);
    lock->count = 1;
}

static bool spin_try_lock(spinlock_t *lock)
{
    if (lock->count)
        return false;
    lock->count = 1;
    return true;
}

static void spin_unlock(spinlock_t *lock)
{
    assert(lock->count == 1);
    lock->count = 0;
}

#include "../src/iodev.c"

struct iodev iodev_uart;
struct iodev iodev_fb;
struct iodev iodev_log;
struct iodev iodev_usb_vuart;

struct fake_device {
    size_t free;
    unsigned data_write_calls;
    unsigned queue_calls;
    size_t bytes_written;
    unsigned event_calls;
    bool print_from_event;
    bool lock_held_during_event;
};

static bool fake_can_write(void *opaque)
{
    (void)opaque;
    return true;
}

static size_t fake_write_space(void *opaque)
{
    return ((struct fake_device *)opaque)->free;
}

static ssize_t fake_write(void *opaque, const void *buf, size_t length)
{
    struct fake_device *fake = opaque;
    (void)buf;
    if (length)
        fake->data_write_calls++;
    if (length > fake->free)
        return 0;
    fake->free -= length;
    fake->bytes_written += length;
    return (ssize_t)length;
}

static ssize_t fake_queue(void *opaque, const void *buf, size_t length)
{
    struct fake_device *fake = opaque;
    (void)buf;
    fake->queue_calls++;
    if (length > fake->free)
        return 0;
    fake->free -= length;
    fake->bytes_written += length;
    return (ssize_t)length;
}

static void fake_handle_events(void *opaque)
{
    struct fake_device *fake = opaque;
    fake->event_calls++;
    fake->lock_held_during_event = iodevs[IODEV_USB0]->lock.count == 1;
    if (fake->print_from_event)
        iodev_console_write("event", 5);
}

static char tapped[16384];
static size_t tapped_len;
static bool tap_saw_lock;

static void test_tap(const void *buf, size_t length)
{
    assert(tapped_len + length <= sizeof(tapped));
    memcpy(tapped + tapped_len, buf, length);
    tapped_len += length;
    tap_saw_lock = console_lock.count == 1;
}

/* hv_j613_log.c's RAM ring: history replay, then every write, nested ones too. */
static void test_console_tap(struct fake_device *fake)
{
    char big[CONSOLE_BUFFER_SIZE + 100];

    fake->print_from_event = false;
    iodev_console_set_tap(test_tap);
    /* Replayed: what con_buf still holds ("blocked" first). */
    assert(tapped_len == con_wp && memcmp(tapped, "blocked", 7) == 0);
    assert(tap_saw_lock);

    tapped_len = 0;
    iodev_console_write("abc", 3);
    iodev_console_write(NULL, 0); /* kick: nothing to copy */
    assert(tapped_len == 3 && memcmp(tapped, "abc", 3) == 0);

    /* The nested (in_iodev) path also reaches the tap. */
    fake->print_from_event = true;
    iodev_handle_events(IODEV_USB0);
    assert(tapped_len == 8 && memcmp(tapped + 3, "event", 5) == 0);
    fake->print_from_event = false;

    /* After a wrap of con_buf the replay is the newest CONSOLE_BUFFER_SIZE bytes. */
    for (size_t i = 0; i < sizeof(big); i++)
        big[i] = (char)('a' + i % 26);
    iodev_console_write(big, sizeof(big));
    iodev_console_set_tap(NULL);
    iodev_console_write("gone", 4);
    tapped_len = 0;
    iodev_console_set_tap(test_tap);
    assert(tapped_len == CONSOLE_BUFFER_SIZE);
    assert(memcmp(tapped + CONSOLE_BUFFER_SIZE - 4, "gone", 4) == 0);
    assert(memcmp(tapped, big + 104, CONSOLE_BUFFER_SIZE - 4) == 0);
    iodev_console_set_tap(NULL);
}

int main(void)
{
    static const struct iodev_ops ops = {
        .can_write = fake_can_write,
        .write_space = fake_write_space,
        .write = fake_write,
        .queue = fake_queue,
        .handle_events = fake_handle_events,
    };
    struct fake_device fake = {.free = 0};
    struct iodev device = {
        .ops = &ops,
        .usage = USAGE_CONSOLE,
        .opaque = &fake,
    };

    iodevs[IODEV_USB0] = &device;
    iodev_console_write("blocked", 7);

    /* A full asynchronous USB ring must never enter its potentially blocking write(). */
    assert(fake.data_write_calls == 0);
    assert(fake.queue_calls == 0);

    fake.free = 64;
    iodev_console_write(NULL, 0);
    assert(fake.data_write_calls == 0);
    assert(fake.queue_calls == 1);
    assert(fake.bytes_written == 7);

    /* A DWC3 event may diagnose an error through printf while event polling is active. */
    fake.print_from_event = true;
    iodev_handle_events(IODEV_USB0);
    assert(fake.event_calls == 1);
    /* Ring consumption must serialize with queue/write on other CPUs. */
    assert(fake.lock_held_during_event);

    test_console_tap(&fake);

    puts("iodev_console_backpressure_test: ok");
    return 0;
}
