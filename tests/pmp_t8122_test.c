#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../src/pmp_t8122.h"

static void put32(u8 *p, u32 v)
{
    for (int i = 0; i < 4; i++)
        p[i] = (u8)(v >> (8 * i));
}

static void range(u8 *t, u32 i, u32 id, u32 base, u32 count, const char *name)
{
    u8 *r = t + i * PMP_RANGE_SIZE;
    memset(r, 0, PMP_RANGE_SIZE);
    put32(r, id);
    put32(r + PMP_RANGE_BASE, base);
    put32(r + PMP_RANGE_COUNT, count);
    memcpy(r + PMP_RANGE_NAME, name, strlen(name) < 16 ? strlen(name) : 16);
}

/* The T8122 table as the Linux offsets imply it: status 1, req 0x100, ack 0x108 */
static u32 good_ranges(u8 *t)
{
    range(t, 0, 1, 0, 1, "PMP-CONFIG");
    range(t, 1, PMP_RANGE_STATUS, 1, 1, "PMP-STATUS");
    range(t, 2, PMP_RANGE_STATE, 0x10, 8, "DVFS-STATE");
    range(t, 3, PMP_RANGE_REQ, 0x100, 1, "SOC-DEV-PS-REQ");
    range(t, 4, PMP_RANGE_ACK, 0x108, 1, "SOC-DEV-PS-ACK");
    range(t, 5, PMP_RANGE_DVFS, 0x20, 3, "SOC-DEV-DVFS");
    return 6 * PMP_RANGE_SIZE;
}

static void dev(u8 *t, u32 i, u32 id, u32 flags, const char *name)
{
    u8 *r = t + i * PMP_DEV_SIZE;
    memset(r, 0, PMP_DEV_SIZE);
    put32(r, id);
    put32(r + PMP_DEV_FLAGS, flags);
    memcpy(r + PMP_DEV_NAME, name, strlen(name));
}

/* 25G83-like: DISP (id 8) at record 11, ANS (id 18) at record 19, CPU clients present */
static u32 good_devs(u8 *t)
{
    for (u32 i = 0; i < 24; i++)
        dev(t, i, 100 + i, 0, "X");
    dev(t, 2, 3, 0, "EACC0");
    dev(t, 3, 4, 0, "PACC0");
    dev(t, 4, 5, 0, "PACC1");
    dev(t, 11, PMP_DEV_ID_DISP, PMP_DEV_ACK, "DISP");
    dev(t, 19, PMP_DEV_ID_ANS, 0, "ANS");
    return 24 * PMP_DEV_SIZE;
}

static void test_uuid(void)
{
    u8 b[16], c[16];
    char txt[37];
    const char *s = "EFD60284-7C58-33A9-8522-CB3366AF6040";

    assert(!pmp_uuid_parse(s, 36, b));
    assert(!pmp_uuid_parse(s, 37, b)); /* ADT string with its NUL */
    pmp_uuid_text(b, txt);
    assert(!strcmp(txt, s));
    assert(pmp_uuid_known(b) && strstr(pmp_uuid_known(b), "25G83"));
    assert(!pmp_uuid_parse("3b18c886-4c70-349b-b1c4-70f35de2c5cd", 36, c));
    assert(pmp_uuid_known(c) && strstr(pmp_uuid_known(c), "14.x"));

    /* the SRAM words read as little-endian u32s give the bytes in string order */
    u32 w[4];
    for (int i = 0; i < 4; i++)
        w[i] = b[4 * i] | b[4 * i + 1] << 8 | b[4 * i + 2] << 16 | (u32)b[4 * i + 3] << 24;
    pmp_uuid_from_words(w, c);
    assert(!memcmp(b, c, 16));

    /* unknown image, malformed strings */
    c[15] ^= 1;
    assert(!pmp_uuid_known(c));
    assert(pmp_uuid_parse("EFD60284-7C58-33A9-8522-CB3366AF604", 35, b));
    assert(pmp_uuid_parse("EFD60284x7C58-33A9-8522-CB3366AF6040", 36, b));
    assert(pmp_uuid_parse("EFD60284-7C58-33A9-8522-CB3366AF604G", 36, b));
    assert(pmp_uuid_parse("EFD60284-7C58-33A9-8522-CB3366AF6040X", 37, b));
    assert(pmp_uuid_parse(NULL, 36, b));
}

