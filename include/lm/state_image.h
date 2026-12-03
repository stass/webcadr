/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The state image reader and writer (design.md section 10.3, version 2;
 * MACH is docs/state-contract.md section 6.2). Only version 2 is read.
 * An image is a little-endian byte string: a 32-byte header, then the
 * sections IDNT, MACH, AMEM, PMEM, DISK, the optional device record DEVS
 * (docs/state-contract.md 6.3) and END, each a 16-byte section header,
 * its payload and zero padding to a multiple of 8. END holds the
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
#include "lm/device_record.h"
#include "lm/disk_layout.h"
#include "lm/mem.h"
#include "lm/sha256.h"
#include "lm/word.h"

#define LM_STATE_IMAGE_VERSION 2u
#define LM_STATE_IMAGE_SECTIONS 6u        /* without DEVS */
#define LM_STATE_IMAGE_SECTIONS_DEVS 7u   /* with DEVS */
#define LM_STATE_IMAGE_HEADER_BYTES 32u
#define LM_STATE_SECTION_HEADER_BYTES 16u
#define LM_STATE_IDNT_BYTES 160u
#define LM_STATE_MACH_BYTES 160u
#define LM_STATE_PROFILE_BYTES 16u
#define LM_STATE_NAME_BYTES 4u
#define LM_STATE_OVERLAY_BYTES 16u

/* A frame is a page of words (layout.json address_space); a recorded disk
 * block is one disk.json block. */
#define LM_STATE_FRAME_WORDS LM_PAGE_SIZE
#define LM_STATE_BLOCK_BYTES LM_DISK_BLOCK_BYTES

/*
 * AMEM holds the whole A-memory window (the reader checks the window's
 * size). M-memory is not recorded: it equals A-memory words 0-37 octal
 * (docs/state-contract.md section 1).
 */
#define LM_STATE_A_WORDS 1024u

/* The A-memory word groups MACH carries (docs/state-contract.md 6.1). */
#define LM_STATE_CONS_CACHE_WORDS 5u
#define LM_STATE_SCAV_WORDS 6u

/* Deterministic time: the 60 Hz tick comes every 16667 microseconds. */
#define LM_STATE_TICK_US 16667u

/* MACH flags. Bit 0: time is deterministic. Bit 1: the image is partial. */
#define LM_STATE_FLAG_DETERMINISTIC 1u
#define LM_STATE_FLAG_PARTIAL 2u

/* MACH processor flags. Bit 0: a sequence break is requested. */
#define LM_STATE_PROCESSOR_SB_REQUEST 1u

/* ap, ipmark, sp and sb are virtual word addresses of 24 bits. */
#define LM_STATE_ADDRESS_MASK 0xffffffu

/* pc is below 2^25, so 4 * pointer(fef) + 2 * pc cannot wrap 32 bits. */
#define LM_STATE_PC_LIMIT (1u << 25)

/*
 * Resource limits of the reader, not guest facts: configured memory fits
 * the store of lm/mem.h, and the disk is no larger than the largest pack a label
 * can describe. LM_STATE_IMAGE_MAX_BYTES is the largest image within them.
 */
