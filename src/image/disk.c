/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The disk label and band-header reader (include/lm/disk.h). The layout
 * comes from lm/disk_layout.h, generated from profiles/100/strata/disk.dl.
 *
 * Validation order, each step relying only on the ones before it:
 *   1. the label blocks lie on the disk and read;
 *   2. READ-DISK-LABEL's halfword tests (check word, then version);
 *   3. blocks per cylinder = heads * blocks per track, and the geometry is
 *      one of the pack types, which bounds the pack's size;
 *   4. words per partition holds the fixed fields and fits the label, and
 *      partition count * words per partition fits after the first
 *      descriptor word, which bounds every descriptor read to the label;
 *   5. every partition lies within both the pack and the disk; overlaps are
 *      recorded, not rejected.
 * Sums of block numbers are computed in 64 bits, so no check can wrap.
 */

#include <stddef.h>
#include <stdint.h>

#include "lm/disk.h"
#include "lm/sha256.h"

#define LABEL_BYTES (LM_DISK_LABEL_WORDS * LM_DISK_BYTES_PER_WORD)

_Static_assert(LABEL_BYTES <= UINT16_MAX,
    "string offsets into the label fit lm_disk_string_t");
_Static_assert(LM_DISK_PARTITION_FIRST_WORD + LM_DISK_PARTITION_TABLE_WORDS
    == LM_DISK_LABEL_WORDS, "descriptors end with the label");
_Static_assert(LM_BAND_PAGE_NUMBER_SHIFT < 32, "page-number shift is a shift");
/* A band's valid size, in pages, is compared with its partition's blocks. */
_Static_assert(1u << LM_BAND_PAGE_NUMBER_SHIFT == LM_DISK_BLOCK_WORDS,
    "a page is a block");

typedef struct pack_type {
	const char *name;
	uint32_t cylinders;
	uint32_t heads;
	uint32_t blocks_per_track;
	uint32_t blocks_per_cylinder;
	uint32_t blocks;
} pack_type_t;

#define PACK_TYPE(name, c, h, bpt, bpc, b) { name, c, h, bpt, bpc, b },
static const pack_type_t pack_types[] = { LM_DISK_PACK_TYPES(PACK_TYPE) };
#undef PACK_TYPE
_Static_assert(sizeof(pack_types) / sizeof(pack_types[0]) ==
    LM_DISK_PACK_TYPE_COUNT, "one entry per pack type");

#define LABEL_BLOCK(b) b,
static const uint32_t label_blocks[] = { LM_DISK_LABEL_BLOCKS(LABEL_BLOCK) };
#undef LABEL_BLOCK

typedef struct halfword_check {
	uint32_t halfword;
	uint32_t value;
} halfword_check_t;

#define READ_CHECK(h, v) { h, v },
static const halfword_check_t read_checks[] = {
	LM_DISK_LABEL_READ_CHECKS(READ_CHECK)
};
#undef READ_CHECK

static const char *const error_text[] = {
	[LM_DISK_OK] = "no error",
	[LM_DISK_EREAD] = "disk read failed",
	[LM_DISK_ETRUNCATED] = "block lies past the end of the disk",
	[LM_DISK_ECHECK] = "label check word is not LABL",
	[LM_DISK_EVERSION] = "label version is not 1",
	[LM_DISK_EGEOMETRY] =
	    "blocks per cylinder is not heads times blocks per track",
	[LM_DISK_EPACK_TYPE] = "label geometry is not a known pack type",
	[LM_DISK_EDESCRIPTOR_SIZE] = "words per partition out of range",
	[LM_DISK_EPARTITION_COUNT] =
	    "partition descriptors run past the end of the label",
	[LM_DISK_EPARTITION_RANGE] =
	    "partition runs past the end of the pack or disk",
	[LM_DISK_ENO_PARTITION] = "no such partition",
	[LM_DISK_EBAND_SIZE] = "partition is too small for a band header",
	[LM_DISK_EBAND_VALID_SIZE] =
	    "band valid size exceeds its partition",
	[LM_DISK_EBAND_INCREMENTAL] = "incremental bands are not decoded: "
	    "no band of this format has been checked against data",
	[LM_DISK_EBAND_FORMAT] =
	    "band format word and its low halfword name different layouts",
	[LM_DISK_EBAND_WINDOW] = "band ends before its region-table window",
	[LM_DISK_EBAND_TABLES] = "region tables lie outside the table window",
	[LM_DISK_EBAND_ORIGIN] =
	    "REGION-ORIGIN entry of a fixed area is not its address",
	[LM_DISK_EBAND_REGION] =
	    "region uses more than its length or lies past the band's pages",
	[LM_DISK_EBAND_UNCARRIED] =
	    "region pages lie past the end of the page image",
	[LM_DISK_EBAND_PAST_END] =
	    "region walk reaches the last block of the partition",
	[LM_DISK_EBAND_OVERLAP] = "two regions place the same virtual page",
	[LM_DISK_EBAND_PLACEMENT] =
	    "region-table page is not on the block it was read from",
	[LM_DISK_EBAND_BLOCKS] = "blocks the walk consumes differ from the "
	    "header valid size",
	[LM_DISK_EBAND_HIGHEST] = "regions end off the header highest "
	    "virtual page",
	[LM_DISK_EBAND_SINK] = "page sink refused a page",
};

