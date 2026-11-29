/* SPDX-License-Identifier: MIT */

#include "hv_adt_edit.h"

#include <string.h>

#define PROP_HDR      (HV_ADT_EDIT_NAME_LEN + 4u)
#define NODE_HDR      8u
#define LEN_MASK      0x7fffffffu
#define MAX_PROP_LEN  (1u << 20) /* same 1 MiB sanity limit as rust/src/adt.rs */
#define MAX_DEPTH     16
#define ALIGN4(x)     (((x) + 3u) & ~3u)

static size_t bounded_len(const char *s, size_t max)
{
    const char *nul = memchr(s, '\0', max);
    return nul ? (size_t)(nul - s) : max;
}

static uint32_t rd32(const struct hv_adt_edit *ed, uint32_t off)
{
    uint32_t v;
    memcpy(&v, ed->data + off, sizeof(v));
    return v;
}

static void wr32(struct hv_adt_edit *ed, uint32_t off, uint32_t v)
{
    memcpy(ed->data + off, &v, sizeof(v));
}

/* Total bytes of the property at off, or 0 if it does not fit. */
static uint32_t prop_span(const struct hv_adt_edit *ed, uint32_t off)
{
    uint32_t len;

    if (off > ed->size || ed->size - off < PROP_HDR)
        return 0;
    len = rd32(ed, off + HV_ADT_EDIT_NAME_LEN) & LEN_MASK;
    if (len > MAX_PROP_LEN || ed->size - off - PROP_HDR < ALIGN4(len))
        return 0;
    return PROP_HDR + ALIGN4(len);
}

/* Offset just past the node's own properties (= its first child). */
static uint32_t props_end(const struct hv_adt_edit *ed, uint32_t node)
{
    uint32_t count, off;

    if (node > ed->size || ed->size - node < NODE_HDR)
        return HV_ADT_EDIT_NONE;
    count = rd32(ed, node);
    off = node + NODE_HDR;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t span = prop_span(ed, off);
        if (!span)
            return HV_ADT_EDIT_NONE;
        off += span;
    }
    return off;
}

/* Offset just past the node and its subtree. */
static uint32_t node_end_depth(const struct hv_adt_edit *ed, uint32_t node, int depth)
{
    uint32_t off, children;

    if (depth > MAX_DEPTH)
        return HV_ADT_EDIT_NONE;
    off = props_end(ed, node);
    if (off == HV_ADT_EDIT_NONE)
        return off;
    children = rd32(ed, node + 4);
    for (uint32_t i = 0; i < children; i++) {
        off = node_end_depth(ed, off, depth + 1);
        if (off == HV_ADT_EDIT_NONE)
            return off;
    }
    return off;
}

static uint32_t node_end(const struct hv_adt_edit *ed, uint32_t node)
{
    return node_end_depth(ed, node, 0);
}

/* Property offset by name within node, or NONE. */
static uint32_t find_prop(const struct hv_adt_edit *ed, uint32_t node, const char *name)
{
    uint32_t count, off;

    if (node > ed->size || ed->size - node < NODE_HDR)
        return HV_ADT_EDIT_NONE;
    count = rd32(ed, node);
    off = node + NODE_HDR;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t span = prop_span(ed, off);
        if (!span)
            return HV_ADT_EDIT_NONE;
        if (strncmp((const char *)ed->data + off, name, HV_ADT_EDIT_NAME_LEN) == 0)
            return off;
        off += span;
    }
    return HV_ADT_EDIT_NONE;
}

bool hv_adt_edit_init(struct hv_adt_edit *ed, void *data, uint32_t size, uint32_t capacity)
{
    if (!ed || !data || size < NODE_HDR || capacity < size)
        return false;
    ed->data = data;
    ed->size = size;
    ed->capacity = capacity;
    return node_end(ed, 0) != HV_ADT_EDIT_NONE && node_end(ed, 0) <= size;
}

uint32_t hv_adt_edit_child_count(const struct hv_adt_edit *ed, uint32_t node)
{
    if (node > ed->size || ed->size - node < NODE_HDR)
        return 0;
    return rd32(ed, node + 4);
}