static void test_ranges(void)
{
    u8 t[16 * PMP_RANGE_SIZE];
    struct pmp_ptd_layout l;
    u32 n = good_ranges(t);

    assert(!pmp_check_ranges(t, n, &l));
    assert(l.status == 0x10 && l.req_read == 0x1000 && l.req_write == 0x10800 && l.ack == 0x1080);

    assert(pmp_check_ranges(t, n - 1, &l));     /* not whole records */
    assert(pmp_check_ranges(t, 0, &l));
    assert(pmp_check_ranges(t, 2 * PMP_RANGE_SIZE, &l)); /* no request/ack range */

    good_ranges(t);
    put32(t + 3 * PMP_RANGE_SIZE + PMP_RANGE_BASE, 0x101); /* request elsewhere */
    assert(pmp_check_ranges(t, n, &l));
    good_ranges(t);
    put32(t + 4 * PMP_RANGE_SIZE + PMP_RANGE_BASE, 0x109);
    assert(pmp_check_ranges(t, n, &l));
    good_ranges(t);
    put32(t + 1 * PMP_RANGE_SIZE + PMP_RANGE_BASE, 2);
    assert(pmp_check_ranges(t, n, &l));
    good_ranges(t);
    put32(t + 3 * PMP_RANGE_SIZE + PMP_RANGE_COUNT, 0);
    assert(pmp_check_ranges(t, n, &l));
    good_ranges(t);
    range(t, 6, PMP_RANGE_ACK, 0x108, 1, "SOC-DEV-PS-ACK"); /* twice */
    assert(pmp_check_ranges(t, n + PMP_RANGE_SIZE, &l));
}

static void test_seeds(void)
{
    u8 t[32 * PMP_DEV_SIZE];
    struct pmp_seeds s;
    u32 n = good_devs(t);

    assert(!pmp_check_seeds(t, n, &s));
    assert(s.disp_record == 11 && s.ans_record == 19);
    assert(s.seed == ((1ULL << 11) | (1ULL << 19)) && s.startup_ack == (1ULL << 11));
    assert(pmp_record_of_id(t, n, PMP_DEV_ID_ANS) == 19);
    assert(pmp_record_of_id(t, n, 999) == -1);
    assert(pmp_record_of_id(t, n, 0) == -1);

    assert(pmp_check_seeds(t, n - 1, &s));
    good_devs(t);
    dev(t, 12, PMP_DEV_ID_DISP, PMP_DEV_ACK, "DISP"); /* two DISP records */
    assert(pmp_check_seeds(t, n, &s));
    good_devs(t);
    dev(t, 11, PMP_DEV_ID_DISP, 0, "DISP"); /* not acknowledged */
    assert(pmp_check_seeds(t, n, &s));
    good_devs(t);
    dev(t, 19, PMP_DEV_ID_ANS, PMP_DEV_ACK, "ANS");
    assert(pmp_check_seeds(t, n, &s));
    good_devs(t);
    dev(t, 11, PMP_DEV_ID_DISP, PMP_DEV_ACK, "DISPX"); /* other name */
    assert(pmp_check_seeds(t, n, &s));
    good_devs(t);
    dev(t, 19, PMP_DEV_ID_ANS + 1, 0, "ANS"); /* no ANS id */
    assert(pmp_check_seeds(t, n, &s));
}

