/* SPDX-License-Identifier: MIT */

/*
 * J613 standalone launch: the assisted run_uefi.py / proxyclient HV steps,
 * in m1n1 C, in the order that starts Mu soonest. docs/J613-STANDALONE.md
 * maps every run_uefi.py step to the function here that does it.
 *
 * Gate: nothing is changed before the ESP switches file has been read and
 * says standalone=on. Every failure before hv_init() leaves the machine as it
 * was, so m1n1 falls back to the proxy (today's assisted workflow).
 */

#include "hv_autonomous_runtime_j613.h"

#include "adt.h"
#include "arm_cpu_regs.h"
#include "chickens.h"
#include "cpu_regs.h"
#include "cpufreq.h"
#include "display_facts.h"
#include "fb.h"
#include "heapblock.h"
#include "hv.h"
#include "hv_adt_edit.h"
#include "hv_assisted_layout.h"
#include "hv_autonomous_layout_j613.generated.h"
#include "hv_autonomous_memory.h"
#include "hv_autonomous_profile.h"
#include "hv_battery.h"
#include "hv_cpio.h"
#include "hv_cpufreq.h"
#include "hv_dchid.h"
#include "hv_display.h"
#include "hv_gpu.h"
#include "hv_j613_config.h"
#include "hv_j613_log.h"
#include "hv_j613_plan.h"
#include "hv_j613_wifi.h"
#include "hv_kbdlight.h"
#include "hv_launch_golden_j613.h"
#include "hv_launch_j313.h"
#include "hv_launch_preflight.h"
#include "hv_lid.h"
#include "hv_pmp.h"
#include "hv_poweroff.h"
#include "hv_sensors.h"
#include "hv_usb_hotplug.h"
#include "hv_usbio.h"
#include "hv_vgic.h"
#include "iodev.h"
#include "malloc.h"
#include "mcc.h"
#include "mcc_check.h"
#include "memory.h"
#include "minilzlib/minlzma.h"
#include "nvme.h"
#include "pmp_t8122.h"
#include "string.h"
#include "tinf/tinf.h"
#include "types.h"
#include "uartproxy.h"
#include "usb.h"
#include "utils.h"
#include "xnuboot.h"

int rust_esp_read_file(const char *path, size_t max, int *esp, void **data, size_t *size);

/* The config file's values are the m1n1 setters' own (hv_j613_config.h). */
_Static_assert(HV_J613_CPU_OFF == HV_CPUFREQ_OFF && HV_J613_CPU_FIXED == HV_CPUFREQ_FIXED &&
                   HV_J613_CPU_AUTO == HV_CPUFREQ_AUTO,
               "cpu= values");
_Static_assert(HV_J613_LID_OFF == HV_LID_OFF && HV_J613_LID_ON == HV_LID_EVENTS &&
                   HV_J613_LID_POLL == HV_LID_POLL,
               "lid= values");
_Static_assert(HV_J613_PMP_OFF == PMP_MODE_OFF && HV_J613_PMP_PROBE == PMP_MODE_PROBE &&
                   HV_J613_PMP_START == PMP_MODE_START && HV_J613_PMP_ON == PMP_MODE_FLOOR,
               "pmp= values");
_Static_assert(HV_J613_USB_HOTPLUG_OFF == HV_USB_HOTPLUG_OFF &&
                   HV_J613_USB_HOTPLUG_ON == HV_USB_HOTPLUG_ON &&
                   HV_J613_USB_HOTPLUG_WATCH == HV_USB_HOTPLUG_WATCH,
               "usb_hotplug= values");
_Static_assert(HV_J613_USBIO_DIAG == HV_USBIO_DIAG && HV_J613_USBIO_GBL_HOST == HV_USBIO_GBL_HOST,
               "usbio= bits");
_Static_assert(HV_J613_M3_COUNT == M3_TUNE_COUNT && (1u << 0) == M3_TUNE_P_CHICKENS &&
                   (1u << 7) == M3_TUNE_ACC_BP,
               "m3= bits");

#define TPMTFW_NAME          "tpmtfw-j613.bin"
#define TPMTFW_ESP_PATH      "m1n1/" TPMTFW_NAME
#define VENDORFW_CPIO_PATH   "vendorfw/firmware.cpio"
#define TPMTFW_MAX_SIZE      (4u * 1024u * 1024u)
#define VENDORFW_CPIO_MAX    (64u * 1024u * 1024u)

#define J613_LOG(...)                                                                              \
    do {                                                                                           \
        printf("Standalone J613: " __VA_ARGS__);                                                   \
        iodev_console_kick();                                                                      \
    } while (0)

