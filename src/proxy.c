/* SPDX-License-Identifier: MIT */

#include "proxy.h"
#include "chickens.h"
#include "cpufreq.h"
#include "dapf.h"
#include "dart.h"
#include "display.h"
#include "exception.h"
#include "fb.h"
#include "gxf.h"
#include "heapblock.h"
#include "hv_display.h"
#include "hv_gpu.h"
#include "hv.h"
#include "hv_battery.h"
#include "hv_lid.h"
#include "hv_sensors.h"
#include "hv_pmp.h"
#include "hv_cpufreq.h"
#include "hv_poweroff.h"
#include "hv_usb_hotplug.h"
#include "hv_usbio.h"
#include "hv_kbdlight.h"
#include "wlan.h"
#include "hv_dchid.h"
#include "hv_diag.h"
#include "hv_launch_j313.h"
#include "iodev.h"
#include "kboot.h"
#include "malloc.h"
#include "mcc.h"
#include "memory.h"
#include "nvme.h"
#include "pcie.h"
#include "pmgr.h"
#include "smp.h"
#include "string.h"
#include "tunables.h"
#include "types.h"
#include "uart.h"
#include "uartproxy.h"
#include "usb.h"
#include "utils.h"
#include "xnuboot.h"
#include "hv_psci.h"

#include "minilzlib/minlzma.h"
#include "tinf/tinf.h"