/* A boot-argument block: BDID 1 byte, DVID 1 byte, DCAP 4 bytes, XXXX 3 bytes */
static u32 bootargs(u8 *b)
{
    u32 p = 0;
    put32(b + p, PMP_KEY_BDID), put32(b + p + 4, 1), b[p + 8] = 0xaa, p += 9;
    put32(b + p, PMP_KEY_DVID), put32(b + p + 4, 1), b[p + 8] = 0xbb, p += 9;
    put32(b + p, PMP_KEY_DCAP), put32(b + p + 4, 4), put32(b + p + 8, 0x11111111), p += 12;
    put32(b + p, 0x58585858), put32(b + p + 4, 3), b[p + 8] = 1, b[p + 9] = 2, b[p + 10] = 3,
        p += 11;
    return p;
}

static void test_bootargs(void)
{
    u8 b[128], orig[128];
    u64 v;
    u32 n = bootargs(b);

    assert(!memcmp(&(u32){PMP_KEY_BDID}, "DIDB", 4)); /* stored as the LE word 'BDID' */
    assert(!pmp_bootargs_check(b, n));
    assert(pmp_bootargs_check(b, n - 1)); /* truncated */
    assert(pmp_bootargs_check(b, n + 1)); /* trailing byte */
    assert(!pmp_bootargs_check(b, 18));     /* BDID+DVID alone are enough */
    assert(pmp_bootargs_check(b, 9));       /* no DVID */
    put32(b + 9 + 4, 0);                    /* DVID of size 0 */
    assert(pmp_bootargs_check(b, 18 - 1));
    n = bootargs(b);
    assert(!pmp_bootargs_get(b, n, PMP_KEY_DCAP, &v) && v == 0x11111111);
    assert(pmp_bootargs_get(b, n, PMP_KEY_CVAR, &v));

    struct pmp_bootarg p[] = {
        {PMP_KEY_BDID, 0x26}, {PMP_KEY_DVID, 0x1}, {PMP_KEY_DCAP, 0x400}, {PMP_KEY_CVAR, 7},
    };
    assert(!pmp_bootargs_patch(b, n, p, 4));
    assert(!pmp_bootargs_get(b, n, PMP_KEY_BDID, &v) && v == 0x26);
    assert(!pmp_bootargs_get(b, n, PMP_KEY_DVID, &v) && v == 1);
    assert(!pmp_bootargs_get(b, n, PMP_KEY_DCAP, &v) && v == 0x400);
    assert(pmp_bootargs_get(b, n, PMP_KEY_CVAR, &v)); /* absent keys stay absent */
    assert(b[n - 3] == 1 && b[n - 1] == 3);          /* unknown record untouched */

    /* all or nothing: a malformed tail leaves the block as it was */
    n = bootargs(b);
    put32(b + n, PMP_KEY_DCHD), put32(b + n + 4, 99);
    memcpy(orig, b, sizeof(b));
    assert(pmp_bootargs_patch(b, n + 8, p, 4));
    assert(!memcmp(orig, b, sizeof(b)));

    /* a patched key with a size of 9 refuses before anything is written */
    memset(b, 0, sizeof(b));
    n = bootargs(b);
    put32(b + 18 + 4, 9); /* DCAP: 9 bytes */
    n = 18 + 8 + 9;
    assert(!pmp_bootargs_check(b, n));
    memcpy(orig, b, sizeof(b));
    assert(pmp_bootargs_patch(b, n, p, 4));
    assert(!memcmp(orig, b, sizeof(b)));

    assert(pmp_bootargs_region_ok(0x1000, 0x100, 0x20000));
    assert(pmp_bootargs_region_ok(0x1001, 0x100, 0x20000)); /* byte access: any offset */
    assert(!pmp_bootargs_region_ok(0x100, 0x100, 0x20000)); /* inside the header */
    assert(!pmp_bootargs_region_ok(0x1000, 4, 0x20000));
    assert(!pmp_bootargs_region_ok(0x1000, 4097, 0x20000));
    assert(!pmp_bootargs_region_ok(0x1ff00, 0x101, 0x20000));
    assert(pmp_bootargs_region_ok(0x1ff00, 0x100, 0x20000));
    assert(!pmp_bootargs_region_ok(0x30000, 0x100, 0x20000));
}