struct j613_runtime {
    void *firmware;
    u32 firmware_size;
    u64 ram_end;
    struct hv_autonomous_profile profile;
    struct hv_assisted_layout guest_layout;
    struct hv_contract_snapshot golden[HV_LAUNCH_PREFLIGHT_BLOCKING_CHECKPOINTS];
    struct hv_contract_snapshot actual;
    struct hv_launch_j313_host_state base_state;
    struct hv_launch_preflight preflight;
    u64 firmware_entry;
    struct hv_j613_config config;
    bool config_valid; /* the switches file parsed: its log= applies */
    bool guest_entered;
    int esp;
    void *mt_fw;
    size_t mt_fw_size;
    iodev_id_t vuart_iodev;
    u32 fb_height; /* guest surface rows: the layout's, or notch-safe (`display_notch=on`) */
    bool cpu_mode_set; /* PLATFORM set `cpu=`: undone if the launch falls back to the proxy */
    int usb_debug_index;
    struct hv_autonomous_setup setup;
};

static const struct hv_autonomous_layout *const layout = &J613_AUTONOMOUS_LAYOUT;

/* ---- ESP: switches and trackpad firmware (run_uefi.py firmware/ folder) ---- */

static bool read_switches(struct j613_runtime *rt)
{
    void *text = NULL;
    size_t size = 0;
    int ret;

    rt->esp = -1;
    ret = rust_esp_read_file(HV_J613_CONFIG_PATH, HV_J613_CONFIG_MAX_SIZE, &rt->esp, &text,
                             &size);
    if (ret == -2) {
        J613_LOG("no %s on any ESP: standalone is off\n", HV_J613_CONFIG_PATH);
        return false;
    }
    if (ret) {
        J613_LOG("cannot read %s (error %d): standalone is off\n", HV_J613_CONFIG_PATH, ret);
        return false;
    }
    bool ok = hv_j613_config_parse(text, size, &rt->config);
    free(text);
    rt->config_valid = ok;
    if (!ok) {
        J613_LOG("%s line %u is invalid: standalone is off\n", HV_J613_CONFIG_PATH,
                 rt->config.error_line);
        return false;
    }
    J613_LOG("switches from ESP %d: standalone=%u mtp=%u trackpad=%u screen=%u rows=%u "
             "battery=%u kbdlight=%d usb_reset=%u usb_tunables=%u log=%s unknown=%u\n",
             rt->esp, rt->config.standalone, rt->config.mtp, rt->config.trackpad,
             rt->config.screen, rt->config.screen_rows, rt->config.battery,
             rt->config.kbdlight == HV_J613_KBDLIGHT_OFF ? -1 : (int)rt->config.kbdlight,
             rt->config.usb_reset, rt->config.usb_tunables, rt->config.log_esp ? "esp" : "off", rt->config.unknown_keys);
    J613_LOG("switches: wifi=%u cpu=%u m3=0x%x usbio=0x%x%s usb_hotplug=%u lid=%u sensors=%u "
             "pmp=%u display_notch=%u display_probe=%u gpu_probe=%u poweroff=%u\n",
             rt->config.wifi, rt->config.cpu, rt->config.m3, rt->config.usbio,
             rt->config.usbio_bt ? "+bt" : "", rt->config.usb_hotplug, rt->config.lid,
             rt->config.sensors, rt->config.pmp, rt->config.display_notch,
             rt->config.display_probe, rt->config.gpu_probe, rt->config.poweroff);
    if (!rt->config.standalone) {
        J613_LOG("standalone=off: leaving Windows to the assisted path\n");
        return false;
    }
    return true;
}

/* Same sources as tools/j613/extract-tpmtfw.py: a converted HIDF next to
 * boot.bin, else apple/tpmtfw-j613.bin inside the stub's vendorfw cpio. */
static void load_trackpad_firmware(struct j613_runtime *rt)
{
    void *blob = NULL;
    size_t size = 0;
    int esp = rt->esp;
    size_t used;

    if (!rust_esp_read_file(TPMTFW_ESP_PATH, TPMTFW_MAX_SIZE, &esp, &blob, &size)) {
        used = hv_hidf_check(blob, size);
        if (used) {
            rt->mt_fw = blob;
            rt->mt_fw_size = used;
            J613_LOG("trackpad firmware %s (%lu bytes)\n", TPMTFW_ESP_PATH, (u64)used);
            return;
        }
        J613_LOG("%s is not a HIDF container, ignored\n", TPMTFW_ESP_PATH);
        free(blob);
    }

    esp = rt->esp;
    blob = NULL;
    if (rust_esp_read_file(VENDORFW_CPIO_PATH, VENDORFW_CPIO_MAX, &esp, &blob, &size)) {
        J613_LOG("no trackpad firmware on the ESP: keyboard only\n");
        return;
    }
    const void *member;
    size_t member_size;
    if (hv_cpio_find_suffix(blob, size, TPMTFW_NAME, &member, &member_size) &&
        (used = hv_hidf_check(member, member_size)) != 0) {
        rt->mt_fw = malloc(used);
        if (rt->mt_fw) {
            memcpy(rt->mt_fw, member, used);
            rt->mt_fw_size = used;
            J613_LOG("trackpad firmware %s:%s (%lu bytes)\n", VENDORFW_CPIO_PATH, TPMTFW_NAME,
                     (u64)used);
        }
    } else {
        J613_LOG("%s has no valid %s: keyboard only\n", VENDORFW_CPIO_PATH, TPMTFW_NAME);
    }
    free(blob);
}

