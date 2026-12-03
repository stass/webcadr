/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The state image reader and writer (design.md section 10.3, version 1).
 * An image is a little-endian byte string: a 32-byte header, then the
 * sections IDNT, MACH, AMEM, PMEM, DISK and END, each a 16-byte section
 * header, its payload and zero padding to a multiple of 8. END holds the
 * SHA-256 of every byte before its section header.
 *
 * The reader takes the whole image in memory and treats it as untrusted.
 * It validates the image completely before it hands anything over: the
 * framing (magic, version, count, size, tags in order, lengths, reserved
 * fields and padding, nothing after END), then the digest, then every
 * section against this profile (the rules are listed at lm_state_error_t).
 * Only then does it fill lm_state_image_t and pass the recorded frames and
 * disk blocks to a sink, so a rejected image delivers nothing.
 *
 * The writer is the reader's inverse: from the same content it produces the
 * same bytes, so an image read and written again is byte-identical. It
 * validates what it wrote with the reader before it reports success, so it
 * never emits an image the reader rejects.
 *
 * Both work on caller memory, do no I/O and build freestanding.
 *
 * The names here describe the file. The machine state of design.md section
 * 5.1, which a later stage fills from an image, is a different type.
 */

#ifndef LM_STATE_IMAGE_H
#define LM_STATE_IMAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/address_layout.h"
#include "lm/disk_layout.h"
#include "lm/mem.h"
#include "lm/sha256.h"
#include "lm/word.h"

#define LM_STATE_IMAGE_VERSION 1u
#define LM_STATE_IMAGE_SECTIONS 6u
#define LM_STATE_IMAGE_HEADER_BYTES 32u
#define LM_STATE_SECTION_HEADER_BYTES 16u
#define LM_STATE_IDNT_BYTES 160u
#define LM_STATE_MACH_BYTES 88u
#define LM_STATE_PROFILE_BYTES 16u
#define LM_STATE_NAME_BYTES 4u
#define LM_STATE_OVERLAY_BYTES 16u

/* A frame is a page of words (layout.json address_space); a recorded disk
 * block is one disk.json block. */
#define LM_STATE_FRAME_WORDS LM_PAGE_SIZE
#define LM_STATE_BLOCK_BYTES LM_DISK_BLOCK_BYTES

/* AMEM holds all of A-memory, the whole A-memory window (the reader checks
 * the window's size), and the 32 words of M-memory (design.md 10.3). */
#define LM_STATE_A_WORDS 1024u
#define LM_STATE_M_WORDS 32u

/*
 * The PDL buffer has 1024 words: the reference converts a buffer index to a
 * virtual address modulo 1024 (docs/reference.md, State and digest).
 */
#define LM_STATE_PDL_BUFFER_WORDS 1024u
/* sp is the 24-bit pointer field of that conversion (same section). */
#define LM_STATE_PDL_ADDRESS_MASK 0xffffffu

/* MACH flags. Bit 0: time is deterministic. No other bit is defined. */
#define LM_STATE_FLAG_DETERMINISTIC 1u

/*
 * Resource limits of the reader, not guest facts: configured memory fits
 * the store of lm/mem.h, and the disk is no larger than the largest pack a label
 * can describe. LM_STATE_IMAGE_MAX_BYTES is the largest image within them.
 */
#define LM_STATE_MAX_FRAMES LM_STORE_MAX_FRAMES
#define LM_STATE_MAX_DISK_BLOCKS LM_DISK_MAX_BLOCKS
#define LM_STATE_IMAGE_MAX_BYTES \
	((uint64_t)LM_STATE_IMAGE_HEADER_BYTES + \
	    6u * LM_STATE_SECTION_HEADER_BYTES + LM_STATE_IDNT_BYTES + \
	    LM_STATE_MACH_BYTES + \
	    16u + 4u * (LM_STATE_A_WORDS + LM_STATE_M_WORDS) + \
	    16u + (uint64_t)LM_STATE_MAX_FRAMES * (8u + 4u * LM_STATE_FRAME_WORDS) + \
	    32u + (uint64_t)LM_STATE_MAX_DISK_BLOCKS * (8u + LM_STATE_BLOCK_BYTES) + \
	    LM_SHA256_BYTES)

