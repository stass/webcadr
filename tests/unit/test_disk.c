/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The disk label and band-header reader on synthetic disks built here: a
 * sparse disk holds a few written blocks and reads every other block as
 * zeros, so a full-size pack costs no memory. No byte comes from a release
 * image.
 */

#include <stdint.h>
#include <string.h>

#include "lm/disk.h"
#include "lm_test.h"

#define T80_BLOCKS 69275u
#define SPARSE_BLOCKS 8

/* Partition 0 holds a microload, partition 1 a band. */
#define MCR_START 17u
#define MCR_SIZE 100u
#define LOD_START 200u
#define LOD_SIZE 1000u

typedef struct sparse_disk {
	uint32_t numbers[SPARSE_BLOCKS];
	uint8_t blocks[SPARSE_BLOCKS][LM_DISK_BLOCK_BYTES];
	uint32_t used;
	uint32_t fail_block; /* a read of this block fails */
} sparse_disk_t;

static sparse_disk_t sd;
static lm_disk_label_t label;

static int
sparse_read(void *ctx, uint32_t block, uint32_t count, void *dst)
{
	sparse_disk_t *d = ctx;
	uint8_t *out = dst;

	for (uint32_t b = block; b < block + count; b++) {
		if (b == d->fail_block)
			return -1;
		memset(out, 0, LM_DISK_BLOCK_BYTES);
		for (uint32_t i = 0; i < d->used; i++) {
			if (d->numbers[i] == b)
				memcpy(out, d->blocks[i], LM_DISK_BLOCK_BYTES);
		}
		out += LM_DISK_BLOCK_BYTES;
	}
	return 0;
}

static uint8_t *
block_of(uint32_t number)
{
	for (uint32_t i = 0; i < sd.used; i++) {
		if (sd.numbers[i] == number)
			return sd.blocks[i];
	}
	sd.numbers[sd.used] = number;
	return sd.blocks[sd.used++];
}

