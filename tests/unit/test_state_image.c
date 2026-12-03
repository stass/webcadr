/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The state image reader and writer on synthetic version 2 images built
 * here: two frames of a 16-frame memory and two blocks of a 1000-block disk. A test
 * writes the valid image, changes one field and, for a rule checked after
 * the digest, recomputes END so that only the field breaks a rule. No byte
 * comes from an oracle export.
 */

#include <stdint.h>
#include <string.h>

#include "lm/mem.h"
#include "lm/state_image.h"
#include "lm/word.h"
#include "lm_test.h"

#define FRAMES 2u
#define BLOCKS 2u
#define CONFIGURED 16u
#define DISK_BLOCKS 1000u

/* Byte offsets in the image of FRAMES frames and BLOCKS blocks. */
#define SECTION 16u
#define IDNT_AT (LM_STATE_IMAGE_HEADER_BYTES + SECTION)
#define MACH_AT (IDNT_AT + LM_STATE_IDNT_BYTES + SECTION)
#define AMEM_AT (MACH_AT + LM_STATE_MACH_BYTES + SECTION)
#define AMEM_BYTES (16u + 4u * LM_STATE_A_WORDS)
#define PMEM_AT (AMEM_AT + AMEM_BYTES + SECTION)
#define FRAME_RECORD (8u + 4u * LM_STATE_FRAME_WORDS)
#define FRAME_AT(i) (PMEM_AT + 16u + (i) * FRAME_RECORD)
#define DISK_AT (FRAME_AT(FRAMES) + SECTION)
#define BLOCK_RECORD (8u + LM_STATE_BLOCK_BYTES)
#define BLOCK_AT(i) (DISK_AT + 32u + (i) * BLOCK_RECORD)
#define END_AT (BLOCK_AT(BLOCKS) + SECTION)
#define IMAGE_BYTES (END_AT + LM_SHA256_BYTES)

static const uint32_t frame_numbers[FRAMES] = {3, 9};
static const uint32_t block_numbers[BLOCKS] = {1, 700};

static lm_state_image_t content;
/* Room for one record more than the valid image holds. */
static uint8_t image[IMAGE_BYTES + FRAME_RECORD + SECTION + LM_DEVICE_RECORD_BYTES];
static size_t image_size;

static lm_q_t
frame_word(uint32_t index, uint32_t w)
{
	return index * 0x10000u + w + 1u;
}

static uint8_t
block_byte(uint32_t index, uint32_t b)
{
	return (uint8_t)(index * 31u + b);
}

static bool
source_frame(void *ctx, uint32_t index, uint32_t *frame,
    lm_q_t words[LM_STATE_FRAME_WORDS])
{
	(void)ctx;
	if (index >= FRAMES)
		return false;
	*frame = frame_numbers[index];
	for (uint32_t w = 0; w < LM_STATE_FRAME_WORDS; w++)
		words[w] = frame_word(index, w);
	return true;
}

static bool
source_block(void *ctx, uint32_t index, uint32_t *block,
    uint8_t bytes[LM_STATE_BLOCK_BYTES])
{
	(void)ctx;
	if (index >= BLOCKS)
		return false;
	*block = block_numbers[index];
	for (uint32_t b = 0; b < LM_STATE_BLOCK_BYTES; b++)
		bytes[b] = block_byte(index, b);
	return true;
}

static const lm_state_source_t source = {source_frame, source_block, NULL};

static void
set_partition(lm_state_partition_t *p, const char *name, uint32_t first,
    uint32_t blocks)
{
	memset(p, 0, sizeof *p);
	memcpy(p->name, name, strlen(name));
	p->first = first;
	p->blocks = blocks;
	memset(p->sha256, 0xa5, sizeof p->sha256);
}

/*
 * A valid, complete image's content: deterministic time with clock reads
 * since the count started, an open call block between ap and sp, and a
 * frame scan at the edge of configured memory.
 */
static void
set_content(void)
{
	lm_state_mach_t *m = &content.mach;

	memset(&content, 0, sizeof content);
	memcpy(content.ident.profile, "100", 3);
	content.ident.microcode_version = lm_q_make(0, LM_DTP_FIX, 323);
	content.ident.block_bytes = LM_STATE_BLOCK_BYTES;
	content.ident.disk_blocks = DISK_BLOCKS;
	memset(content.ident.disk_sha256, 0x5a, LM_SHA256_BYTES);
	set_partition(&content.ident.band, "LOD2", 500, 100);
	set_partition(&content.ident.microload, "MCR1", 17, 148);
	m->icount = 12345;
	m->vtime = 12400;
	m->next_tick = 16667;
	m->events_delivered = 2;
	m->flags = LM_STATE_FLAG_DETERMINISTIC;
	m->fef = lm_q_make(0, LM_DTP_FEF_POINTER, 0x1234);
	m->pc = 0400;
	m->ap = 0x1005u;
	m->ipmark = 0x1006u;
	m->sp = 0x1007u;
	m->sb = 0x2000u;
	m->t = 0xdeadbeefu;
	m->trap_ap_level = 0x31u;
	for (uint32_t i = 0; i < LM_STATE_CONS_CACHE_WORDS; i++) {
		m->scons_cache[i] = 0x100u + i;
		m->lcons_cache[i] = 0x200u + i;
	}
	m->findcore_scan = CONFIGURED;
	for (uint32_t i = 0; i < LM_STATE_SCAV_WORDS; i++)
		m->scav[i] = 0x300u + i;
	m->tv_clock_counter = 7;
	m->bus_status = 06000;
	for (uint32_t i = 0; i < LM_STATE_A_WORDS; i++)
		content.a_memory[i] = i * 3u;
	content.configured_frames = CONFIGURED;
	content.frames_recorded = FRAMES;
	content.blocks_recorded = BLOCKS;
	content.write_generation = 5;
}

