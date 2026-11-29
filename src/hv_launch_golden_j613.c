/* SPDX-License-Identifier: MIT */

#include "hv_launch_golden_j613.h"
#include "hv_apple_input.generated.h"
#include "hv_launch_j313.h"

/* T8122: E-cluster 0 (cpu0..3) and P-cluster 1 (cpu4..7). */
static const uint64_t j613_mpidrs[HV_CONTRACT_MAX_CPUS] = {
    0x0, 0x1, 0x2, 0x3, 0x10100, 0x10101, 0x10102, 0x10103,
};

/* Same rule set as HV_J313_STANDALONE_*, except BOOT_RAM_SIZE: J613 RAM size
 * comes from iBoot's mem_size for the 16 GiB machine, not from a capture. */
#define J613_RAM_SIZE_RULE                                                                         \
    {.field = HV_CONTRACT_FIELD_BOOT_RAM_SIZE,                                                     \
     .kind = HV_CONTRACT_RANGE,                                                                    \
     .minimum = HV_J613_GUEST_RAM_SIZE_MIN,                                                        \
     .maximum = HV_J613_GUEST_RAM_SIZE_MAX}

static const struct hv_contract_rule j613_standalone_rules[] = {
    {.field = HV_CONTRACT_FIELD_IDENTITY_TARGET, .kind = HV_CONTRACT_EXACT},
    {.field = HV_CONTRACT_FIELD_BOOT_RAM_BASE, .kind = HV_CONTRACT_EXACT},
    J613_RAM_SIZE_RULE,
    {.field = HV_CONTRACT_FIELD_BOOT_GUEST_ENTRY, .kind = HV_CONTRACT_EXACT},
    {.field = HV_CONTRACT_FIELD_BOOT_ARG, .index = 0, .kind = HV_CONTRACT_EXACT},
    {.field = HV_CONTRACT_FIELD_CPU_MPIDR, .index = HV_CONTRACT_ALL_ITEMS, .kind = HV_CONTRACT_SET},
    {.field = HV_CONTRACT_FIELD_CPU_HACR, .index = HV_CONTRACT_ALL_ITEMS,
     .kind = HV_CONTRACT_MASKED, .mask = HV_J313_HACR_REQUIRED_MASK},
    {.field = HV_CONTRACT_FIELD_CPU_MDCR, .index = HV_CONTRACT_ALL_ITEMS,
     .kind = HV_CONTRACT_MASKED, .mask = HV_J313_MDCR_REQUIRED_MASK},
    {.field = HV_CONTRACT_FIELD_CPU_MDSCR, .index = HV_CONTRACT_ALL_ITEMS,
     .kind = HV_CONTRACT_MASKED, .mask = HV_J313_MDSCR_REQUIRED_MASK},
    {.field = HV_CONTRACT_FIELD_CPU_AMX_CONFIG, .index = HV_CONTRACT_ALL_ITEMS,
     .kind = HV_CONTRACT_MASKED, .mask = HV_J313_AMX_REQUIRED_MASK},
    {.field = HV_CONTRACT_FIELD_CPU_APVMKEYLO, .index = HV_CONTRACT_ALL_ITEMS,
     .kind = HV_CONTRACT_EXACT},
    {.field = HV_CONTRACT_FIELD_CPU_APVMKEYHI, .index = HV_CONTRACT_ALL_ITEMS,
     .kind = HV_CONTRACT_EXACT},
    {.field = HV_CONTRACT_FIELD_CPU_APSTS, .index = HV_CONTRACT_ALL_ITEMS,
     .kind = HV_CONTRACT_EXACT},
    {.field = HV_CONTRACT_FIELD_CPU_ACTLR, .index = HV_CONTRACT_ALL_ITEMS,
     .kind = HV_CONTRACT_MASKED, .mask = HV_J313_ACTLR_REQUIRED_MASK},
    {.field = HV_CONTRACT_FIELD_IRQ_ROUTE, .index = HV_CONTRACT_ALL_ITEMS,
     .kind = HV_CONTRACT_SET},
    {.field = HV_CONTRACT_FIELD_REGION, .index = HV_CONTRACT_REGION_HEAP,
     .kind = HV_CONTRACT_RELATIVE_REGION, .reference = HV_CONTRACT_REGION_GUEST_RAM},
    {.field = HV_CONTRACT_FIELD_REGION, .index = HV_CONTRACT_REGION_FRAMEBUFFER,
     .kind = HV_CONTRACT_RELATIVE_REGION, .reference = HV_CONTRACT_REGION_GUEST_RAM},
    {.field = HV_CONTRACT_FIELD_REGION, .index = HV_CONTRACT_REGION_DART_TABLES,
     .kind = HV_CONTRACT_RELATIVE_REGION, .reference = HV_CONTRACT_REGION_GUEST_RAM},
};

