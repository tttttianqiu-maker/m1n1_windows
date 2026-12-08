/* SPDX-License-Identifier: MIT */
/*
 * T8122 PMP start: parsing and validation (no hardware access). Sources: pmp_t8122.h.
 */
#include "pmp_t8122.h"

#ifdef PMP_T8122_HOST_TEST
#include <string.h>
#else
#include "string.h"
#endif

const char *const pmp_ps_names[PMP_PS_COUNT] = {
    [PMP_PS_PMP] = "PMP",           [PMP_PS_PMS_SRAM] = "PMS_SRAM",
    [PMP_PS_DISP_SYS] = "DISP_SYS", [PMP_PS_DISP_FE] = "DISP_FE",
    [PMP_PS_DISP_CPU] = "DISP_CPU",
};

/* Offsets in the first PMGR register block (Aurora Linux t8122-pmgr.dtsi ps_* reg) */
const u32 pmp_ps_offsets[PMP_PS_COUNT] = {
    [PMP_PS_PMP] = 0x450,      [PMP_PS_PMS_SRAM] = 0x458, [PMP_PS_DISP_SYS] = 0x1d8,
    [PMP_PS_DISP_FE] = 0x208, [PMP_PS_DISP_CPU] = 0x10000,
};

/*
 * T8122 PMP images (display-gate.c): the support is written for these, and an image whose
 * PTD or soc-device layout differs is refused by the table checks as well.
 */
static const struct {
    const char *uuid;
    const char *name;
} pmp_images[] = {
    {"3B18C886-4C70-349B-B1C4-70F35DE2C5CD", "macOS 14.x"},
    {"EFD60284-7C58-33A9-8522-CB3366AF6040", "macOS 26.6 (25G83)"},
    {"C6CCB960-AC83-34A2-9493-C3131BD5AE4B", "macOS 27.2 (26B123)"},
};