int proxy_process(ProxyRequest *request, ProxyReply *reply)
{
    enum exc_guard_t guard_save = exc_guard;

    reply->opcode = request->opcode;
    reply->status = S_OK;
    reply->retval = 0;
    switch (request->opcode) {
        case P_NOP:
            break;
        case P_EXIT:
            if (request->args[0])
                return request->args[0];
            return 1;
        case P_CALL: {
            generic_func *f = (generic_func *)request->args[0];
            reply->retval = f(request->args[1], request->args[2], request->args[3],
                              request->args[4], request->args[5]);
            break;
        }
        case P_GET_BOOTARGS:
            reply->retval = boot_args_addr;
            break;
        case P_GET_BASE:
            reply->retval = (u64)_base;
            break;
        case P_SET_BAUD: {
            int cnt = request->args[1];
            printf("Changing baud rate to %lu...\n", request->args[0]);
            uart_setbaud(request->args[0]);
            while (cnt--) {
                uart_putbyte(request->args[2]);
                uart_putbyte(request->args[2] >> 8);
                uart_putbyte(request->args[2] >> 16);
                uart_putbyte(request->args[2] >> 24);
            }
            break;
        }
        case P_UDELAY:
            udelay(request->args[0]);
            break;
        case P_SET_EXC_GUARD:
            exc_count = 0;
            guard_save = request->args[0];
            break;
        case P_GET_EXC_COUNT:
            reply->retval = exc_count;
            exc_count = 0;
            break;
        case P_EL0_CALL:
            reply->retval = el0_call((void *)request->args[0], request->args[1], request->args[2],
                                     request->args[3], request->args[4]);
            break;
        case P_EL1_CALL:
            reply->retval = el1_call((void *)request->args[0], request->args[1], request->args[2],
                                     request->args[3], request->args[4]);
            break;
        case P_VECTOR:
            // forcefully restore tps6598x IRQs
            usb_hpm_restore_irqs(1);
            iodev_console_flush();
            next_stage.entry = (generic_func *)request->args[0];
            memcpy(next_stage.args, &request->args[1], 5 * sizeof(u64));
            next_stage.restore_logo = true;
            return 1;
        case P_GL1_CALL:
            reply->retval = gl1_call((void *)request->args[0], request->args[1], request->args[2],
                                     request->args[3], request->args[4]);
            break;
        case P_GL2_CALL:
            reply->retval = gl2_call((void *)request->args[0], request->args[1], request->args[2],
                                     request->args[3], request->args[4]);
            break;
        case P_GET_SIMD_STATE:
            get_simd_state((void *)request->args[0]);
            break;
        case P_PUT_SIMD_STATE:
            put_simd_state((void *)request->args[0]);
            break;
        case P_REBOOT:
            reboot();
            break;
        case P_SLEEP:
            cpu_sleep(request->args[0]);
            break;
        case P_EL3_CALL:
            reply->retval = el3_call((void *)request->args[0], request->args[1], request->args[2],
                                     request->args[3], request->args[4]);
            break;
        case P_GET_CHIPID:
            reply->retval = chip_id;
            break;

        case P_WRITE64:
            exc_guard = GUARD_SKIP;
            write64(request->args[0], request->args[1]);
            break;
        case P_WRITE32:
            exc_guard = GUARD_SKIP;
            write32(request->args[0], request->args[1]);
            break;
        case P_WRITE16:
            exc_guard = GUARD_SKIP;
            write16(request->args[0], request->args[1]);
            break;
        case P_WRITE8:
            exc_guard = GUARD_SKIP;
            write8(request->args[0], request->args[1]);
            break;

        case P_READ64:
            exc_guard = GUARD_MARK;
            reply->retval = read64(request->args[0]);
            break;
        case P_READ32:
            exc_guard = GUARD_MARK;
            reply->retval = read32(request->args[0]);
            break;
        case P_READ16:
            exc_guard = GUARD_MARK;
            reply->retval = read16(request->args[0]);
            break;
        case P_READ8:
            exc_guard = GUARD_MARK;
            reply->retval = read8(request->args[0]);
            break;

        case P_SET64:
            exc_guard = GUARD_MARK;
            reply->retval = set64(request->args[0], request->args[1]);
            break;
        case P_SET32:
            exc_guard = GUARD_MARK;
            reply->retval = set32(request->args[0], request->args[1]);
            break;
        case P_SET16:
            exc_guard = GUARD_MARK;
            reply->retval = set16(request->args[0], request->args[1]);
            break;
        case P_SET8:
            exc_guard = GUARD_MARK;
            reply->retval = set8(request->args[0], request->args[1]);
            break;

        case P_CLEAR64:
            exc_guard = GUARD_MARK;
            reply->retval = clear64(request->args[0], request->args[1]);
            break;
        case P_CLEAR32:
            exc_guard = GUARD_MARK;
            reply->retval = clear32(request->args[0], request->args[1]);
            break;
        case P_CLEAR16:
            exc_guard = GUARD_MARK;
            reply->retval = clear16(request->args[0], request->args[1]);
            break;
        case P_CLEAR8:
            exc_guard = GUARD_MARK;
            reply->retval = clear8(request->args[0], request->args[1]);
            break;

        case P_MASK64:
            exc_guard = GUARD_MARK;
            reply->retval = mask64(request->args[0], request->args[1], request->args[2]);
            break;
        case P_MASK32:
            exc_guard = GUARD_MARK;
            reply->retval = mask32(request->args[0], request->args[1], request->args[2]);
            break;
        case P_MASK16:
            exc_guard = GUARD_MARK;
            reply->retval = mask16(request->args[0], request->args[1], request->args[2]);
            break;
        case P_MASK8:
            exc_guard = GUARD_MARK;
            reply->retval = mask8(request->args[0], request->args[1], request->args[2]);
            break;

        case P_WRITEREAD64:
            exc_guard = GUARD_MARK;
            reply->retval = writeread64(request->args[0], request->args[1]);
            break;
        case P_WRITEREAD32:
            exc_guard = GUARD_MARK;
            reply->retval = writeread32(request->args[0], request->args[1]);
            break;
        case P_WRITEREAD16:
            exc_guard = GUARD_MARK;
            reply->retval = writeread16(request->args[0], request->args[1]);
            break;
        case P_WRITEREAD8:
            exc_guard = GUARD_MARK;
            reply->retval = writeread8(request->args[0], request->args[1]);
            break;

        case P_MEMCPY64:
            exc_guard = GUARD_RETURN;
            memcpy64((void *)request->args[0], (void *)request->args[1], request->args[2]);
            break;
        case P_MEMCPY32:
            exc_guard = GUARD_RETURN;
            memcpy32((void *)request->args[0], (void *)request->args[1], request->args[2]);
            break;
        case P_MEMCPY16:
            exc_guard = GUARD_RETURN;
            memcpy16((void *)request->args[0], (void *)request->args[1], request->args[2]);
            break;
        case P_MEMCPY8:
            exc_guard = GUARD_RETURN;
            memcpy8((void *)request->args[0], (void *)request->args[1], request->args[2]);
            break;

        case P_MEMSET64:
            exc_guard = GUARD_RETURN;
            memset64((void *)request->args[0], request->args[1], request->args[2]);
            break;
        case P_MEMSET32:
            exc_guard = GUARD_RETURN;
            memset32((void *)request->args[0], request->args[1], request->args[2]);
            break;
        case P_MEMSET16:
            exc_guard = GUARD_RETURN;
            memset16((void *)request->args[0], request->args[1], request->args[2]);
            break;
        case P_MEMSET8:
            exc_guard = GUARD_RETURN;
            memset8((void *)request->args[0], request->args[1], request->args[2]);
            break;

        case P_IC_IALLUIS:
            ic_ialluis();
            break;
        case P_IC_IALLU:
            ic_iallu();
            break;
        case P_IC_IVAU:
            ic_ivau_range((void *)request->args[0], request->args[1]);
            break;
        case P_DC_IVAC:
            dc_ivac_range((void *)request->args[0], request->args[1]);
            break;
        case P_DC_ISW:
            dc_isw((void *)request->args[0]);
            break;
        case P_DC_CSW:
            dc_csw((void *)request->args[0]);
            break;
        case P_DC_CISW:
            dc_cisw((void *)request->args[0]);
            break;
        case P_DC_ZVA:
            dc_zva_range((void *)request->args[0], request->args[1]);
            break;
        case P_DC_CVAC:
            dc_cvac_range((void *)request->args[0], request->args[1]);
            break;
        case P_DC_CVAU:
            dc_cvau_range((void *)request->args[0], request->args[1]);
            break;
        case P_DC_CIVAC:
            dc_civac_range((void *)request->args[0], request->args[1]);
            break;
        case P_MMU_SHUTDOWN:
            mmu_shutdown();
            break;
        case P_MMU_INIT:
            mmu_init();
            break;
        case P_MMU_DISABLE:
            reply->retval = mmu_disable();
            break;
        case P_MMU_RESTORE:
            mmu_restore(request->args[0]);
            break;
        case P_MMU_INIT_SECONDARY:
            mmu_init_secondary(request->args[0]);
            break;

        case P_XZDEC: {
            uint32_t destlen, srclen;
            destlen = request->args[3];
            srclen = request->args[1];
            if (XzDecode((void *)request->args[0], &srclen, (void *)request->args[2], &destlen))
                reply->retval = destlen;
            else
                reply->retval = ~0L;
            break;
        }
        case P_GZDEC: {
            unsigned int destlen, srclen;
            destlen = request->args[3];
            srclen = request->args[1];
            size_t ret = tinf_gzip_uncompress((void *)request->args[2], &destlen,
                                              (void *)request->args[0], &srclen);
            if (ret != TINF_OK)
                reply->retval = ret;
            else
                reply->retval = destlen;
            break;
        }

        case P_SMP_START_SECONDARIES:
            smp_start_secondaries();
            break;
        case P_SMP_STOP_SECONDARIES:
            smp_stop_secondaries(request->args[0]);
            break;
        case P_SMP_CALL:
            smp_call4(request->args[0], (void *)request->args[1], request->args[2],
                      request->args[3], request->args[4], request->args[5]);
            break;
        case P_SMP_CALL_SYNC:
            smp_call4(request->args[0], (void *)request->args[1], request->args[2],
                      request->args[3], request->args[4], request->args[5]);
            reply->retval = smp_wait(request->args[0]);
            break;
        case P_SMP_WAIT:
            reply->retval = smp_wait(request->args[0]);
            break;
        case P_SMP_SET_WFE_MODE:
            smp_set_wfe_mode(request->args[0]);
            break;
        case P_SMP_IS_ALIVE:
            reply->retval = smp_is_alive(request->args[0]);
            break;
        case P_SMP_CALL_EL1:
            smp_call4(request->args[0], el1_call, request->args[1], request->args[2],
                      request->args[3], request->args[4]);
            break;
        case P_SMP_CALL_EL1_SYNC:
            smp_call4(request->args[0], el1_call, request->args[1], request->args[2],
                      request->args[3], request->args[4]);
            reply->retval = smp_wait(request->args[0]);
            break;
        case P_SMP_CALL_EL0:
            smp_call4(request->args[0], el0_call, request->args[1], request->args[2],
                      request->args[3], request->args[4]);
            break;
        case P_SMP_CALL_EL0_SYNC:
            smp_call4(request->args[0], el0_call, request->args[1], request->args[2],
                      request->args[3], request->args[4]);
            reply->retval = smp_wait(request->args[0]);
            break;

        case P_HEAPBLOCK_ALLOC:
            reply->retval = (u64)heapblock_alloc(request->args[0]);
            break;
        case P_MALLOC:
            reply->retval = (u64)malloc(request->args[0]);
            break;
        case P_MEMALIGN:
            reply->retval = (u64)memalign(request->args[0], request->args[1]);
            break;
        case P_FREE:
            free((void *)request->args[0]);
            break;

        case P_KBOOT_BOOT:
            if (kboot_boot((void *)request->args[0]) == 0)
                return 1;
            break;
        case P_KBOOT_SET_CHOSEN:
            reply->retval = kboot_set_chosen((void *)request->args[0], (void *)request->args[1]);
            break;
        case P_KBOOT_SET_INITRD:
            kboot_set_initrd((void *)request->args[0], request->args[1]);
            break;
        case P_KBOOT_PREPARE_DT:
            reply->retval = kboot_prepare_dt((void *)request->args[0]);
            break;

        case P_PMGR_POWER_ENABLE:
            reply->retval = pmgr_power_enable(request->args[0]);
            break;
        case P_PMGR_POWER_DISABLE:
            reply->retval = pmgr_power_enable(request->args[0]);
            break;
        case P_PMGR_ADT_POWER_ENABLE:
            reply->retval = pmgr_adt_power_enable((const char *)request->args[0]);
            break;
        case P_PMGR_ADT_POWER_DISABLE:
            reply->retval = pmgr_adt_power_disable((const char *)request->args[0]);
            break;
        case P_PMGR_RESET:
            reply->retval = pmgr_reset(request->args[0], (const char *)request->args[1]);
            break;

        case P_IODEV_SET_USAGE:
            iodev_set_usage(request->args[0], request->args[1]);
            break;
        case P_IODEV_CAN_READ:
            reply->retval = iodev_can_read(request->args[0]);
            break;
        case P_IODEV_CAN_WRITE:
            reply->retval = iodev_can_write(request->args[0]);
            break;
        case P_IODEV_READ:
            reply->retval =
                iodev_read(request->args[0], (void *)request->args[1], request->args[2]);
            break;
        case P_IODEV_WRITE:
            reply->retval =
                iodev_write(request->args[0], (void *)request->args[1], request->args[2]);
            break;
        case P_IODEV_WHOAMI:
            reply->retval = uartproxy_iodev;
            break;

        case P_USB_IODEV_VUART_SETUP:
            usb_iodev_vuart_setup(request->args[0]);
            break;

        case P_TUNABLES_APPLY_GLOBAL:
            reply->retval = tunables_apply_global((const char *)request->args[0],
                                                  (const char *)request->args[1]);
            break;
        case P_TUNABLES_APPLY_LOCAL:
            reply->retval = tunables_apply_local((const char *)request->args[0],
                                                 (const char *)request->args[1], request->args[2]);
            break;
        case P_TUNABLES_APPLY_LOCAL_ADDR:
            reply->retval = tunables_apply_local_addr(
                (const char *)request->args[0], (const char *)request->args[1], request->args[2]);
            break;

        case P_DART_INIT:
            reply->retval = (u64)dart_init(request->args[0], request->args[1], request->args[2],
                                           request->args[3]);
            break;
        case P_DART_SHUTDOWN:
            dart_shutdown((dart_dev_t *)request->args[0]);
            break;
        case P_DART_MAP:
            reply->retval = dart_map((dart_dev_t *)request->args[0], request->args[1],
                                     (void *)request->args[2], request->args[3]);
            break;
        case P_DART_UNMAP:
            dart_unmap((dart_dev_t *)request->args[0], request->args[1], request->args[2]);
            break;

        case P_HV_INIT:
            reply->retval = hv_init();
            break;
        case P_HV_MTP_FIRMWARE:
            reply->retval = hv_dchid_set_mt_firmware((void *)request->args[0], request->args[1]);
            break;
        case P_HV_MAP:
            hv_map(request->args[0], request->args[1], request->args[2], request->args[3]);
            break;
        case P_HV_START:
            hv_start((void *)request->args[0], &request->args[1]);
            break;
        case P_HV_TRANSLATE:
            reply->retval = hv_translate(request->args[0], request->args[1], request->args[2],
                                         (void *)request->args[3]);
            break;
        case P_HV_PT_WALK:
            reply->retval = hv_pt_walk(request->args[0]);
            break;
        case P_HV_MAP_VUART:
            // hv_map_vuart now also serves the emulated PL011 (kd) in the UART block's
            // second page; no separate mapping needed.
            hv_map_vuart(request->args[0], request->args[1], request->args[2]);
            break;
        case P_HV_MAP_PCI:
            // Emulated PCIe ECAM + NVMe (hv_pci.c / hv_nvme.c). args: ecam, bar_window, intx_irq.
            reply->retval = hv_pci_init(request->args[0], request->args[1], request->args[2]);
            break;
        case P_HV_FB_STREAM_CONFIG:
            reply->retval = hv_configure_fb_stream(
                request->args[0], request->args[1], request->args[2], request->args[3],
                request->args[4]);
            break;
        case P_HV_USB_RESET_MODE:
            /* bit 0 (any nonzero): ordered reset; bit 1: + ADT DRD tunables after it */
            hv_usb_ordered_reset = request->args[0] != 0;
            hv_usb_drd_tunables = (request->args[0] & 2) != 0;
            printf("HV: guest USB ordered reset %s%s\n", hv_usb_ordered_reset ? "ON" : "off",
                   hv_usb_drd_tunables ? " + DRD tunables" : "");
            reply->retval = 1;
            break;
        case P_HV_M3_TUNE:
            /* `j613 m3 <name>`: one M3_TUNE_* bit (mcc_check.h); applied to this CPU now and
             * to secondaries in init_cpu() when hv_init starts them. */
            reply->retval = m3_tune_set(request->args[0]);
            break;
        case P_HV_USBIO:
            /* `j613 usbio`: args[0] 0 = mode bits (args[1], HV_USBIO_*), 1 = Bluetooth
               function probe now (read-only, after the Wi-Fi probe) */
            if (request->args[0] == HV_USBIO_OP_MODE)
                reply->retval = hv_usbio_set_mode(request->args[1]);
            else if (request->args[0] == HV_USBIO_OP_BT_PROBE)
                reply->retval = hv_usbio_bt_probe() == 0;
            else
                reply->retval = 0;
            break;
        case P_HV_USB_HOTPLUG_MODE:
            /* `j613 usb hotplug`: 0 off, 1 on (implies the ordered reset), 2 watch only */
            reply->retval = hv_usb_hotplug_set_mode(request->args[0]);
            break;
        case P_HV_BATTERY_MODE:
            hv_battery_set_mode(request->args[0] != 0);
            reply->retval = 1;
            break;
        case P_HV_DISPLAY:
            /* `j613 display`: 1 report (ADT), 2 probe (guarded reads), 3 mirror placement */
            reply->retval = hv_display_call(request->args[0], request->args[1], request->args[2]);
            break;
        case P_HV_LID_MODE:
            /* `j613 lid`: 0 off, 1 SMC events (session kept booted), 2 SMC polled */
            reply->retval = hv_lid_set_mode(request->args[0]);
            break;
        case P_HV_GPU:
            /* `j613 gpu probe`: 1 read-only GPU identity report (args[1..2] = guest RAM) */
            reply->retval = hv_gpu_call(request->args[0], request->args[1], request->args[2]);
            break;
        case P_HV_SENSORS:
            /* `j613 sensors`: 0 off, 1 SMC sensors read-only -> AVHD +0x200 */
            reply->retval = hv_sensors_set_mode(request->args[0]);
            break;
        case P_HV_PMP_MODE:
            /* `j613 pmp`: 0 off, 1 probe, 2 start, 3 start + CPU memory floor (hv_pmp.c) */
            reply->retval = hv_pmp_set_mode(request->args[0]);
            break;
        case P_HV_CPUFREQ_MODE:
            /* `j613 cpu`: 0 off, 1 fixed E5/P6, 2 auto (load + SMC die temperatures) */
            reply->retval = hv_cpufreq_set_mode(request->args[0]);
        case P_HV_POWEROFF_MODE:
            /* `j613 poweroff`: guest SYSTEM_OFF 0 = reboot (old), 1 = SMC power-off */
            reply->retval = hv_poweroff_set_mode(request->args[0]);
            break;
        case P_HV_KBD_BACKLIGHT:
            reply->retval = hv_kbdlight_setup(request->args[0]) == 0;
            break;
        case P_HV_WIFI:
            /* J613 built-in Wi-Fi (wlan.c): 0 = probe (args[1]: optional struct wlan_info *
               the host reads back), 1 = firmware boot + rings + dongle init (args[1]:
               struct brcm_fw_set *), 2 = join one network (args[1]: struct wlan_net *),
               3 = save the networks (args[1]: struct wlan_nets *; 0 from older m1n1),
               4 = scan + join the strongest saved one (blocking, ~2 min at most) */
            if (request->args[0] == 0)
                reply->retval = wlan_probe((struct wlan_info *)request->args[1]) == 0;
            else if (request->args[0] == 1)
                reply->retval = wlan_boot((const struct brcm_fw_set *)request->args[1]) == 0;
            else if (request->args[0] == 2)
                reply->retval = wlan_join((const struct wlan_net *)request->args[1]) == 0;
            else if (request->args[0] == 3)
                reply->retval = wlan_set_networks((const struct wlan_nets *)request->args[1]) == 0;
            else if (request->args[0] == 4)
                reply->retval = wlan_connect() == 0;
            else
                reply->retval = 0;
            break;
        case P_HV_FB_MIRROR_CONFIG:
            reply->retval = hv_configure_fb_mirror(request->args[0], request->args[1],
                                                   request->args[2], request->args[3],
                                                   request->args[4], request->args[5]);
            break;
        case P_HV_DIAG_STATUS:
            reply->retval = hv_diag_copy_status((void *)request->args[0], request->args[1]);
            break;
        case P_HV_DIAG_SAMPLE:
            reply->retval = hv_diag_copy_sample(request->args[0], (void *)request->args[1],
                                                request->args[2]);
            break;
        case P_HV_LAUNCH_PUBLISH:
            reply->retval = request->args[1] == sizeof(struct hv_launch_j313_descriptor) &&
                            hv_launch_j313_publish_descriptor((void *)request->args[0]);
            break;
        case P_HV_LAUNCH_CAPTURE:
            reply->retval = request->args[3] == sizeof(struct hv_contract_snapshot) &&
                            hv_launch_j313_capture(request->args[0], request->args[1],
                                                   (void *)request->args[2]);
            break;
        case P_HV_MAP_VIRTIO:
            hv_map_virtio(request->args[0], (void *)request->args[1]);
            break;
        case P_VIRTIO_PUT_BUFFER:
            virtio_put_buffer(request->args[0], request->args[1], request->args[2],
                              request->args[3]);
            break;
        case P_HV_TRACE_IRQ:
            reply->retval = hv_trace_irq(request->args[0], request->args[1], request->args[2],
                                         request->args[3]);
            break;
        case P_HV_WDT_START:
            hv_wdt_start(request->args[0]);
            break;
        case P_HV_START_SECONDARY:
            hv_start_secondary(request->args[0], (void *)request->args[1], &request->args[2]);
            break;
        case P_HV_SWITCH_CPU:
            reply->retval = hv_switch_cpu(request->args[0]);
            break;
        case P_HV_SET_TIME_STEALING:
            hv_set_time_stealing(request->args[0], request->args[1]);
            break;
        case P_HV_PIN_CPU:
            hv_pin_cpu(request->args[0]);
            break;
        case P_HV_WRITE_HCR:
            hv_write_hcr(request->args[0]);
            break;
        case P_HV_EXIT_CPU:
            hv_exit_cpu(request->args[0]);
            break;
        case P_HV_ADD_TIME:
            hv_add_time(request->args[0]);
            break;
        case P_HV_PSCI_SUSPEND_CPU:
            reply->retval =  hv_psci_suspend_cpu(request->args[0], request->args[1], request->args[2]);
            break;
        case P_HV_PSCI_TURN_OFF_CPU:
            reply->retval = hv_psci_turn_off_cpu();
            break;
        case P_HV_PSCI_TURN_ON_CPU:
            reply->retval = hv_psci_turn_on_cpu(request->args[0], request->args[1], request->args[2]);
            break;
        case P_HV_PSCI_TURN_OFF_SYSTEM:
            hv_psci_turn_off_system();
            //
            // No return.
            //
            break;
        case P_HV_PSCI_RESET_SYSTEM:
            hv_psci_reset_system();
            //
            // No return.
            //
        case P_HV_PSCI_FEATURES:
            reply->retval = hv_psci_features(request->args[0]);
            break;
        case P_HV_PSCI_MEM_PROTECT:
            reply->retval = hv_psci_mem_protect(request->args[0]);
            break;
        case P_HV_PSCI_MEM_PROTECT_CHECK_RANGE:
            reply->retval = hv_psci_mem_protect_check_range(request->args[0], request->args[1]);
            break;

        case P_FB_INIT:
            fb_init(request->args[0]);
            break;
        case P_FB_SHUTDOWN:
            fb_shutdown(request->args[0]);
            break;
        case P_FB_BLIT:
            // HACK: Running out of args, stash pix fmt in high bits of stride...
            fb_blit(request->args[0], request->args[1], request->args[2], request->args[3],
                    (void *)request->args[4], (u32)request->args[5], request->args[5] >> 32);
            break;
        case P_FB_UNBLIT:
            fb_unblit(request->args[0], request->args[1], request->args[2], request->args[3],
                      (void *)request->args[4], request->args[5]);
            break;
        case P_FB_FILL:
            fb_fill(request->args[0], request->args[1], request->args[2], request->args[3],
                    int2rgb(request->args[4]));
            break;
        case P_FB_CLEAR:
            fb_clear(int2rgb(request->args[0]));
            break;
        case P_FB_DISPLAY_LOGO:
            fb_display_logo();
            break;
        case P_FB_RESTORE_LOGO:
            fb_restore_logo();
            break;
        case P_FB_IMPROVE_LOGO:
            fb_improve_logo();
            break;

        case P_PCIE_INIT:
            pcie_init();
            break;
        case P_PCIE_SHUTDOWN:
            pcie_shutdown();
            break;

        case P_NVME_INIT:
            reply->retval = nvme_init();
            break;
        case P_NVME_SHUTDOWN:
            nvme_shutdown();
            break;
        case P_NVME_READ:
            reply->retval = nvme_read(request->args[0], request->args[1], (void *)request->args[2]);
            break;
        case P_NVME_FLUSH:
            reply->retval = nvme_flush(request->args[0]);
            break;

        case P_MCC_GET_CARVEOUTS:
            reply->retval = (u64)mcc_carveouts;
            break;

        case P_DISPLAY_INIT:
            reply->retval = display_init();
            break;
        case P_DISPLAY_CONFIGURE:
            reply->retval = display_configure((char *)request->args[0]);
            break;
        case P_DISPLAY_SHUTDOWN:
            display_shutdown(request->args[0]);
            break;
        case P_DISPLAY_START_DCP:
            display_start_dcp();
            break;
        case P_DISPLAY_IS_EXTERNAL:
            reply->retval = display_is_external;
            break;
        case P_DISPLAY_PREPARE_GUEST_SURFACE:
            reply->retval = display_prepare_guest_surface(
                request->args[0], request->args[1], request->args[2], request->args[3],
                request->args[4], request->args[5]);
            break;

        case P_DAPF_INIT_ALL:
            reply->retval = dapf_init_all();
            break;
        case P_DAPF_INIT:
            reply->retval = dapf_init((const char *)request->args[0], 1);
            break;

        case P_CPUFREQ_INIT:
            reply->retval = cpufreq_init();
            break;

        default:
            reply->status = S_BADCMD;
            break;
    }
    sysop("dsb sy");
    sysop("isb");
    exc_guard = guard_save;
    return 0;
}