/* ---- memory ---- */

/* m1n1's heap (heapblock, also behind malloc) grows from top_of_kernel_data
 * and never shrinks. It must stay below the guest RAM the hypervisor hands
 * out; run_uefi.py pins the proxy heap below phys_base the same way. */
static bool heap_below_guest(const char *when)
{
    u64 top = (u64)heapblock_alloc_aligned(0, 64);
    u64 limit = hv_j613_log_heap_limit(layout->phys_base);

    if (top > limit) {
        J613_LOG("m1n1 heap top 0x%lx is above 0x%lx (guest RAM 0x%lx, log ring) (%s)\n", top,
                 limit, layout->phys_base, when);
        return false;
    }
    return true;
}

static bool read_memory_map_region(int node, const char *name, u64 region[2], bool required)
{
    u32 size = 0;
    const u64 *value = adt_getprop(adt, node, name, &size);

    if (!value)
        return !required;
    if (size != sizeof(u64) * 2)
        return false;
    region[0] = value[0];
    region[1] = value[1];
    return true;
}

static bool prepare_secondary_rvbars(u64 entry)
{
    int cpus = adt_path_offset(adt, "/cpus");
    u64 rvbar = entry & ~0xfffULL;

    if (cpus < 0)
        return false;
    ADT_FOREACH_CHILD(adt, cpus)
    {
        const char *state = adt_getprop(adt, cpus, "state", NULL);
        u64 cpu_impl_reg[2];

        if (state && strcmp(state, "running") == 0)
            continue;
        if (ADT_GETPROP_ARRAY(adt, cpus, "cpu-impl-reg", cpu_impl_reg) < 0)
            return false;
        write64(cpu_impl_reg[0], rvbar);
    }
    sysop("dmb sy");
    return true;
}

/* HV.load_raw() + the ADT half of HV.setup_adt()/run_uefi.py. */
static bool prepare_boot_data(struct j613_runtime *rt, struct hv_autonomous_status *status)
{
    struct boot_args guest_args = cur_boot_args;
    u64 trust_cache[2] = {0}, sepfw[2] = {0}, preoslog[2] = {0};
    int mm = adt_path_offset(adt, "/chosen/memory-map");
    void *guest_adt = (void *)layout->adt_base;
    u32 devtree_size = cur_boot_args.devtree_size;
    u32 window = ALIGN_UP(devtree_size, HV_ASSISTED_ALIGNMENT);
    struct hv_adt_edit ed;
    struct hv_j613_adt_result edits;

    if (mm < 0 || !read_memory_map_region(mm, "TrustCache", trust_cache, true) ||
        !read_memory_map_region(mm, "SEPFW", sepfw, true) ||
        !read_memory_map_region(mm, "preoslog", preoslog, false) ||
        devtree_size > layout->adt_max_size || rt->firmware_size > layout->firmware_max_size ||
        !hv_assisted_layout_compute(layout->phys_base, devtree_size, trust_cache[1],
                                    rt->firmware_size, sepfw[1], preoslog[1], &rt->guest_layout) ||
        rt->guest_layout.adt_base != layout->adt_base ||
        rt->guest_layout.firmware_base != layout->firmware_base ||
        rt->guest_layout.boot_args_base != layout->boot_args_base ||
        rt->guest_layout.trust_cache_base != layout->adt_base + window ||
        rt->guest_layout.top_of_kernel_data > layout->ramdisk_base) {
        J613_LOG("boot data does not fit the J613 layout\n");
        return false;
    }

    memcpy(guest_adt, adt, devtree_size);
    memcpy((void *)rt->guest_layout.trust_cache_base, (void *)trust_cache[0], trust_cache[1]);
    memcpy((void *)rt->guest_layout.firmware_base, rt->firmware, rt->firmware_size);
    memcpy((void *)rt->guest_layout.sepfw_base, (void *)sepfw[0], sepfw[1]);
    if (preoslog[1])
        memcpy((void *)rt->guest_layout.preoslog_base, (void *)preoslog[0], preoslog[1]);

    /* The guest copy is edited with hv_adt_edit: these edits add, grow and
     * delete, which adt_setprop() cannot (see hv_adt_edit.h). */
    struct hv_j613_adt_plan plan = {
        .trust_cache = {rt->guest_layout.trust_cache_base, trust_cache[1]},
        .sepfw = {rt->guest_layout.sepfw_base, sepfw[1]},
        .device_tree = {rt->guest_layout.adt_base, window},
        .boot_args = {rt->guest_layout.boot_args_base, HV_ASSISTED_BOOTARGS_SIZE},
        .preoslog = {rt->guest_layout.preoslog_base, preoslog[1]},
        .kernel_header = {rt->guest_layout.firmware_base, 0},
        .usb_index = rt->usb_debug_index,
        .hide_avhd = !rt->config.mtp,
    };
    if (!hv_adt_edit_init(&ed, guest_adt, devtree_size, window) ||
        !hv_j613_edit_guest_adt(&ed, &plan, &edits)) {
        J613_LOG("guest ADT edit failed\n");
        return false;
    }
    /* run_uefi.py's last ADT edit: `j613 clock`, from the RTC (hv_j613_rtc_hw.c). */
    hv_j613_wall_clock_apply(&ed, &rt->config.clock, &rt->config.tz);
    memset((u8 *)guest_adt + ed.size, 0, window - ed.size);
    J613_LOG("guest ADT 0x%x -> 0x%x bytes: removed %u USB%d nodes, %u __OS_LOG, product %s%s\n",
             devtree_size, ed.size, edits.removed_nodes, rt->usb_debug_index,
             edits.oslog_removed, edits.product_renamed ? "renamed" : "NOT renamed",
             edits.avhd_hidden    ? ", AVHD hidden (wom-avhd-off)"
             : edits.avhd_no_room ? ", AVHD NOT hidden (no room in the guest ADT)"
                                  : "");

    guest_args.phys_base = layout->phys_base;
    guest_args.mem_size = rt->ram_end - layout->phys_base;
    guest_args.virt_base = 0xfffffe0010000000ULL + (layout->phys_base & (SZ_32M - 1));
    guest_args.devtree =
        (void *)(guest_args.virt_base + rt->guest_layout.adt_base - layout->phys_base);
    /* HV.load_raw() leaves devtree_size at the host value. */
    guest_args.devtree_size = devtree_size;
    guest_args.top_of_kernel_data = rt->guest_layout.top_of_kernel_data;
    guest_args.video.base = layout->virtual_fb_base;
    guest_args.video.display = 1;
    guest_args.video.stride = layout->virtual_fb_stride;
    guest_args.video.width = layout->virtual_fb_width;
    guest_args.video.height = rt->fb_height;
    guest_args.video.depth = 32;
    if (guest_args.revision <= 1)
        guest_args.rv1.mem_size_actual = guest_args.mem_size;
    else if (guest_args.revision == 2)
        guest_args.rv2.mem_size_actual = guest_args.mem_size;
    else
        guest_args.rv3.mem_size_actual = guest_args.mem_size;
    memcpy((void *)rt->guest_layout.boot_args_base, &guest_args, sizeof(guest_args));

    dc_cvau_range((void *)rt->guest_layout.firmware_base, rt->firmware_size);
    ic_ivau_range((void *)rt->guest_layout.firmware_base, rt->firmware_size);
    dc_cvau_range(guest_adt, window);
    dc_cvau_range((void *)rt->guest_layout.trust_cache_base, trust_cache[1]);
    dc_cvau_range((void *)rt->guest_layout.sepfw_base, sepfw[1]);
    if (preoslog[1])
        dc_cvau_range((void *)rt->guest_layout.preoslog_base, preoslog[1]);
    dc_cvau_range((void *)rt->guest_layout.boot_args_base, sizeof(guest_args));
    status->firmware_entry = rt->guest_layout.firmware_base;
    return prepare_secondary_rvbars(rt->guest_layout.firmware_base);
}

