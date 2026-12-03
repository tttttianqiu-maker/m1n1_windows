/* wlan_files.c (J613 standalone Wi-Fi): the host-side Python counterparts are compared
 * against this code with shared fixtures in the root repo (tests/test_j613_standalone_wifi.py);
 * these are the fixed cases. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../src/hv_cpio.h"
#include "../src/sha256.h"
#include "../src/wlan_files.h"

static void hex(const uint8_t *p, size_t n, char *out)
{
    for (size_t i = 0; i < n; i++)
        sprintf(out + 2 * i, "%02x", p[i]);
}

static void test_sha256(void)
{
    uint8_t d[32];
    char h[65];
    static uint8_t million[1000000];

    sha256("", 0, d);
    hex(d, 32, h);
    assert(!strcmp(h, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    sha256("abc", 3, d);
    hex(d, 32, h);
    assert(!strcmp(h, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    const char *two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    sha256(two, strlen(two), d);
    hex(d, 32, h);
    assert(!strcmp(h, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
    memset(million, 'a', sizeof(million));
    struct sha256_ctx ctx;
    sha256_init(&ctx);
    for (size_t i = 0; i < sizeof(million); i += 999) /* odd chunks across blocks */
        sha256_update(&ctx, million + i, sizeof(million) - i < 999 ? sizeof(million) - i : 999);
    sha256_final(&ctx, d);
    hex(d, 32, h);
    assert(!strcmp(h, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));
}