static lm_state_error_t
write_image(void)
{
	return lm_state_image_write(&content, &source, image, sizeof image,
	    &image_size);
}

/* Writes the valid image; every test starts from it. */
static void
valid_image(void)
{
	set_content();
	LM_CHECK(write_image() == LM_STATE_OK);
	LM_CHECK(image_size == IMAGE_BYTES);
}

static lm_state_error_t
read_image(void)
{
	lm_state_image_t out;

	return lm_state_image_read(image, image_size, &out, NULL);
}

static void
set32(size_t at, uint32_t v)
{
	for (unsigned i = 0; i < 4; i++)
		image[at + i] = (uint8_t)(v >> (8u * i));
}

static void
set64(size_t at, uint64_t v)
{
	set32(at, (uint32_t)v);
	set32(at + 4, (uint32_t)(v >> 32));
}

static void
redigest(void)
{
	lm_sha256(image, image_size - LM_SHA256_BYTES - SECTION,
	    image + image_size - LM_SHA256_BYTES);
}

/* A sink that counts what it receives and checks it against the source. */
typedef struct tally {
	uint32_t begins, frames, blocks;
	bool matches;
	uint32_t refuse_frame; /* refuse this many-th frame (1-based); 0 never */
} tally_t;

static bool
tally_begin(void *ctx, const lm_state_image_t *img)
{
	tally_t *t = ctx;

	t->begins++;
	t->matches = t->matches && memcmp(img, &content, sizeof *img) == 0;
	return true;
}

static bool
tally_frame(void *ctx, uint32_t frame, const lm_q_t words[LM_STATE_FRAME_WORDS])
{
	tally_t *t = ctx;
	uint32_t i = t->frames++;

	if (t->frames == t->refuse_frame)
		return false;
	t->matches = t->matches && i < FRAMES && frame == frame_numbers[i];
	for (uint32_t w = 0; t->matches && w < LM_STATE_FRAME_WORDS; w++)
		t->matches = words[w] == frame_word(i, w);
	return true;
}

static bool
tally_block(void *ctx, uint32_t block, const uint8_t bytes[LM_STATE_BLOCK_BYTES])
{
	tally_t *t = ctx;
	uint32_t i = t->blocks++;

	t->matches = t->matches && i < BLOCKS && block == block_numbers[i];
	for (uint32_t b = 0; t->matches && b < LM_STATE_BLOCK_BYTES; b++)
		t->matches = bytes[b] == block_byte(i, b);
	return true;
}

LM_TEST(state_image_round_trip_is_byte_identical)
{
	static uint8_t again[IMAGE_BYTES];
	tally_t t = {.matches = true};
	lm_state_sink_t sink = {tally_begin, tally_frame, tally_block, &t,
	    false};
	lm_state_image_t out;
	size_t size;

	/* Zeroed so that memcmp sees equal padding bytes. */
	memset(&out, 0, sizeof out);
	valid_image();
	LM_CHECK(lm_state_image_read(image, image_size, &out, &sink) ==
	    LM_STATE_OK);
	LM_CHECK(t.begins == 1 && t.frames == FRAMES && t.blocks == BLOCKS);
	LM_CHECK(t.matches);
	LM_CHECK(memcmp(&out, &content, sizeof out) == 0);
	LM_CHECK(lm_state_image_write(&out, &source, again, sizeof again,
	    &size) == LM_STATE_OK);
	LM_CHECK(size == image_size && memcmp(again, image, size) == 0);
	LM_CHECK(lm_state_image_size(&content) == IMAGE_BYTES);
}

LM_TEST(state_image_layout_matches_design)
{
	valid_image();
	LM_CHECK(memcmp(image, "LMSTATE\0", 8) == 0);
	LM_CHECK(memcmp(image + IDNT_AT - SECTION, "IDNT", 4) == 0);
	LM_CHECK(memcmp(image + MACH_AT - SECTION, "MACH", 4) == 0);
	LM_CHECK(memcmp(image + AMEM_AT - SECTION, "AMEM", 4) == 0);
	LM_CHECK(memcmp(image + PMEM_AT - SECTION, "PMEM", 4) == 0);
	LM_CHECK(memcmp(image + DISK_AT - SECTION, "DISK", 4) == 0);
	LM_CHECK(memcmp(image + END_AT - SECTION, "END\0", 4) == 0);
	/* Spot checks of field positions, least significant byte first. */
	LM_CHECK(image[16] == (uint8_t)IMAGE_BYTES);
	LM_CHECK(image[MACH_AT] == (uint8_t)12345 && image[MACH_AT + 1] == 0x30);
	LM_CHECK(image[MACH_AT + 8] == (uint8_t)12400);
	LM_CHECK(image[MACH_AT + 44 + 3] == LM_DTP_FEF_POINTER << 1);
	LM_CHECK(image[MACH_AT + 56] == 0x06 && image[MACH_AT + 60] == 0x07);
	LM_CHECK(image[MACH_AT + 120] == CONFIGURED);
	LM_CHECK(image[MACH_AT + 152] == 7 && image[MACH_AT + 153] == 0);
	LM_CHECK(image[MACH_AT + 157] == 0x0c);
	LM_CHECK(image[AMEM_AT + 4] == 0x00 && image[AMEM_AT + 5] == 0x04);
	LM_CHECK(image[FRAME_AT(1)] == 9);
	LM_CHECK(image[BLOCK_AT(1)] == (700 & 0xff));
}

