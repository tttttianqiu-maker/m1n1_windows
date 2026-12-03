/* SPDX-License-Identifier: MIT */

#ifndef HV_ADT_EDIT_H
#define HV_ADT_EDIT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Self-contained editor for an Apple device tree held in a caller-owned
 * buffer (the guest copy at the layout's ADT address).
 *
 * m1n1's adt_*() accessors (rust/src/adt.rs) work on the tree they are given
 * but can only overwrite a property of the same size in place; they cannot
 * add, grow, shrink or delete. This
 * module does what the Python proxyclient ADT class does for the assisted
 * launch (setup_adt(), load_raw()), on an explicit buffer, with every offset
 * bounds-checked against the buffer and every growth checked against the
 * capacity (the guest ADT window is align(devtree_size) bytes; the
 * TrustCache follows it).
 *
 * Format: node = {u32 property_count, u32 child_count}, then the properties,
 * then the child nodes. Property = {char name[32], u32 size, value padded to
 * 4 bytes}; bit 31 of size marks a template and is not part of the length.
 * A node's name is its "name" property; the root is "device-tree".
 */

#define HV_ADT_EDIT_NAME_LEN 32
#define HV_ADT_EDIT_NONE     UINT32_MAX

struct hv_adt_edit {
    uint8_t *data;
    uint32_t size;
    uint32_t capacity;
};

/* Validates the whole tree (every node and property inside size). */
bool hv_adt_edit_init(struct hv_adt_edit *ed, void *data, uint32_t size, uint32_t capacity);

/* Node offset of an absolute path ("/", "/chosen/memory-map"), or
 * HV_ADT_EDIT_NONE. *parent (optional) receives the parent's offset. */
uint32_t hv_adt_edit_find(const struct hv_adt_edit *ed, const char *path, uint32_t *parent);

uint32_t hv_adt_edit_child_count(const struct hv_adt_edit *ed, uint32_t node);
/* Offset of the index-th child of node, or HV_ADT_EDIT_NONE. */
uint32_t hv_adt_edit_child(const struct hv_adt_edit *ed, uint32_t node, uint32_t index);

const void *hv_adt_edit_getprop(const struct hv_adt_edit *ed, uint32_t node, const char *name,
                                uint32_t *len);
/* Replace (with resize) or append a property. Fails without changing the
 * tree if the result would not fit in the capacity. Node offsets after the
 * edit point move; look nodes up again after a successful call. */
bool hv_adt_edit_setprop(struct hv_adt_edit *ed, uint32_t node, const char *name,
                         const void *value, uint32_t len);
/* Remove the node at path and its subtree; false if absent. */
bool hv_adt_edit_delete_node(struct hv_adt_edit *ed, const char *path);

/* Append a suffix to a NUL-terminated string property (Python "+="). */
bool hv_adt_edit_append_string(struct hv_adt_edit *ed, uint32_t node, const char *name,
                               const char *prefix, const char *suffix);

/* proxyclient load_raw() remove_oslog(): drop "__OS_LOG" from segment-names
 * ("a;b;c") and its 32-byte entry from segment-ranges. Returns 1 if removed,
 * 0 if not present, -1 on a malformed node or no room. */
int hv_adt_edit_remove_segment(struct hv_adt_edit *ed, uint32_t node, const char *segment);

#endif