static void test_ioreg(void)
{
    u8 h[0x50] = {0};
    char name[PMP_REGISTER_NAME + 1];

    assert(pmp_tunable_excluded("compatible") && pmp_tunable_excluded("AAPL,phandle"));
    assert(pmp_tunable_excluded("dram-capacity") && pmp_tunable_excluded("name"));
    assert(!pmp_tunable_excluded("soc-device") && !pmp_tunable_excluded("ptd-range"));

    memcpy(h, "soc-device", 10);
    assert(pmp_register_name(h, sizeof(h), name) && !strcmp(name, "soc-device"));
    assert(!pmp_register_name(h, PMP_REGISTER_MIN - 1, name));
    h[3] = '/';
    assert(!pmp_register_name(h, sizeof(h), name));
    memset(h, 'a', PMP_REGISTER_NAME); /* no NUL within 0x30 */
    assert(!pmp_register_name(h, sizeof(h), name));
    memset(h, 0, sizeof(h));
    assert(!pmp_register_name(h, sizeof(h), name)); /* empty */

    struct pmp_budget b = {0, 0};
    assert(!pmp_budget_claim(&b, 0));
    assert(!pmp_budget_claim(&b, PMP_MALLOC_MAX + 1));
    assert(pmp_budget_claim(&b, PMP_MALLOC_MAX) && pmp_budget_claim(&b, PMP_MALLOC_MAX));
    assert(!pmp_budget_claim(&b, 3)); /* total bound */
    pmp_budget_release(&b, PMP_MALLOC_MAX);
    assert(pmp_budget_claim(&b, 0x4000));
    b = (struct pmp_budget){0, 0};
    for (u32 i = 0; i < PMP_ALLOC_COUNT_MAX; i++)
        assert(pmp_budget_claim(&b, 1));
    assert(!pmp_budget_claim(&b, 1)); /* count bound */

    assert(pmp_reply(PMP_OPC_MALLOC + 1, 0xdeadbeef0000ULL) == 0x0013deadbeef0000ULL);
    assert(pmp_reply(0x11, 0xffff000000000001ULL) == 0x0011000000000001ULL);
    assert(pmp_msg_opc(0x0032000012345678ULL | PMP_PM_MARKER) == 0x32);
}

static void test_ps(void)
{
    assert(pmp_ps_active(0xff) && !pmp_ps_active(0x0f) && !pmp_ps_active(0x4f));
    assert(pmp_ps_min_active(0xf0000) && !pmp_ps_min_active(0x40000));
    /* the W1C flags are written as 0, the target stays, MIN becomes active */
    assert(pmp_ps_with_min_active(0x100030f) == 0x10f000f);
    assert(pmp_ps_with_min_active(0x0000030f) == 0x000f000f);
    assert(pmp_ps_with_min_active(0x0004000f) == 0x000f000f);
    assert(pmp_ps_with_min_active(0x100000ff) == 0x100f00ff);
    assert(!strcmp(pmp_ps_names[PMP_PS_DISP_CPU], "DISP_CPU") && pmp_ps_offsets[PMP_PS_DISP_CPU] == 0x10000);
    assert(pmp_ps_offsets[PMP_PS_PMP] == 0x450 && pmp_ps_offsets[PMP_PS_PMS_SRAM] == 0x458);
}