/* ---- stage 2 ---- */

static bool map_arm_io_ranges(void)
{
    int node = adt_path_offset(adt, "/arm-io");
    u32 ranges_len = 0;
    const u32 *ranges;

    if (node < 0)
        return false;
    ranges = adt_getprop(adt, node, "ranges", &ranges_len);
    if (!ranges || ranges_len % 24)
        return false;
    for (u32 offset = 0; offset < ranges_len; offset += 24, ranges += 6) {
        u64 base = ranges[2] | ((u64)ranges[3] << 32);
        u64 size = ranges[4] | ((u64)ranges[5] << 32);

        if (!size || hv_map_hw(base, base, size))
            return false;
    }
    return true;
}

/* HV.init() + load_raw() RAM-HIGH + unmap_carveouts() + run_uefi.py low mem. */
static bool map_stage2(struct j613_runtime *rt)
{
    struct hv_j613_range carveouts[HV_J613_MAX_CARVEOUTS];
    struct hv_j613_range protected_ranges[6];
    struct hv_j613_range ram[HV_J613_MAX_RAM_RANGES];
    size_t carveout_count = 0, protected_count, ram_count = 0;

    for (size_t i = 0; i < mcc_carveout_count && mcc_carveouts[i].base; i++) {
        if (carveout_count == HV_J613_MAX_CARVEOUTS)
            return false;
        carveouts[carveout_count++] =
            (struct hv_j613_range){mcc_carveouts[i].base, mcc_carveouts[i].size};
    }
    protected_count = hv_j613_layout_regions(layout, protected_ranges);
    if (!hv_j613_plan_ram_maps(layout->phys_base, rt->ram_end, carveouts, carveout_count,
                               protected_ranges, protected_count, ram, HV_J613_MAX_RAM_RANGES,
                               &ram_count)) {
        J613_LOG("a TrustZone carveout overlaps the guest layout\n");
        return false;
    }
    J613_LOG("guest RAM: %lu carveouts known, %lu identity ranges\n", (u64)carveout_count,
             (u64)ram_count);

    rt->setup.hv_initialised = true; /* from here on, no in-place proxy */
    /* `j613 m3`: run_uefi.py sends it right before hv.init(), so the secondaries that
       hv_init() starts take it. After the marker above: a later failure reboots, which
       also drops the tuning, instead of leaving it on for the proxy fallback. */
    if (rt->config.m3 && !m3_tune_set(rt->config.m3))
        J613_LOG("WARNING: M3 tuning 0x%x refused (see 'M3 tune:' above)\n", rt->config.m3);
    if (!hv_init())
        return false;
    hv_prepare_guest_cpu_state();
    for (size_t i = 0; i < ram_count; i++)
        if (hv_map_hw(ram[i].base, ram[i].base, ram[i].size))
            return false;
    if (hv_map_hw(layout->low_mem_ipa, layout->low_mem_pa, layout->low_mem_size))
        return false;
    return map_arm_io_ranges();
}