/* A partition IDNT names: the current band or the current microload. */
typedef struct lm_state_partition {
	uint8_t name[LM_STATE_NAME_BYTES];  /* printable ASCII, NUL-padded */
	uint32_t first;                     /* first block */
	uint32_t blocks;
	uint8_t sha256[LM_SHA256_BYTES];    /* of the partition in the base image */
} lm_state_partition_t;

/* IDNT: the profile and the disk the state belongs to. */
typedef struct lm_state_ident {
	uint8_t profile[LM_STATE_PROFILE_BYTES]; /* NUL-padded */
	lm_q_t microcode_version;           /* %MICROCODE-VERSION-NUMBER */
	uint32_t block_bytes;
	uint32_t disk_blocks;
	uint8_t disk_sha256[LM_SHA256_BYTES]; /* of the base disk image */
	lm_state_partition_t band;
	lm_state_partition_t microload;
} lm_state_ident_t;

/* MACH: the oracle's register view (design.md 10.3; provisional there). */
typedef struct lm_state_mach {
	uint64_t instructions;      /* instructions completed */
	uint32_t pc;                /* virtual byte address about to dispatch */
	lm_q_t fef;                 /* the word at the frame pointer */
	uint32_t ap;
	uint32_t sp;
	lm_q_t sb;                  /* A-memory word of the special PDL pointer */
	lm_q_t sg;                  /* A-memory word of the current stack group */
	uint32_t pdl_base;          /* virtual address of PDL buffer word head */
	uint32_t pdl_live;          /* live PDL buffer words, head to pointer */
	uint32_t lc;
	uint32_t interrupt_control;
	uint32_t bus_interrupt_status;
	uint32_t flags;             /* LM_STATE_FLAG_* */
	uint64_t next_tick;         /* next 60 Hz tick, in instructions */
	uint64_t timer;             /* interval timer count, 0 when not armed */
	uint64_t events;            /* replayed events delivered */
	uint32_t pdl_pointer;
	uint32_t pdl_head;
} lm_state_mach_t;

/*
 * Everything in an image but its frame and block records: the fixed
 * sections whole, and the record headers of PMEM and DISK.
 */
typedef struct lm_state_image {
	lm_state_ident_t ident;
	lm_state_mach_t mach;
	lm_q_t a_memory[LM_STATE_A_WORDS];
	lm_q_t m_memory[LM_STATE_M_WORDS];
	uint32_t configured_frames;   /* PMEM: frames of configured memory */
	uint32_t frames_recorded;
	uint64_t write_generation;    /* DISK: block writes since the base */
	uint8_t overlay[LM_STATE_OVERLAY_BYTES]; /* all zero: blocks recorded */
	uint32_t blocks_recorded;
} lm_state_image_t;

/* The first rule an image breaks. */
typedef enum lm_state_error {
	LM_STATE_OK = 0,
	/* Framing. */
	LM_STATE_ESIZE,          /* shorter than a header, or size field differs */
	LM_STATE_EMAGIC,         /* the magic is not LMSTATE\0 */
	LM_STATE_EVERSION,       /* the version is not 1 */
	LM_STATE_ECOUNT,         /* the section count is not 6 */
	LM_STATE_ETAG,           /* a section tag is out of place */
	LM_STATE_ETRUNCATED,     /* a section runs past the end of the file */
	LM_STATE_ERESERVED,      /* a reserved field or padding is nonzero */
	LM_STATE_ETRAILING,      /* bytes follow END */
	LM_STATE_EDIGEST,        /* END is not the SHA-256 of what precedes it */
	/* Content. */
	LM_STATE_ELENGTH,        /* a payload length disagrees with its content */
	LM_STATE_EPROFILE,       /* IDNT names another profile */
	LM_STATE_EGEOMETRY,      /* block, frame or A-memory geometry differs */
	LM_STATE_EIDENT,         /* disk size, partition name or range invalid */
	LM_STATE_EFLAGS,         /* undefined MACH flag bits */
	LM_STATE_EEVENTS,        /* events delivered without deterministic time */
	LM_STATE_EPDL,           /* PDL buffer fields inconsistent */
	LM_STATE_EMEMORY,        /* configured frames 0 or over the limit */
	LM_STATE_EORDER,         /* record numbers not strictly increasing */
	LM_STATE_EBOUNDS,        /* a record's frame or block is out of range */
	LM_STATE_EZERO_FRAME,    /* an all-zero frame is recorded */
	LM_STATE_EOVERLAY,       /* overlay identifier and records disagree */
	/* The caller's side. */
	LM_STATE_ESINK,          /* a sink callback refused */
	LM_STATE_ESOURCE,        /* a source callback failed */
	LM_STATE_ECAPACITY,      /* the output buffer is too small */
} lm_state_error_t;

