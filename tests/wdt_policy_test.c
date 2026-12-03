#include <assert.h>
#include <stdio.h>

#include "../src/wdt_policy.h"

int main(void)
{
    assert(!wdt_version_has_secondary(0));
    assert(!wdt_version_has_secondary(1));
    assert(wdt_version_has_secondary(2));
    assert(wdt_version_has_secondary(3));
    assert(!wdt_version_has_secondary(4));
    assert(!wdt_version_has_secondary(UINT32_MAX));
    puts("wdt_policy_test: ok");
    return 0;
}