static const struct hv_contract_rule j613_standalone_pre_init_rules[] = {
    {.field = HV_CONTRACT_FIELD_IDENTITY_TARGET, .kind = HV_CONTRACT_EXACT},
    {.field = HV_CONTRACT_FIELD_BOOT_RAM_BASE, .kind = HV_CONTRACT_EXACT},
    J613_RAM_SIZE_RULE,
    {.field = HV_CONTRACT_FIELD_BOOT_GUEST_ENTRY, .kind = HV_CONTRACT_EXACT},
    {.field = HV_CONTRACT_FIELD_BOOT_ARG, .index = 0, .kind = HV_CONTRACT_EXACT},
    {.field = HV_CONTRACT_FIELD_CPU_MPIDR, .index = HV_CONTRACT_ALL_ITEMS,
     .kind = HV_CONTRACT_SET},
    {.field = HV_CONTRACT_FIELD_REGION, .index = HV_CONTRACT_REGION_HEAP,
     .kind = HV_CONTRACT_RELATIVE_REGION, .reference = HV_CONTRACT_REGION_GUEST_RAM},
    {.field = HV_CONTRACT_FIELD_REGION, .index = HV_CONTRACT_REGION_FRAMEBUFFER,
     .kind = HV_CONTRACT_RELATIVE_REGION, .reference = HV_CONTRACT_REGION_GUEST_RAM},
    {.field = HV_CONTRACT_FIELD_REGION, .index = HV_CONTRACT_REGION_DART_TABLES,
     .kind = HV_CONTRACT_RELATIVE_REGION, .reference = HV_CONTRACT_REGION_GUEST_RAM},
};

const struct hv_contract_schema HV_J613_STANDALONE_CONTRACT_SCHEMA = {
    .version = HV_CONTRACT_VERSION,
    .rules = j613_standalone_rules,
    .rule_count = sizeof(j613_standalone_rules) / sizeof(j613_standalone_rules[0]),
};

const struct hv_contract_schema HV_J613_STANDALONE_PRE_INIT_SCHEMA = {
    .version = HV_CONTRACT_VERSION,
    .rules = j613_standalone_pre_init_rules,
    .rule_count = sizeof(j613_standalone_pre_init_rules) /
                  sizeof(j613_standalone_pre_init_rules[0]),
};

static void fill_cpu(struct hv_contract_cpu *cpu, uint64_t mpidr, bool initialized)
{
    /* The register image hv_prepare_guest_cpu_state() writes (the same image
     * as Python HV.init(), which the assisted J613 launch runs with). */
    *cpu = (struct hv_contract_cpu){
        .mpidr = mpidr,
        .hacr = initialized ? 0x317000000014000ULL : 0,
        .mdcr = initialized ? 0xf00 : 0,
        .mdscr = initialized ? 0x8000 : 0,
        .amx_config = initialized ? 0x4000000000000100ULL : 0x100,
        .apvmkeylo = initialized ? 0x4e7672476f6e6147ULL : 0,
        .apvmkeyhi = initialized ? 0x697665596f755570ULL : 0,
        .apsts = initialized ? 1 : 0,
        .actlr = initialized ? 0x1c00 : 0xc00,
    };
}

