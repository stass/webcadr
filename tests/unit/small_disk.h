/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * A small disk image for machine tests (the micro machine, the cut
 * harness): a Trident T-80's label (815 cylinders, 5 heads, 17 blocks a
 * track), with partitions MCR1 and LOD1 that it names current, and zeros
 * elsewhere; the file is sparse.
 */

#ifndef LM_TEST_SMALL_DISK_H
#define LM_TEST_SMALL_DISK_H

#include <stdbool.h>
#include <stddef.h>

#define LM_TEST_SMALL_DISK_CYLINDERS 815u
#define LM_TEST_SMALL_DISK_HEADS 5u
#define LM_TEST_SMALL_DISK_BLOCKS_PER_TRACK 17u
#define LM_TEST_SMALL_DISK_BLOCKS \
	(LM_TEST_SMALL_DISK_CYLINDERS * LM_TEST_SMALL_DISK_HEADS * LM_TEST_SMALL_DISK_BLOCKS_PER_TRACK)

/*
 * Writes the image to a new temporary file and names it in path; on
 * failure no file is left behind. The caller unlinks it. The label's pack
 * name is empty, which no site has.
 */
bool lm_test_small_disk(char *path, size_t size);

/* The same with the label's 32-byte pack-name field holding the length (at most 32) bytes of pack_name. */
bool lm_test_small_disk_named(char *path, size_t size, const char *pack_name, size_t length);

#endif
