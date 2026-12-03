/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* SHA-256 as FIPS 180-4 section 6.2 defines it; see lm/sha256.h. */

#include "lm/sha256.h"

/* The round constants, FIPS 180-4 section 4.2.2. */
static const uint32_t k[64] = {
	0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
	0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
	0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
	0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
	0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
	0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
	0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
	0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
	0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
	0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
	0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
	0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
	0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
	0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
	0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
	0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

static uint32_t
rotr(uint32_t x, unsigned n)
{
	return (x >> n) | (x << (32u - n));
}

/* Processes one 64-byte block (FIPS 180-4 section 6.2.2). */
static void
compress(uint32_t h[8], const uint8_t block[LM_SHA256_BLOCK_BYTES])
{
	uint32_t w[64];
	uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
	uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];

	for (unsigned t = 0; t < 16; t++)
		w[t] = (uint32_t)block[4 * t] << 24 |
		    (uint32_t)block[4 * t + 1] << 16 |
		    (uint32_t)block[4 * t + 2] << 8 | (uint32_t)block[4 * t + 3];
	for (unsigned t = 16; t < 64; t++) {
		uint32_t s0 = rotr(w[t - 15], 7) ^ rotr(w[t - 15], 18) ^
		    (w[t - 15] >> 3);
		uint32_t s1 = rotr(w[t - 2], 17) ^ rotr(w[t - 2], 19) ^
		    (w[t - 2] >> 10);

		w[t] = w[t - 16] + s0 + w[t - 7] + s1;
	}
	for (unsigned t = 0; t < 64; t++) {
		uint32_t t1 = hh + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) +
		    ((e & f) ^ (~e & g)) + k[t] + w[t];
		uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) +
		    ((a & b) ^ (a & c) ^ (b & c));

		hh = g;
		g = f;
		f = e;
		e = d + t1;
		d = c;
		c = b;
		b = a;
		a = t1 + t2;
	}
	h[0] += a;
	h[1] += b;
	h[2] += c;
	h[3] += d;
	h[4] += e;
	h[5] += f;
	h[6] += g;
	h[7] += hh;
}

void
lm_sha256_init(lm_sha256_t *ctx)
{
	/* The initial hash value, FIPS 180-4 section 5.3.3. */
	static const uint32_t h0[8] = {
		0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
		0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
	};

	for (unsigned i = 0; i < 8; i++)
		ctx->h[i] = h0[i];
	ctx->length = 0;
	ctx->used = 0;
}

void
lm_sha256_update(lm_sha256_t *ctx, const void *data, size_t size)
{
	const uint8_t *p = data;

	ctx->length += size;
	while (size > 0) {
		if (ctx->used == 0 && size >= LM_SHA256_BLOCK_BYTES) {
			compress(ctx->h, p);
			p += LM_SHA256_BLOCK_BYTES;
			size -= LM_SHA256_BLOCK_BYTES;
			continue;
		}
		ctx->block[ctx->used++] = *p++;
		size--;
		if (ctx->used == LM_SHA256_BLOCK_BYTES) {
			compress(ctx->h, ctx->block);
			ctx->used = 0;
		}
	}
}

void
lm_sha256_final(lm_sha256_t *ctx, uint8_t digest[LM_SHA256_BYTES])
{
	/* The padding of FIPS 180-4 section 5.1.1: a 1 bit, zeros to 56
	 * bytes mod 64, then the length in bits, most significant first. */
	uint64_t bits = ctx->length * 8u;

	ctx->block[ctx->used++] = 0x80;
	if (ctx->used > LM_SHA256_BLOCK_BYTES - 8u) {
		while (ctx->used < LM_SHA256_BLOCK_BYTES)
			ctx->block[ctx->used++] = 0;
		compress(ctx->h, ctx->block);
		ctx->used = 0;
	}
	while (ctx->used < LM_SHA256_BLOCK_BYTES - 8u)
		ctx->block[ctx->used++] = 0;
	for (unsigned i = 0; i < 8; i++)
		ctx->block[LM_SHA256_BLOCK_BYTES - 1u - i] =
		    (uint8_t)(bits >> (8u * i));
	compress(ctx->h, ctx->block);
	for (unsigned i = 0; i < 8; i++)
		for (unsigned j = 0; j < 4; j++)
			digest[4 * i + j] = (uint8_t)(ctx->h[i] >> (24u - 8u * j));
	ctx->used = 0;
}

void
lm_sha256(const void *data, size_t size, uint8_t digest[LM_SHA256_BYTES])
{
	lm_sha256_t ctx;

	lm_sha256_init(&ctx);
	lm_sha256_update(&ctx, data, size);
	lm_sha256_final(&ctx, digest);
}