static void test_floor(void)
{
    u8 d[32 * PMP_DEV_SIZE], r[16 * PMP_RANGE_SIZE];
    u32 dn = good_devs(d), rn = good_ranges(r);
    struct pmp_floor_layout l;
    u64 w;

    /* J613 apple,cpu-memory-floor = <0x21 2 0x25 4> */
    const u32 j613[] = {0x21, 2, 0x25, 4};
    assert(pmp_floor_word(j613, 4, &w));
    assert(w == (PMP_FLOOR_VALID | (2ULL << 32) | (4ULL << 48)));
    const u32 bad_cls[] = {0x20, 2}, bad_lvl[] = {0x21, 16}, twice[] = {0x21, 1, 0x21, 2},
              zero[] = {0x21, 0};
    assert(!pmp_floor_word(bad_cls, 2, &w) && !pmp_floor_word(bad_lvl, 2, &w));
    assert(!pmp_floor_word(twice, 4, &w) && !pmp_floor_word(zero, 2, &w));
    assert(!pmp_floor_word(j613, 3, &w) && !pmp_floor_word(j613, 0, &w));

    assert(!pmp_floor_tables(d, dn, r, rn, &l));
    assert(l.cpu_first == 0x20 && l.state_first == 0x10);
    assert(pmp_floor_req_read(&l) == 0x210 && pmp_floor_req_update(&l) == 0x10108);
    assert(pmp_floor_state_read(&l, 0) == 0x100);
    assert(pmp_floor_end(&l) == 0x10110);

    dev(d, 4, 5, 0, "X"); /* PACC1 is optional */
    assert(!pmp_floor_tables(d, dn, r, rn, &l));
    dev(d, 5, 6, 0, "PACC0"); /* named twice */
    assert(pmp_floor_tables(d, dn, r, rn, &l));
    dn = good_devs(d);
    dev(d, 2, 3, 0, "X"); /* no EACC0 */
    assert(pmp_floor_tables(d, dn, r, rn, &l));
    dn = good_devs(d);
    range(r, 5, PMP_RANGE_DVFS, 0x20, 1, "SOC-DEV-DVFS"); /* too few clients */
    assert(pmp_floor_tables(d, dn, r, rn, &l));
    good_ranges(r);
    range(r, 5, PMP_RANGE_DVFS, 0x20, 3, "SOC-DEV-DVFX"); /* other name */
    assert(pmp_floor_tables(d, dn, r, rn, &l));
    good_ranges(r);
    range(r, 2, PMP_RANGE_STATE, 0x10, 3, "DVFS-STATE"); /* too few states */
    assert(pmp_floor_tables(d, dn, r, rn, &l));
    good_ranges(r);
    range(r, 5, PMP_RANGE_DVFS, 0x2000, 3, "SOC-DEV-DVFS"); /* outside the aperture */
    assert(pmp_floor_tables(d, dn, r, rn, &l));
    good_ranges(r);
    range(r, 5, PMP_RANGE_DVFS, 0x100, 3, "SOC-DEV-DVFS"); /* over the request word */
    assert(pmp_floor_tables(d, dn, r, rn, &l));
    good_ranges(r);
    range(r, 6, PMP_RANGE_DVFS, 0x30, 3, "SOC-DEV-DVFS"); /* twice */
    assert(pmp_floor_tables(d, dn, r, rn + PMP_RANGE_SIZE, &l));

    assert(pmp_floor_initial_ok(0) && pmp_floor_initial_ok(PMP_FLOOR_VALID));
    assert(!pmp_floor_initial_ok(w) && !pmp_floor_initial_ok(1));

    assert(pmp_floor_word(j613, 4, &w));
    assert(pmp_floor_confirmed(0x24, w));  /* class 0x25 at 4, class 0x21 at 2 */
    assert(pmp_floor_confirmed(0xff, w));
    assert(!pmp_floor_confirmed(0x23, w)); /* 0x25 below its floor */
    assert(!pmp_floor_confirmed(0x14, w)); /* 0x21 below its floor */
    assert(!pmp_floor_confirmed(0, w));
}

int main(void)
{
    test_uuid();
    test_ranges();
    test_seeds();
    test_bootargs();
    test_ioreg();
    test_ps();
    test_floor();
    printf("pmp_t8122_test: ok\n");
    return 0;
}
