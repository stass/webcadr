/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* A small disk image for machine tests; small_disk.h describes it. */

#include "small_disk.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "lm/disk_layout.h"

/* Four ASCII characters as a label word, the first in the low byte. */
static uint32_t
chars(const char *s)
{
	return (uint32_t)(uint8_t)s[0] | (uint32_t)(uint8_t)s[1] << 8 | (uint32_t)(uint8_t)s[2] << 16 |
	       (uint32_t)(uint8_t)s[3] << 24;
}

bool
lm_test_small_disk(char *path, size_t size)
{
	return lm_test_small_disk_named(path, size, "", 0);
}

bool
lm_test_small_disk_named(char *path, size_t size, const char *pack_name, size_t length)
{
	static const struct {
		const char *name;
		uint32_t start, blocks;
	} partitions[] = {{"MCR1", 10, 4}, {"LOD1", 20, 8}};
	const char *dir = getenv("TMPDIR");
	uint32_t words[LM_DISK_BLOCK_WORDS] = {0};
	uint8_t block[LM_DISK_BLOCK_BYTES];
	int fd;
	bool ok;

	if (length > LM_DISK_LABEL_PACK_NAME_CHARS)
		return false;
	if (snprintf(path, size, "%s/lm-small-disk.XXXXXX", dir != NULL && dir[0] != '\0' ? dir : "/tmp") >=
	        (int)size ||
	    (fd = mkstemp(path)) < 0)
		return false;
	words[LM_DISK_LABEL_CHECK_WORD] = chars("LABL");
	words[LM_DISK_LABEL_VERSION_WORD] = 1;
	words[LM_DISK_LABEL_CYLINDERS_WORD] = LM_TEST_SMALL_DISK_CYLINDERS;
	words[LM_DISK_LABEL_HEADS_WORD] = LM_TEST_SMALL_DISK_HEADS;
	words[LM_DISK_LABEL_BLOCKS_PER_TRACK_WORD] = LM_TEST_SMALL_DISK_BLOCKS_PER_TRACK;
	words[LM_DISK_LABEL_BLOCKS_PER_CYLINDER_WORD] = LM_TEST_SMALL_DISK_HEADS * LM_TEST_SMALL_DISK_BLOCKS_PER_TRACK;
	words[LM_DISK_LABEL_CURRENT_MICROLOAD_WORD] = chars("MCR1");
	words[LM_DISK_LABEL_CURRENT_BAND_WORD] = chars("LOD1");
	words[LM_DISK_LABEL_PARTITION_COUNT_WORD] = 2;
	words[LM_DISK_LABEL_WORDS_PER_PARTITION_WORD] = 7;
	for (size_t i = 0; i < 2; i++) {
		uint32_t *p = words + LM_DISK_PARTITION_FIRST_WORD + 7 * i;

		p[LM_DISK_PARTITION_NAME_OFFSET] = chars(partitions[i].name);
		p[LM_DISK_PARTITION_START_OFFSET] = partitions[i].start;
		p[LM_DISK_PARTITION_SIZE_OFFSET] = partitions[i].blocks;
	}
	for (size_t w = 0; w < LM_DISK_BLOCK_WORDS; w++)
		for (size_t b = 0; b < 4; b++)
			block[w * 4 + b] = (uint8_t)(words[w] >> (8 * b));
	memcpy(block + LM_DISK_LABEL_PACK_NAME_WORD * LM_DISK_BYTES_PER_WORD, pack_name, length);
	/* The label is block 0; the rest of the pack reads as zeros. */
	ok = pwrite(fd, block, sizeof block, 0) == (ssize_t)sizeof block &&
	     ftruncate(fd, (off_t)LM_TEST_SMALL_DISK_BLOCKS * LM_DISK_BLOCK_BYTES) == 0;
	ok = close(fd) == 0 && ok;
	if (!ok)
		unlink(path);
	return ok;
}