/* Framing rules: checked before the digest, so no redigest is needed. */
LM_TEST(state_image_rejects_bad_framing)
{
	valid_image();
	image[0] = 'X';
	LM_CHECK(read_image() == LM_STATE_EMAGIC);

	valid_image();
	set32(8, 1);
	LM_CHECK(read_image() == LM_STATE_EVERSION);
	set32(8, 3);
	LM_CHECK(read_image() == LM_STATE_EVERSION);

	valid_image();
	set32(12, 5);
	LM_CHECK(read_image() == LM_STATE_ECOUNT);

	valid_image();
	set64(16, IMAGE_BYTES + 8);
	LM_CHECK(read_image() == LM_STATE_ESIZE);

	valid_image();
	image_size--;
	LM_CHECK(read_image() == LM_STATE_ESIZE);

	valid_image();
	image_size = 31;
	LM_CHECK(read_image() == LM_STATE_ESIZE);

	valid_image();
	image[24] = 1;
	LM_CHECK(read_image() == LM_STATE_ERESERVED);
}

LM_TEST(state_image_rejects_section_out_of_place)
{
	valid_image();
	memcpy(image + IDNT_AT - SECTION, "MACH", 4);
	LM_CHECK(read_image() == LM_STATE_ETAG);

	valid_image();
	memcpy(image + END_AT - SECTION, "END ", 4);
	LM_CHECK(read_image() == LM_STATE_ETAG);

	/* A longer IDNT runs into MACH, whose header is then out of place. */
	valid_image();
	set64(IDNT_AT - 8, LM_STATE_IDNT_BYTES + 8);
	LM_CHECK(read_image() == LM_STATE_ETAG);
}

LM_TEST(state_image_rejects_length_past_end)
{
	valid_image();
	set64(PMEM_AT - 8, UINT64_MAX);
	LM_CHECK(read_image() == LM_STATE_ETRUNCATED);

	valid_image();
	set64(END_AT - 8, LM_SHA256_BYTES + 1);
	LM_CHECK(read_image() == LM_STATE_ETRUNCATED);
}

LM_TEST(state_image_rejects_nonzero_reserved_and_padding)
{
	valid_image();
	set32(MACH_AT - 12, 1);
	LM_CHECK(read_image() == LM_STATE_ERESERVED);

	/* IDNT shortened by 4: its last 4 bytes become nonzero padding. */
	valid_image();
	set64(IDNT_AT - 8, LM_STATE_IDNT_BYTES - 4);
	LM_CHECK(read_image() == LM_STATE_ERESERVED);

	/* Zero padding passes the framing; the length is then wrong. */
	set32(MACH_AT - SECTION - 4, 0);
	redigest();
	LM_CHECK(read_image() == LM_STATE_ELENGTH);
}

/*
 * Shortens the section whose payload starts at `at` from `length` to
 * `shorter` bytes, both multiples of 8: the sections after it move up and
 * the size field and END follow, so only the payload's length is wrong.
 */
static void
shorten_section(size_t at, size_t length, size_t shorter)
{
	memmove(image + at + shorter, image + at + length,
	    image_size - at - length);
	image_size -= length - shorter;
	set64(16, image_size);
	set64(at - 8, shorter);
	redigest();
}

LM_TEST(state_image_rejects_payload_lengths_that_disagree_with_content)
{
	valid_image();
	shorten_section(MACH_AT, LM_STATE_MACH_BYTES, LM_STATE_MACH_BYTES - 8);
	LM_CHECK(read_image() == LM_STATE_ELENGTH);

	/* Shorter than AMEM's head, and a whole head with too few words. */
	valid_image();
	shorten_section(AMEM_AT, AMEM_BYTES, 8);
	LM_CHECK(read_image() == LM_STATE_ELENGTH);
	valid_image();
	shorten_section(AMEM_AT, AMEM_BYTES, AMEM_BYTES - 8);
	LM_CHECK(read_image() == LM_STATE_ELENGTH);

	/* An empty DISK; a wrong record count is a patch below. */
	valid_image();
	shorten_section(DISK_AT, END_AT - SECTION - DISK_AT, 0);
	LM_CHECK(read_image() == LM_STATE_ELENGTH);
}

LM_TEST(state_image_rejects_bytes_after_end)
{
	valid_image();
	image_size += 8;
	memset(image + IMAGE_BYTES, 0, 8);
	set64(16, image_size);
	LM_CHECK(read_image() == LM_STATE_ETRAILING);

	/* END shorter than a digest leaves bytes after it. */
	valid_image();
	set64(END_AT - 8, LM_SHA256_BYTES - 8);
	LM_CHECK(read_image() == LM_STATE_ETRAILING);
}

LM_TEST(state_image_checks_digest_before_content)
{
	valid_image();
	image[AMEM_AT + 100] ^= 1;
	LM_CHECK(read_image() == LM_STATE_EDIGEST);

	valid_image();
	image[END_AT] ^= 1;
	LM_CHECK(read_image() == LM_STATE_EDIGEST);

	/* A content error behind a bad digest reports the digest. */
	valid_image();
	set32(PMEM_AT, 512);
	LM_CHECK(read_image() == LM_STATE_EDIGEST);
}

/* One 32-bit field changed, END recomputed, and the error expected. */
typedef struct patch {
	size_t at;
	uint32_t value;
	lm_state_error_t want;
} patch_t;

static void
check_patches(const patch_t *patches, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		lm_state_error_t got;

		valid_image();
		set32(patches[i].at, patches[i].value);
		redigest();
		got = read_image();
		LM_CHECK(got == patches[i].want);
	}
}

