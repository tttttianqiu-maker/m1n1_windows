#!/bin/sh
set -eu

repo=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$repo" # every source path below is relative to the m1n1 root
build_dir=$(mktemp -d "${TMPDIR:-/tmp}/m1n1-host-tests.XXXXXX")
trap 'rm -rf "$build_dir"' EXIT HUP INT TERM
cc=${CC:-cc}

all_tests="
adt_rust_test
hv_guest_memory_map_test
chainload_layout_test
hv_assisted_layout_test
display_guest_test
firmware_version_test
cpufreq_state_test
cpufreq_gov_test
hv_autonomous_manifest_test
hv_bootstrap_manifest_test
hv_bootstrap_test
hv_autonomous_memory_test
hv_autonomous_profile_test
hv_autonomous_stage_test
hv_autonomous_boot_test
hv_autonomous_transport_test
hv_exception_lower_test
hv_diag_test
hv_fb_stream_test
hv_fb_stream_usb_limit_test
hv_fb_mirror_test
display_facts_test
gpu_facts_test
hv_guest_cpu_state_test
hv_irq_routes_test
hv_pci_state_test
hv_stage2_state_test
hv_stage_role_test
hv_launch_contract_test
hv_launch_j313_test
hv_launch_transport_test
hv_launch_snapshot_test
hv_launch_preflight_test
hv_launch_golden_j313_test
hv_launch_golden_j613_test
hv_adt_edit_test
hv_j613_config_test
hv_j613_rtc_test
wlan_files_test
hv_j613_logring_test
rust_esp_log_test
hv_nvme_queue_test
hv_nvme_fast_path_test
hv_fiq_fast_path_test
hv_tick_policy_test
hv_timer_delivery_test
hv_runtime_diag_debug_test
hv_runtime_diag_verbose_test
hv_runtime_diag_release_test
hv_watchdog_snapshot_test
hv_wfx_policy_test
hv_adt_window_test
hv_apple_input_contract_test
hv_psci_cpu_test
hv_sgi_pending_test
hv_sgi_diag_test
hv_vgic_diag_test
hv_vgic_redist_test
hv_xhci_handoff_test
iodev_console_backpressure_test
ringbuffer_test
uartproxy_event_test
usb_dwc3_bulk_state_test
usb_hotplug_test
usb_guest_reset_seq_test
lid_proto_test
sensor_proto_test
mcc_check_test
bt_pci_probe_test
pmp_t8122_test
rtkit_boot_policy_test
poweroff_proto_test
"

# rust/src/adt.rs built for the host (the firmware build is no_std aarch64);
# rustc lists the native libraries its std needs.
rust_adt_libs=""
build_rust_adt() {
    [ -f "$build_dir/libadt_host.a" ] && return 0
    rustc_out=$(${RUSTC:-rustc} --edition 2021 --crate-type staticlib -C panic=abort \
        -C opt-level=1 --crate-name adt_host --print native-static-libs \
        -o "$build_dir/libadt_host.a" tests/adt_rust_host.rs 2>&1) || {
        printf '%s\n' "$rustc_out" >&2
        exit 1
    }
    rust_adt_libs=$(printf '%s\n' "$rustc_out" | sed -n 's/^note: native-static-libs: //p')
}

if [ "$#" -eq 0 ]; then
    # shellcheck disable=SC2086
    set -- $all_tests
fi

