/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The PROM image reader (docs/microcode-engine.md 5.1, 8.3; cadr.json
 * microload file_encoding, prom_image and prom_load). The image is
 * untrusted until its size and SHA-256 are the profile's; the section
 * header is then still checked against the PROM's size.
 */

#include "lm/cadr.h"
#include "lm/sha256.h"

/* profiles/100/sources.lock, fixture tests/fixtures/100/microload/promh.mcr. */
const uint8_t lm_cadr_prom_sha256[LM_SHA256_BYTES] = {
    0x2c, 0x66, 0x7f, 0x99, 0xf0, 0x14, 0xa7, 0x13, 0x0a, 0x55, 0xb2, 0x55, 0xd3, 0x1d, 0xf0, 0x25,
    0x88, 0xd9, 0x39, 0x6b, 0xea, 0xce, 0x78, 0xab, 0xfe, 0x93, 0x25, 0x26, 0x9e, 0x4f, 0xf3, 0xe6};

/* cadr.json microload: a type-1 (I-memory) section. */
#define SECTION_IMEM 1u

_Static_assert(4u * (3u + 2u * LM_CADR_PROM_WORDS) <= LM_CADR_PROM_IMAGE_BYTES,
               "a section that fits the PROM lies inside the image");

/* file_encoding: two 16-bit halves, the high half first, each LE. */
static uint32_t
file_word(const uint8_t *image, size_t i)
{
	const uint8_t *b = image + 4u * i;

	return ((uint32_t)b[0] | (uint32_t)b[1] << 8) << 16 | (uint32_t)b[2] | (uint32_t)b[3] << 8;
}

bool
lm_cadr_prom_read(const uint8_t *image, size_t size, uint64_t prom[LM_CADR_PROM_WORDS],
                  size_t *count)
{
	uint8_t digest[LM_SHA256_BYTES];
	uint8_t differ = 0;

	if (image == NULL || size != LM_CADR_PROM_IMAGE_BYTES)
		return false;
	lm_sha256(image, size, digest);
	for (size_t i = 0; i < LM_SHA256_BYTES; i++)
		differ |= digest[i] ^ lm_cadr_prom_sha256[i];
	if (differ != 0)
		return false;

	/* prom_load: the first section, type 1, fitting the PROM; the rest is ignored. */
	uint32_t type = file_word(image, 0), address = file_word(image, 1), n = file_word(image, 2);

	if (type != SECTION_IMEM || address > LM_CADR_PROM_WORDS || n > LM_CADR_PROM_WORDS - address)
		return false;
	for (uint32_t i = 0; i < n; i++)
		if (file_word(image, 3u + 2u * i) > 0xffffu)
			return false;
	for (size_t i = 0; i < LM_CADR_PROM_WORDS; i++)
		prom[i] = 0;
	for (uint32_t i = 0; i < n; i++)
		prom[address + i] = (uint64_t)file_word(image, 3u + 2u * i) << 32 |
		                    file_word(image, 4u + 2u * i);
	*count = (size_t)address + n;
	return true;
}
