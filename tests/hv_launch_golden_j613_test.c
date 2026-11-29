#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../src/hv_autonomous_layout_j613.generated.h"
#include "../src/hv_irq_routes.h"
#include "../src/hv_j613_plan.h"
#include "../src/hv_launch_golden_j313.h"
#include "../src/hv_launch_golden_j613.h"

/* iBoot's mem_size makes the effective guest RAM end lower than the layout's
 * ram_end; any value in the range rule must pass. */
#define LIVE_RAM_END 0x103b8000000ULL

static const struct hv_contract_rule *find_rule(const struct hv_contract_schema *schema,
                                                uint16_t field)
{
    for (size_t i = 0; i < schema->rule_count; i++)
        if (schema->rules[i].field == field)
            return &schema->rules[i];
    return NULL;
}

static void test_golden_matches_layout(void)
{
    const struct hv_autonomous_layout *l = &J613_AUTONOMOUS_LAYOUT;
    struct hv_contract_snapshot golden[HV_LAUNCH_PREFLIGHT_BLOCKING_CHECKPOINTS];

    assert(hv_launch_golden_j613_init(golden, false));
    for (unsigned i = 0; i < HV_LAUNCH_PREFLIGHT_BLOCKING_CHECKPOINTS; i++) {
        assert(golden[i].header.checkpoint == i && golden[i].header.sequence == i + 1);
        assert(golden[i].identity.target == HV_J613_TARGET);
        assert(golden[i].boot.ram_base == l->phys_base);
        assert(golden[i].boot.ram_size == l->ram_end - l->phys_base);
        assert(golden[i].boot.guest_entry == l->firmware_base);
        assert(golden[i].boot.args[0] == l->boot_args_base);
        assert(golden[i].regions[HV_CONTRACT_REGION_FRAMEBUFFER].base == l->virtual_fb_base);
        assert(golden[i].regions[HV_CONTRACT_REGION_FRAMEBUFFER].size ==
               (uint64_t)l->virtual_fb_stride * l->virtual_fb_height);
        assert(golden[i].regions[HV_CONTRACT_REGION_LOW_MEMORY].base == l->low_mem_pa);
        assert(golden[i].devices.xhci_base == l->xhci_base);
        assert(golden[i].devices.display_height == l->virtual_fb_height);
        assert(golden[i].irq_routes[0].physical_irq == 1030);
        assert(golden[i].irq_routes[0].vintid == 857);
        assert(golden[i].irq_route_count == 1);
    }
    assert(HV_J613_GUEST_RAM_BASE == l->phys_base);
    assert(HV_J613_GUEST_RAM_SIZE_MAX == l->ram_end - l->phys_base);
    assert(HV_J613_GUEST_RAM_SIZE_MIN == l->low_mem_pa + l->low_mem_size - l->phys_base);
    assert(golden[0].cpus[4].hacr == 0 && golden[1].cpus[4].hacr == 0x317000000014000ULL);
    assert(hv_launch_golden_j613_init(golden, true));
    assert(golden[0].irq_route_count == 1 && golden[1].irq_route_count == 2);

    /* Range rule instead of J313's captured exact size, everything else alike. */
    const struct hv_contract_rule *r =
        find_rule(&HV_J613_STANDALONE_CONTRACT_SCHEMA, HV_CONTRACT_FIELD_BOOT_RAM_SIZE);
    assert(r && r->kind == HV_CONTRACT_RANGE && r->minimum == HV_J613_GUEST_RAM_SIZE_MIN &&
           r->maximum == HV_J613_GUEST_RAM_SIZE_MAX);
    r = find_rule(&HV_J613_STANDALONE_PRE_INIT_SCHEMA, HV_CONTRACT_FIELD_BOOT_RAM_SIZE);
    assert(r && r->kind == HV_CONTRACT_RANGE);
    assert(HV_J613_STANDALONE_CONTRACT_SCHEMA.rule_count ==
           HV_J313_STANDALONE_CONTRACT_SCHEMA.rule_count);
    assert(HV_J613_STANDALONE_PRE_INIT_SCHEMA.rule_count ==
           HV_J313_STANDALONE_PRE_INIT_SCHEMA.rule_count);
    assert(!find_rule(&HV_J613_STANDALONE_PRE_INIT_SCHEMA, HV_CONTRACT_FIELD_CPU_HACR));
}