for name in "$@"; do
    definitions=""
    sources="tests/$name.c"
    link=""
    case "$name" in
        adt_rust_test)
            build_rust_adt
            sources="$sources $build_dir/libadt_host.a"
            link=$rust_adt_libs
            ;;
        hv_guest_memory_map_test)
            build_rust_adt
            definitions="-DHV_GUEST_MEMORY_MAP_HOST_TEST"
            sources="$sources src/hv_guest_memory_map.c $build_dir/libadt_host.a"
            link=$rust_adt_libs
            ;;
        chainload_layout_test)
            sources="$sources src/chainload_layout.c"
            ;;
        hv_assisted_layout_test)
            sources="$sources src/hv_assisted_layout.c"
            ;;
        display_guest_test)
            definitions="-DDISPLAY_GUEST_HOST_TEST"
            sources="$sources src/display_guest.c"
            ;;
        firmware_version_test)
            definitions="-DFIRMWARE_VERSION_HOST_TEST"
            sources="$sources src/firmware_version.c"
            ;;
        cpufreq_state_test)
            sources="$sources src/cpufreq_state.c"
            ;;
        cpufreq_gov_test)
            definitions="-DCPUFREQ_GOV_HOST_TEST"
            sources="$sources src/cpufreq_gov.c"
            ;;
        hv_autonomous_manifest_test)
            sources="$sources src/hv_autonomous_manifest.c src/hv_autonomous_profile.c"
            ;;
        hv_bootstrap_manifest_test)
            sources="$sources src/hv_bootstrap_manifest.c src/hv_autonomous_profile.c"
            ;;
        hv_bootstrap_test)
            definitions="-DHV_BOOTSTRAP_HOST_TEST"
            sources="$sources src/hv_bootstrap.c"
            ;;
        hv_autonomous_memory_test)
            sources="$sources src/hv_autonomous_memory.c"
            ;;
        hv_autonomous_profile_test)
            sources="$sources src/hv_autonomous_profile.c"
            ;;
        hv_autonomous_stage_test)
            sources="$sources src/hv_autonomous.c"
            ;;
        hv_autonomous_boot_test)
            sources="$sources src/hv_autonomous_boot.c"
            ;;
        hv_autonomous_transport_test)
            ;;
        hv_exception_lower_test)
            definitions="-DHV_EXCEPTION_LOWER_HOST_TEST"
            ;;
        hv_diag_test)
            definitions="-DHV_DIAG_HOST_TEST"
            sources="$sources src/hv_diag.c"
            ;;
        hv_fb_stream_test)
            definitions="-DHV_FB_STREAM_HOST_TEST -DHV_FB_STREAM_PAYLOAD_SIZE=4"
            sources="$sources src/hv_fb_stream.c"
            ;;
        hv_fb_mirror_test)
            definitions="-DHV_FB_MIRROR_HOST_TEST"
            sources="$sources src/hv_fb_mirror.c"
            ;;
        display_facts_test)
            definitions="-DDISPLAY_FACTS_HOST_TEST"
            sources="$sources src/display_facts.c"
            ;;
        gpu_facts_test)
            definitions="-DGPU_FACTS_HOST_TEST"
            sources="$sources src/gpu_facts.c"
            ;;
        hv_fb_stream_usb_limit_test)
            definitions="-DHV_FB_STREAM_HOST_TEST -DUARTPROXY_EVENT_HOST_TEST"
            sources="$sources src/hv_fb_stream.c src/uartproxy_event.c"
            ;;
        hv_guest_cpu_state_test)
            sources="$sources src/hv_guest_cpu_state.c"
            ;;
        hv_irq_routes_test)
            definitions="-DHV_IRQ_ROUTES_HOST_TEST"
            sources="$sources src/hv_irq_routes.c"
            ;;
        hv_pci_state_test)
            sources="$sources src/hv_pci_state.c"
            ;;
        hv_stage2_state_test)
            sources="$sources src/hv_stage2_state.c"
            ;;
        hv_stage_role_test)
            sources="$sources src/hv_stage_role.c"
            ;;
        hv_launch_contract_test)
            sources="$sources src/hv_launch_contract.c"
            ;;
        hv_launch_j313_test)
            definitions="-DHV_LAUNCH_J313_HOST_TEST -DHV_IRQ_ROUTES_HOST_TEST"
            sources="$sources src/hv_launch_j313.c src/hv_launch_snapshot.c src/hv_launch_contract.c src/hv_irq_routes.c"
            ;;
        hv_launch_transport_test)
            sources="$sources src/hv_launch_transport.c src/hv_launch_contract.c"
            ;;
        hv_launch_snapshot_test)
            sources="$sources src/hv_launch_snapshot.c src/hv_launch_contract.c"
            ;;
        hv_launch_preflight_test)
            sources="$sources src/hv_launch_preflight.c src/hv_launch_contract.c"
            ;;
        hv_launch_golden_j313_test)
            sources="$sources src/hv_launch_golden_j313.c src/hv_launch_contract.c"
            ;;
        hv_launch_golden_j613_test)
            definitions="-DHV_LAUNCH_J313_HOST_TEST -DHV_IRQ_ROUTES_HOST_TEST"
            sources="$sources src/hv_launch_golden_j613.c src/hv_launch_golden_j313.c src/hv_j613_plan.c src/hv_adt_edit.c src/hv_launch_j313.c src/hv_launch_snapshot.c src/hv_launch_preflight.c src/hv_launch_contract.c src/hv_irq_routes.c"
            ;;
        hv_adt_edit_test)
            definitions="-DHV_LAUNCH_J313_HOST_TEST -DHV_IRQ_ROUTES_HOST_TEST"
            sources="$sources src/hv_adt_edit.c src/hv_j613_plan.c src/hv_launch_golden_j613.c src/hv_launch_contract.c"
            ;;
        hv_j613_config_test)
            sources="$sources src/hv_j613_config.c src/hv_j613_rtc.c src/hv_adt_edit.c src/hv_cpio.c"
            ;;
        hv_j613_rtc_test)
            sources="$sources src/hv_j613_rtc.c src/hv_adt_edit.c"
            ;;
        wlan_files_test)
            sources="$sources src/wlan_files.c src/hv_cpio.c src/sha256.c"
            ;;
        hv_j613_logring_test)
            sources="$sources src/hv_j613_logring.c"
            ;;
        rust_esp_log_test)
            # rust/src/esp_log.rs on FAT images in memory (cargo, offline:
            # the same crates the m1n1 build already fetched).
            if ! command -v cargo >/dev/null 2>&1; then
                echo "  SKIP    $name (no cargo)"
                continue
            fi
            echo "  CARGO   $name"
            CARGO_TARGET_DIR="$build_dir/rust_esp_log" cargo test --quiet --offline \
                --manifest-path "$repo/tests/rust_esp_log/Cargo.toml"
            continue
            ;;
        hv_nvme_queue_test)
            definitions="-DVNVME_HOST_TEST"
            sources="$sources src/hv_nvme_queue.c src/hv_guest_ram.c"
            ;;
        hv_nvme_fast_path_test)
            definitions="-DHV_NVME_FAST_PATH_HOST_TEST"
            sources="$sources src/hv_nvme_fast_path.c"
            ;;
        hv_fiq_fast_path_test)
            definitions="-DHV_FIQ_FAST_PATH_HOST_TEST"
            sources="$sources src/hv_fiq_fast_path.c"
            ;;
        hv_tick_policy_test)
            sources="$sources src/hv_tick_policy.c"
            ;;
        hv_timer_delivery_test)
            definitions="-DHV_TIMER_DELIVERY_HOST_TEST"
            sources="$sources src/hv_timer_delivery.c"
            ;;
        hv_runtime_diag_debug_test)
            definitions="-DHV_RUNTIME_DIAG_HOST_TEST"
            ;;
        hv_runtime_diag_verbose_test)
            definitions="-DHV_RUNTIME_DIAG_HOST_TEST -DHV_RUNTIME_DIAG_VERBOSE"
            ;;
        hv_runtime_diag_release_test)
            definitions="-DHV_RUNTIME_DIAG_HOST_TEST -DRELEASE"
            ;;
        hv_watchdog_snapshot_test)
            definitions="-DHV_WATCHDOG_SNAPSHOT_HOST_TEST"
            sources="$sources src/hv_watchdog_snapshot.c"
            ;;
        hv_wfx_policy_test)
            definitions="-DHV_WFX_POLICY_HOST_TEST"
            ;;
        hv_adt_window_test)
            definitions="-DHV_ADT_WINDOW_HOST_TEST"
            ;;
        hv_apple_input_contract_test)
            definitions="-DHV_APPLE_INPUT_HOST_TEST"
            sources="$sources src/hv_apple_input.c"
            ;;
        hv_psci_cpu_test)
            definitions="-DHV_PSCI_CPU_HOST_TEST"
            sources="$sources src/hv_psci_cpu.c"
            ;;
        hv_sgi_pending_test)
            definitions="-DHV_SGI_PENDING_HOST_TEST"
            sources="$sources src/hv_sgi_pending.c"
            ;;
        hv_sgi_diag_test)
            definitions="-DHV_SGI_DIAG_HOST_TEST"
            sources="$sources src/hv_sgi_diag.c"
            ;;
        hv_vgic_diag_test)
            definitions="-DHV_VGIC_DIAG_HOST_TEST"
            sources="$sources src/hv_vgic_diag.c"
            ;;
        hv_vgic_redist_test)
            definitions="-DHV_VGIC_REDIST_HOST_TEST"
            sources="$sources src/hv_vgic_redist.c"
            ;;
        hv_xhci_handoff_test)
            definitions="-DHV_XHCI_HANDOFF_HOST_TEST"
            sources="$sources src/hv_xhci_handoff.c"
            ;;
        iodev_console_backpressure_test)
            ;;
        ringbuffer_test)
            definitions="-DRINGBUFFER_HOST_TEST"
            sources="$sources src/ringbuffer.c"
            ;;
        uartproxy_event_test)
            definitions="-DUARTPROXY_EVENT_HOST_TEST"
            sources="$sources src/uartproxy_event.c"
            ;;
        usb_hotplug_test)
            definitions="-DUSB_HOTPLUG_HOST_TEST"
            sources="$sources src/usb_hotplug.c"
            ;;
        usb_guest_reset_seq_test)
            definitions="-DUSB_GUEST_RESET_SEQ_HOST_TEST"
            sources="$sources src/usb_guest_reset_seq.c"
            ;;
        lid_proto_test)
            definitions="-DLID_PROTO_HOST_TEST"
            sources="$sources src/lid_proto.c"
            ;;
        sensor_proto_test)
            definitions="-DSENSOR_PROTO_HOST_TEST"
            sources="$sources src/sensor_proto.c"
            ;;
        mcc_check_test)
            definitions="-DMCC_CHECK_HOST_TEST"
            sources="$sources src/mcc_check.c"
            ;;
        bt_pci_probe_test)
            definitions="-DBT_PCI_PROBE_HOST_TEST"
            sources="$sources src/bt_pci_probe.c"
            ;;
        pmp_t8122_test)
            definitions="-DPMP_T8122_HOST_TEST"
            sources="$sources src/pmp_t8122.c"
            ;;
        rtkit_boot_policy_test)
            definitions="-DRTKIT_BOOT_POLICY_HOST_TEST"
            ;;
        poweroff_proto_test)
            definitions="-DPOWEROFF_PROTO_HOST_TEST"
            sources="$sources src/poweroff_proto.c"
            ;;
        usb_dwc3_bulk_state_test)
            definitions="-DUSB_DWC3_BULK_STATE_HOST_TEST"
            sources="$sources src/usb_dwc3_bulk_state.c"
            ;;
        *)
            echo "unknown host test: $name" >&2
            exit 2
            ;;
    esac

    echo "  HOSTCC  $name"
    # The lists above are fixed repository paths, not user-provided shell input.
    # shellcheck disable=SC2086
    "$cc" -std=c11 -Wall -Wextra -Werror $definitions $sources -o "$build_dir/$name" $link
    "$build_dir/$name"
done
