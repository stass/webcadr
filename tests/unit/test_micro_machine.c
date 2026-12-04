/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The machine of lm micro-record (tools/lm/micro_machine.h) on the
 * committed PROM fixture, read relative to the repository root (where
 * `make check-unit` runs), and a sparse T-80 disk image holding a label
 * with no partitions and zeros.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "lm/devices.h"
#include "lm/disk_layout.h"
#include "lm_test.h"
#include "../../tools/lm/micro_machine.h"

#define PROM "tests/fixtures/100/microload/promh.mcr"

/* A Trident T-80: more blocks than any small fixed overlay holds. */
#define T80_CYLINDERS 815u
#define T80_HEADS 5u
#define T80_BLOCKS_PER_TRACK 17u
#define T80_BLOCKS (T80_CYLINDERS * T80_HEADS * T80_BLOCKS_PER_TRACK)

/*
 * Writes the T-80 image to a new temporary file and names it in path;
 * on failure no file is left behind.
 */
static bool
make_disk(char *path, size_t size)
{
	const char *dir = getenv("TMPDIR");
	uint32_t words[LM_DISK_BLOCK_WORDS] = {0};
	uint8_t block[LM_DISK_BLOCK_BYTES];
	int fd;
	bool ok;

	if (snprintf(path, size, "%s/lm-micro-machine.XXXXXX",
	        dir != NULL && dir[0] != '\0' ? dir : "/tmp") >= (int)size ||
	    (fd = mkstemp(path)) < 0)
		return false;
	words[LM_DISK_LABEL_CHECK_WORD] = 0x4c42414cu; /* "LABL" */
	words[LM_DISK_LABEL_VERSION_WORD] = 1;
	words[LM_DISK_LABEL_CYLINDERS_WORD] = T80_CYLINDERS;
	words[LM_DISK_LABEL_HEADS_WORD] = T80_HEADS;
	words[LM_DISK_LABEL_BLOCKS_PER_TRACK_WORD] = T80_BLOCKS_PER_TRACK;
	words[LM_DISK_LABEL_BLOCKS_PER_CYLINDER_WORD] = T80_HEADS * T80_BLOCKS_PER_TRACK;
	words[LM_DISK_LABEL_PARTITION_COUNT_WORD] = 0;
	words[LM_DISK_LABEL_WORDS_PER_PARTITION_WORD] = 7;
	for (size_t w = 0; w < LM_DISK_BLOCK_WORDS; w++)
		for (size_t b = 0; b < 4; b++)
			block[w * 4 + b] = (uint8_t)(words[w] >> (8 * b));
	/* The label is block 0; the rest of the pack reads as zeros. */
	ok = pwrite(fd, block, sizeof block, 0) == (ssize_t)sizeof block &&
	     ftruncate(fd, (off_t)T80_BLOCKS * LM_DISK_BLOCK_BYTES) == 0;
	ok = close(fd) == 0 && ok;
	if (!ok)
		unlink(path);
	return ok;
}

/*
 * The overlay the machine attaches holds a write to every block of the
 * disk (design 10.2), not a fixed few thousand: a boot that writes more
 * distinct blocks than that never finds the overlay full.
 */
LM_TEST(micro_machine_overlay_holds_a_write_to_every_block)
{
	char path[1024], error[256];
	uint8_t bytes[LM_DISK_BLOCK_BYTES] = {0};
	lm_micro_machine_t *vm;
	uint32_t written = 0;

	if (!make_disk(path, sizeof path)) {
		LM_CHECK(false);
		return;
	}
	vm = lm_micro_machine_power_on(PROM, path, error, sizeof error);
	unlink(path);
	LM_CHECK(vm != NULL);
	if (vm == NULL)
		return;
	for (uint32_t b = 0; b < T80_BLOCKS; b++) {
		bytes[0] = (uint8_t)b;
		written += lm_disk_write_block(b, bytes) ? 1u : 0u;
	}
	LM_CHECK(written == T80_BLOCKS);
	LM_CHECK(lm_disk_read_block(T80_BLOCKS - 1u, bytes) &&
	         bytes[0] == (uint8_t)(T80_BLOCKS - 1u));
	lm_micro_machine_free(vm);
}