/* HV.map_vuart(): the guest's uart0 goes to the bound USB debug iodev when a
 * host took it during the boot window, else to the physical UART. */
static bool map_vuart(struct j613_runtime *rt)
{
    int path[8];
    int node = adt_path_offset_trace(adt, "/arm-io/uart0", path);
    u64 base;
    const u32 *interrupts;
    u32 length;

    if (node < 0 || adt_get_reg(adt, path, "reg", 0, &base, NULL))
        return false;
    interrupts = adt_getprop(adt, node, "interrupts", &length);
    if (!interrupts || length < sizeof(*interrupts))
        return false;
    return hv_map_vuart(base, interrupts[0], rt->vuart_iodev);
}

/* ---- run_uefi.py pre-start switches ---- */

/* run_uefi.py configure_display_consumers(), HV.start()'s pre-guest hook: runs after every
 * other switch. */
static void configure_display(struct j613_runtime *rt)
{
    u64 fb_size = (u64)layout->virtual_fb_stride * rt->fb_height;
    u64 reserved = (u64)layout->virtual_fb_stride * layout->virtual_fb_height;

    /* The whole reserved window: with display_notch the rows below the guest surface too. */
    memset((void *)layout->virtual_fb_base, 0, reserved);

    /* ... stream to the host, only when one took the USB debug port in the boot window:
       without one, every tick would copy a chunk for a send that cannot happen ... */
    if (rt->profile.virtual_display && rt->vuart_iodev != IODEV_UART &&
        !hv_configure_fb_stream(layout->virtual_fb_base, fb_size, layout->virtual_fb_width,
                                rt->fb_height, layout->virtual_fb_stride))
        J613_LOG("virtual framebuffer stream not configured\n");

    /* ... `j613 display`: the ADT-only report every run, the probe, the notch placement ... */
    J613_LOG("display report flags 0x%lx (see 'display:' / 'gpu:' above)\n",
             hv_display_call(HV_DISPLAY_OP_REPORT, layout->phys_base, rt->ram_end));
    if (rt->config.display_probe)
        J613_LOG("display probe flags 0x%lx\n", hv_display_call(HV_DISPLAY_OP_REGS, 0, 0));
    if (rt->config.display_notch &&
        hv_display_call(HV_DISPLAY_OP_PLACEMENT, 1 /* bottom */, 0) != 1)
        J613_LOG("WARNING: notch-safe mirror placement refused\n");

    /* ... and `j613 screen on`: the panel, the only display without a host. */
    if (rt->config.screen &&
        !hv_configure_fb_mirror(layout->virtual_fb_base, fb_size, layout->virtual_fb_width,
                                rt->fb_height, layout->virtual_fb_stride,
                                rt->config.screen_rows))
        J613_LOG("WARNING: panel mirror rejected (see 'fb mirror' above)\n");
}

/* run_uefi.py's switch blocks between load_raw() and hv.start(), in its order. Each
 * setter is the one the proxy opcode calls (proxy.c); a refusal is logged, never fatal,
 * as run_uefi.py prints a WARNING and goes on. */
