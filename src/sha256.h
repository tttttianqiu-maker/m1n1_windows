/* SPDX-License-Identifier: MIT */

#ifndef SHA256_H
#define SHA256_H

#include <stddef.h>
#include <stdint.h>

/* FIPS 180-4 SHA-256 (host-tested against Python hashlib). */

#define SHA256_SIZE 32

struct sha256_ctx {
    uint32_t h[8];
    uint64_t length; /* bytes hashed so far */
    uint8_t block[64];
    uint32_t used; /* bytes in block */
};

void sha256_init(struct sha256_ctx *ctx);
void sha256_update(struct sha256_ctx *ctx, const void *data, size_t len);
/* Writes the digest and wipes the context. */
void sha256_final(struct sha256_ctx *ctx, uint8_t out[SHA256_SIZE]);
void sha256(const void *data, size_t len, uint8_t out[SHA256_SIZE]);

#endif