uint32_t hv_adt_edit_child(const struct hv_adt_edit *ed, uint32_t node, uint32_t index)
{
    uint32_t off;

    if (index >= hv_adt_edit_child_count(ed, node))
        return HV_ADT_EDIT_NONE;
    off = props_end(ed, node);
    for (uint32_t i = 0; i < index && off != HV_ADT_EDIT_NONE; i++)
        off = node_end(ed, off);
    return off;
}

static bool node_named(const struct hv_adt_edit *ed, uint32_t node, const char *name,
                       size_t name_len)
{
    uint32_t len = 0;
    const char *value = hv_adt_edit_getprop(ed, node, "name", &len);

    if (!value || name_len >= len)
        return false;
    return memcmp(value, name, name_len) == 0 && value[name_len] == '\0';
}

uint32_t hv_adt_edit_find(const struct hv_adt_edit *ed, const char *path, uint32_t *parent)
{
    uint32_t node = 0, up = HV_ADT_EDIT_NONE;

    if (!ed || !path || path[0] != '/')
        return HV_ADT_EDIT_NONE;
    while (*path) {
        const char *seg, *end;
        uint32_t count, child;
        bool found = false;

        while (*path == '/')
            path++;
        if (!*path)
            break;
        seg = path;
        end = strchr(seg, '/');
        if (!end)
            end = seg + strlen(seg);
        count = hv_adt_edit_child_count(ed, node);
        child = props_end(ed, node);
        for (uint32_t i = 0; i < count && child != HV_ADT_EDIT_NONE; i++) {
            if (node_named(ed, child, seg, (size_t)(end - seg))) {
                found = true;
                break;
            }
            child = node_end(ed, child);
        }
        if (!found)
            return HV_ADT_EDIT_NONE;
        up = node;
        node = child;
        path = end;
    }
    if (parent)
        *parent = up;
    return node;
}

const void *hv_adt_edit_getprop(const struct hv_adt_edit *ed, uint32_t node, const char *name,
                                uint32_t *len)
{
    uint32_t off = find_prop(ed, node, name);

    if (off == HV_ADT_EDIT_NONE)
        return NULL;
    if (len)
        *len = rd32(ed, off + HV_ADT_EDIT_NAME_LEN) & LEN_MASK;
    return ed->data + off + PROP_HDR;
}

/* Move [at, size) by delta (positive grows). Caller checked capacity. */
static void shift_tail(struct hv_adt_edit *ed, uint32_t at, int64_t delta)
{
    memmove(ed->data + (int64_t)at + delta, ed->data + at, ed->size - at);
    ed->size = (uint32_t)((int64_t)ed->size + delta);
}

bool hv_adt_edit_setprop(struct hv_adt_edit *ed, uint32_t node, const char *name,
                         const void *value, uint32_t len)
{
    uint32_t off, old_span, new_span = PROP_HDR + ALIGN4(len);
    size_t name_len;

    if (!ed || !name || (len && !value) || len > MAX_PROP_LEN)
        return false;
    name_len = strlen(name);
    if (!name_len || name_len >= HV_ADT_EDIT_NAME_LEN)
        return false;
    off = find_prop(ed, node, name);
    if (off == HV_ADT_EDIT_NONE) {
        off = props_end(ed, node);
        if (off == HV_ADT_EDIT_NONE || ed->capacity - ed->size < new_span)
            return false;
        shift_tail(ed, off, new_span);
        memset(ed->data + off, 0, new_span);
        memcpy(ed->data + off, name, name_len);
        wr32(ed, node, rd32(ed, node) + 1);
    } else {
        old_span = prop_span(ed, off);
        if (new_span > old_span && ed->capacity - ed->size < new_span - old_span)
            return false;
        if (new_span != old_span)
            shift_tail(ed, off + old_span, (int64_t)new_span - (int64_t)old_span);
        memset(ed->data + off + PROP_HDR, 0, new_span - PROP_HDR);
    }
    wr32(ed, off + HV_ADT_EDIT_NAME_LEN, len);
    if (len)
        memcpy(ed->data + off + PROP_HDR, value, len);
    return true;
}

