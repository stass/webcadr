/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * SHA-256 against the FIPS 180-4 example vectors (NIST, "SHA256.pdf" and
 * the one-million-'a' message), and piecewise hashing against whole-buffer
 * hashing across the padding boundaries.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "lm/sha256.h"
#include "lm_test.h"

static void
hex(const uint8_t digest[LM_SHA256_BYTES], char out[2 * LM_SHA256_BYTES + 1])
{
	for (unsigned i = 0; i < LM_SHA256_BYTES; i++)
		snprintf(out + 2 * i, 3, "%02x", digest[i]);
}

static bool
digest_is(const char *message, const char *want)
{
	uint8_t digest[LM_SHA256_BYTES];
	char got[2 * LM_SHA256_BYTES + 1];

	lm_sha256(message, strlen(message), digest);
	hex(digest, got);
	return strcmp(got, want) == 0;
}

LM_TEST(sha256_empty_message)
{
	LM_CHECK(digest_is("",
	    "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
}

LM_TEST(sha256_abc)
{
	LM_CHECK(digest_is("abc",
	    "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
}

LM_TEST(sha256_two_block_message)
{
	LM_CHECK(digest_is(
	    "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
	    "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
}

LM_TEST(sha256_896_bit_message)
{
	LM_CHECK(digest_is(
	    "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmn"
	    "hijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu",
	    "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1"));
}

LM_TEST(sha256_one_million_a)
{
	static uint8_t block[1000];
	uint8_t digest[LM_SHA256_BYTES];
	char got[2 * LM_SHA256_BYTES + 1];
	lm_sha256_t ctx;

	memset(block, 'a', sizeof block);
	lm_sha256_init(&ctx);
	for (unsigned i = 0; i < 1000; i++)
		lm_sha256_update(&ctx, block, sizeof block);
	lm_sha256_final(&ctx, digest);
	hex(digest, got);
	LM_CHECK(strcmp(got, "cdc76e5c9914fb9281a1c7e284d73e67"
	    "f1809a48a497200e046d39ccc7112cd0") == 0);
}

/* Every split of messages whose padding fills 0, 1 or 2 blocks. */
LM_TEST(sha256_piecewise_matches_whole)
{
	static const size_t lengths[] = {0, 1, 55, 56, 63, 64, 65, 119, 120, 200};
	uint8_t message[200];

	for (size_t i = 0; i < sizeof message; i++)
		message[i] = (uint8_t)(i * 7 + 3);
	for (size_t l = 0; l < sizeof lengths / sizeof lengths[0]; l++) {
		size_t n = lengths[l];
		uint8_t whole[LM_SHA256_BYTES];

		lm_sha256(message, n, whole);
		for (size_t split = 0; split <= n; split++) {
			uint8_t parts[LM_SHA256_BYTES];
			lm_sha256_t ctx;

			lm_sha256_init(&ctx);
			lm_sha256_update(&ctx, message, split);
			lm_sha256_update(&ctx, message + split, n - split);
			lm_sha256_final(&ctx, parts);
			LM_CHECK(memcmp(whole, parts, sizeof whole) == 0);
		}
	}
}