LM_TEST(state_image_rejects_bad_identity)
{
	static const patch_t patches[] = {
		{IDNT_AT, 0x3939, LM_STATE_EPROFILE},           /* "99" */
		{IDNT_AT + 12, 1, LM_STATE_EPROFILE},           /* NUL padding */
		{IDNT_AT + 20, 512, LM_STATE_EGEOMETRY},        /* block bytes */
		{IDNT_AT + 28, 1, LM_STATE_ERESERVED},
		{IDNT_AT + 24, 0, LM_STATE_EIDENT},             /* no disk */
		{IDNT_AT + 24, LM_DISK_MAX_BLOCKS + 1, LM_STATE_EIDENT},
		{IDNT_AT + 24, 599, LM_STATE_EIDENT},           /* band past disk */
		{IDNT_AT + 64, 0x0132444f, LM_STATE_EIDENT},    /* "OD2\1" */
		{IDNT_AT + 64, 0, LM_STATE_EIDENT},             /* empty name */
		{IDNT_AT + 64, 0x0000004c, LM_STATE_OK},        /* "L" */
		{IDNT_AT + 64, 0x4c00004c, LM_STATE_EIDENT},    /* NUL inside */
		{IDNT_AT + 68, 0xffffffffu, LM_STATE_EIDENT},   /* first wraps */
		{IDNT_AT + 76, 1, LM_STATE_ERESERVED},
		{IDNT_AT + 112 + 8, DISK_BLOCKS, LM_STATE_EIDENT},
	};

	check_patches(patches, sizeof patches / sizeof patches[0]);
}

LM_TEST(state_image_rejects_bad_mach)
{
	static const patch_t patches[] = {
		{MACH_AT + 40, 4, LM_STATE_EFLAGS},
		{MACH_AT + 40, 0x80000001u, LM_STATE_EFLAGS},
		{MACH_AT + 76, 2, LM_STATE_EFLAGS},             /* processor */
		{MACH_AT + 76, 1, LM_STATE_OK},                 /* sb_request */
		{MACH_AT + 40, 0, LM_STATE_ETIME},              /* time is set */
		{MACH_AT + 8, 12344, LM_STATE_ETIME},           /* vtime < icount */
		{MACH_AT + 8, 12345, LM_STATE_OK},
		{MACH_AT + 16, 16668, LM_STATE_ETIME},          /* not a tick */
		{MACH_AT + 16, 0, LM_STATE_ETIME},
		{MACH_AT + 16, 2 * 16667, LM_STATE_ETIME},      /* a tick late */
		{MACH_AT + 8, 16667, LM_STATE_ETIME},           /* tick not ahead */
		{MACH_AT + 8, 16666, LM_STATE_OK},
		{MACH_AT + 24, 12400, LM_STATE_ETIME},          /* timer not ahead */
		{MACH_AT + 24, 12401, LM_STATE_OK},
		{MACH_AT + 52, 0x01001005u, LM_STATE_ESTACK},   /* ap 24 bits */
		{MACH_AT + 52, 0x1007u, LM_STATE_ESTACK},       /* ap > ipmark */
		{MACH_AT + 52, 0x1006u, LM_STATE_OK},           /* ap = ipmark */
		{MACH_AT + 56, 0x1008u, LM_STATE_ESTACK},       /* ipmark > sp */
		{MACH_AT + 56, 0x1007u, LM_STATE_OK},           /* ipmark = sp */
		{MACH_AT + 56, 0x80001006u, LM_STATE_ESTACK},
		{MACH_AT + 60, 0x01001007u, LM_STATE_ESTACK},
		{MACH_AT + 64, 0x01000000u, LM_STATE_ESTACK},   /* sb 24 bits */
		{MACH_AT + 64, 0x00ffffffu, LM_STATE_OK},
		{MACH_AT + 44, LM_DTP_FIX << 25 | 0x1234u, LM_STATE_EPC},
		{MACH_AT + 44, LM_DTP_FEF_POINTER << 25 | 0x01001234u, LM_STATE_EPC},
		{MACH_AT + 44, LM_DTP_FEF_POINTER << 25 | 0x00ffffffu, LM_STATE_OK},
		{MACH_AT + 48, 1u << 25, LM_STATE_EPC},         /* pc wraps */
		{MACH_AT + 48, (1u << 25) - 1u, LM_STATE_OK},
		{MACH_AT + 120, CONFIGURED + 1u, LM_STATE_ESCAN},
		{MACH_AT + 124, CONFIGURED + 1u, LM_STATE_ESCAN},
		{MACH_AT + 124, CONFIGURED, LM_STATE_OK},
		{MACH_AT + 68, 0xffffffffu, LM_STATE_OK},       /* t: any word */
	};

	check_patches(patches, sizeof patches / sizeof patches[0]);
}

/*
 * The time fields are 64 bits wide. top is the last tick below 2^64, so
 * vtime + 16667 wraps for a vtime at top: a check that adds before it
 * compares would accept a next_tick at or below vtime there.
 */
LM_TEST(state_image_time_checks_do_not_wrap)
{
	const uint64_t top = UINT64_MAX - UINT64_MAX % LM_STATE_TICK_US;

	valid_image();
	set64(MACH_AT, top - 1);                        /* icount */
	set64(MACH_AT + 8, top - 1);                    /* vtime */
	set64(MACH_AT + 16, top);
	set64(MACH_AT + 24, 0);
	redigest();
	LM_CHECK(read_image() == LM_STATE_OK);
	set64(MACH_AT + 8, top);
	redigest();
	LM_CHECK(read_image() == LM_STATE_ETIME);
}

LM_TEST(state_image_accepts_nondeterministic_without_time)
{
	static const size_t time[] = {8, 16, 24, 32};

	valid_image();
	set32(MACH_AT + 40, 0);
	for (size_t i = 0; i < 4; i++)
		set64(MACH_AT + time[i], 0);
	redigest();
	LM_CHECK(read_image() == LM_STATE_OK);
	for (size_t i = 0; i < 4; i++) {
		set32(MACH_AT + time[i] + 4, 1);
		redigest();
		LM_CHECK(read_image() == LM_STATE_ETIME);
		set32(MACH_AT + time[i] + 4, 0);
	}
}