const char *
lm_disk_strerror(lm_disk_error_t error)
{
	size_t i = (size_t)error;

	if (i >= sizeof(error_text) / sizeof(error_text[0]) ||
	    error_text[i] == NULL)
		return "unknown disk error";
	return error_text[i];
}

/* Word `w` of `bytes`, least significant byte first; w is in range. */
static uint32_t
word_at(const uint8_t *bytes, uint32_t w)
{
	const uint8_t *p = bytes + (size_t)w * LM_DISK_BYTES_PER_WORD;

	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
	    (uint32_t)p[3] << 24;
}

static uint32_t
low_halfword(uint32_t word)
{
	return word & 0xffffu;
}

static uint32_t
halfword_at(const uint8_t *bytes, uint32_t h)
{
	uint32_t word = word_at(bytes, h / 2);

	return (h % 2 == 0) ? low_halfword(word) : word >> 16;
}

/* The disk table's band.page_number: (word AND mask) shifted right by shift. */
static uint32_t
page_number(uint32_t word)
{
	return (word & LM_BAND_PAGE_NUMBER_MASK) >> LM_BAND_PAGE_NUMBER_SHIFT;
}

/*
 * A string of at most `chars` characters from word `w` of the label, with
 * trailing NULs dropped. The caller guarantees the field lies in the label.
 */
static lm_disk_string_t
string_at(const uint8_t *bytes, uint32_t w, uint32_t chars)
{
	uint32_t offset = w * LM_DISK_BYTES_PER_WORD;
	uint32_t length = chars;

	while (length > 0 && bytes[offset + length - 1] == 0)
		length--;
	return (lm_disk_string_t){ .offset = (uint16_t)offset,
		.length = (uint16_t)length };
}

/* Reads one block into `dst` after checking it lies on the disk. */
static lm_disk_error_t
read_block(const lm_disk_t *disk, uint32_t block, uint8_t *dst)
{
	if (block >= disk->blocks)
		return LM_DISK_ETRUNCATED;
	if (disk->read(disk->ctx, block, 1, dst) != 0)
		return LM_DISK_EREAD;
	return LM_DISK_OK;
}

static lm_disk_error_t
read_label_blocks(const lm_disk_t *disk, lm_disk_label_t *label)
{
	for (size_t i = 0; i < LM_DISK_LABEL_BLOCK_COUNT; i++) {
		lm_disk_error_t error = read_block(disk, label_blocks[i],
		    label->bytes + i * LM_DISK_BLOCK_BYTES);

		if (error != LM_DISK_OK)
			return error;
	}
	return LM_DISK_OK;
}

/* READ-DISK-LABEL's halfword tests, in table order. */
static lm_disk_error_t
check_label_identity(const lm_disk_label_t *label)
{
	for (size_t i = 0; i < sizeof(read_checks) / sizeof(read_checks[0]);
	    i++) {
		const halfword_check_t *c = &read_checks[i];

		if (halfword_at(label->bytes, c->halfword) != c->value)
			return c->halfword / 2 == LM_DISK_LABEL_CHECK_WORD ?
			    LM_DISK_ECHECK : LM_DISK_EVERSION;
	}
	return LM_DISK_OK;
}

