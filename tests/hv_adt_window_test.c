#include <assert.h>
#include "../src/hv_adt_window.h"

/* the values of smp.h ADT_EL2_36_BIT / ADT_EL2_42_BIT and hv_dchid.h HV_AVHD_IPA /
   HV_AVHD_SIZE (tests/test_m1n1_adt_window.py checks they still match the headers) */
#define ADT_EL2_36_BIT 0xF30000000ULL
#define ADT_EL2_42_BIT 0x5300000000ULL
#define HV_AVHD_IPA    0x5300000000ULL
#define HV_AVHD_SIZE   0x1000ULL

int main(void)
{
    u64 adt = 0xc8000; /* an ADT rounded up to 16 KiB */

    assert(hv_ipa_ranges_overlap(0x1000, 0x1000, 0x1fff, 1));
    assert(!hv_ipa_ranges_overlap(0x1000, 0x1000, 0x2000, 0x1000));
    assert(!hv_ipa_ranges_overlap(0x2000, 0x1000, 0x1000, 0x1000));
    assert(!hv_ipa_ranges_overlap(0x1000, 0, 0x1000, 0x1000));

    /* T8122: the 42-bit window starts on the AVHD page -> never mapped over it */
    assert(!hv_el2_adt_guest_map_ok(ADT_EL2_42_BIT, adt, HV_AVHD_IPA, HV_AVHD_SIZE));
    /* nor if the ADT ends on the page or the page sits inside it */
    assert(!hv_el2_adt_guest_map_ok(HV_AVHD_IPA - 0x4000, 0x4001, HV_AVHD_IPA, HV_AVHD_SIZE));
    assert(!hv_el2_adt_guest_map_ok(HV_AVHD_IPA - 0x4000, 0x8000, HV_AVHD_IPA, HV_AVHD_SIZE));
    /* ending right below the page, or starting right after it, is fine */
    assert(hv_el2_adt_guest_map_ok(HV_AVHD_IPA - 0x4000, 0x4000, HV_AVHD_IPA, HV_AVHD_SIZE));
    assert(hv_el2_adt_guest_map_ok(HV_AVHD_IPA + HV_AVHD_SIZE, adt, HV_AVHD_IPA, HV_AVHD_SIZE));

    /* other chips: no AVHD page (size 0), the ADT is mapped as before */
    assert(hv_el2_adt_guest_map_ok(ADT_EL2_42_BIT, adt, HV_AVHD_IPA, 0));
    assert(hv_el2_adt_guest_map_ok(ADT_EL2_36_BIT, adt, HV_AVHD_IPA, 0));
    return 0;
}