LM_TEST(state_image_rejects_bad_amem)
{
	static const patch_t patches[] = {
		{AMEM_AT, 0, LM_STATE_EGEOMETRY},               /* window */
		{AMEM_AT + 4, LM_STATE_A_WORDS - 1, LM_STATE_EGEOMETRY},
		{AMEM_AT + 8, 32, LM_STATE_ERESERVED},          /* M words */
		{AMEM_AT + 12, 1, LM_STATE_ERESERVED},
	};

	check_patches(patches, sizeof patches / sizeof patches[0]);
}

LM_TEST(state_image_rejects_bad_pmem)
{
	static const patch_t patches[] = {
		{PMEM_AT, 512, LM_STATE_EGEOMETRY},             /* words/frame */
		{PMEM_AT + 4, 0, LM_STATE_EMEMORY},
		{PMEM_AT + 4, LM_STORE_MAX_FRAMES + 1, LM_STATE_EMEMORY},
		{PMEM_AT + 4, 9, LM_STATE_EBOUNDS},             /* frame 9 */
		{PMEM_AT + 8, FRAMES + 1, LM_STATE_ELENGTH},
		{PMEM_AT + 8, 0xffffffffu, LM_STATE_ELENGTH},
		{PMEM_AT + 12, 1, LM_STATE_ERESERVED},
		{FRAME_AT(1), 3, LM_STATE_EORDER},              /* repeated */
		{FRAME_AT(1), 2, LM_STATE_EORDER},              /* decreasing */
		{FRAME_AT(1), CONFIGURED, LM_STATE_EBOUNDS},
		{FRAME_AT(0) + 4, 1, LM_STATE_ERESERVED},
	};

	check_patches(patches, sizeof patches / sizeof patches[0]);
}

LM_TEST(state_image_rejects_recorded_zero_frame)
{
	valid_image();
	memset(image + FRAME_AT(1) + 8, 0, FRAME_RECORD - 8);
	redigest();
	LM_CHECK(read_image() == LM_STATE_EZERO_FRAME);
}

LM_TEST(state_image_rejects_bad_disk)
{
	static const patch_t patches[] = {
		{DISK_AT, 512, LM_STATE_EGEOMETRY},             /* bytes/block */
		{DISK_AT + 4, BLOCKS + 1, LM_STATE_ELENGTH},
		{DISK_AT + 8, BLOCKS - 1, LM_STATE_EOVERLAY},   /* generation */
		{DISK_AT + 16, 1, LM_STATE_EOVERLAY},           /* identifier */
		{BLOCK_AT(1), 1, LM_STATE_EORDER},
		{BLOCK_AT(1), DISK_BLOCKS, LM_STATE_EBOUNDS},
		{BLOCK_AT(1) + 4, 1, LM_STATE_ERESERVED},
	};

	check_patches(patches, sizeof patches / sizeof patches[0]);
}

LM_TEST(state_image_overlay_identifier_records_no_blocks)
{
	size_t size;

	set_content();
	content.blocks_recorded = 0;
	content.overlay[15] = 1;
	content.write_generation = 0;
	LM_CHECK(lm_state_image_write(&content, &source, image, sizeof image,
	    &size) == LM_STATE_OK);
	content.blocks_recorded = 1;
	LM_CHECK(lm_state_image_write(&content, &source, image, sizeof image,
	    &size) == LM_STATE_EOVERLAY);
}

/* As source, but the second frame is recorded all zero. */
static bool
zero_second_frame(void *ctx, uint32_t index, uint32_t *frame,
    lm_q_t words[LM_STATE_FRAME_WORDS])
{
	if (index == 1) {
		*frame = frame_numbers[1];
		return true;
	}
	return source_frame(ctx, index, frame, words);
}

LM_TEST(state_image_partial_image_records_all_zero_frames)
{
	lm_state_source_t zero = {zero_second_frame, source_block, NULL};
	lm_state_image_t out;
	size_t size;

	set_content();
	LM_CHECK(!lm_state_image_partial(&content));
	LM_CHECK(lm_state_image_write(&content, &zero, image, sizeof image,
	    &size) == LM_STATE_EZERO_FRAME);
	content.mach.flags |= LM_STATE_FLAG_PARTIAL;
	LM_CHECK(lm_state_image_write(&content, &zero, image, sizeof image,
	    &size) == LM_STATE_OK);
	LM_CHECK(lm_state_image_read(image, size, &out, NULL) == LM_STATE_OK);
	LM_CHECK(lm_state_image_partial(&out));
}

LM_TEST(state_image_partial_image_rejects_an_overlay_identifier)
{
	size_t size;

	set_content();
	content.mach.flags |= LM_STATE_FLAG_PARTIAL;
	content.blocks_recorded = 0;
	content.write_generation = 0;
	LM_CHECK(lm_state_image_write(&content, &source, image, sizeof image,
	    &size) == LM_STATE_OK);
	content.overlay[0] = 1;
	LM_CHECK(lm_state_image_write(&content, &source, image, sizeof image,
	    &size) == LM_STATE_EOVERLAY);
	content.mach.flags &= ~LM_STATE_FLAG_PARTIAL;
	LM_CHECK(lm_state_image_write(&content, &source, image, sizeof image,
	    &size) == LM_STATE_OK);
}

/*
 * A partial image reaches only a sink that tracks absence; one that does
 * not is refused before begin.
 */
LM_TEST(state_image_partial_image_needs_a_sink_that_tracks_absence)
{
	tally_t t = {.matches = true};
	lm_state_sink_t tracking = {tally_begin, tally_frame, tally_block, &t,
	    true};
	lm_state_sink_t complete_only = tracking;
	lm_state_image_t out;
	size_t size;

	set_content();
	content.mach.flags |= LM_STATE_FLAG_PARTIAL;
	LM_CHECK(lm_state_image_write(&content, &source, image, sizeof image,
	    &size) == LM_STATE_OK);
	complete_only.partial = false;
	LM_CHECK(lm_state_image_read(image, size, &out, &complete_only) ==
	    LM_STATE_EPARTIAL);
	LM_CHECK(t.begins == 0 && t.frames == 0);
	LM_CHECK(lm_state_image_read(image, size, &out, &tracking) ==
	    LM_STATE_OK);
	LM_CHECK(t.begins == 1 && t.frames == FRAMES && t.blocks == BLOCKS);
}