u32 pmp_le32(const u8 *p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

u64 pmp_le64(const u8 *p)
{
    return pmp_le32(p) | ((u64)pmp_le32(p + 4) << 32);
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

int pmp_uuid_parse(const char *s, u32 len, u8 out[16])
{
    static const u8 at[16] = {0, 2, 4, 6, 9, 11, 14, 16, 19, 21, 24, 26, 28, 30, 32, 34};

    if (!s || len < 36 || len > 37 || (len == 37 && s[36]))
        return -1;
    if (s[8] != '-' || s[13] != '-' || s[18] != '-' || s[23] != '-')
        return -1;
    for (int i = 0; i < 16; i++) {
        int hi = hexval(s[at[i]]), lo = hexval(s[at[i] + 1]);
        if (hi < 0 || lo < 0)
            return -1;
        out[i] = (u8)((hi << 4) | lo);
    }
    return 0;
}

void pmp_uuid_from_words(const u32 w[4], u8 out[16])
{
    for (int i = 0; i < 4; i++)
        for (int k = 0; k < 4; k++)
            out[4 * i + k] = (u8)(w[i] >> (8 * k));
}

void pmp_uuid_text(const u8 b[16], char out[37])
{
    static const char hex[] = "0123456789ABCDEF";
    char *p = out;

    for (int i = 0; i < 16; i++) {
        if (i == 4 || i == 6 || i == 8 || i == 10)
            *p++ = '-';
        *p++ = hex[b[i] >> 4];
        *p++ = hex[b[i] & 0xf];
    }
    *p = '\0';
}

const char *pmp_uuid_known(const u8 b[16])
{
    for (u32 i = 0; i < sizeof(pmp_images) / sizeof(pmp_images[0]); i++) {
        u8 want[16];
        if (!pmp_uuid_parse(pmp_images[i].uuid, 36, want) && !memcmp(want, b, 16))
            return pmp_images[i].name;
    }
    return NULL;
}

const char *pmp_check_ranges(const u8 *t, u32 len, struct pmp_ptd_layout *out)
{
    static const u32 ids[3] = {PMP_RANGE_STATUS, PMP_RANGE_REQ, PMP_RANGE_ACK};
    u64 base[3] = {0, 0, 0};
    u32 found = 0;

    if (!t || !len || len % PMP_RANGE_SIZE)
        return "ptd-range missing or not 32-byte records";
    for (u32 pos = 0; pos < len; pos += PMP_RANGE_SIZE) {
        u32 id = pmp_le32(t + pos);
        for (int i = 0; i < 3; i++) {
            if (id != ids[i])
                continue;
            if (found & (1u << i))
                return "ptd-range names a status/request/ack range twice";
            if (!pmp_le32(t + pos + PMP_RANGE_COUNT))
                return "ptd-range status/request/ack range has count 0";
            base[i] = pmp_le32(t + pos + PMP_RANGE_BASE);
            found |= 1u << i;
        }
    }
    if (found != 7)
        return "ptd-range lacks the status, request or ack range";
    if (base[0] * 16 != PMP_T8122_STATUS)
        return "PMP-STATUS is not at PTD +0x10";
    if (base[1] * 16 != PMP_T8122_REQ_READ || PMP_PTD_UPDATE_BASE + base[1] * 8 != PMP_T8122_REQ_WRITE)
        return "SOC-DEV-PS-REQ is not at PTD +0x1000 / +0x10800";
    if (base[2] * 16 != PMP_T8122_ACK)
        return "SOC-DEV-PS-ACK is not at PTD +0x1080";
    out->status = PMP_T8122_STATUS;
    out->req_read = PMP_T8122_REQ_READ;
    out->req_write = PMP_T8122_REQ_WRITE;
    out->ack = PMP_T8122_ACK;
    return NULL;
}

int pmp_record_of_id(const u8 *t, u32 len, u32 id)
{
    int found = -1;

    if (!t || !len || len % PMP_DEV_SIZE || !id)
        return -1;
    for (u32 pos = 0; pos < len; pos += PMP_DEV_SIZE) {
        if (pmp_le32(t + pos) != id)
            continue;
        if (found >= 0)
            return -1;
        found = (int)(pos / PMP_DEV_SIZE);
    }
    return found;
}

static bool name_is(const u8 *rec, const char *name)
{
    char want[8] = {0};
    for (u32 i = 0; i < sizeof(want) && name[i]; i++)
        want[i] = name[i];
    return !memcmp(rec + PMP_DEV_NAME, want, sizeof(want));
}

const char *pmp_check_seeds(const u8 *t, u32 len, struct pmp_seeds *out)
{
    if (!t || !len || len % PMP_DEV_SIZE)
        return "soc-device missing or not 0x7c-byte records";
    int disp = pmp_record_of_id(t, len, PMP_DEV_ID_DISP);
    int ans = pmp_record_of_id(t, len, PMP_DEV_ID_ANS);
    if (disp < 0 || ans < 0)
        return "soc-device has no single DISP (id 8) or ANS (id 18) record";
    if (disp > 63 || ans > 63)
        return "DISP or ANS record index above 63";
    const u8 *d = t + (u32)disp * PMP_DEV_SIZE, *a = t + (u32)ans * PMP_DEV_SIZE;
    if (!name_is(d, "DISP") || !name_is(a, "ANS"))
        return "soc-device id 8 / 18 are not named DISP / ANS";
    if (!(pmp_le32(d + PMP_DEV_FLAGS) & PMP_DEV_ACK))
        return "DISP record is not acknowledged";
    if (pmp_le32(a + PMP_DEV_FLAGS) & PMP_DEV_ACK)
        return "ANS record is acknowledged (this code expects it not to be)";
    out->disp_record = disp;
    out->ans_record = ans;
    out->seed = (1ULL << disp) | (1ULL << ans);
    out->startup_ack = 1ULL << disp;
    return NULL;
}

bool pmp_bootargs_region_ok(u32 off, u32 size, u64 sram_size)
{
    /* Linux pmp_bootargs.rs region_valid(), plus: outside the header, and a sane size */
    return size >= PMP_BOOTARGS_MIN && size <= PMP_BOOTARGS_MAX && off >= PMP_SRAM_HEADER_END &&
           (u64)off <= sram_size && (u64)size <= sram_size - off;
}

/* Walks the records; calls @fn on each. Returns false unless they end exactly at @len. */
static bool walk(const u8 *b, u32 len, bool (*fn)(u32 key, u32 size, u32 pos, void *ctx),
                 void *ctx)
{
    u32 pos = 0;

    if (!b || !len)
        return false;
    while (pos < len) {
        if (len - pos < 8)
            return false;
        u32 key = pmp_le32(b + pos), size = pmp_le32(b + pos + 4);
        if (size > len - pos - 8)
            return false;
        if (fn && !fn(key, size, pos + 8, ctx))
            return false;
        pos += 8 + size;
    }
    return true;
}

static bool check_one(u32 key, u32 size, u32 pos, void *ctx)
{
    u32 *found = ctx;
    (void)pos;
    if (key == PMP_KEY_BDID || key == PMP_KEY_DVID) {
        if (!size || size > 8)
            return false;
        *found |= key == PMP_KEY_BDID ? 1 : 2;
    }
    return true;
}

const char *pmp_bootargs_check(const u8 *b, u32 len)
{
    u32 found = 0;

    if (!walk(b, len, check_one, &found))
        return "boot arguments do not parse as packed records to the end";
    if (found != 3)
        return "boot arguments lack BDID or DVID";
    return NULL;
}

struct patch_ctx {
    u8 *b;
    const struct pmp_bootarg *p;
    u32 n;
    bool write;
};

static bool patch_one(u32 key, u32 size, u32 pos, void *ctx)
{
    struct patch_ctx *c = ctx;
    for (u32 i = 0; i < c->n; i++) {
        if (c->p[i].key != key)
            continue;
        if (!size || size > 8)
            return false;
        if (c->write)
            for (u32 k = 0; k < size; k++)
                c->b[pos + k] = k < 4 ? (u8)(c->p[i].value >> (8 * k)) : 0;
        break; /* the first patch for a key wins, as in Linux pmp_bootargs.rs */
    }
    return true;
}

int pmp_bootargs_patch(u8 *b, u32 len, const struct pmp_bootarg *p, u32 n)
{
    struct patch_ctx c = {b, p, n, false};

    if (pmp_bootargs_check(b, len))
        return -1;
    if (!walk(b, len, patch_one, &c))
        return -1;
    c.write = true;
    return walk(b, len, patch_one, &c) ? 0 : -1;
}

struct get_ctx {
    const u8 *b;
    u32 key;
    u64 *val;
    bool found;
};

static bool get_one(u32 key, u32 size, u32 pos, void *ctx)
{
    struct get_ctx *c = ctx;
    if (key != c->key || c->found || !size || size > 8)
        return true;
    u64 v = 0;
    for (u32 k = 0; k < size; k++)
        v |= (u64)c->b[pos + k] << (8 * k);
    *c->val = v;
    c->found = true;
    return true;
}

int pmp_bootargs_get(const u8 *b, u32 len, u32 key, u64 *val)
{
    struct get_ctx c = {b, key, val, false};
    if (!walk(b, len, get_one, &c) || !c.found)
        return -1;
    return 0;
}

bool pmp_tunable_excluded(const char *name)
{
    static const char *const excluded[] = {
        "compatible",    "AAPL,phandle",   "region-base", "region-size",
        "segment-names", "segment-ranges", "pre-loaded",  "firmware-name",
        "dram-capacity", "coredump-enable", "name",
    };
    for (u32 i = 0; i < sizeof(excluded) / sizeof(excluded[0]); i++)
        if (!strcmp(name, excluded[i]))
            return true;
    return false;
}

bool pmp_register_name(const u8 *hdr, u32 len, char out[PMP_REGISTER_NAME + 1])
{
    u32 n = 0;

    if (!hdr || len < PMP_REGISTER_MIN)
        return false;
    while (n < PMP_REGISTER_NAME && hdr[n])
        n++;
    if (!n || n == PMP_REGISTER_NAME)
        return false;
    for (u32 i = 0; i < n; i++) {
        if (hdr[i] < 0x21 || hdr[i] > 0x7e || hdr[i] == '/')
            return false;
        out[i] = (char)hdr[i];
    }
    out[n] = '\0';
    return true;
}

bool pmp_budget_claim(struct pmp_budget *b, u64 size)
{
    if (!size || size > PMP_MALLOC_MAX || b->count >= PMP_ALLOC_COUNT_MAX ||
        size > PMP_ALLOC_BYTES_MAX - b->bytes)
        return false;
    b->count++;
    b->bytes += size;
    return true;
}

void pmp_budget_release(struct pmp_budget *b, u64 size)
{
    b->count = b->count ? b->count - 1 : 0;
    b->bytes = b->bytes > size ? b->bytes - size : 0;
}

u64 pmp_reply(u32 opc, u64 payload)
{
    return ((u64)(opc & 0xff) << PMP_OPC_SHIFT) | (payload & PMP_MSG_IOVA_MASK);
}

u32 pmp_msg_opc(u64 msg)
{
    return (u32)((msg >> PMP_OPC_SHIFT) & 0xff);
}

bool pmp_ps_active(u32 v)
{
    return ((v >> PMP_PS_ACTUAL_SHIFT) & 0xf) == PMP_PS_ACTIVE;
}

bool pmp_ps_min_active(u32 v)
{
    return ((v & PMP_PS_MIN_MASK) >> PMP_PS_MIN_SHIFT) == PMP_PS_ACTIVE;
}

/* Linux regmap_update_bits(FLAGS | PS_MIN, PS_MIN = active): the W1C flags written as 0 */
u32 pmp_ps_with_min_active(u32 v)
{
    return (v & ~(PMP_PS_FLAGS | PMP_PS_MIN_MASK)) | (PMP_PS_ACTIVE << PMP_PS_MIN_SHIFT);
}

static u32 name_count(const u8 *t, u32 len, const char *name)
{
    u32 found = 0;
    for (u32 pos = 0; pos + PMP_DEV_SIZE <= len; pos += PMP_DEV_SIZE)
        if (name_is(t + pos, name))
            found++;
    return found;
}

static bool range_find(const u8 *t, u32 len, u32 id, const char *name, u32 minimum, u32 *base)
{
    char want[16] = {0};
    u32 found = 0;

    for (u32 i = 0; i < sizeof(want) && name[i]; i++)
        want[i] = name[i];
    for (u32 pos = 0; pos + PMP_RANGE_SIZE <= len; pos += PMP_RANGE_SIZE) {
        if (pmp_le32(t + pos) != id)
            continue;
        if (++found != 1 || memcmp(t + pos + PMP_RANGE_NAME, want, sizeof(want)) ||
            pmp_le32(t + pos + PMP_RANGE_COUNT) < minimum)
            return false;
        *base = pmp_le32(t + pos + PMP_RANGE_BASE);
    }
    return found == 1;
}

u64 pmp_floor_req_read(const struct pmp_floor_layout *l)
{
    return (u64)(l->cpu_first + PMP_FLOOR_PACC0) * 16;
}

u64 pmp_floor_req_update(const struct pmp_floor_layout *l)
{
    return PMP_PTD_UPDATE_BASE + (u64)(l->cpu_first + PMP_FLOOR_PACC0) * 8;
}

u64 pmp_floor_state_read(const struct pmp_floor_layout *l, u32 i)
{
    return (u64)(l->state_first + i) * 16;
}

u64 pmp_floor_end(const struct pmp_floor_layout *l)
{
    u64 a = pmp_floor_req_update(l) + 8, b = pmp_floor_req_read(l) + 8;
    u64 c = pmp_floor_state_read(l, 2 * PMP_FLOOR_CLIENTS - 1) + 8;
    u64 m = a > b ? a : b;
    return m > c ? m : c;
}

const char *pmp_floor_tables(const u8 *dev, u32 dlen, const u8 *rng, u32 rlen,
                             struct pmp_floor_layout *out)
{
    struct pmp_floor_layout l = {0, 0};

    if (!dev || !dlen || dlen % PMP_DEV_SIZE)
        return "soc-device table size";
    if (name_count(dev, dlen, "EACC0") != 1 || name_count(dev, dlen, "PACC0") != 1)
        return "CPU clients EACC0/PACC0 not named once";
    if (!rng || !rlen || rlen % PMP_RANGE_SIZE)
        return "ptd-range table size";
    if (!range_find(rng, rlen, PMP_RANGE_DVFS, "SOC-DEV-DVFS", PMP_FLOOR_CLIENTS, &l.cpu_first))
        return "SOC-DEV-DVFS range";
    if (!range_find(rng, rlen, PMP_RANGE_STATE, "DVFS-STATE", 2 * PMP_FLOOR_CLIENTS,
                    &l.state_first))
        return "DVFS-STATE range";
    if (l.cpu_first > 0x100000 || l.state_first > 0x100000)
        return "ptd-range base out of range";
    if (pmp_floor_end(&l) > PMP_T8122_PTD_SIZE)
        return "floor entries outside the PTD aperture";
    /* never the status/request/ack words the start uses */
    if (pmp_floor_req_read(&l) < PMP_T8122_ACK + 8 && pmp_floor_req_read(&l) + 8 > PMP_T8122_REQ_READ)
        return "floor entry overlaps the request/ack words";
    *out = l;
    return NULL;
}

bool pmp_floor_word(const u32 *cells, u32 n, u64 *word)
{
    u64 w = PMP_FLOOR_VALID;
    u32 seen = 0;

    if (!cells || !word || !n || n % 2 || n > 2 * (PMP_FLOOR_CLASS_LAST - PMP_FLOOR_CLASS_FIRST + 1))
        return false;
    for (u32 i = 0; i < n; i += 2) {
        u32 cls = cells[i], level = cells[i + 1];
        if (cls < PMP_FLOOR_CLASS_FIRST || cls > PMP_FLOOR_CLASS_LAST || level > 0xf ||
            (seen & (1u << (cls - PMP_FLOOR_CLASS_FIRST))))
            return false;
        seen |= 1u << (cls - PMP_FLOOR_CLASS_FIRST);
        w |= (u64)level << (32 + 4 * (cls - PMP_FLOOR_CLASS_FIRST));
    }
    if (w == PMP_FLOOR_VALID)
        return false;
    *word = w;
    return true;
}

bool pmp_floor_initial_ok(u64 word)
{
    return word == 0 || word == PMP_FLOOR_VALID;
}

static u32 floor_level(u64 word, u32 cls)
{
    return (u32)((word >> (32 + 4 * (cls - PMP_FLOOR_CLASS_FIRST))) & 0xf);
}

/* J613: DVFS-STATE[0] bits 3:0 follow class 0x25, bits 7:4 class 0x21 (pmp-floor-gov.h) */
bool pmp_floor_confirmed(u64 resp, u64 word)
{
    return (resp & 0xf) >= floor_level(word, 0x25) && ((resp >> 4) & 0xf) >= floor_level(word, 0x21);
}
