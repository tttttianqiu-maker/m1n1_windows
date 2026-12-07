#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../src/hv_cpio.h"
#include "../src/hv_j613_config.h"

static bool parse(const char *text, struct hv_j613_config *c)
{
    return hv_j613_config_parse(text, strlen(text), c);
}

static void test_config(void)
{
    struct hv_j613_config c;

    /* Off by default: an empty or missing file never launches. */
    hv_j613_config_defaults(&c);
    assert(!c.standalone && c.mtp && c.trackpad && c.screen && !c.battery && !c.usb_reset &&
           !c.usb_tunables);
    assert(c.kbdlight == HV_J613_KBDLIGHT_OFF && c.screen_rows == 0);
    assert(parse("", &c) && !c.standalone);
    assert(parse("# nothing\n\n   \n", &c) && !c.standalone);

    assert(parse("standalone=on\n", &c) && c.standalone);
    assert(parse("  standalone = on   # go\r\nmtp=off\nkbdlight=5\nbattery=1\n"
                 "usb_reset=yes\nusb_tunables=on\nscreen=off\nscreen_rows=64\ntrackpad=false",
                 &c));
    assert(c.standalone && !c.mtp && c.kbdlight == 5 && c.battery && c.usb_reset && c.usb_tunables && !c.screen &&
           c.screen_rows == 64 && !c.trackpad && c.unknown_keys == 0);
    assert(parse("kbdlight=on\n", &c) && c.kbdlight == 3);
    assert(parse("kbdlight=off\n", &c) && c.kbdlight == HV_J613_KBDLIGHT_OFF);
    assert(parse("future=on\nlater=on\nstandalone=on\n", &c) && c.standalone && c.unknown_keys == 2);

    /* Wall clock: default on (the RTC) in UTC, as a missing firmware/clock. */
    hv_j613_config_defaults(&c);
    assert(c.clock.mode == HV_J613_CLOCK_ON && !c.tz.set);
    assert(parse("clock=off\n", &c) && c.clock.mode == HV_J613_CLOCK_OFF && c.unknown_keys == 0);
    assert(parse("clock=2024-04-02T08:30\n", &c) && c.clock.mode == HV_J613_CLOCK_FIXED &&
           c.clock.fixed_local == 1712046600);
    assert(parse("clock = 2024-04-02 08:30 # space separator too\n", &c) &&
           c.clock.fixed_local == 1712046600);
    assert(parse("tz=CET-1CEST,M3.5.0,M10.5.0/3\n", &c) && c.tz.set && c.tz.has_dst &&
           c.tz.std_offset == 3600 && c.tz.dst_offset == 7200);
    assert(parse("utc_offset_minutes=-300\n", &c) && c.tz.set && !c.tz.has_dst &&
           c.tz.std_offset == -18000);
    assert(!parse("standalone=on\nclock=yesterday\n", &c) && !c.standalone && c.error_line == 2);
    assert(!parse("clock=2024-02-30\n", &c) && c.error_line == 1);
    assert(!parse("tz=CET-1CEST\n", &c)); /* DST without rules */
    assert(!parse("utc_offset_minutes=900\n", &c));
    /* one zone source: a second one makes the file invalid */
    assert(!parse("tz=UTC0\nutc_offset_minutes=60\n", &c) && c.error_line == 2);
    assert(!parse("utc_offset_minutes=60\ntz=UTC0\n", &c) && c.error_line == 2);
    assert(!parse("tz=UTC0\ntz=UTC0\n", &c) && c.error_line == 2);

    /* wifi=off|probe|boot|on, default off; anything else invalidates the file. */
    assert(parse("", &c) && c.wifi == HV_J613_WIFI_OFF);
    assert(parse("wifi=probe\n", &c) && c.wifi == HV_J613_WIFI_PROBE && c.unknown_keys == 0);
    assert(parse("wifi = boot\n", &c) && c.wifi == HV_J613_WIFI_BOOT);
    assert(parse("standalone=on\nwifi=on # join\n", &c) && c.wifi == HV_J613_WIFI_ON);
    assert(parse("wifi=on\nwifi=off\n", &c) && c.wifi == HV_J613_WIFI_OFF);
    assert(!parse("standalone=on\nwifi=yes\n", &c) && !c.standalone && c.error_line == 2 &&
           c.wifi == HV_J613_WIFI_OFF);
    assert(!parse("wifi=\n", &c) && !parse("wifi=ON\n", &c) && !parse("wifi=join\n", &c));

    /* log=esp|off: default esp, nothing else accepted. */
    hv_j613_config_defaults(&c);
    assert(c.log_esp);
    assert(parse("standalone=on\n", &c) && c.log_esp);
    assert(parse("log=off\n", &c) && !c.log_esp && c.unknown_keys == 0);
    assert(parse(" log = esp # default\n", &c) && c.log_esp);
    assert(!parse("log=on\n", &c) && c.error_line == 1 && c.log_esp);
    assert(!parse("log=ESP\n", &c));
    assert(!parse("log=\n", &c));
    assert(!parse("log=off\nstandalone=on\nlog=usb\n", &c) && c.error_line == 3);
    /* An invalid file reports the defaults, log included. */
    assert(c.log_esp && !c.standalone);

    /* Invalid values or lines: whole file invalid, defaults (standalone off). */
    assert(!parse("standalone=on\nkbdlight=9\n", &c) && !c.standalone && c.error_line == 2);
    assert(!parse("standalone=maybe\n", &c) && !c.standalone && c.error_line == 1);
    assert(!parse("standalone on\n", &c) && c.error_line == 1);
    assert(!parse("=on\n", &c));
    assert(!parse("screen_rows=99999999999\n", &c));
    assert(!parse("standalone=on\nmtp=\n", &c) && !c.standalone);

    /* Not NUL-terminated input and size bound. */
    const char raw[] = {'s', 't', 'a', 'n', 'd', 'a', 'l', 'o', 'n', 'e', '=', 'o', 'n'};
    assert(hv_j613_config_parse(raw, sizeof(raw), &c) && c.standalone);
    static char big[HV_J613_CONFIG_MAX_SIZE + 2];
    memset(big, '#', sizeof(big));
    assert(!hv_j613_config_parse(big, sizeof(big), &c) && !c.standalone);
    assert(!hv_j613_config_parse(NULL, 0, &c));
}