/* A short NUL-terminated description of an error code. */
const char *lm_state_strerror(lm_state_error_t error);

/*
 * Where the reader delivers an image, after it has validated all of it.
 * Each callback may be NULL; one that returns false stops the read with
 * LM_STATE_ESINK. begin sees the decoded image first; frame then gets each
 * recorded frame in increasing frame order with its words decoded, and
 * block each recorded disk block in increasing block order.
 */
typedef struct lm_state_sink {
	bool (*begin)(void *ctx, const lm_state_image_t *image);
	bool (*frame)(void *ctx, uint32_t frame,
	    const lm_q_t words[LM_STATE_FRAME_WORDS]);
	bool (*block)(void *ctx, uint32_t block,
	    const uint8_t bytes[LM_STATE_BLOCK_BYTES]);
	void *ctx;
} lm_state_sink_t;

/*
 * Reads the image of `size` bytes at `bytes` into *image and delivers its
 * records to `sink` (which may be NULL). On failure *image is unspecified
 * and the sink saw nothing, unless the error is LM_STATE_ESINK.
 */
lm_state_error_t lm_state_image_read(const uint8_t *bytes, size_t size,
    lm_state_image_t *image, const lm_state_sink_t *sink);

/*
 * A sink that loads the frames into the store of lm/mem.h: begin
 * configures a store of image->configured_frames frames with lm_mem_init()
 * (which wants a power of two, and also empties every xlate entry and
 * device slot), frame writes each word with lm_mem_write_phys(). Disk
 * blocks are not delivered anywhere; lm_mem_report() says why a refused
 * callback refused. ctx is unused.
 */
extern const lm_state_sink_t lm_state_store_sink;

/*
 * Where the writer gets an image's records: frame fills the index'th of
 * image->frames_recorded frames, block the index'th of
 * image->blocks_recorded blocks, each with its number. Both arrive zeroed,
 * so what a callback leaves unwritten is written as zero. A NULL callback, or
 * one that returns false, stops the write with LM_STATE_ESOURCE.
 */
typedef struct lm_state_source {
	bool (*frame)(void *ctx, uint32_t index, uint32_t *frame,
	    lm_q_t words[LM_STATE_FRAME_WORDS]);
	bool (*block)(void *ctx, uint32_t index, uint32_t *block,
	    uint8_t bytes[LM_STATE_BLOCK_BYTES]);
	void *ctx;
} lm_state_source_t;

/*
 * The size in bytes of the image of `image`, from its record counts. Not
 * above LM_STATE_IMAGE_MAX_BYTES when the counts are within the limits.
 */
uint64_t lm_state_image_size(const lm_state_image_t *image);

/*
 * Writes the image of `image` and the records of `source` into `out`, which
 * holds `capacity` bytes, and sets *size to the bytes written. Fails with
 * LM_STATE_ECAPACITY when lm_state_image_size() exceeds capacity, and with
 * the reader's error when the content breaks a rule; on failure the bytes
 * of `out` are unspecified.
 */
lm_state_error_t lm_state_image_write(const lm_state_image_t *image,
    const lm_state_source_t *source, uint8_t *out, size_t capacity,
    size_t *size);

#endif