static bool apply_switches(struct j613_runtime *rt)
{
    const struct hv_j613_config *c = &rt->config;

    /* `j613 mtp off` / trackpad firmware. */
    if (!c->mtp)
        hv_dchid_set_mt_firmware(NULL, 0);
    else if (rt->mt_fw)
        hv_dchid_set_mt_firmware(rt->mt_fw, rt->mt_fw_size);

    /* `j613 usbio diag|gblhost` (bt: after the Wi-Fi start below). */
    if (c->usbio && !hv_usbio_set_mode(c->usbio))
        J613_LOG("WARNING: usbio mode 0x%x refused\n", c->usbio);

    /* `j613 usb reset|tunables`, then `j613 usb hotplug` (on also sets the reset). */
    hv_usb_ordered_reset = c->usb_reset || c->usb_tunables;
    hv_usb_drd_tunables = c->usb_tunables;
    if (c->usb_hotplug && hv_usb_hotplug_set_mode(c->usb_hotplug) != 1)
        J613_LOG("WARNING: USB hot-plug mode %u refused\n", c->usb_hotplug);

    if (c->battery)
        hv_battery_set_mode(true);
    if (c->lid && hv_lid_set_mode(c->lid) != 1)
        J613_LOG("WARNING: lid switch + power button not set up (see 'lid:' above)\n");
    if (c->sensors && hv_sensors_set_mode(HV_SENSORS_ON) != 1)
        J613_LOG("WARNING: SMC sensors not set up (see 'sensors:' above)\n");
    /* `j613 gpu probe`: one read-only report, same guest RAM bounds as run_uefi.py. */
    if (c->gpu_probe)
        J613_LOG("GPU probe flags 0x%lx (see 'gpu:' above)\n",
                 hv_gpu_call(HV_GPU_OP_REPORT, layout->phys_base, rt->ram_end));
    /* `j613 pmp`: only the mode here; hv_start() runs the start, before the MTP. */
    if (c->pmp && hv_pmp_set_mode(c->pmp) != 1)
        J613_LOG("WARNING: PMP mode %u refused (see 'pmp:' above)\n", c->pmp);
    /* `j613 poweroff on`: Windows Shut down turns the Air off instead of rebooting it */
    if (c->poweroff && hv_poweroff_set_mode(1) != 1)
        J613_LOG("WARNING: real power-off not set up (see 'poweroff:' above)\n");
    if (c->kbdlight != HV_J613_KBDLIGHT_OFF && hv_kbdlight_setup(c->kbdlight))
        J613_LOG("WARNING: keyboard backlight not set up (see 'kbdlight:' above)\n");

    hv_j613_wifi_start();
    if (c->usbio_bt && hv_usbio_bt_probe() != 0)
        J613_LOG("Bluetooth probe FAILED (read-only; see 'bt:' above)\n");

    /* `j613 clock` is the guest ADT's last edit (BOOT_DATA). Then HV.start():
       fb_improve_logo(); fb_shutdown(True); the pre-guest hook. */
    fb_improve_logo();
    fb_shutdown(true);
    configure_display(rt);
    return true;
}

/* ---- preflight ---- */

static bool check_checkpoint(struct j613_runtime *rt, enum hv_contract_checkpoint checkpoint)
{
    static const char *const names[] = {
        [HV_CONTRACT_PRE_HV_INIT] = "PRE_HV_INIT",
        [HV_CONTRACT_POST_HV_INIT] = "POST_HV_INIT",
        [HV_CONTRACT_POST_MAPS] = "POST_MAPS",
        [HV_CONTRACT_PRE_GUEST] = "PRE_GUEST",
    };
    const char *name = checkpoint < HV_CONTRACT_CPU_ENTRY ? names[checkpoint] : "INVALID";
    bool pre = checkpoint == HV_CONTRACT_PRE_HV_INIT;
    bool captured = pre ? hv_launch_j313_capture_base(checkpoint, checkpoint + 1, &rt->actual)
                        : hv_launch_j313_capture(checkpoint, checkpoint + 1, &rt->actual);

    if (!captured) {
        J613_LOG("PREFLIGHT FAIL checkpoint=%s reason=capture\n", name);
        return false;
    }
    if (!hv_launch_preflight_check_schema(&rt->preflight, &rt->actual,
                                          pre ? &HV_J613_STANDALONE_PRE_INIT_SCHEMA
                                              : &HV_J613_STANDALONE_CONTRACT_SCHEMA)) {
        const struct hv_contract_failure *f = &rt->preflight.failure;
        J613_LOG("PREFLIGHT FAIL checkpoint=%s field=%u index=%u rule=%u expected=0x%lx "
                 "actual=0x%lx\n",
                 name, f->field, f->index, f->rule, f->expected, f->actual);
        return false;
    }
    J613_LOG("PREFLIGHT PASS checkpoint=%s\n", name);
    return true;
}

/* m1n1/j613-standalone.log (hv_j613_log.c): only while m1n1 alone drives
 * NVMe, and only to the ESP whose switches file asked for it. */
static void save_log(struct j613_runtime *rt, const char *reason)
{
    if (rt->config_valid && rt->config.log_esp && rt->esp >= 0 && !rt->guest_entered)
        hv_j613_log_save(rt->esp, reason);
}

static bool enter_guest(void *opaque)
{
    struct j613_runtime *rt = opaque;
    u64 regs[4] = {rt->guest_layout.boot_args_base, 0, 0, 0};

    /* run_uefi.py --no-guest-gxf: T8122 has no SPRR/GXF for the guest. */
    J613_LOG("entering guest entry=0x%lx arg0=0x%lx\n", rt->firmware_entry, regs[0]);
    /* Last ESP write: from hv_start on, the guest's NVMe and Windows own the
     * disk. The RAM ring keeps recording for the next boot. */
    save_log(rt, "right before hv_start");
    hv_j613_log_seal();
    rt->guest_entered = true;
    hv_start((void *)rt->firmware_entry, regs);
    return false;
}

/* ---- stages ---- */