static void test_names(void)
{
    char b[WLAN_FW_MAX_BASES][WLAN_FW_BASE_LEN];

    assert(wlan_fw_bases(0x4388, 4, b) == 1 && !strcmp(b[0], "4388c0"));
    assert(wlan_fw_bases(0x4388, 6, b) == 2 && !strcmp(b[0], "4388c2") && !strcmp(b[1], "4388c0"));
    assert(wlan_fw_bases(0x4388, 14, b) == 2 && !strcmp(b[0], "4388c10"));
    assert(wlan_fw_bases(0x4388, 1, b) == 1 && !strcmp(b[0], "4388b0"));
    assert(wlan_fw_bases(0x4387, 7, b) == 1 && !strcmp(b[0], "4387c2")); /* deduplicated */
    assert(wlan_fw_bases(0x4378, 5, b) == 1 && !strcmp(b[0], "4378b3"));
    assert(wlan_fw_bases(0x4378, 4, b) == 0);
    assert(wlan_fw_bases(0x1234, 4, b) == 0);

    char bt[WLAN_FW_MAX_BOARDS][WLAN_FW_BOARD_LEN];
    struct wlan_fw_ident id = {.chip = 0x4388, .chiprev = 4, .board = WLAN_FW_BOARD_J613};
    assert(wlan_fw_board_types(&id, bt) == 1 && !strcmp(bt[0], "apple,dnieper"));
    strcpy(id.antenna, "X3");
    assert(wlan_fw_board_types(&id, bt) == 1); /* antenna without OTP */
    id.otp_valid = true;
    strcpy(id.module, "HRPN");
    strcpy(id.vendor, "u");
    strcpy(id.version, "7.5");
    assert(wlan_fw_board_types(&id, bt) == 6);
    assert(!strcmp(bt[0], "apple,dnieper-HRPN-u-7.5-X3") && !strcmp(bt[1], "apple,dnieper-HRPN-u-7.5") &&
           !strcmp(bt[2], "apple,dnieper-HRPN-u") && !strcmp(bt[3], "apple,dnieper-HRPN") &&
           !strcmp(bt[4], "apple,dnieper-X3") && !strcmp(bt[5], "apple,dnieper"));
    id.antenna[0] = '\0';
    assert(wlan_fw_board_types(&id, bt) == 1); /* OTP without antenna */

    char a[9];
    uint8_t sku[16] = {0, 0, 0, 0, 0, 0, 0, 0, 'X', '3', 0, 'Z'};
    wlan_fw_antenna_from_sku(sku, sizeof(sku), a);
    assert(!strcmp(a, "X3"));
    wlan_fw_antenna_from_sku(sku, 15, a);
    assert(!strcmp(a, ""));
    memcpy(sku + 8, "ABCDEFGH", 8);
    wlan_fw_antenna_from_sku(sku, sizeof(sku), a);
    assert(!strcmp(a, "ABCDEFGH"));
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

static void test_select(void)
{
    static uint8_t cpio[8192];
    size_t n = 0;
    struct wlan_fw_choice c;
    struct wlan_fw_ident id = {.chip = 0x4388, .chiprev = 6, .board = WLAN_FW_BOARD_J613,
                               .otp_valid = true, .module = "HRPN", .vendor = "u",
                               .version = "7.5", .antenna = "X0"};

#define M(name, s) n += put_member(cpio + n, name, s, sizeof(s) - 1)
    /* basename rule: a longer name ending in the same text is not that file */
    M("brcm/xbrcmfmac4388c0-pcie.apple,dnieper.bin", "WRONG");
    M("brcm/brcmfmac4388c0-pcie.apple,dnieper.bin", "FW-C0");
    M("brcm/brcmfmac4388c0-pcie.apple,dnieper.clm_blob", "CLM");
    M("brcmfmac4388c0-pcie.apple,dnieper-HRPN-u-7.5-X0.txt", "a=1\n");
    M("vendorfw/brcm/brcmfmac4388c2-pcie.apple,dnieper.bin", "FW-C2");
    n += put_member(cpio + n, "TRAILER!!!", "", 0);
#undef M

    /* rev 6 (C2): firmware but no NVRAM in c2; c0 has both and wins */
    assert(wlan_fw_select(cpio, n, &id, &c) && !c.without_nvram && !strcmp(c.base, "4388c0"));
    assert(c.size[WLAN_FW_BIN] == 5 && !memcmp(c.data[WLAN_FW_BIN], "FW-C0", 5));
    assert(!strcmp(c.name[WLAN_FW_TXT], "brcmfmac4388c0-pcie.apple,dnieper-HRPN-u-7.5-X0.txt"));
    assert(c.data[WLAN_FW_CLM] && !c.data[WLAN_FW_TXCAP] && !c.data[WLAN_FW_SIG]);
    assert(!c.name[WLAN_FW_SIG][0]);

    /* no OTP: board-only names, no NVRAM anywhere -> the first base with a firmware */
    id.otp_valid = false;
    assert(wlan_fw_select(cpio, n, &id, &c) && c.without_nvram && !strcmp(c.base, "4388c2"));
    assert(!memcmp(c.data[WLAN_FW_BIN], "FW-C2", 5) && !c.data[WLAN_FW_TXT]);

    id.chip = 0x4387;
    assert(!wlan_fw_select(cpio, n, &id, &c));
    assert(!wlan_fw_select(NULL, 0, &id, &c));
}

static void test_nvram(void)
{
    static uint8_t out[WLAN_NVRAM_BLOB_MAX];
    size_t len;
    const uint8_t mac[6] = {0xa1, 0xb2, 0xc3, 0xd4, 0xe5, 0xf6};
    const char *t = "a=1\nb=2\n";

    assert(wlan_nvram_blob(t, strlen(t), NULL, out, sizeof(out), &len) == 0);
    const uint8_t body[] = "a=1\0b=2\0boardrev=0xff\0\0\0";
    assert(len == 28 && !memcmp(out, body, 24));
    assert(out[24] == 6 && out[25] == 0 && out[26] == 0xf9 && out[27] == 0xff);

    t = "# header\nRAW1=80 32 fe\nmacaddr=00:90:4c:00:00:01\nbad key=1\n"
        "name=two words # trailing comment\n\r\nboardrev=0x1101\r\n";
    assert(wlan_nvram_blob(t, strlen(t), mac, out, sizeof(out), &len) == 0);
    const char want[] = "name=two words \0boardrev=0x1101\0macaddr=a1:b2:c3:d4:e5:f6";
    assert(!memcmp(out, want, sizeof(want)) && len % 4 == 0);

    assert(wlan_nvram_blob("devpath0=pcie/1/1/\n", 19, NULL, out, sizeof(out), &len) == -2);
    assert(wlan_nvram_blob("# only\n\n", 8, NULL, out, sizeof(out), &len) == -1);
    assert(wlan_nvram_blob("a=1\n", 4, NULL, out, 8, &len) == -3);
}

static void put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static void test_nets_and_seed(void)
{
    static uint8_t f[WLAN_NETS_FILE_SIZE + 1];

    memset(f, 0, sizeof(f));
    put32(f, 0x53544e57);
    put32(f + 4, 2);
    put32(f + 8, 0x54454e57);
    put32(f + 12, 4);
    put32(f + 8 + 72, 10);
    put32(f + 148, 0x54454e57);
    put32(f + 152, 0); /* empty name: not usable */
    assert(wlan_nets_file_check(f, WLAN_NETS_FILE_SIZE) == 1);
    put32(f + 152, 5);
    assert(wlan_nets_file_check(f, WLAN_NETS_FILE_SIZE) == 2);
    put32(f + 148 + 72, 64);
    assert(wlan_nets_file_check(f, WLAN_NETS_FILE_SIZE) == 1);
    assert(wlan_nets_file_check(f, WLAN_NETS_FILE_SIZE + 1) == -1);
    assert(wlan_nets_file_check(f, WLAN_NETS_FILE_SIZE - 1) == -1);
    put32(f + 4, 9);
    assert(wlan_nets_file_check(f, WLAN_NETS_FILE_SIZE) == -3);
    put32(f, 0x54454e57);
    assert(wlan_nets_file_check(f, WLAN_NETS_FILE_SIZE) == -2);

    uint8_t a[WLAN_SEED_SIZE], b[WLAN_SEED_SIZE];
    wlan_seed_derive("sep", 3, "adt", 3, 1, a);
    wlan_seed_derive("sep", 3, "adt", 3, 2, b);
    assert(memcmp(a, b, sizeof(a)) && memcmp(a, a + 32, 32));
    wlan_seed_derive(NULL, 0, "adt", 3, 1, b);
    assert(memcmp(a, b, sizeof(a)));
}

int main(void)
{
    test_sha256();
    test_names();
    test_select();
    test_nvram();
    test_nets_and_seed();
    printf("wlan_files_test: OK\n");
    return 0;
}