static size_t put_member(uint8_t *out, const char *name, const void *data, uint32_t size)
{
    char header[111];
    size_t namesize = strlen(name) + 1, off;

    snprintf(header, sizeof(header),
             "070701%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X", 1u, 0100644u, 0u,
             0u, 1u, 0u, size, 0u, 0u, 0u, 0u, (unsigned)namesize, 0u);
    memcpy(out, header, 110);
    memcpy(out + 110, name, namesize);
    off = (110 + namesize + 3) & ~(size_t)3;
    memset(out + 110 + namesize, 0, off - 110 - namesize);
    memcpy(out + off, data, size);
    off += size;
    while (off & 3)
        out[off++] = 0;
    return off;
}

static void test_cpio_and_hidf(void)
{
    static uint8_t archive[4096];
    uint8_t hidf[64] = {'H', 'I', 'D', 'F'};
    uint32_t v1 = 1, hdr = 32, data_len = 24, iface = 4;
    const void *found;
    size_t found_size, n = 0;

    memcpy(hidf + 4, &v1, 4);
    memcpy(hidf + 8, &hdr, 4);
    memcpy(hidf + 12, &data_len, 4);
    memcpy(hidf + 16, &iface, 4);
    assert(hv_hidf_check(hidf, sizeof(hidf)) == 56);
    assert(hv_hidf_check(hidf, 40) == 0);           /* data past the end */
    assert(hv_hidf_check("HIDX", 4) == 0);

    n += put_member(archive + n, "apple", "", 0);
    n += put_member(archive + n, "apple/wifi.bin", "abc", 3);
    n += put_member(archive + n, "apple/tpmtfw-j613.bin", hidf, sizeof(hidf));
    n += put_member(archive + n, "TRAILER!!!", "", 0);

    assert(hv_cpio_find_suffix(archive, n, "tpmtfw-j613.bin", &found, &found_size));
    assert(found_size == sizeof(hidf) && memcmp(found, hidf, sizeof(hidf)) == 0);
    assert(hv_hidf_check(found, found_size) == 56);
    assert(!hv_cpio_find_suffix(archive, n, "tpmtfw-j614.bin", &found, &found_size));
    /* truncated archive: no out-of-bounds read, not found */
    assert(!hv_cpio_find_suffix(archive, 300, "tpmtfw-j613.bin", &found, &found_size));
    archive[0] = 'X';
    assert(!hv_cpio_find_suffix(archive, n, "tpmtfw-j613.bin", &found, &found_size));
}

int main(void)
{
    test_config();
    test_cpio_and_hidf();
    puts("hv_j613_config_test: ok");
    return 0;
}
