/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * libFuzzer target for the band decoder.
 *
 * Input: a 2-byte partition size in blocks (least significant byte first),
 * a flag byte, then up to MAX_INPUT_BLOCKS blocks of data. The partition
 * starts at block (flag >> 1) and the disk ends with it, or one block
 * before its end when bit 0 of the flag is set. Disk block b reads as data
 * block b mod n, n being the number of data blocks (the last one zero
 * padded), so a few kilobytes describe a band of any size.
 *
 * Beyond the sanitizers, the sink traps when the decoder breaks its
 * contract: a page outside the page field, a page handed twice, or more
 * pages than the partition has blocks.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "lm/band.h"

#define MAX_INPUT_BLOCKS 32
#define PAGE_LIMIT (UINT32_C(1) << LM_BAND_PAGE_FIELD_SIZE)

typedef struct fuzz_disk {
	const uint8_t *data;
	size_t size;     /* bytes of block data */
	uint32_t blocks; /* data blocks, the last possibly partial */
} fuzz_disk_t;

typedef struct fuzz_sink {
	uint8_t seen[PAGE_LIMIT / 8];
	uint32_t pages;
	uint32_t limit;
	uint32_t sum;
} fuzz_sink_t;

static int
fuzz_read(void *ctx, uint32_t block, uint32_t count, void *dst)
{
	const fuzz_disk_t *d = ctx;
	uint8_t *out = dst;

	for (uint32_t i = 0; i < count; i++, out += LM_DISK_BLOCK_BYTES) {
		memset(out, 0, LM_DISK_BLOCK_BYTES);
		if (d->blocks == 0)
			continue;
		size_t at = (size_t)((block + i) % d->blocks) * LM_DISK_BLOCK_BYTES;
		size_t n = d->size - at < LM_DISK_BLOCK_BYTES ? d->size - at :
		    LM_DISK_BLOCK_BYTES;
		memcpy(out, d->data + at, n);
	}
	return 0;
}

static int
fuzz_page(void *ctx, uint32_t page, const uint32_t *words)
{
	fuzz_sink_t *s = ctx;
	uint8_t bit = (uint8_t)(1u << (page % 8));

	if (page >= PAGE_LIMIT || (s->seen[page / 8] & bit) != 0 ||
	    ++s->pages > s->limit)
		__builtin_trap();
	s->seen[page / 8] |= bit;
	for (uint32_t w = 0; w < LM_DISK_BLOCK_WORDS; w++)
		s->sum += words[w];
	return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static lm_disk_label_t label;
	static fuzz_sink_t s;
	lm_band_info_t info;
	fuzz_disk_t fd;
	lm_disk_t disk;
	uint32_t part_start, part_size;

	if (size < 3)
		return 0;
	part_size = (uint32_t)data[0] | (uint32_t)data[1] << 8;
	fd.data = data + 3;
	fd.size = size - 3;
	if (fd.size > (size_t)MAX_INPUT_BLOCKS * LM_DISK_BLOCK_BYTES)
		fd.size = (size_t)MAX_INPUT_BLOCKS * LM_DISK_BLOCK_BYTES;
	fd.blocks = (uint32_t)((fd.size + LM_DISK_BLOCK_BYTES - 1) /
	    LM_DISK_BLOCK_BYTES);
	disk.read = fuzz_read;
	disk.ctx = &fd;
	part_start = (uint32_t)data[2] >> 1;
	disk.blocks = part_start + part_size -
	    (uint32_t)((data[2] & 1) != 0 && part_size > 0);

	memset(&label, 0, sizeof(label));
	label.partition_count = 1;
	label.partitions[0].start = part_start;
	label.partitions[0].size = part_size;
	label.partitions[0].overlaps = LM_DISK_NO_OVERLAP;
	memset(&s, 0, sizeof(s));
	s.limit = part_size;

	/* The sink sees no more pages than the blocks reported, and on
	 * success exactly those. */
	if (lm_band_decode(&disk, &label, 0,
	    (lm_band_sink_t){ .page = fuzz_page, .ctx = &s }, &info) ==
	    LM_DISK_OK ? s.pages != info.blocks : s.pages > info.blocks)
		__builtin_trap();
	return 0;
}