static bool validate(struct j613_runtime *rt, const struct hv_autonomous_payload *payload)
{
    bool apple_input;

    if (chip_id != T8122 || payload->layout_version != layout->layout_version) {
        J613_LOG("image layout 0x%x does not match this machine (chip 0x%x)\n",
                 payload->layout_version, chip_id);
        return false;
    }
    if (!hv_autonomous_profile_decode(payload->flags, &rt->profile) ||
        payload->uncompressed_size > layout->firmware_max_size ||
        payload->compressed_size > UINT32_MAX)
        return false;
    if (!heap_below_guest("start"))
        return false;

    /* Off by default: the ESP switches decide before anything is touched. */
    if (!nvme_init()) {
        J613_LOG("NVMe init failed: standalone is off\n");
        return false;
    }
    rt->setup.nvme_up = true;
    if (!read_switches(rt)) {
        save_log(rt, "after VALIDATE (standalone off), before the proxy fallback");
        nvme_shutdown();
        rt->setup.nvme_up = false; /* runtime_failed() must not shut it down twice */
        return false;
    }
    /* `j613 display notch`: run_uefi.py gives Mu the notch-safe height (2560x1600) in
       the boot args; the reserved window and the launch contract keep the full 1664 rows. */
    rt->fb_height = layout->virtual_fb_height;
    if (rt->config.display_notch) {
        rt->fb_height =
            display_notch_safe_height(layout->virtual_fb_width, layout->virtual_fb_height);
        J613_LOG("display_notch: guest surface %ux%u\n", layout->virtual_fb_width,
                 rt->fb_height);
    }
    if (rt->config.mtp && rt->config.trackpad)
        load_trackpad_firmware(rt);
    hv_j613_wifi_load(rt->config.wifi, rt->esp);

    if (uartproxy_iodev >= IODEV_USB0 && uartproxy_iodev < IODEV_MAX) {
        rt->vuart_iodev = uartproxy_iodev;
        rt->usb_debug_index = uartproxy_iodev - IODEV_USB0;
    } else {
        /* No host bound: guest UART to the physical UART (J313 standalone);
         * the boot window's USB gadget ran on usb-drd0, hide it like
         * assisted mode does. */
        rt->vuart_iodev = IODEV_UART;
        rt->usb_debug_index = 0;
    }

    if (!hv_autonomous_resolve_ram_end(layout->phys_base, layout->ram_end,
                                       cur_boot_args.phys_base, cur_boot_args.mem_size,
                                       &rt->ram_end)) {
        J613_LOG("invalid RAM bounds platform=0x%lx+0x%lx\n", cur_boot_args.phys_base,
                 cur_boot_args.mem_size);
        goto fail;
    }
    apple_input = adt_path_offset(adt, "/arm-io/spi3/ipd") >= 0;
    if (!hv_launch_golden_j613_init(rt->golden, apple_input) ||
        !hv_launch_preflight_init(&rt->preflight, rt->golden,
                                  HV_LAUNCH_PREFLIGHT_BLOCKING_CHECKPOINTS,
                                  &HV_J613_STANDALONE_CONTRACT_SCHEMA) ||
        !hv_j613_build_base_state(layout, &rt->golden[0], rt->ram_end,
                                  payload->uncompressed_size, cur_boot_args.devtree_size,
                                  &rt->base_state) ||
        !hv_launch_j313_set_base_state(&rt->base_state)) {
        J613_LOG("PREFLIGHT FAIL checkpoint=PRE_HV_INIT reason=setup\n");
        goto fail;
    }
    if (!check_checkpoint(rt, HV_CONTRACT_PRE_HV_INIT))
        goto fail;
    return true;

fail:
    hv_j613_wifi_discard();
    save_log(rt, "after VALIDATE failed, before the proxy fallback");
    nvme_shutdown();
    rt->setup.nvme_up = false;
    return false;
}

static bool runtime_stage(enum hv_autonomous_stage stage,
                          const struct hv_autonomous_payload *payload,
                          struct hv_autonomous_status *status, void *opaque)
{
    struct j613_runtime *rt = opaque;