/* The runtime path: base state -> capture -> preflight, per checkpoint. */
static void test_preflight_accepts_live_j613_state(void)
{
    const struct hv_autonomous_layout *l = &J613_AUTONOMOUS_LAYOUT;
    struct hv_contract_snapshot golden[HV_LAUNCH_PREFLIGHT_BLOCKING_CHECKPOINTS];
    struct hv_contract_snapshot actual;
    struct hv_launch_j313_host_state state;
    struct hv_launch_preflight pf;
    const struct hv_launch_j313_cpu_registers regs = {
        .hacr = 0x317000000014000ULL,
        .mdcr = 0xf00,
        .mdscr = 0x8000,
        .amx_config = 0x4000000000000100ULL,
        .apvmkeylo = 0x4e7672476f6e6147ULL,
        .apvmkeyhi = 0x697665596f755570ULL,
        .apsts = 1,
        .actlr = 0x1c00,
    };
    uint64_t mpidrs[8];
    const struct hv_irq_route route = {.hw_irq = 1030, .vintid = 857, .level = true};

    assert(hv_launch_golden_j613_init(golden, false));
    assert(hv_launch_preflight_init(&pf, golden, HV_LAUNCH_PREFLIGHT_BLOCKING_CHECKPOINTS,
                                    &HV_J613_STANDALONE_CONTRACT_SCHEMA));
    assert(hv_j613_build_base_state(l, &golden[0], LIVE_RAM_END, 0x1d88000, 0x6a1c4, &state));
    assert(state.identity.target == HV_J613_TARGET);
    assert(state.boot.ram_size == LIVE_RAM_END - l->phys_base);
    assert(state.regions[HV_CONTRACT_REGION_ADT].size == 0x6c000);
    assert(hv_launch_j313_set_base_state(&state));
    assert(hv_launch_j313_capture_base(HV_CONTRACT_PRE_HV_INIT, 1, &actual));
    assert(hv_launch_preflight_check_schema(&pf, &actual, &HV_J613_STANDALONE_PRE_INIT_SCHEMA));

    for (unsigned i = 0; i < 8; i++)
        mpidrs[i] = state.cpus[i].mpidr;
    assert(hv_launch_j313_fill_cpus(&state, mpidrs, 8, &regs));
    assert(hv_launch_j313_fill_irq_routes(&state, &route, 1));
    assert(hv_launch_j313_set_base_state(&state));
    for (unsigned cp = HV_CONTRACT_POST_HV_INIT; cp <= HV_CONTRACT_PRE_GUEST; cp++) {
        assert(hv_launch_j313_capture_base(cp, cp + 1, &actual));
        assert(hv_launch_preflight_check_schema(&pf, &actual,
                                                &HV_J613_STANDALONE_CONTRACT_SCHEMA));
    }
}

static void test_preflight_rejects_wrong_board_and_ram(void)
{
    const struct hv_autonomous_layout *l = &J613_AUTONOMOUS_LAYOUT;
    struct hv_contract_snapshot golden[HV_LAUNCH_PREFLIGHT_BLOCKING_CHECKPOINTS];
    struct hv_contract_snapshot j313[HV_LAUNCH_PREFLIGHT_BLOCKING_CHECKPOINTS];
    struct hv_contract_snapshot actual;
    struct hv_launch_j313_host_state state;
    struct hv_launch_preflight pf;

    assert(hv_launch_golden_j613_init(golden, false));

    /* RAM too small for the layout: blocked at PRE_HV_INIT. */
    assert(hv_j613_build_base_state(l, &golden[0], l->phys_base + 0x80000000ULL, 0x1d88000,
                                    0x6a1c4, &state));
    assert(hv_launch_j313_set_base_state(&state));
    assert(hv_launch_j313_capture_base(HV_CONTRACT_PRE_HV_INIT, 1, &actual));
    assert(hv_launch_preflight_init(&pf, golden, HV_LAUNCH_PREFLIGHT_BLOCKING_CHECKPOINTS,
                                    &HV_J613_STANDALONE_CONTRACT_SCHEMA));
    assert(!hv_launch_preflight_check_schema(&pf, &actual, &HV_J613_STANDALONE_PRE_INIT_SCHEMA));
    assert(pf.failure.field == HV_CONTRACT_FIELD_BOOT_RAM_SIZE);

    /* RAM beyond the configured end: blocked too. */
    assert(hv_j613_build_base_state(l, &golden[0], l->ram_end + 0x4000, 0x1d88000, 0x6a1c4,
                                    &state));
    assert(hv_launch_j313_set_base_state(&state));
    assert(hv_launch_j313_capture_base(HV_CONTRACT_PRE_HV_INIT, 1, &actual));
    assert(hv_launch_preflight_init(&pf, golden, HV_LAUNCH_PREFLIGHT_BLOCKING_CHECKPOINTS,
                                    &HV_J613_STANDALONE_CONTRACT_SCHEMA));
    assert(!hv_launch_preflight_check_schema(&pf, &actual, &HV_J613_STANDALONE_PRE_INIT_SCHEMA));

    /* The J313 golden (today's failure mode on the Air) never matches J613. */
    assert(hv_launch_golden_j313_init(j313, false));
    assert(hv_j613_build_base_state(l, &golden[0], LIVE_RAM_END, 0x1d88000, 0x6a1c4, &state));
    assert(hv_launch_j313_set_base_state(&state));
    assert(hv_launch_j313_capture_base(HV_CONTRACT_PRE_HV_INIT, 1, &actual));
    assert(hv_launch_preflight_init(&pf, j313, HV_LAUNCH_PREFLIGHT_BLOCKING_CHECKPOINTS,
                                    &HV_J313_STANDALONE_CONTRACT_SCHEMA));
    assert(!hv_launch_preflight_check_schema(&pf, &actual, &HV_J313_STANDALONE_PRE_INIT_SCHEMA));
    assert(pf.failure.field == HV_CONTRACT_FIELD_IDENTITY_TARGET);

    /* Unknown identities are refused outright. */
    state.identity.target = 0x3331364bU;
    assert(!hv_launch_j313_set_base_state(&state));
    state.identity.target = HV_J613_TARGET;
    state.identity.schema_revision = 2;
    assert(!hv_launch_j313_set_base_state(&state));
}

