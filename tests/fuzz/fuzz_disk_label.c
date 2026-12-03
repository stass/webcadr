/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * libFuzzer target for the disk label and band-header reader.
 *
 * Input: a 4-byte disk size in blocks (least significant byte first), then
 * up to MAX_INPUT_BLOCKS blocks of data. Block b of the disk reads as
 * data block b mod n, n being the number of data blocks (the last one zero
 * padded); a disk with no data reads as zeros. So a few kilobytes reach the
 * label and any partition's header block on a disk of any size. Every
 * label the reader accepts has its strings touched and every partition's
 * band header read.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "lm/disk.h"

#define MAX_INPUT_BLOCKS 16

typedef struct fuzz_disk {
	const uint8_t *data;
	size_t size;     /* bytes of block data */
	uint32_t blocks; /* data blocks, the last possibly partial */
} fuzz_disk_t;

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

/* Sums a string's characters so a read past its bounds is observed. */
static uint32_t
touch(const lm_disk_label_t *label, lm_disk_string_t s)
{
	const uint8_t *chars = lm_disk_string(label, s);
	uint32_t sum = 0;

	for (uint32_t i = 0; i < s.length; i++)
		sum += chars[i];
	return sum;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static lm_disk_label_t label;
	fuzz_disk_t fd;
	lm_disk_t disk;
	volatile uint32_t sink = 0;

	if (size < 4)
		return 0;
	fd.data = data + 4;
	fd.size = size - 4;
	if (fd.size > (size_t)MAX_INPUT_BLOCKS * LM_DISK_BLOCK_BYTES)
		fd.size = (size_t)MAX_INPUT_BLOCKS * LM_DISK_BLOCK_BYTES;
	fd.blocks = (uint32_t)((fd.size + LM_DISK_BLOCK_BYTES - 1) /
	    LM_DISK_BLOCK_BYTES);
	disk.read = fuzz_read;
	disk.ctx = &fd;
	disk.blocks = (uint32_t)data[0] | (uint32_t)data[1] << 8 |
	    (uint32_t)data[2] << 16 | (uint32_t)data[3] << 24;

	if (lm_disk_read_label(&disk, &label) != LM_DISK_OK)
		return 0;
	sink += touch(&label, label.current_microload);
	sink += touch(&label, label.current_band);
	sink += touch(&label, label.drive_name);
	sink += touch(&label, label.pack_name);
	sink += touch(&label, label.comment);
	for (uint32_t i = 0; i < label.partition_count; i++) {
		lm_band_header_t h;

		sink += touch(&label, label.partitions[i].name);
		sink += touch(&label, label.partitions[i].comment);
		if (lm_band_read_header(&disk, &label, i, &h) == LM_DISK_OK)
			sink += h.format + h.valid_size + h.highest_virtual_page;
	}
	(void)sink;
	return 0;
}
