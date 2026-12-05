/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The disk label and band-header reader. It reads a disk through a
 * caller-supplied block-read function, so it does no I/O of its own and
 * builds freestanding. Everything it reads is untrusted: every field is
 * validated against the layout in profiles/100/strata/disk.dl (generated into
 * lm/disk_layout.h) before it is returned, and a failure names the first
 * rule broken.
 *
 * A disk image stores each 32-bit word in four bytes, least significant
 * first (profiles/100/evidence/E11.md); a word's characters are its bytes in
 * that order, the first character in the low byte (disk.dl
 * word_encoding.character_order).
 */

#ifndef LM_DISK_H
#define LM_DISK_H

#include <stdbool.h>
#include <stdint.h>

#include "lm/disk_layout.h"
#include "lm/sha256.h"

/*
 * Reads `count` blocks of LM_DISK_BLOCK_BYTES from block `block` on into
 * `dst`. Returns 0 only after filling all count * LM_DISK_BLOCK_BYTES bytes,
 * and nonzero on failure. The reader asks only for blocks below
 * lm_disk_t.blocks.
 */
typedef int (*lm_disk_read_t)(void *ctx, uint32_t block, uint32_t count,
    void *dst);

/* A disk: its read function and its size in blocks. */
typedef struct lm_disk {
	lm_disk_read_t read;
	void *ctx;
	uint32_t blocks;
} lm_disk_t;

typedef enum lm_disk_error {
	LM_DISK_OK = 0,
	LM_DISK_EREAD,             /* the read function failed */
	LM_DISK_ETRUNCATED,        /* a block to read lies past the disk */
	LM_DISK_ECHECK,            /* the check word is not LABL */
	LM_DISK_EVERSION,          /* the version halfword is not 1 */
	LM_DISK_EGEOMETRY,         /* blocks per cylinder != heads * blocks per track */
	LM_DISK_EPACK_TYPE,        /* the geometry is no known pack type */
	LM_DISK_EDESCRIPTOR_SIZE,  /* words per partition out of range */
	LM_DISK_EPARTITION_COUNT,  /* the descriptors run past the label */
	LM_DISK_EPARTITION_RANGE,  /* a partition runs past the pack or disk */
	LM_DISK_ENO_PARTITION,     /* no partition with that index */
	LM_DISK_EBAND_SIZE,        /* the partition has no header block */
	LM_DISK_EBAND_VALID_SIZE,  /* the valid size exceeds the partition */
	/* Band decoding (lm/band.h). */
	LM_DISK_EBAND_INCREMENTAL, /* incremental bands are not decoded */
	LM_DISK_EBAND_FORMAT,      /* format word and low halfword disagree */
	LM_DISK_EBAND_WINDOW,      /* band ends before its region-table window */
	LM_DISK_EBAND_TABLES,      /* a region table lies outside the window */
	LM_DISK_EBAND_ORIGIN,      /* a fixed REGION-ORIGIN entry is wrong */
	LM_DISK_EBAND_REGION,      /* a region's extent or pages are malformed */
	LM_DISK_EBAND_UNCARRIED,   /* a region's pages lie past a page image */
	LM_DISK_EBAND_PAST_END,    /* the walk reaches the partition's last block */
	LM_DISK_EBAND_OVERLAP,     /* two regions place the same page */
	LM_DISK_EBAND_PLACEMENT,   /* a table page is not where it was read */
	LM_DISK_EBAND_BLOCKS,      /* blocks consumed differ from the valid size */
	LM_DISK_EBAND_HIGHEST,     /* regions end off the highest virtual page */
	LM_DISK_EBAND_SINK,        /* the page sink refused a page */
} lm_disk_error_t;

/* A short NUL-terminated description of an error code. */
const char *lm_disk_strerror(lm_disk_error_t error);

/*
 * A string field: `length` characters from byte `offset` of the label's
 * bytes, with trailing NULs dropped (the disk table's label.fields). A field has a
 * fixed width and no terminator, so a string that fills its field is whole
 * and a NUL inside one is kept. Read it with lm_disk_string().
 */