#define LM_STATE_MAX_FRAMES LM_STORE_MAX_FRAMES
#define LM_STATE_MAX_DISK_BLOCKS LM_DISK_MAX_BLOCKS
#define LM_STATE_IMAGE_MAX_BYTES \
	((uint64_t)LM_STATE_IMAGE_HEADER_BYTES + \
	    LM_STATE_IMAGE_SECTIONS_DEVS * LM_STATE_SECTION_HEADER_BYTES + \
	    LM_STATE_IDNT_BYTES + \
	    LM_STATE_MACH_BYTES + \
	    16u + 4u * LM_STATE_A_WORDS + \
	    16u + (uint64_t)LM_STATE_MAX_FRAMES * (8u + 4u * LM_STATE_FRAME_WORDS) + \
	    32u + (uint64_t)LM_STATE_MAX_DISK_BLOCKS * (8u + LM_STATE_BLOCK_BYTES) + \
	    LM_DEVICE_RECORD_BYTES + \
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

/*
 * MACH: the serialized fields of the machine state, in the order and with
 * the meaning of docs/state-contract.md section 6.1. A "word" is a guest
 * word with its tag bits; an address is a 24-bit virtual word address.
 */
typedef struct lm_state_mach {
	uint64_t icount;            /* macroinstructions completed */
	uint64_t vtime;             /* virtual microseconds: icount + clock reads */
	uint64_t next_tick;         /* virtual time of the next 60 Hz tick */
	uint64_t timer_due;         /* virtual time the timer fires; 0 not armed */
	uint64_t events_delivered;  /* replayed events delivered */
	uint32_t flags;             /* LM_STATE_FLAG_* */
	lm_q_t fef;                 /* the running function */
	uint32_t pc;                /* halfword index within fef */
	uint32_t ap;                /* current frame */
	uint32_t ipmark;            /* newest open call block */
	uint32_t sp;                /* top of the regular PDL */
	uint32_t sb;                /* top of the special PDL */
	lm_q_t t;                   /* last value */
	lm_q_t trap_ap_level;
	uint32_t processor_flags;   /* LM_STATE_PROCESSOR_* */
	lm_q_t scons_cache[LM_STATE_CONS_CACHE_WORDS];
	lm_q_t lcons_cache[LM_STATE_CONS_CACHE_WORDS];
	lm_q_t findcore_scan;       /* frame number, at most configured_frames */
	lm_q_t aging_scan;          /* frame number, at most configured_frames */
	lm_q_t scav[LM_STATE_SCAV_WORDS];
	lm_q_t tv_clock_counter;
	uint32_t bus_status;        /* bus interface status, unclassified */
} lm_state_mach_t;

/*
 * Everything in an image but its frame and block records: the fixed
 * sections whole, the record headers of PMEM and DISK, and the device
 * record when the image has DEVS. With the record's TV memory this is
 * about 136 KiB: keep it off a small (Wasm) stack.
 */
typedef struct lm_state_image {
	lm_state_ident_t ident;
	lm_state_mach_t mach;
	lm_q_t a_memory[LM_STATE_A_WORDS];
	uint32_t configured_frames;   /* PMEM: frames of configured memory */
	uint32_t frames_recorded;
	uint64_t write_generation;    /* DISK: block writes since the base */
	uint8_t overlay[LM_STATE_OVERLAY_BYTES]; /* all zero: blocks recorded */
	uint32_t blocks_recorded;
	bool has_devices;             /* DEVS present; else devices is zero */
	lm_device_record_t devices;   /* DEVS, record version 1 */
} lm_state_image_t;

/* The first rule an image breaks. */
typedef enum lm_state_error {
	LM_STATE_OK = 0,
	/* Framing. */
	LM_STATE_ESIZE,          /* shorter than a header, or size field differs */
	LM_STATE_EMAGIC,         /* the magic is not LMSTATE\0 */
	LM_STATE_EVERSION,       /* the version is not 2 */
	LM_STATE_ECOUNT,         /* the section count is not 6 or 7 */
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
	LM_STATE_EFLAGS,         /* undefined MACH or processor flag bits */
	LM_STATE_ETIME,          /* time fields break the deterministic rules */
	LM_STATE_ESTACK,         /* ap, ipmark, sp, sb wide or out of order */
	LM_STATE_EPC,            /* fef not a FEF pointer, or pc too large */
	LM_STATE_ESCAN,          /* a frame scan past configured memory */
	LM_STATE_EMEMORY,        /* configured frames 0 or over the limit */
	LM_STATE_EORDER,         /* record numbers not strictly increasing */
	LM_STATE_EBOUNDS,        /* a record's frame or block is out of range */
	LM_STATE_EZERO_FRAME,    /* an all-zero frame in a complete image */
	LM_STATE_EOVERLAY,       /* overlay identifier disagrees with the
	                            records, or names one in a partial image */
	LM_STATE_EDEVICES,       /* DEVS's record version or a field out of
	                            range (docs/state-contract.md 6.3) */
	/* The caller's side. */
	LM_STATE_EPARTIAL,       /* a partial image for a sink without absence */
	LM_STATE_ESINK,          /* a sink callback refused */
	LM_STATE_ESOURCE,        /* a source callback failed */
	LM_STATE_ECAPACITY,      /* the output buffer is too small */
} lm_state_error_t;

/* A short NUL-terminated description of an error code. */
const char *lm_state_strerror(lm_state_error_t error);

/*
 * Whether the image is partial (flag bit 1, docs/state-contract.md 6.2).
 * In a partial image the recorded frames and disk blocks are the present
 * ones: every other frame below configured_frames and every other block
 * of the disk is absent, and an engine that reaches one stops with FAULT
 * naming it. In a complete image an unrecorded frame is all zero and an
 * unrecorded block is the base image's (or the host overlay's).
 */
static inline bool
lm_state_image_partial(const lm_state_image_t *image)
{
	return (image->mach.flags & LM_STATE_FLAG_PARTIAL) != 0;
}

/*
 * Where the reader delivers an image, after it has validated all of it.
 * Each callback may be NULL; one that returns false stops the read with
 * LM_STATE_ESINK. begin sees the decoded image first; frame then gets each
 * recorded frame in increasing frame order with its words decoded, and
 * block each recorded disk block in increasing block order.
 *
 * For a partial image what is delivered is the present set, and a sink
 * must keep note of it to fault on an absent frame or block. Only a sink
 * that sets `partial` does: the reader refuses a partial image for any
 * other with LM_STATE_EPARTIAL before begin, so a sink that does not
 * model absence never loads absent frames as zero.
 */
typedef struct lm_state_sink {
	bool (*begin)(void *ctx, const lm_state_image_t *image);
	bool (*frame)(void *ctx, uint32_t frame,
	    const lm_q_t words[LM_STATE_FRAME_WORDS]);
	bool (*block)(void *ctx, uint32_t block,
	    const uint8_t bytes[LM_STATE_BLOCK_BYTES]);
	void *ctx;
	bool partial;   /* accepts a partial image and tracks absence */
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
 * configures a store of image->configured_frames frames with lm_mem_init(),
 * or for a partial image lm_mem_init_partial(), which leaves every frame
 * absent (both want a power of two, and also empty every xlate entry and
 * device slot); frame loads each recorded frame with lm_mem_load_frame().
 * So in a partial image's store exactly the recorded frames are present,
 * and an access to any other stops with LM_MEM_ABSENT naming it. Disk
 * blocks are not delivered anywhere: the runtime has no disk yet, so no
 * block, absent or not, can be reached; a disk layer must keep a partial
 * image's unrecorded blocks absent. lm_mem_report() says why a refused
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
 * of `out` are unspecified and *size is not set.
 */
lm_state_error_t lm_state_image_write(const lm_state_image_t *image,
    const lm_state_source_t *source, uint8_t *out, size_t capacity,
    size_t *size);

#endif
