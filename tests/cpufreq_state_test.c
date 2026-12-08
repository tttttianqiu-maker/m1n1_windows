#include <assert.h>
#include <stdio.h>

#include "../src/cpufreq_state.h"
#include "../src/soc.h"

int main(void)
{
    assert(cpufreq_pstate_supported(T8103));
    assert(!cpufreq_pstate_supported(0xdead));
    assert(cpufreq_decode_pstate(T8103, 0) == 0);
    assert(cpufreq_decode_pstate(T8103, 5) == 5);
    assert(cpufreq_decode_pstate(T8103, 7 | (1ULL << 25)) == 7);
    assert(cpufreq_decode_pstate(S5L8960X, 3ULL << 22) == 3);

    /* T8122 (M3): DESIRED1 field like T8112, no APSC snooze write (upstream 59dd4575) */
    assert(cpufreq_pstate_supported(T8122));
    assert(cpufreq_decode_pstate(T8122, 6 | (1ULL << 25)) == 6);
    assert(cpufreq_decode_pstate(T8122, 0x1f) == 0x1f);
    assert(!cpufreq_init_sets_apsc_snooze(T8122));
    assert(cpufreq_init_sets_apsc_snooze(T8103));
    assert(cpufreq_init_sets_apsc_snooze(T8112));
    assert(cpufreq_init_sets_apsc_snooze(T6022));
    assert(!cpufreq_init_sets_apsc_snooze(S8000));

    puts("cpufreq_state_test: ok");
    return 0;
}