LM_TEST(state_image_rejected_image_delivers_nothing)
{
	tally_t t = {.matches = true};
	lm_state_sink_t sink = {tally_begin, tally_frame, tally_block, &t,
	    false};
	lm_state_image_t out;

	/* The second block is out of range, after both frames passed. */
	valid_image();
	set32(BLOCK_AT(1), DISK_BLOCKS);
	redigest();
	LM_CHECK(lm_state_image_read(image, image_size, &out, &sink) ==
	    LM_STATE_EBOUNDS);
	LM_CHECK(t.begins == 0 && t.frames == 0 && t.blocks == 0);
}

LM_TEST(state_image_sink_refusal_stops_the_read)
{
	tally_t t = {.matches = true, .refuse_frame = 1};
	lm_state_sink_t sink = {tally_begin, tally_frame, tally_block, &t,
	    false};
	lm_state_image_t out;

	valid_image();
	LM_CHECK(lm_state_image_read(image, image_size, &out, &sink) ==
	    LM_STATE_ESINK);
	LM_CHECK(t.frames == 1 && t.blocks == 0);
}

LM_TEST(state_image_loads_frames_into_the_store)
{
	lm_state_image_t out;
	lm_q_t q = 0;
	bool same = true;

	valid_image();
	LM_CHECK(lm_state_image_read(image, image_size, &out,
	    &lm_state_store_sink) == LM_STATE_OK);
	LM_CHECK(lm_mem_store_words() == CONFIGURED * LM_PAGE_SIZE);
	for (uint32_t i = 0; i < FRAMES; i++)
		for (uint32_t w = 0; w < LM_PAGE_SIZE; w++) {
			lm_paddr_t pa = frame_numbers[i] * LM_PAGE_SIZE + w;

			same = same && lm_mem_read_phys(pa, &q) == LM_MEM_OK &&
			    q == frame_word(i, w);
		}
	LM_CHECK(same);
	LM_CHECK(lm_mem_read_phys(0, &q) == LM_MEM_OK && q == 0);
}

/*
 * The store loads a partial image's recorded frames, and every other frame
 * of configured memory is absent (docs/state-contract.md 2.2).
 */
LM_TEST(state_image_store_loads_a_partial_image_with_absent_frames)
{
	lm_state_image_t out;
	lm_q_t q = 0;
	size_t size;
	bool same = true;

	set_content();
	content.mach.flags |= LM_STATE_FLAG_PARTIAL;
	LM_CHECK(lm_state_image_write(&content, &source, image, sizeof image,
	    &size) == LM_STATE_OK);
	LM_CHECK(lm_state_store_sink.partial);
	LM_CHECK(lm_state_image_read(image, size, &out, &lm_state_store_sink) ==
	    LM_STATE_OK);
	LM_CHECK(lm_mem_store_words() == CONFIGURED * LM_PAGE_SIZE);
	for (uint32_t f = 0, i = 0; f < CONFIGURED; f++) {
		lm_paddr_t pa = f * LM_PAGE_SIZE + 5;
		bool recorded = i < FRAMES && frame_numbers[i] == f;
		lm_mem_status_t status = lm_mem_read_phys(pa, &q);

		if (recorded) {
			same = same && status == LM_MEM_OK && q == frame_word(i, 5);
			i++;
		} else
			same = same && status == LM_MEM_ABSENT &&
			    lm_mem_report()->detail == f;
	}
	LM_CHECK(same);
}

/* A complete image leaves every frame of configured memory present. */
LM_TEST(state_image_store_complete_image_has_every_frame_present)
{
	lm_state_image_t out;
	lm_q_t q = 0;
	bool present = true;

	valid_image();
	LM_CHECK(lm_state_image_read(image, image_size, &out,
	    &lm_state_store_sink) == LM_STATE_OK);
	for (uint32_t f = 0; f < CONFIGURED; f++)
		present = present &&
		    lm_mem_read_phys(f * LM_PAGE_SIZE, &q) == LM_MEM_OK;
	LM_CHECK(present);
}

/* Configures a store of 8 frames, too few for the image's frame 9. */
static bool
small_store_begin(void *ctx, const lm_state_image_t *img)
{
	(void)ctx;
	(void)img;
	return lm_mem_init(8) == LM_MEM_OK;
}

LM_TEST(state_image_store_refuses_a_frame_past_its_store)
{
	lm_state_sink_t sink = {small_store_begin, lm_state_store_sink.frame,
	    NULL, NULL, false};
	lm_state_image_t out;
	lm_q_t q = 0;

	valid_image();
	LM_CHECK(lm_state_image_read(image, image_size, &out, &sink) ==
	    LM_STATE_ESINK);
	LM_CHECK(lm_mem_report()->status == LM_MEM_BAD_ARGUMENT);
	LM_CHECK(lm_mem_report()->access == LM_MEM_SETUP);
	LM_CHECK(lm_mem_report()->detail == frame_numbers[1]);
	/* Frame 3, delivered first, was stored. */
	LM_CHECK(lm_mem_read_phys(frame_numbers[0] * LM_PAGE_SIZE, &q) ==
	    LM_MEM_OK && q == frame_word(0, 0));
}

LM_TEST(state_image_store_refuses_memory_it_cannot_configure)
{
	lm_state_image_t out;
	size_t size;

	set_content();
	content.configured_frames = 12; /* not a power of two */
	content.mach.findcore_scan = 12;
	LM_CHECK(lm_state_image_write(&content, &source, image, sizeof image,
	    &size) == LM_STATE_OK);
	LM_CHECK(lm_state_image_read(image, size, &out, &lm_state_store_sink) ==
	    LM_STATE_ESINK);
}

