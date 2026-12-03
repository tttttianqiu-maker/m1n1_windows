/* SPDX-License-Identifier: MIT */

#ifndef HEAPBLOCK_H
#define HEAPBLOCK_H

#include "types.h"

void heapblock_init(void);

void *heapblock_alloc(size_t size);
void *heapblock_alloc_aligned(size_t size, size_t align);
/* Current top of the heap, without allocating or aligning anything. */
void *heapblock_peek(void);

#endif
