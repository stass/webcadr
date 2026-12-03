/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * SHA-256 (FIPS 180-4), freestanding: it uses no C library, so the Wasm
 * core can check a state image's digest (design.md section 10.3). A
 * context hashes a message given in any number of pieces; lm_sha256()
 * hashes one buffer.
 */

#ifndef LM_SHA256_H
#define LM_SHA256_H

#include <stddef.h>
#include <stdint.h>

#define LM_SHA256_BYTES 32u
#define LM_SHA256_BLOCK_BYTES 64u

typedef struct lm_sha256 {
	uint32_t h[8];                        /* the chaining value */
	uint64_t length;                      /* message bytes so far */
	uint8_t block[LM_SHA256_BLOCK_BYTES]; /* the partial block */
	uint32_t used;                        /* bytes in block */
} lm_sha256_t;

void lm_sha256_init(lm_sha256_t *ctx);
void lm_sha256_update(lm_sha256_t *ctx, const void *data, size_t size);
/* Writes the digest and leaves ctx unusable until the next init. */
void lm_sha256_final(lm_sha256_t *ctx, uint8_t digest[LM_SHA256_BYTES]);

void lm_sha256(const void *data, size_t size, uint8_t digest[LM_SHA256_BYTES]);

#endif