LM_TEST(state_image_writer_reports_capacity_and_source)
{
	size_t size;

	set_content();
	LM_CHECK(lm_state_image_write(&content, &source, image, IMAGE_BYTES - 1,
	    &size) == LM_STATE_ECAPACITY);
	content.frames_recorded = FRAMES + 1;
	LM_CHECK(lm_state_image_write(&content, &source, image, sizeof image,
	    &size) == LM_STATE_ESOURCE);
	set_content();
	LM_CHECK(lm_state_image_write(&content, NULL, image, sizeof image,
	    &size) == LM_STATE_ESOURCE);
	content.frames_recorded = 0;
	content.blocks_recorded = 0;
	LM_CHECK(lm_state_image_write(&content, NULL, image, sizeof image,
	    &size) == LM_STATE_OK);
}

LM_TEST(state_image_writer_rejects_invalid_content)
{
	size_t size;

	set_content();
	content.mach.ipmark = content.mach.sp + 1u;
	LM_CHECK(lm_state_image_write(&content, &source, image, sizeof image,
	    &size) == LM_STATE_ESTACK);
	set_content();
	content.ident.profile[0] = '9';
	LM_CHECK(lm_state_image_write(&content, &source, image, sizeof image,
	    &size) == LM_STATE_EPROFILE);
}

LM_TEST(state_image_error_strings_are_distinct)
{
	for (int e = LM_STATE_OK; e <= LM_STATE_ECAPACITY; e++)
		for (int f = e + 1; f <= LM_STATE_ECAPACITY; f++)
			LM_CHECK(strcmp(lm_state_strerror((lm_state_error_t)e),
			    lm_state_strerror((lm_state_error_t)f)) != 0);
}

LM_TEST(state_image_accepts_boundary_values)
{
	static const patch_t patches[] = {
		{IDNT_AT + 112 + 8, DISK_BLOCKS - 17, LM_STATE_OK}, /* to the end */
		{IDNT_AT + 112, 0x01, LM_STATE_EIDENT},         /* microload name */
		{DISK_AT + 8, BLOCKS, LM_STATE_OK},             /* generation */
	};

	check_patches(patches, sizeof patches / sizeof patches[0]);
}

LM_TEST(state_image_rejects_end_longer_than_a_digest)
{
	valid_image();
	memset(image + IMAGE_BYTES, 0, 8);
	image_size += 8;
	set64(16, image_size);
	set64(END_AT - 8, LM_SHA256_BYTES + 8);
	LM_CHECK(read_image() == LM_STATE_ELENGTH);
}

static bool
reversed_frame(void *ctx, uint32_t index, uint32_t *frame,
    lm_q_t words[LM_STATE_FRAME_WORDS])
{
	return source_frame(ctx, FRAMES - 1u - index, frame, words);
}

static bool
silent_frame(void *ctx, uint32_t index, uint32_t *frame,
    lm_q_t words[LM_STATE_FRAME_WORDS])
{
	(void)ctx;
	(void)words;
	*frame = frame_numbers[index];
	return true;
}

static bool
silent_block(void *ctx, uint32_t index, uint32_t *block,
    uint8_t bytes[LM_STATE_BLOCK_BYTES])
{
	(void)ctx;
	(void)bytes;
	*block = block_numbers[index];
	return true;
}

LM_TEST(state_image_writer_checks_record_order)
{
	lm_state_source_t reversed = {reversed_frame, source_block, NULL};
	size_t size;

	set_content();
	LM_CHECK(lm_state_image_write(&content, &reversed, image, sizeof image,
	    &size) == LM_STATE_EORDER);
}

/* What a source leaves unwritten is written as zero, not as stale bytes. */
LM_TEST(state_image_writer_zeroes_what_the_source_skips)
{
	lm_state_source_t silent_frames = {silent_frame, source_block, NULL};
	lm_state_source_t silent_blocks = {source_frame, silent_block, NULL};
	size_t size;

	set_content();
	memset(image, 0xff, sizeof image);
	LM_CHECK(lm_state_image_write(&content, &silent_frames, image,
	    sizeof image, &size) == LM_STATE_EZERO_FRAME);
	memset(image, 0xff, sizeof image);
	LM_CHECK(lm_state_image_write(&content, &silent_blocks, image,
	    sizeof image, &size) == LM_STATE_OK);
	for (uint32_t i = 0; i < BLOCKS; i++)
		for (uint32_t b = 0; b < LM_STATE_BLOCK_BYTES; b++)
			LM_CHECK(image[BLOCK_AT(i) + 8 + b] == 0);
}

LM_TEST(state_image_max_bytes_counts_the_device_record)
{
	set_content();
	content.frames_recorded = LM_STATE_MAX_FRAMES;
	content.blocks_recorded = LM_STATE_MAX_DISK_BLOCKS;
	content.has_devices = true;
	LM_CHECK(lm_state_image_size(&content) == LM_STATE_IMAGE_MAX_BYTES);
}

/* --- DEVS (docs/state-contract.md 2.3) ----------------------------------- */

/* The DEVS payload of the image devs_image() writes: where END was. */
#define DEVS_AT END_AT
#define DEVS_IMAGE_BYTES (IMAGE_BYTES + SECTION + LM_DEVICE_RECORD_BYTES)

/* A record with every field away from zero and both buffers part full. */
static void
set_devices(lm_device_record_t *r)
{
	memset(r, 0, sizeof *r);
	r->tv_control = 011;
	r->iob_csr = 5;
	r->mouse[0] = 0123456;
	r->mouse[1] = 0177777;
	r->chaos_address = 03050;
	r->chaos_enables = 060;
	r->rx_len = 3;
	r->rx_next = 1;
	r->tx_len = 2;
	r->clock_latch = 0xdeadbeefu;
	r->rx_words[0] = 0111;
	r->rx_words[2] = 0177777;
	r->tx_words[1] = 0222;
	for (uint32_t i = 0; i < LM_TV_MEMORY_WORDS; i++)
		r->tv[i] = i * 2654435761u;
}