typedef struct lm_disk_string {
	uint16_t offset;
	uint16_t length;
} lm_disk_string_t;

/* Marks a partition that shares no block with an earlier one. */
#define LM_DISK_NO_OVERLAP UINT32_MAX

typedef struct lm_disk_partition {
	lm_disk_string_t name;
	uint32_t start;    /* first block */
	uint32_t size;     /* in blocks */
	lm_disk_string_t comment;
	/*
	 * The index of the first earlier partition sharing a block with this
	 * one, or LM_DISK_NO_OVERLAP. Overlap is reported, not rejected.
	 */
	uint32_t overlaps;
} lm_disk_partition_t;

typedef struct lm_disk_label {
	/* The label blocks, in the disk table's label.blocks order. */
	uint8_t bytes[LM_DISK_LABEL_WORDS * LM_DISK_BYTES_PER_WORD];

	uint32_t version;
	uint32_t cylinders;
	uint32_t heads;
	uint32_t blocks_per_track;
	uint32_t blocks_per_cylinder;
	uint32_t blocks;              /* cylinders * blocks per cylinder */
	const char *pack_type;        /* the pack type the geometry matches */

	lm_disk_string_t current_microload;
	lm_disk_string_t current_band;
	lm_disk_string_t drive_name;
	lm_disk_string_t pack_name;
	lm_disk_string_t comment;

	uint32_t partition_count;
	uint32_t words_per_partition;
	lm_disk_partition_t partitions[LM_DISK_MAX_PARTITIONS];

	/* After LM_DISK_EPARTITION_RANGE, the index of the partition. */
	uint32_t bad_partition;
} lm_disk_label_t;

/*
 * Reads and validates the label of `disk` into `label`. On failure the
 * contents of `label` other than bad_partition are unspecified.
 *
 * Two rules go beyond what READ-DISK-LABEL tests, as input validation: the
 * geometry must be one of the pack types disk.dl lists (so a label never
 * describes more than the largest pack), and every partition must lie
 * within both that pack and `disk`; one partition out of range rejects the
 * whole label.
 */
lm_disk_error_t lm_disk_read_label(const lm_disk_t *disk,
    lm_disk_label_t *label);

/* The characters of a string field of `label`. */
const uint8_t *lm_disk_string(const lm_disk_label_t *label,
    lm_disk_string_t s);

/* Compares a string field with a NUL-terminated name. */
bool lm_disk_string_equals(const lm_disk_label_t *label, lm_disk_string_t s,
    const char *name);

/*
 * The SHA-256 of blocks [first, first + count) of `disk`, as a state
 * image's IDNT records the base image's and its partitions'. False when
 * the range lies past disk->blocks or a block cannot be read, *digest then
 * unspecified.
 */
bool lm_disk_sha256(const lm_disk_t *disk, uint32_t first, uint32_t count,
    uint8_t digest[LM_SHA256_BYTES]);

/*
 * The system-communication words the disk table's band.words lists. `format` is
 * the format word's low halfword, as DESCRIBE-PARTITION reads it; the
 * band decoder (lm/band.h) also reads the whole word.
 */
typedef struct lm_band_header {
	uint32_t format;            /* low halfword */
	uint32_t valid_size;       /* pages */
	bool valid_size_set;        /* above LM_BAND_VALID_SIZE_FLOOR */
	uint32_t highest_virtual_page;
	uint32_t microcode_version; /* low halfword */
} lm_band_header_t;

/*
 * Reads the header of partition `index` of `label`, a label
 * lm_disk_read_label returned for `disk`, and checks that the partition
 * holds the header block and, when the valid size is set, that many pages
 * (a page is a block; this bound is input validation, not a system rule).
 */
lm_disk_error_t lm_band_read_header(const lm_disk_t *disk,
    const lm_disk_label_t *label, uint32_t index, lm_band_header_t *header);

#endif