static lm_disk_error_t
check_geometry(lm_disk_label_t *label)
{
	const uint8_t *b = label->bytes;

	label->version = word_at(b, LM_DISK_LABEL_VERSION_WORD);
	label->cylinders = word_at(b, LM_DISK_LABEL_CYLINDERS_WORD);
	label->heads = word_at(b, LM_DISK_LABEL_HEADS_WORD);
	label->blocks_per_track = word_at(b, LM_DISK_LABEL_BLOCKS_PER_TRACK_WORD);
	label->blocks_per_cylinder =
	    word_at(b, LM_DISK_LABEL_BLOCKS_PER_CYLINDER_WORD);

	if ((uint64_t)label->heads * label->blocks_per_track !=
	    label->blocks_per_cylinder)
		return LM_DISK_EGEOMETRY;
	for (size_t i = 0; i < LM_DISK_PACK_TYPE_COUNT; i++) {
		const pack_type_t *t = &pack_types[i];

		if (label->cylinders == t->cylinders &&
		    label->heads == t->heads &&
		    label->blocks_per_track == t->blocks_per_track) {
			label->blocks = t->blocks;
			label->pack_type = t->name;
			return LM_DISK_OK;
		}
	}
	return LM_DISK_EPACK_TYPE;
}

static void
read_strings(lm_disk_label_t *label)
{
	const uint8_t *b = label->bytes;

	label->current_microload = string_at(b,
	    LM_DISK_LABEL_CURRENT_MICROLOAD_WORD,
	    LM_DISK_LABEL_CURRENT_MICROLOAD_CHARS);
	label->current_band = string_at(b, LM_DISK_LABEL_CURRENT_BAND_WORD,
	    LM_DISK_LABEL_CURRENT_BAND_CHARS);
	label->drive_name = string_at(b, LM_DISK_LABEL_DRIVE_NAME_WORD,
	    LM_DISK_LABEL_DRIVE_NAME_CHARS);
	label->pack_name = string_at(b, LM_DISK_LABEL_PACK_NAME_WORD,
	    LM_DISK_LABEL_PACK_NAME_CHARS);
	label->comment = string_at(b, LM_DISK_LABEL_COMMENT_WORD,
	    LM_DISK_LABEL_COMMENT_CHARS);
}

/* Checks the descriptor table's shape; afterwards every descriptor word
 * lies inside the label. */
static lm_disk_error_t
check_descriptor_table(lm_disk_label_t *label)
{
	uint32_t count, stride;

	count = word_at(label->bytes, LM_DISK_LABEL_PARTITION_COUNT_WORD);
	stride = word_at(label->bytes, LM_DISK_LABEL_WORDS_PER_PARTITION_WORD);
	label->partition_count = count;
	label->words_per_partition = stride;

	if (stride < LM_DISK_MIN_WORDS_PER_PARTITION ||
	    stride > LM_DISK_MAX_WORDS_PER_PARTITION)
		return LM_DISK_EDESCRIPTOR_SIZE;
	/* stride >= 1 here, and count * stride <= the room after FIRST_WORD. */
	if (count > LM_DISK_PARTITION_TABLE_WORDS / stride)
		return LM_DISK_EPARTITION_COUNT;
	return LM_DISK_OK;
}

/* Whether two non-empty block ranges share a block. */
static bool
ranges_overlap(const lm_disk_partition_t *a, const lm_disk_partition_t *b)
{
	uint64_t a_end = (uint64_t)a->start + a->size;
	uint64_t b_end = (uint64_t)b->start + b->size;

	return a->size != 0 && b->size != 0 && a->start < b_end &&
	    b->start < a_end;
}