static void test_ram_maps_punch_carveouts(void)
{
    const struct hv_autonomous_layout *l = &J613_AUTONOMOUS_LAYOUT;
    struct hv_j613_range prot[6], out[HV_J613_MAX_RAM_RANGES];
    size_t np = hv_j613_layout_regions(l, prot), n = 0;
    /* Two carveouts below the DRAM top (outside guest RAM) and one inside
     * the guest window but clear of every fixed region. */
    const struct hv_j613_range carve[] = {
        {0x103fbb00000ULL, 0x400000},
        {0x103fc000000ULL, 0x2000000},
        {0x10200000000ULL, 0x100000},
    };

    assert(np == 6);
    assert(hv_j613_plan_ram_maps(l->phys_base, l->ram_end, carve, 3, prot, np, out,
                                 HV_J613_MAX_RAM_RANGES, &n));
    assert(n == 2);
    assert(out[0].base == l->phys_base && out[0].base + out[0].size == 0x10200000000ULL);
    assert(out[1].base == 0x10200100000ULL && out[1].base + out[1].size == l->ram_end);

    /* none: one identity range */
    assert(hv_j613_plan_ram_maps(l->phys_base, l->ram_end, NULL, 0, prot, np, out,
                                 HV_J613_MAX_RAM_RANGES, &n));
    assert(n == 1 && out[0].size == l->ram_end - l->phys_base);

    /* a carveout over the firmware window: refuse */
    const struct hv_j613_range bad = {l->firmware_base + 0x1000, 0x1000};
    assert(!hv_j613_plan_ram_maps(l->phys_base, l->ram_end, &bad, 1, prot, np, out,
                                  HV_J613_MAX_RAM_RANGES, &n));
    /* overlapping/unsorted carveouts and one at the window edge */
    const struct hv_j613_range edge[] = {
        {l->ram_end - 0x4000, 0x8000},
        {0x10200000000ULL, 0x200000},
        {0x10200100000ULL, 0x200000},
    };
    assert(hv_j613_plan_ram_maps(l->phys_base, l->ram_end, edge, 3, prot, np, out,
                                 HV_J613_MAX_RAM_RANGES, &n));
    assert(n == 2 && out[1].base == 0x10200300000ULL &&
           out[1].base + out[1].size == l->ram_end - 0x4000);
    /* output capacity enforced */
    assert(!hv_j613_plan_ram_maps(l->phys_base, l->ram_end, carve, 3, prot, np, out, 1, &n));
}

int main(void)
{
    test_golden_matches_layout();
    test_preflight_accepts_live_j613_state();
    test_preflight_rejects_wrong_board_and_ram();
    test_ram_maps_punch_carveouts();
    puts("hv_launch_golden_j613_test: ok");
    return 0;
}