static void fill_common(struct hv_contract_snapshot *snapshot, uint32_t checkpoint,
                        bool apple_input_declared)
{
    snapshot->identity = (struct hv_contract_identity){
        .target = HV_J613_TARGET,
        .schema_revision = HV_J613_SCHEMA_REVISION,
    };
    snapshot->boot = (struct hv_contract_boot){
        .ram_base = HV_J613_GUEST_RAM_BASE,
        .ram_size = HV_J613_GUEST_RAM_SIZE_MAX,
        .guest_entry = 0x100510b4000ULL,
        .args = {0x100533e8000ULL, 0, 0, 0},
    };
    snapshot->regions[0] = (struct hv_contract_region){.kind = HV_CONTRACT_REGION_GUEST_RAM,
                                                       .base = HV_J613_GUEST_RAM_BASE,
                                                       .size = HV_J613_GUEST_RAM_SIZE_MAX};
    snapshot->regions[1] = (struct hv_contract_region){
        .kind = HV_CONTRACT_REGION_HEAP, .base = HV_J613_GUEST_RAM_BASE, .size = 0x1000000ULL};
    snapshot->regions[2] = (struct hv_contract_region){
        .kind = HV_CONTRACT_REGION_FIRMWARE, .base = 0x100510b4000ULL, .size = 0x1e00000ULL};
    snapshot->regions[3] = (struct hv_contract_region){
        .kind = HV_CONTRACT_REGION_ADT, .base = 0x10051000000ULL, .size = 0xb4000ULL};
    snapshot->regions[4] = (struct hv_contract_region){
        .kind = HV_CONTRACT_REGION_BOOT_ARGS, .base = 0x100533e8000ULL, .size = 0x4000ULL};
    /* 2560 x 1664 x 4 bytes at phys_base + 0xe000000. */
    snapshot->regions[5] = (struct hv_contract_region){
        .kind = HV_CONTRACT_REGION_FRAMEBUFFER, .base = 0x1005e000000ULL, .size = 0x1040000ULL};
    snapshot->regions[6] = (struct hv_contract_region){
        .kind = HV_CONTRACT_REGION_LOW_MEMORY, .base = 0x100a0100000ULL, .size = 0x3ff00000ULL};
    snapshot->regions[7] = (struct hv_contract_region){
        .kind = HV_CONTRACT_REGION_DART_TABLES, .flags = 1, .base = HV_J613_GUEST_RAM_BASE};
    snapshot->region_count = 8;

    snapshot->cpu_count = HV_CONTRACT_MAX_CPUS;
    for (uint32_t i = 0; i < HV_CONTRACT_MAX_CPUS; i++)
        fill_cpu(&snapshot->cpus[i], j613_mpidrs[i], checkpoint != HV_CONTRACT_PRE_HV_INIT);

    /* hv_irq_routes.c routes_t8122: dwc3_1 (usb@b02280000) AIC 1030 -> 857. */
    snapshot->irq_routes[0] = (struct hv_contract_irq_route){
        .physical_irq = 1030, .vintid = 857, .flags = HV_CONTRACT_IRQ_LEVEL};
    snapshot->irq_route_count = 1;
    if (apple_input_declared && checkpoint != HV_CONTRACT_PRE_HV_INIT) {
        snapshot->irq_routes[1] = (struct hv_contract_irq_route){
            .physical_irq = HV_APPLE_INPUT_PHYSICAL_PARENT_IRQ,
            .vintid = HV_APPLE_INPUT_GUEST_VINTID,
            .flags = HV_CONTRACT_IRQ_LEVEL,
        };
        snapshot->irq_route_count = 2;
    }
    snapshot->devices = (struct hv_contract_devices){
        .pci_ecam_base = 0x690000000ULL,
        .xhci_base = 0xb02280000ULL,
        .display_base = 0x1005e000000ULL,
        .display_width = 2560,
        .display_height = 1664,
        .display_stride = 10240,
    };
}

bool hv_launch_golden_j613_init(
    struct hv_contract_snapshot out[HV_LAUNCH_PREFLIGHT_BLOCKING_CHECKPOINTS],
    bool apple_input_declared)
{
    if (!out)
        return false;
    for (uint32_t i = 0; i < HV_LAUNCH_PREFLIGHT_BLOCKING_CHECKPOINTS; i++) {
        out[i] = (struct hv_contract_snapshot){0};
        out[i].header.magic = HV_CONTRACT_MAGIC;
        out[i].header.version = HV_CONTRACT_VERSION;
        out[i].header.checkpoint = i;
        out[i].header.sequence = i + 1;
        fill_common(&out[i], i, apple_input_declared);
        if (!hv_contract_finalize(&out[i]))
            return false;
    }
    return true;
}