/* Writes the valid image with a device record. */
static void
devs_image(void)
{
	set_content();
	content.has_devices = true;
	set_devices(&content.devices);
	LM_CHECK(write_image() == LM_STATE_OK);
	LM_CHECK(image_size == DEVS_IMAGE_BYTES);
}

LM_TEST(state_image_round_trips_a_device_record)
{
	static lm_state_image_t out;
	static uint8_t again[DEVS_IMAGE_BYTES];
	size_t size = 0;

	devs_image();
	LM_CHECK(image[12] == LM_STATE_IMAGE_SECTIONS_DEVS);
	LM_CHECK(memcmp(image + DEVS_AT - SECTION, "DEVS", 4) == 0);
	LM_CHECK(lm_state_image_read(image, image_size, &out, NULL) ==
	    LM_STATE_OK);
	LM_CHECK(out.has_devices);
	LM_CHECK(memcmp(&out.devices, &content.devices,
	    sizeof out.devices) == 0);
	/* Read and written again, the image is byte-identical. */
	LM_CHECK(lm_state_image_write(&out, &source, again, sizeof again,
	    &size) == LM_STATE_OK);
	LM_CHECK(size == image_size && memcmp(again, image, size) == 0);
}

LM_TEST(state_image_without_devs_reads_no_device_record)
{
	static lm_state_image_t out;

	valid_image();
	LM_CHECK(image[12] == LM_STATE_IMAGE_SECTIONS);
	memset(&out.devices, 0xff, sizeof out.devices);
	LM_CHECK(lm_state_image_read(image, image_size, &out, NULL) ==
	    LM_STATE_OK);
	LM_CHECK(!out.has_devices);
	LM_CHECK(out.devices.chaos_address == 0 && out.devices.tv[0] == 0 &&
	    out.devices.tv[LM_TV_MEMORY_WORDS - 1] == 0);
}

LM_TEST(state_image_refuses_a_count_that_disagrees_with_devs)
{
	devs_image();
	set32(12, LM_STATE_IMAGE_SECTIONS);
	redigest();
	LM_CHECK(read_image() == LM_STATE_ETAG);

	valid_image();
	set32(12, LM_STATE_IMAGE_SECTIONS_DEVS);
	redigest();
	LM_CHECK(read_image() == LM_STATE_ETAG);

	valid_image();
	set32(12, 8);
	LM_CHECK(read_image() == LM_STATE_ECOUNT);
}

LM_TEST(state_image_refuses_a_devs_payload_of_another_length)
{
	devs_image();
	shorten_section(DEVS_AT, LM_DEVICE_RECORD_BYTES,
	    LM_DEVICE_RECORD_BYTES - 8);
	LM_CHECK(read_image() == LM_STATE_ELENGTH);
}

/* One DEVS field changed, END recomputed, and the error expected. */
static void
check_devs_patches(const patch_t *patches, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		devs_image();
		set32(DEVS_AT + patches[i].at, patches[i].value);
		redigest();
		LM_CHECK(read_image() == patches[i].want);
	}
}

LM_TEST(state_image_refuses_device_record_fields_out_of_range)
{
	static const patch_t patches[] = {
		{0, 2, LM_STATE_EDEVICES},            /* record version */
		{0, 0, LM_STATE_EDEVICES},
		{4, 020, LM_STATE_EDEVICES},          /* TV control bit 4 */
		{8, 1, LM_STATE_EDEVICES},            /* IOB CSR */
		{8, 6, LM_STATE_EDEVICES},
		{12, 0200000, LM_STATE_EDEVICES},     /* mouse register 1 */
		{16, 0x80000000u, LM_STATE_EDEVICES}, /* mouse register 2 */
		{20, 0, LM_STATE_EDEVICES},           /* Chaosnet address */
		{20, 0200000, LM_STATE_EDEVICES},
		{24, 010, LM_STATE_EDEVICES},         /* enables */
		{24, 0160, LM_STATE_EDEVICES},
		{28, 256, LM_STATE_EDEVICES},         /* rx_len */
		{28, 0, LM_STATE_EDEVICES},           /* rx_next 1 above it */
		{32, 4, LM_STATE_EDEVICES},           /* rx_next above rx_len 3 */
		{36, 254, LM_STATE_EDEVICES},         /* tx_len */
		{36, 1, LM_STATE_EDEVICES},           /* slot 1 then past it */
		{44, 1, LM_STATE_ERESERVED},          /* the zero word */
		{48 + 2 * 4, 1, LM_STATE_EDEVICES},   /* rx slot 4, past rx_len */
		{560 + 2 * 254, 1, LM_STATE_EDEVICES},/* tx slot 254 */
		/* Accepted: the edges of each range, and any latch. */
		{4, 017, LM_STATE_OK},
		{8, 0, LM_STATE_OK},
		{8, 4, LM_STATE_OK},
		{20, 0177777, LM_STATE_OK},
		{24, 0, LM_STATE_OK},
		{32, 3, LM_STATE_OK},
		{36, 253, LM_STATE_OK},
		{40, 0, LM_STATE_OK},
	};

	check_devs_patches(patches, sizeof patches / sizeof patches[0]);
}

LM_TEST(state_image_write_refuses_an_invalid_device_record)
{
	set_content();
	content.has_devices = true;
	set_devices(&content.devices);
	content.devices.rx_len = 300;
	LM_CHECK(write_image() == LM_STATE_EDEVICES);
	set_devices(&content.devices);
	content.devices.tx_words[2] = 1;  /* past tx_len 2 */
	LM_CHECK(write_image() == LM_STATE_EDEVICES);
}
