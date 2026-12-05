/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The state image reader and writer, version 3 (docs/state-contract.md
 * sections 2 to 4). An image is a little-endian byte string: a 32-byte
 * header, then the sections IDNT, CPU, AMEM, PDLB, MAPS, IMEM, DMEM,
 * PMEM, DISK, DEVS and END, each a 16-byte section header and a payload
 * whose length is a multiple of 8; a partial image (CPU flags bit 0) may
 * omit IMEM, DMEM or both. END holds the SHA-256 of every byte before its
 * section header. Every layout comes from the generated lm/state_layout.h
 * (profiles/100/strata/state-image.dl and devices.dl).
 *
 * The reader takes the whole image in memory and treats it as untrusted.
 * It applies the reader rules of section 4 in the contract's order and
 * returns the first broken rule; it delivers nothing until every rule has
 * passed. What it delivers is a view: the payloads in place, read through
 * the lm_state_view_ functions, which fill the machine's structures.
 *
 * The writer serialises a machine (lm_cadr_t and its fetch source, the
 * physical memory, the disk's records and the device record), sets every
 * byte it emits, and checks what it wrote with the reader before it
 * reports success, so it never emits an image the reader rejects.
 *
 * Loading and saving through the public API, with the load and save
 * refusals of section 5, are built on these. Both work on caller memory,
 * do no I/O and build freestanding.
 */

#ifndef LM_STATE_IMAGE_H
#define LM_STATE_IMAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/cadr.h"
#include "lm/cadr_memory.h"
#include "lm/disk_layout.h"
#include "lm/sha256.h"
#include "lm/state_layout.h"

#define LM_STATE_IMAGE_VERSION 3u
#define LM_STATE_TICK_US 16667u                 /* the 60 Hz tick period */
#define LM_STATE_COUNT_LIMIT (UINT64_C(1) << 63) /* rule C4 */
#define LM_STATE_FRAME_WORDS 256u
#define LM_STATE_MAX_FRAMES 15360u
#define LM_STATE_BLOCK_BYTES 1024u
#define LM_STATE_MAX_DISK_BLOCKS LM_DISK_MAX_BLOCKS
#define LM_STATE_OVERLAY_BYTES 16u
#define LM_STATE_NAME_BYTES 4u
/* The header, eleven section headers and every fixed payload (section 2). */
#define LM_STATE_IMAGE_FIXED_BYTES 154528u

/* The reader rules of section 4, and the writer's own failures. */
typedef enum lm_state_rule {
	LM_STATE_OK = 0,
	LM_STATE_F1, LM_STATE_F2, LM_STATE_F3, LM_STATE_F4, LM_STATE_F5,
	LM_STATE_F6, LM_STATE_F7, LM_STATE_F8, LM_STATE_F9, LM_STATE_F10,
	LM_STATE_F11, LM_STATE_F12,
	LM_STATE_D1,
	LM_STATE_L1, LM_STATE_L2, LM_STATE_R1, LM_STATE_W1,
	LM_STATE_I1, LM_STATE_I2, LM_STATE_I3, LM_STATE_I4, LM_STATE_I5,
	LM_STATE_C1, LM_STATE_C2, LM_STATE_C3, LM_STATE_C4,
	LM_STATE_M1, LM_STATE_M2,
	LM_STATE_P1, LM_STATE_P2, LM_STATE_P3, LM_STATE_P4, LM_STATE_P5,
	LM_STATE_P6,
	LM_STATE_K1, LM_STATE_K2, LM_STATE_K3, LM_STATE_K4, LM_STATE_K5,
	LM_STATE_K6,
	LM_STATE_V1, LM_STATE_V2, LM_STATE_V3, LM_STATE_V4,
	LM_STATE_ESPACE,  /* writer: the output buffer is too small */
	LM_STATE_ESOURCE, /* writer: the source gave no record or an invalid one */
	/* The load and save refusals of section 5 (lm/state_core.h), named as their samples. */
	LM_STATE_PROM_OTHER,         /* the PROM image is not the profile's */
	LM_STATE_IMEM_MISSING,       /* IMEM omitted and not supplied */
	LM_STATE_IMEM_OTHER,         /* IMEM supplied with other contents */
	LM_STATE_DMEM_MISSING,
	LM_STATE_DMEM_OTHER,
	LM_STATE_FRAMES_OTHER,       /* another configured frame count (decision O1) */
	LM_STATE_DISK_OTHER,         /* another base disk */
	LM_STATE_OVERLAY_GENERATION, /* another overlay, or it at another generation */
	LM_STATE_OVERLAY_CAPACITY,   /* more blocks than the overlay holds */
	LM_STATE_OVERLAY_NOT_EMPTY,  /* the overlay holds blocks already */
	LM_STATE_STOPPED,            /* save: the machine stopped FAULT or UNIMPLEMENTED */
	LM_STATE_RULES
} lm_state_rule_t;

/*
 * The rule's identifier, such as "F7", or the refusal's sample name, such
 * as "prom-other"; "OK" for LM_STATE_OK.
 */
const char *lm_state_rule_name(lm_state_rule_t rule);

#ifdef LM_STATE_SEEDED
/*
 * The rule whose check a seeded build leaves out (make check-seeded): the
 * reader then lets that rule's samples through, or reports another rule.
 */
extern lm_state_rule_t lm_state_seed_skip;
/* When set, the writer leaves MD out of the CPU record, writing 0 (the cut harness's seed). */
extern bool lm_state_seed_drop_md;
#endif

/*
 * S(F, B) of section 2: the largest image of a machine with F configured
 * frames and a disk of B blocks. Every argument the contract allows keeps
 * it far below 2^63.
 */
uint64_t lm_state_image_max(uint32_t frames, uint32_t disk_blocks);

/*
 * The prefix lm_state_facts() reads: the header and every section up to
 * PMEM's fixed part in a complete image (section 5).
 */
#define LM_STATE_PREFIX_BYTES 154416u
_Static_assert(LM_STATE_PREFIX_BYTES == LM_STATE_HEADER_SIZE + 8u * 16u + LM_STATE_IDNT_SIZE +
                   LM_STATE_CPU_SIZE + LM_STATE_AMEM_SIZE + LM_STATE_PDLB_SIZE + LM_STATE_MAPS_SIZE +
                   LM_STATE_IMEM_SIZE + LM_STATE_DMEM_SIZE + LM_STATE_PMEM_SIZE,
               "the header, eight section headers and the payloads up to PMEM's fixed part");

/* What an image's prefix says, untrusted until the whole image is read. */
typedef struct lm_state_facts {
	uint64_t file_size;   /* the header's, at most the limit (rule F2) */
	uint32_t frames;      /* the configured frames, 1 to LM_STATE_MAX_FRAMES */
	uint32_t disk_blocks; /* 1 to LM_STATE_MAX_DISK_BLOCKS */
	bool partial;         /* CPU flags bit 0 */
	bool imem;            /* IMEM present */
	bool dmem;            /* DMEM present */
} lm_state_facts_t;

/*
 * Reads prefix[0, size), the first min(file length, LM_STATE_PREFIX_BYTES)
 * bytes of an image, and applies the rules whose fields it reads (section
 * 5: F1 to F10, L1, L2, R1, W1, I2, I3, P1, P2), F2 against the smaller of
 * limit and the absolute maximum. On LM_STATE_OK fills *out; on any other
 * result *out is untouched.
 */
lm_state_rule_t lm_state_facts(const uint8_t *prefix, size_t size, uint64_t limit,
    lm_state_facts_t *out);

/* The loading machine, which bounds rule F2. */
typedef struct lm_state_bounds {
	uint64_t limit;        /* the host's bound on the file */
	uint32_t frames;       /* the configured frames */
	uint32_t disk_blocks;  /* the declared base disk's blocks */
} lm_state_bounds_t;

/* The sections of an accepted image, in place; NULL for an omitted one. */
typedef struct lm_state_view {
	const uint8_t *payload[LM_STATE_SECTIONS];
	uint64_t length[LM_STATE_SECTIONS];
} lm_state_view_t;

/*
 * Applies every reader rule to image[0, size). On LM_STATE_OK fills *view,
 * which points into image; on any other result *view is untouched.
 */
lm_state_rule_t lm_state_image_read(const uint8_t *image, size_t size,
    const lm_state_bounds_t *bounds, lm_state_view_t *view);

/* A partition, as IDNT names it. */
typedef struct lm_state_partition {
	char name[LM_STATE_NAME_BYTES];   /* NUL-padded */
	uint32_t first;
	uint32_t length;
	uint8_t sha256[LM_SHA256_BYTES];
} lm_state_partition_t;

/*
 * IDNT without the control-store and dispatch-memory digests, which the
 * writer computes from the machine and the reader checks (rule M2). The
 * profile name and bytes per block are the profile's.
 */
typedef struct lm_state_identity {
	uint32_t disk_blocks;
	uint8_t disk_sha256[LM_SHA256_BYTES];
	lm_state_partition_t band;
	lm_state_partition_t microload;
	uint8_t prom_sha256[LM_SHA256_BYTES];
} lm_state_identity_t;

/* The disk's fixed part. */
typedef struct lm_state_disk {
	uint64_t generation;
	uint8_t overlay[LM_STATE_OVERLAY_BYTES]; /* all zero: the records are the disk's */
} lm_state_disk_t;

/* Reading an accepted view. */
bool lm_state_view_partial(const lm_state_view_t *view);
void lm_state_view_identity(const lm_state_view_t *view, lm_state_identity_t *out);
void lm_state_view_disk(const lm_state_view_t *view, lm_state_disk_t *out);
uint32_t lm_state_view_configured_frames(const lm_state_view_t *view);
uint32_t lm_state_view_frames(const lm_state_view_t *view);
uint32_t lm_state_view_blocks(const lm_state_view_t *view);
/* Record i, i below the recorded count: its number, and its 256 words or 1,024 bytes. */
const uint8_t *lm_state_view_frame(const lm_state_view_t *view, uint32_t i, uint32_t *number);
const uint8_t *lm_state_view_block(const lm_state_view_t *view, uint32_t i, uint32_t *number);
/* The device record, LM_STATE_DEVS_BYTES as DEVS holds it. */
const uint8_t *lm_state_view_devs(const lm_state_view_t *view);

/*
 * Supplies a partial image's omitted IMEM or DMEM, in the section's
 * encoding, for a load (section 5): each omitted section's contents must
 * be given, LM_STATE_IMEM_MISSING or LM_STATE_DMEM_MISSING otherwise, and
 * be the section's length and hold its widths and hash to IDNT's digest, LM_STATE_IMEM_OTHER
 * or LM_STATE_DMEM_OTHER otherwise. On LM_STATE_OK the view reads the
 * supplied contents as the section's, so they must outlive it; on any
 * other result the view is unchanged. A present section ignores its
 * argument.
 */
lm_state_rule_t lm_state_view_supply(lm_state_view_t *view, const uint8_t *imem,
    size_t imem_size, const uint8_t *dmem, size_t dmem_size);

/*
 * Fills the processor from CPU, AMEM, PDLB, MAPS and, when present, IMEM
 * and DMEM: every register, memory, pending item and count of
 * docs/state-contract.md section 1, the control store and the mode
 * register into m->fetch. m must have been initialised (lm_cadr_init);
 * an omitted IMEM or DMEM leaves the control store or dispatch memory as
 * it was.
 */
void lm_state_view_cpu(const lm_state_view_t *view, lm_cadr_t *m);

/*
 * Fills physical memory from PMEM: every word 0, then the recorded
 * frames. In a complete image every frame is present; in a partial image
 * the recorded frames are and every other one is absent (section 3.6).
 * memory's configured frames must be the view's, which rule P5 holds each
 * recorded frame number below.
 */
void lm_state_view_memory(const lm_state_view_t *view, lm_cadr_physical_t *memory);

_Static_assert(LM_STATE_MAX_FRAMES <= LM_CADR_FRAMES_MAX, "physical memory holds every image's frames");

/*
 * The disk's records for the writer: count records in increasing number
 * order; record(context, i, &number) returns record i's 1,024 bytes, or
 * NULL to fail the write with LM_STATE_ESOURCE.
 */
typedef struct lm_state_blocks {
	uint32_t count;
	const void *context;
	const uint8_t *(*record)(const void *context, uint32_t i, uint32_t *number);
} lm_state_blocks_t;

/* What the writer serialises. */
typedef struct lm_state_source {
	const lm_state_identity_t *identity;
	const lm_cadr_t *cpu;               /* with its fetch source */
	const lm_cadr_physical_t *memory;
	/*
	 * A complete image records every nonzero frame; a partial image every
	 * frame present in memory (lm/cadr_memory.h), all-zero ones included.
	 * Memory with an absent frame fails a complete image's write with
	 * LM_STATE_ESOURCE.
	 */
	bool partial;
	bool omit_imem;                     /* partial only */
	bool omit_dmem;                     /* partial only */
	lm_state_disk_t disk;
	lm_state_blocks_t blocks;
	const uint8_t *devs;                /* LM_STATE_DEVS_BYTES */
} lm_state_source_t;

/*
 * The SHA-256 digests IDNT records of m's control store and dispatch
 * memory, in IMEM's and DMEM's encoding.
 */
void lm_state_memory_digests(const lm_cadr_t *m, uint8_t imem[LM_SHA256_BYTES], uint8_t dmem[LM_SHA256_BYTES]);

/* The size of the image lm_state_image_write() writes from source. */
uint64_t lm_state_image_size(const lm_state_source_t *source);

/*
 * Writes the image of source to out[0, capacity) and checks it with the
 * reader, returning the rule it breaks if any; sets *size only on
 * LM_STATE_OK. LM_STATE_ESPACE
 * when capacity is below lm_state_image_size().
 */
lm_state_rule_t lm_state_image_write(const lm_state_source_t *source,
    uint8_t *out, size_t capacity, size_t *size);

#endif /* LM_STATE_IMAGE_H */