static void
put_word(uint8_t *block, uint32_t w, uint32_t v)
{
	uint8_t *p = block + w * LM_DISK_BYTES_PER_WORD;

	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

#define LABEL_BLOCK(b) b,
static const uint32_t label_block_numbers[] = {
	LM_DISK_LABEL_BLOCKS(LABEL_BLOCK)
};
#undef LABEL_BLOCK

/* Label word `w`: word w % 256 of the (w / 256)-th label block. */
static uint8_t *
label_word(uint32_t w)
{
	return block_of(label_block_numbers[w / LM_DISK_BLOCK_WORDS]) +
	    (w % LM_DISK_BLOCK_WORDS) * LM_DISK_BYTES_PER_WORD;
}

static void
set_word(uint32_t w, uint32_t v)
{
	put_word(label_word(w), 0, v);
}

/* Writes `chars` bytes of `s` (NUL padded) from label word `w` on. */
static void
set_chars(uint32_t w, const char *s, size_t len, uint32_t chars)
{
	for (uint32_t i = 0; i < chars; i++)
		label_word(w + i / 4)[i % 4] = i < len ? (uint8_t)s[i] : 0;
}

static void
set_string(uint32_t w, const char *s, uint32_t chars)
{
	set_chars(w, s, strlen(s), chars);
}

static uint32_t
descriptor(uint32_t i, uint32_t stride)
{
	return LM_DISK_PARTITION_FIRST_WORD + i * stride;
}

/* Zeroes every descriptor word. */
static void
clear_descriptors(void)
{
	for (uint32_t w = LM_DISK_PARTITION_FIRST_WORD; w < LM_DISK_LABEL_WORDS; w++)
		set_word(w, 0);
}

static void
set_partition(uint32_t i, uint32_t stride, const char *name, uint32_t start,
    uint32_t size, const char *comment)
{
	uint32_t w = descriptor(i, stride);

	set_string(w + LM_DISK_PARTITION_NAME_OFFSET, name,
	    LM_DISK_PARTITION_NAME_CHARS);
	set_word(w + LM_DISK_PARTITION_START_OFFSET, start);
	set_word(w + LM_DISK_PARTITION_SIZE_OFFSET, size);
	set_string(w + LM_DISK_PARTITION_COMMENT_OFFSET, comment,
	    (stride - LM_DISK_PARTITION_COMMENT_OFFSET) * 4);
}

/* A valid T-80 label with two partitions of seven words, on a disk of
 * the whole pack. */
static lm_disk_t
valid_disk(void)
{
	memset(&sd, 0, sizeof(sd));
	sd.fail_block = UINT32_MAX;
	set_string(LM_DISK_LABEL_CHECK_WORD, "LABL", 4);
	set_word(LM_DISK_LABEL_VERSION_WORD, 1);
	set_word(LM_DISK_LABEL_CYLINDERS_WORD, 815);
	set_word(LM_DISK_LABEL_HEADS_WORD, 5);
	set_word(LM_DISK_LABEL_BLOCKS_PER_TRACK_WORD, 17);
	set_word(LM_DISK_LABEL_BLOCKS_PER_CYLINDER_WORD, 85);
	set_string(LM_DISK_LABEL_CURRENT_MICROLOAD_WORD, "MCR1",
	    LM_DISK_LABEL_CURRENT_MICROLOAD_CHARS);
	set_string(LM_DISK_LABEL_CURRENT_BAND_WORD, "LOD1",
	    LM_DISK_LABEL_CURRENT_BAND_CHARS);
	set_string(LM_DISK_LABEL_DRIVE_NAME_WORD, "Test drive",
	    LM_DISK_LABEL_DRIVE_NAME_CHARS);
	set_string(LM_DISK_LABEL_PACK_NAME_WORD, "TEST-PACK",
	    LM_DISK_LABEL_PACK_NAME_CHARS);
	set_string(LM_DISK_LABEL_COMMENT_WORD, "A synthetic label",
	    LM_DISK_LABEL_COMMENT_CHARS);
	set_word(LM_DISK_LABEL_PARTITION_COUNT_WORD, 2);
	set_word(LM_DISK_LABEL_WORDS_PER_PARTITION_WORD, 7);
	set_partition(0, 7, "MCR1", MCR_START, MCR_SIZE, "micro");
	set_partition(1, 7, "LOD1", LOD_START, LOD_SIZE, "a band");
	return (lm_disk_t){ .read = sparse_read, .ctx = &sd,
		.blocks = T80_BLOCKS };
}

static lm_disk_error_t
read_label(const lm_disk_t *disk)
{
	return lm_disk_read_label(disk, &label);
}

static bool
string_is(lm_disk_string_t s, const char *expected)
{
	return lm_disk_string_equals(&label, s, expected);
}

LM_TEST(disk_valid_label_reads_every_field)
{
	lm_disk_t disk = valid_disk();

	LM_CHECK(read_label(&disk) == LM_DISK_OK);
	LM_CHECK(label.version == 1);
	LM_CHECK(label.cylinders == 815 && label.heads == 5);
	LM_CHECK(label.blocks_per_track == 17 && label.blocks_per_cylinder == 85);
	LM_CHECK(label.blocks == T80_BLOCKS);
	LM_CHECK(strcmp(label.pack_type, "Trident T-80") == 0);
	LM_CHECK(string_is(label.current_microload, "MCR1"));
	LM_CHECK(string_is(label.current_band, "LOD1"));
	LM_CHECK(string_is(label.drive_name, "Test drive"));
	LM_CHECK(string_is(label.pack_name, "TEST-PACK"));
	LM_CHECK(string_is(label.comment, "A synthetic label"));
	LM_CHECK(label.partition_count == 2 && label.words_per_partition == 7);
	LM_CHECK(string_is(label.partitions[0].name, "MCR1"));
	LM_CHECK(label.partitions[0].start == MCR_START);
	LM_CHECK(label.partitions[0].size == MCR_SIZE);
	LM_CHECK(string_is(label.partitions[0].comment, "micro"));
	LM_CHECK(label.partitions[0].overlaps == LM_DISK_NO_OVERLAP);
	LM_CHECK(string_is(label.partitions[1].name, "LOD1"));
	LM_CHECK(label.partitions[1].start == LOD_START);
	LM_CHECK(label.partitions[1].size == LOD_SIZE);
	LM_CHECK(string_is(label.partitions[1].comment, "a band"));
	LM_CHECK(label.partitions[1].overlaps == LM_DISK_NO_OVERLAP);
}

LM_TEST(disk_label_with_no_partitions_is_valid)
{
	lm_disk_t disk = valid_disk();

	set_word(LM_DISK_LABEL_PARTITION_COUNT_WORD, 0);
	LM_CHECK(read_label(&disk) == LM_DISK_OK);
	LM_CHECK(label.partition_count == 0);
}

LM_TEST(disk_strings_drop_only_trailing_nuls)
{
	lm_disk_t disk = valid_disk();

	set_chars(LM_DISK_LABEL_PACK_NAME_WORD, "A\0B", 3,
	    LM_DISK_LABEL_PACK_NAME_CHARS);
	set_string(LM_DISK_LABEL_DRIVE_NAME_WORD,
	    "0123456789abcdef0123456789abcdef", LM_DISK_LABEL_DRIVE_NAME_CHARS);
	set_string(LM_DISK_LABEL_COMMENT_WORD, "", LM_DISK_LABEL_COMMENT_CHARS);
	LM_CHECK(read_label(&disk) == LM_DISK_OK);
	LM_CHECK(label.pack_name.length == 3);
	LM_CHECK(memcmp(lm_disk_string(&label, label.pack_name), "A\0B", 3) == 0);
	/* A string filling its field has no terminator and is whole. */
	LM_CHECK(label.drive_name.length == LM_DISK_LABEL_DRIVE_NAME_CHARS);
	LM_CHECK(string_is(label.drive_name,
	    "0123456789abcdef0123456789abcdef"));
	LM_CHECK(label.comment.length == 0);
	LM_CHECK(!string_is(label.current_band, "LOD"));
	LM_CHECK(!string_is(label.current_band, "LOD12"));
}

LM_TEST(disk_label_on_a_truncated_disk_is_rejected)
{
	lm_disk_t disk = valid_disk();

	/* Block 4 is the last label block. */
	disk.blocks = 4;
	LM_CHECK(read_label(&disk) == LM_DISK_ETRUNCATED);
	disk.blocks = 0;
	LM_CHECK(read_label(&disk) == LM_DISK_ETRUNCATED);
}

LM_TEST(disk_read_failure_is_reported)
{
	lm_disk_t disk = valid_disk();

	sd.fail_block = 2;
	LM_CHECK(read_label(&disk) == LM_DISK_EREAD);
}

LM_TEST(disk_bad_check_word_is_rejected)
{
	lm_disk_t disk = valid_disk();

	set_string(LM_DISK_LABEL_CHECK_WORD, "LABX", 4);
	LM_CHECK(read_label(&disk) == LM_DISK_ECHECK);
	set_string(LM_DISK_LABEL_CHECK_WORD, "XABL", 4);
	LM_CHECK(read_label(&disk) == LM_DISK_ECHECK);
	/* The characters in the wrong byte order. */
	set_string(LM_DISK_LABEL_CHECK_WORD, "LBAL", 4);
	LM_CHECK(read_label(&disk) == LM_DISK_ECHECK);
}

LM_TEST(disk_wrong_version_is_rejected)
{
	lm_disk_t disk = valid_disk();

	set_word(LM_DISK_LABEL_VERSION_WORD, 2);
	LM_CHECK(read_label(&disk) == LM_DISK_EVERSION);
	set_word(LM_DISK_LABEL_VERSION_WORD, 0);
	LM_CHECK(read_label(&disk) == LM_DISK_EVERSION);
}

LM_TEST(disk_version_test_reads_only_the_low_halfword)
{
	lm_disk_t disk = valid_disk();

	/* READ-DISK-LABEL tests halfword 2, the version word's low half. */
	set_word(LM_DISK_LABEL_VERSION_WORD, 0x00050001u);
	LM_CHECK(read_label(&disk) == LM_DISK_OK);
	LM_CHECK(label.version == 0x00050001u);
}

LM_TEST(disk_geometry_breaking_the_cylinder_rule_is_rejected)
{
	lm_disk_t disk = valid_disk();

	set_word(LM_DISK_LABEL_BLOCKS_PER_CYLINDER_WORD, 86);
	LM_CHECK(read_label(&disk) == LM_DISK_EGEOMETRY);
	/* heads * blocks per track wraps to 0 in 32 bits. */
	set_word(LM_DISK_LABEL_HEADS_WORD, 0x10000u);
	set_word(LM_DISK_LABEL_BLOCKS_PER_TRACK_WORD, 0x10000u);
	set_word(LM_DISK_LABEL_BLOCKS_PER_CYLINDER_WORD, 0);
	LM_CHECK(read_label(&disk) == LM_DISK_EGEOMETRY);
}

LM_TEST(disk_geometry_of_no_known_pack_is_rejected)
{
	lm_disk_t disk = valid_disk();

	set_word(LM_DISK_LABEL_CYLINDERS_WORD, 816);
	LM_CHECK(read_label(&disk) == LM_DISK_EPACK_TYPE);
	set_word(LM_DISK_LABEL_CYLINDERS_WORD, 815);
	set_word(LM_DISK_LABEL_HEADS_WORD, 1);
	set_word(LM_DISK_LABEL_BLOCKS_PER_CYLINDER_WORD, 17);
	LM_CHECK(read_label(&disk) == LM_DISK_EPACK_TYPE);
}

LM_TEST(disk_every_pack_type_is_accepted)
{
	static const uint32_t types[][5] = {
#define PACK_TYPE(name, c, h, bpt, bpc, b) { c, h, bpt, bpc, b },
		LM_DISK_PACK_TYPES(PACK_TYPE)
#undef PACK_TYPE
	};

	for (size_t i = 0; i < LM_DISK_PACK_TYPE_COUNT; i++) {
		lm_disk_t disk = valid_disk();

		set_word(LM_DISK_LABEL_CYLINDERS_WORD, types[i][0]);
		set_word(LM_DISK_LABEL_HEADS_WORD, types[i][1]);
		set_word(LM_DISK_LABEL_BLOCKS_PER_TRACK_WORD, types[i][2]);
		set_word(LM_DISK_LABEL_BLOCKS_PER_CYLINDER_WORD, types[i][3]);
		disk.blocks = types[i][4];
		LM_CHECK(read_label(&disk) == LM_DISK_OK);
		LM_CHECK(label.blocks == types[i][4]);
	}
}

LM_TEST(disk_descriptor_size_out_of_range_is_rejected)
{
	lm_disk_t disk = valid_disk();

	set_word(LM_DISK_LABEL_WORDS_PER_PARTITION_WORD,
	    LM_DISK_MIN_WORDS_PER_PARTITION - 1);
	LM_CHECK(read_label(&disk) == LM_DISK_EDESCRIPTOR_SIZE);
	set_word(LM_DISK_LABEL_WORDS_PER_PARTITION_WORD, 0);
	LM_CHECK(read_label(&disk) == LM_DISK_EDESCRIPTOR_SIZE);
	set_word(LM_DISK_LABEL_WORDS_PER_PARTITION_WORD,
	    LM_DISK_MAX_WORDS_PER_PARTITION + 1);
	LM_CHECK(read_label(&disk) == LM_DISK_EDESCRIPTOR_SIZE);
	set_word(LM_DISK_LABEL_WORDS_PER_PARTITION_WORD, UINT32_MAX);
	LM_CHECK(read_label(&disk) == LM_DISK_EDESCRIPTOR_SIZE);
}

LM_TEST(disk_descriptors_of_extreme_sizes_are_read)
{
	lm_disk_t disk = valid_disk();
	uint32_t max = LM_DISK_MAX_WORDS_PER_PARTITION;

	/* The smallest descriptor has an empty comment. */
	set_word(LM_DISK_LABEL_PARTITION_COUNT_WORD, 1);
	set_word(LM_DISK_LABEL_WORDS_PER_PARTITION_WORD, 3);
	set_partition(0, 3, "ONLY", 10, 5, "");
	LM_CHECK(read_label(&disk) == LM_DISK_OK);
	LM_CHECK(label.partitions[0].comment.length == 0);

	/* The largest fills the label to its last word. */
	set_word(LM_DISK_LABEL_WORDS_PER_PARTITION_WORD, max);
	set_partition(0, max, "ONLY", 10, 5, "");
	set_word(LM_DISK_LABEL_WORDS - 1, 0x44434241u);
	LM_CHECK(read_label(&disk) == LM_DISK_OK);
	LM_CHECK(label.partitions[0].comment.length ==
	    (max - LM_DISK_PARTITION_COMMENT_OFFSET) * 4);
	LM_CHECK(memcmp(lm_disk_string(&label, label.partitions[0].comment) +
	    label.partitions[0].comment.length - 4, "ABCD", 4) == 0);
}

LM_TEST(disk_too_many_descriptors_are_rejected)
{
	lm_disk_t disk = valid_disk();

	clear_descriptors();
	set_word(LM_DISK_LABEL_WORDS_PER_PARTITION_WORD, 3);
	set_word(LM_DISK_LABEL_PARTITION_COUNT_WORD, LM_DISK_MAX_PARTITIONS);
	LM_CHECK(read_label(&disk) == LM_DISK_OK);
	set_word(LM_DISK_LABEL_PARTITION_COUNT_WORD, LM_DISK_MAX_PARTITIONS + 1);
	LM_CHECK(read_label(&disk) == LM_DISK_EPARTITION_COUNT);

	set_word(LM_DISK_LABEL_WORDS_PER_PARTITION_WORD,
	    LM_DISK_MAX_WORDS_PER_PARTITION);
	set_word(LM_DISK_LABEL_PARTITION_COUNT_WORD, 2);
	LM_CHECK(read_label(&disk) == LM_DISK_EPARTITION_COUNT);
	set_word(LM_DISK_LABEL_PARTITION_COUNT_WORD, UINT32_MAX);
	LM_CHECK(read_label(&disk) == LM_DISK_EPARTITION_COUNT);
}

LM_TEST(disk_partition_past_the_pack_is_rejected)
{
	lm_disk_t disk = valid_disk();

	set_partition(1, 7, "LOD1", T80_BLOCKS - 10, 10, "");
	LM_CHECK(read_label(&disk) == LM_DISK_OK);
	set_partition(1, 7, "LOD1", T80_BLOCKS - 10, 11, "");
	LM_CHECK(read_label(&disk) == LM_DISK_EPARTITION_RANGE);
	LM_CHECK(label.bad_partition == 1);
	set_partition(1, 7, "LOD1", T80_BLOCKS, 0, "");
	LM_CHECK(read_label(&disk) == LM_DISK_OK);
	set_partition(1, 7, "LOD1", T80_BLOCKS + 1, 0, "");
	LM_CHECK(read_label(&disk) == LM_DISK_EPARTITION_RANGE);
}

LM_TEST(disk_partition_start_plus_size_does_not_wrap)
{
	lm_disk_t disk = valid_disk();

	set_partition(0, 7, "MCR1", UINT32_MAX, 2, "");
	LM_CHECK(read_label(&disk) == LM_DISK_EPARTITION_RANGE);
	LM_CHECK(label.bad_partition == 0);
	set_partition(0, 7, "MCR1", 2, UINT32_MAX, "");
	LM_CHECK(read_label(&disk) == LM_DISK_EPARTITION_RANGE);
}

LM_TEST(disk_partition_past_a_short_disk_is_rejected)
{
	lm_disk_t disk = valid_disk();

	disk.blocks = LOD_START + LOD_SIZE;
	LM_CHECK(read_label(&disk) == LM_DISK_OK);
	disk.blocks = LOD_START + LOD_SIZE - 1;
	LM_CHECK(read_label(&disk) == LM_DISK_EPARTITION_RANGE);
	LM_CHECK(label.bad_partition == 1);
}

LM_TEST(disk_overlapping_partitions_are_reported)
{
	lm_disk_t disk = valid_disk();

	set_word(LM_DISK_LABEL_PARTITION_COUNT_WORD, 4);
	/* Adjacent to partition 0: no overlap. */
	set_partition(1, 7, "NEXT", MCR_START + MCR_SIZE, 10, "");
	/* Shares the last block of partition 0. */
	set_partition(2, 7, "OVER", MCR_START + MCR_SIZE - 1, 10, "");
	/* Empty, inside partition 0: shares no block. */
	set_partition(3, 7, "NONE", MCR_START + 1, 0, "");
	LM_CHECK(read_label(&disk) == LM_DISK_OK);
	LM_CHECK(label.partitions[1].overlaps == LM_DISK_NO_OVERLAP);
	LM_CHECK(label.partitions[2].overlaps == 0);
	LM_CHECK(label.partitions[3].overlaps == LM_DISK_NO_OVERLAP);
}

/* Writes the band header of partition 1 (LOD1). */
static void
set_band(uint32_t format, uint32_t valid_size_word, uint32_t hva_word,
    uint32_t microcode_word)
{
	uint8_t *b = block_of(LOD_START + LM_BAND_HEADER_BLOCK);

	put_word(b, LM_BAND_FORMAT_WORD, format);
	put_word(b, LM_BAND_VALID_SIZE_WORD, valid_size_word);
	put_word(b, LM_BAND_HIGHEST_VIRTUAL_ADDRESS_WORD, hva_word);
	put_word(b, LM_BAND_DESIRED_MICROCODE_VERSION_WORD, microcode_word);
}

static uint32_t
page_address(uint32_t page)
{
	return page << LM_BAND_PAGE_NUMBER_SHIFT;
}

LM_TEST(disk_band_header_reads_the_listed_words)
{
	lm_disk_t disk = valid_disk();
	lm_band_header_t h;

	set_band(LM_BAND_FORMAT_COMPRESSED, page_address(900),
	    page_address(2000) + 17, 323);
	LM_CHECK(read_label(&disk) == LM_DISK_OK);
	LM_CHECK(lm_band_read_header(&disk, &label, 1, &h) == LM_DISK_OK);
	LM_CHECK(h.format == LM_BAND_FORMAT_COMPRESSED);
	LM_CHECK(h.valid_size == 900 && h.valid_size_set);
	LM_CHECK(h.highest_virtual_page == 2000);
	LM_CHECK(h.microcode_version == 323);
}

LM_TEST(disk_band_header_words_use_the_halfword_and_page_rules)
{
	lm_disk_t disk = valid_disk();
	lm_band_header_t h;

	/* Bits above the mask and within the page are ignored; only the low
	 * halfword of the format and microcode words counts. */
	set_band(0xabcd0000u | LM_BAND_FORMAT_INCREMENTAL,
	    0xff000000u | page_address(LOD_SIZE) | 0xffu,
	    0xff000000u | page_address(0xffff) | 0x80u, 0x00070000u | 300u);
	LM_CHECK(read_label(&disk) == LM_DISK_OK);
	LM_CHECK(lm_band_read_header(&disk, &label, 1, &h) == LM_DISK_OK);
	LM_CHECK(h.format == LM_BAND_FORMAT_INCREMENTAL);
	LM_CHECK(h.valid_size == LOD_SIZE);
	LM_CHECK(h.highest_virtual_page == 0xffff);
	LM_CHECK(h.microcode_version == 300);
}

LM_TEST(disk_band_valid_size_at_the_floor_is_unset)
{
	lm_disk_t disk = valid_disk();
	lm_band_header_t h;

	LM_CHECK(read_label(&disk) == LM_DISK_OK);
	set_band(0, page_address(LM_BAND_VALID_SIZE_FLOOR), 0, 0);
	LM_CHECK(lm_band_read_header(&disk, &label, 1, &h) == LM_DISK_OK);
	LM_CHECK(!h.valid_size_set);
	set_band(0, page_address(LM_BAND_VALID_SIZE_FLOOR + 1), 0, 0);
	LM_CHECK(lm_band_read_header(&disk, &label, 1, &h) == LM_DISK_OK);
	LM_CHECK(h.valid_size_set);
}

LM_TEST(disk_band_valid_size_past_its_partition_is_rejected)
{
	lm_disk_t disk = valid_disk();
	lm_band_header_t h;

	LM_CHECK(read_label(&disk) == LM_DISK_OK);
	set_band(0, page_address(LOD_SIZE + 1), 0, 0);
	LM_CHECK(lm_band_read_header(&disk, &label, 1, &h) ==
	    LM_DISK_EBAND_VALID_SIZE);
}

LM_TEST(disk_band_header_needs_its_partition_and_block)
{
	lm_disk_t disk = valid_disk();
	lm_band_header_t h;

	set_partition(1, 7, "LOD1", LOD_START, LM_BAND_HEADER_BLOCK, "");
	LM_CHECK(read_label(&disk) == LM_DISK_OK);
	LM_CHECK(lm_band_read_header(&disk, &label, 1, &h) == LM_DISK_EBAND_SIZE);
	LM_CHECK(lm_band_read_header(&disk, &label, 2, &h) ==
	    LM_DISK_ENO_PARTITION);
	LM_CHECK(lm_band_read_header(&disk, &label, UINT32_MAX, &h) ==
	    LM_DISK_ENO_PARTITION);

	/* A label from a larger disk than the one read. */
	set_partition(1, 7, "LOD1", LOD_START, LOD_SIZE, "");
	LM_CHECK(read_label(&disk) == LM_DISK_OK);
	disk.blocks = LOD_START + 1;
	LM_CHECK(lm_band_read_header(&disk, &label, 1, &h) ==
	    LM_DISK_ETRUNCATED);
	disk.blocks = T80_BLOCKS;
	sd.fail_block = LOD_START + LM_BAND_HEADER_BLOCK;
	LM_CHECK(lm_band_read_header(&disk, &label, 1, &h) == LM_DISK_EREAD);
}

LM_TEST(disk_flagged_band_formats_are_unsupported)
{
	lm_band_header_t h = { 0 };

	LM_CHECK(lm_band_check_page_format(&h) == LM_DISK_OK);
	h.format = LM_BAND_FORMAT_COMPRESSED;
	LM_CHECK(lm_band_check_page_format(&h) == LM_DISK_EBAND_COMPRESSED);
	h.format = LM_BAND_FORMAT_INCREMENTAL;
	LM_CHECK(lm_band_check_page_format(&h) == LM_DISK_EBAND_INCREMENTAL);
	h.format = 7;
	LM_CHECK(lm_band_check_page_format(&h) == LM_DISK_EBAND_FORMAT);
	h.format = 0xffff;
	LM_CHECK(lm_band_check_page_format(&h) == LM_DISK_EBAND_FORMAT);
}

LM_TEST(disk_every_error_has_a_description)
{
	for (int e = LM_DISK_OK; e <= LM_DISK_EBAND_FORMAT; e++)
		LM_CHECK(strcmp(lm_disk_strerror((lm_disk_error_t)e),
		    "unknown disk error") != 0);
	LM_CHECK(strcmp(lm_disk_strerror((lm_disk_error_t)999),
	    "unknown disk error") == 0);
}