static lm_disk_error_t
read_partitions(const lm_disk_t *disk, lm_disk_label_t *label)
{
	uint32_t limit = label->blocks < disk->blocks ? label->blocks :
	    disk->blocks;

	for (uint32_t i = 0; i < label->partition_count; i++) {
		uint32_t w = LM_DISK_PARTITION_FIRST_WORD +
		    i * label->words_per_partition;
		lm_disk_partition_t *p = &label->partitions[i];

		p->name = string_at(label->bytes, w + LM_DISK_PARTITION_NAME_OFFSET,
		    LM_DISK_PARTITION_NAME_CHARS);
		p->start = word_at(label->bytes, w + LM_DISK_PARTITION_START_OFFSET);
		p->size = word_at(label->bytes, w + LM_DISK_PARTITION_SIZE_OFFSET);
		p->comment = string_at(label->bytes,
		    w + LM_DISK_PARTITION_COMMENT_OFFSET,
		    (label->words_per_partition - LM_DISK_PARTITION_COMMENT_OFFSET) *
		    LM_DISK_BYTES_PER_WORD);
		if ((uint64_t)p->start + p->size > limit) {
			label->bad_partition = i;
			return LM_DISK_EPARTITION_RANGE;
		}
		p->overlaps = LM_DISK_NO_OVERLAP;
		for (uint32_t j = 0; j < i; j++) {
			if (ranges_overlap(&label->partitions[j], p)) {
				p->overlaps = j;
				break;
			}
		}
	}
	return LM_DISK_OK;
}

lm_disk_error_t
lm_disk_read_label(const lm_disk_t *disk, lm_disk_label_t *label)
{
	lm_disk_error_t error;

	label->bad_partition = 0;
	if ((error = read_label_blocks(disk, label)) != LM_DISK_OK ||
	    (error = check_label_identity(label)) != LM_DISK_OK ||
	    (error = check_geometry(label)) != LM_DISK_OK ||
	    (error = check_descriptor_table(label)) != LM_DISK_OK)
		return error;
	read_strings(label);
	return read_partitions(disk, label);
}

const uint8_t *
lm_disk_string(const lm_disk_label_t *label, lm_disk_string_t s)
{
	return label->bytes + s.offset;
}

bool
lm_disk_string_equals(const lm_disk_label_t *label, lm_disk_string_t s,
    const char *name)
{
	const uint8_t *chars = lm_disk_string(label, s);
	uint32_t i;

	for (i = 0; i < s.length; i++) {
		if (name[i] == '\0' || (uint8_t)name[i] != chars[i])
			return false;
	}
	return name[i] == '\0';
}

lm_disk_error_t
lm_band_read_header(const lm_disk_t *disk, const lm_disk_label_t *label,
    uint32_t index, lm_band_header_t *header)
{
	uint8_t block[LM_DISK_BLOCK_BYTES] = { 0 };
	const lm_disk_partition_t *p;
	lm_disk_error_t error;

	if (index >= label->partition_count || index >= LM_DISK_MAX_PARTITIONS)
		return LM_DISK_ENO_PARTITION;
	p = &label->partitions[index];
	if (p->size <= LM_BAND_HEADER_BLOCK)
		return LM_DISK_EBAND_SIZE;
	/* The label reader bounded start + size by the disk; recheck in case
	 * the label was not the one read from this disk. */
	if ((uint64_t)p->start + p->size > disk->blocks)
		return LM_DISK_ETRUNCATED;
	if ((error = read_block(disk, p->start + LM_BAND_HEADER_BLOCK, block)) !=
	    LM_DISK_OK)
		return error;

	header->format = low_halfword(word_at(block, LM_BAND_FORMAT_WORD));
	header->valid_size = page_number(word_at(block, LM_BAND_VALID_SIZE_WORD));
	header->valid_size_set = header->valid_size > LM_BAND_VALID_SIZE_FLOOR;
	header->highest_virtual_page =
	    page_number(word_at(block, LM_BAND_HIGHEST_VIRTUAL_ADDRESS_WORD));
	header->microcode_version =
	    low_halfword(word_at(block, LM_BAND_DESIRED_MICROCODE_VERSION_WORD));

	if (header->valid_size_set && header->valid_size > p->size)
		return LM_DISK_EBAND_VALID_SIZE;
	return LM_DISK_OK;
}

bool
lm_disk_sha256(const lm_disk_t *disk, uint32_t first, uint32_t count,
    uint8_t digest[LM_SHA256_BYTES])
{
	uint8_t block[LM_DISK_BLOCK_BYTES];
	lm_sha256_t ctx;

	if (first > disk->blocks || count > disk->blocks - first)
		return false;
	lm_sha256_init(&ctx);
	for (uint32_t b = first; b < first + count; b++) {
		if (disk->read(disk->ctx, b, 1, block) != 0)
			return false;
		lm_sha256_update(&ctx, block, sizeof block);
	}
	lm_sha256_final(&ctx, digest);
	return true;
}