    switch (stage) {
        case HV_AUTONOMOUS_STAGE_VALIDATE:
            return validate(rt, payload);
        case HV_AUTONOMOUS_STAGE_PLATFORM: {
            /* `cpu=fixed|auto` (`j613 cpu`): run_uefi.py sets the mode right before its
               cpufreq_init(). Off (the default): T8122 cpufreq_init() fails and the CPUs
               keep iBoot's clocks, as `--allow-unsupported-cpufreq` lets it. */
            if (rt->config.cpu) {
                rt->cpu_mode_set = hv_cpufreq_set_mode(rt->config.cpu);
                if (!rt->cpu_mode_set)
                    J613_LOG("WARNING: CPU clock mode %u refused (see 'cpufreq:' above)\n",
                             rt->config.cpu);
            }
            int result = cpufreq_init();
            if (result)
                J613_LOG("cpufreq_init=%d: CPUs stay at boot clocks\n", result);
            return true;
        }
        case HV_AUTONOMOUS_STAGE_DECOMPRESS: {
            u32 source_size = payload->compressed_size;
            u32 destination_size = payload->uncompressed_size;

            rt->firmware = heapblock_alloc_aligned(destination_size, SZ_16K);
            if (!rt->firmware ||
                !XzDecode((u8 *)payload->compressed, &source_size, rt->firmware,
                          &destination_size) ||
                source_size != payload->compressed_size ||
                destination_size != payload->uncompressed_size ||
                tinf_crc32(rt->firmware, destination_size) != payload->crc32)
                return false;
            rt->firmware_size = destination_size;
            return heap_below_guest("firmware");
        }
        case HV_AUTONOMOUS_STAGE_BOOT_DATA:
            if (!prepare_boot_data(rt, status))
                return false;
            rt->firmware_entry = status->firmware_entry;
            return true;
        case HV_AUTONOMOUS_STAGE_STAGE2:
            return map_stage2(rt);
        case HV_AUTONOMOUS_STAGE_VGIC:
            return true; /* hv_init() owns vGIC/PSCI */
        case HV_AUTONOMOUS_STAGE_PCI_NVME:
            return hv_pci_init(layout->pci_ecam, layout->pci_bar_window, layout->nvme_vintid);
        case HV_AUTONOMOUS_STAGE_XHCI:
            /* run_uefi.py XHCI-C-HOOK: keep the C hook over the broad /arm-io map. */
            return hv_vgic_rearm_j313_xhci_trace();
        case HV_AUTONOMOUS_STAGE_VUART:
            return map_vuart(rt) && check_checkpoint(rt, HV_CONTRACT_POST_HV_INIT);
        case HV_AUTONOMOUS_STAGE_READY:
            return apply_switches(rt) && heap_below_guest("ready") &&
                   check_checkpoint(rt, HV_CONTRACT_POST_MAPS);
        case HV_AUTONOMOUS_STAGE_ENTERED:
            if (!check_checkpoint(rt, HV_CONTRACT_PRE_GUEST))
                return false;
            return hv_launch_preflight_enter(&rt->preflight, enter_guest, rt);
        case HV_AUTONOMOUS_STAGE_COUNT:
            return false;
    }
    return false;
}

/* See hv_autonomous_fallback_plan(): before hv_init() undo NVMe and the
 * trackpad firmware copy and fall back to the proxy; after it, reboot. */
static void runtime_failed(enum hv_autonomous_stage stage, struct hv_autonomous_status *status,
                           void *opaque)
{
    struct j613_runtime *rt = opaque;
    struct hv_autonomous_fallback plan = hv_autonomous_fallback_plan(&rt->setup);

    UNUSED(status);
    /* The log goes to the ESP first, while NVMe is still up and the guest has
     * not started (VALIDATE saved it itself before its own NVMe shutdown). */
    if (stage != HV_AUTONOMOUS_STAGE_VALIDATE)
        save_log(rt, plan.reboot ? "after a stage failed, before the reboot"
                                 : "after a stage failed, before the proxy fallback");
    if (plan.shutdown_nvme)
        nvme_shutdown();
    rt->setup.nvme_up = false;
    if (plan.reboot) {
        J613_LOG("stage %u failed after hv_init(): the hypervisor state cannot be undone, "
                 "rebooting (a host attached during the USB window gets the proxy)\n",
                 stage);
        flush_and_reboot();
    }
    free(rt->mt_fw);
    rt->mt_fw = NULL;
    rt->mt_fw_size = 0;
    /* The proxy session must start from run_uefi.py's defaults: it only sends `j613 cpu`
       when that is on, so a mode left from here would run its governor (and keep an SMC
       session) unasked. The clocks cpufreq_init() already set stay until reboot. */
    if (rt->cpu_mode_set) {
        hv_cpufreq_set_mode(HV_CPUFREQ_OFF);
        rt->cpu_mode_set = false;
    }
    J613_LOG("stage %u failed before hv_init(): falling back to the proxy\n", stage);
}

enum hv_autonomous_result hv_autonomous_prepare_j613(const struct hv_autonomous_payload *payload,
                                                     struct hv_autonomous_status *status)
{
    static const struct hv_autonomous_ops ops = {
        .callbacks = {
            runtime_stage, runtime_stage, runtime_stage, runtime_stage, runtime_stage,
            runtime_stage, runtime_stage, runtime_stage, runtime_stage, runtime_stage,
            runtime_stage,
        },
        .failed = runtime_failed,
    };
    static struct j613_runtime runtime;
    enum hv_autonomous_result result;

    memset(&runtime, 0, sizeof(runtime));
    hv_j613_log_start(layout->phys_base);
    result = hv_autonomous_prepare_with_ops(payload, status, &ops, &runtime);
    hv_j613_wifi_discard(); /* a failed launch keeps no Wi-Fi key in the heap */
    if (result != HV_AUTONOMOUS_RESULT_OK)
        hv_j613_log_stop(); /* runtime_failed() saved it before NVMe went down */
    return result;
}