bool hv_adt_edit_delete_node(struct hv_adt_edit *ed, const char *path)
{
    uint32_t parent, node, end;

    if (!ed)
        return false;
    node = hv_adt_edit_find(ed, path, &parent);
    if (node == HV_ADT_EDIT_NONE || parent == HV_ADT_EDIT_NONE)
        return false;
    end = node_end(ed, node);
    if (end == HV_ADT_EDIT_NONE)
        return false;
    memmove(ed->data + node, ed->data + end, ed->size - end);
    ed->size -= end - node;
    wr32(ed, parent + 4, rd32(ed, parent + 4) - 1);
    return true;
}

bool hv_adt_edit_append_string(struct hv_adt_edit *ed, uint32_t node, const char *name,
                               const char *prefix, const char *suffix)
{
    char buffer[256];
    uint32_t len = 0, used;
    const char *old = hv_adt_edit_getprop(ed, node, name, &len);
    size_t old_len;
    size_t prefix_len = prefix ? strlen(prefix) : 0;
    size_t suffix_len = suffix ? strlen(suffix) : 0;

    if (!old)
        return false;
    old_len = bounded_len(old, len);
    if (prefix_len + old_len + suffix_len + 1 > sizeof(buffer))
        return false;
    if (prefix_len)
        memcpy(buffer, prefix, prefix_len);
    memcpy(buffer + prefix_len, old, old_len);
    if (suffix_len)
        memcpy(buffer + prefix_len + old_len, suffix, suffix_len);
    used = (uint32_t)(prefix_len + old_len + suffix_len);
    buffer[used++] = '\0';
    return hv_adt_edit_setprop(ed, node, name, buffer, used);
}

int hv_adt_edit_remove_segment(struct hv_adt_edit *ed, uint32_t node, const char *segment)
{
    char names[512], out[512];
    uint8_t ranges[32 * 32];
    uint32_t names_len = 0, ranges_len = 0, index = 0, out_len = 0;
    const char *names_value = hv_adt_edit_getprop(ed, node, "segment-names", &names_len);
    const uint8_t *ranges_value;
    size_t segment_len = strlen(segment), used;
    int found = -1;

    if (!names_value)
        return 0;
    used = bounded_len(names_value, names_len);
    if (used >= sizeof(names))
        return -1;
    memcpy(names, names_value, used);
    names[used] = '\0';

    for (const char *p = names; ; index++) {
        const char *end = strchr(p, ';');
        size_t len = end ? (size_t)(end - p) : strlen(p);

        if (found < 0 && len == segment_len && memcmp(p, segment, len) == 0) {
            found = (int)index;
        } else {
            if (out_len)
                out[out_len++] = ';';
            memcpy(out + out_len, p, len);
            out_len += (uint32_t)len;
        }
        if (!end)
            break;
        p = end + 1;
    }
    if (found < 0)
        return 0;
    out[out_len++] = '\0';

    ranges_value = hv_adt_edit_getprop(ed, node, "segment-ranges", &ranges_len);
    if (!ranges_value || ranges_len > sizeof(ranges) || ranges_len < 32u * (uint32_t)(found + 1))
        return -1;
    /* Python slices: ranges[:idx*32] + ranges[idx*32+32:]. */
    memcpy(ranges, ranges_value, 32u * (uint32_t)found);
    memcpy(ranges + 32u * (uint32_t)found, ranges_value + 32u * (uint32_t)(found + 1),
           ranges_len - 32u * (uint32_t)(found + 1));
    /* Shrinking setprops always fit; do ranges first so a failure leaves
     * names and ranges consistent. */
    if (!hv_adt_edit_setprop(ed, node, "segment-ranges", ranges, ranges_len - 32u))
        return -1;
    if (!hv_adt_edit_setprop(ed, node, "segment-names", out, out_len))
        return -1;
    return 1;
}
