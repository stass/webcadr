/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * lm state-diff [--max N] A B: every field in which two version 3 state
 * images differ (docs/state-contract.md 3), one line each, the first N
 * printed (default 50), then "differences COUNT". Exits 0 when the images
 * are byte-identical, 1 when they differ, 2 when either is refused.
 *
 * A line names the section and the field, then A's value and B's:
 *
 *   CPU upc 01234 01236             a register (M-memory: CPU m[ADDR])
 *   AMEM words[ADDR] V V            A-memory; PDLB, IMEM, DMEM alike
 *   MAPS level_2[ENTRY] V V         a map entry
 *   PMEM frame F word W V V         a word of physical frame F
 *   PMEM frame F only in A          a frame one partial image lacks
 *   DISK block K byte I V V         a byte of a recorded disk block
 *   DISK block K only in B          a block one image has not recorded
 *   DEVS IOBD.csr V V               a device record field
 *   IMEM only in A                  a section one partial image omits
 *
 * Values, memory addresses, frame and word numbers are octal with a
 * leading 0; counts (fields a section rule checks, such as icount) and
 * disk block and byte numbers are decimal; byte strings (digests, the
 * partition names, any field wider than 8 bytes) are hex. In two
 * complete images an unrecorded frame is all zero, so a frame one of
 * them records is compared word by word against zero;
 * unrecorded disk blocks hold the base disk, which the image does not
 * carry, so a block only one image records is reported as such.
 *
 * Both images are untrusted: each passes every reader rule (state.c,
 * lm_state_read_view) before anything is compared, and the comparison
 * reads only through the generated layouts the reader checked against.
 */

#include "state.h"
#include "cli.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "file.h"
#include "lm/state_image.h"

#define DEFAULT_MAX UINT64_C(50)

typedef struct diff {
	uint64_t count; /* differences found */
	uint64_t max;   /* differences printed */
} diff_t;

/* Counts one more difference; true when it is among the first max, to be printed. */
static bool
count_shown(diff_t *d)
{
	return d->count++ < d->max;
}

static uint64_t
little_endian(const uint8_t *p, uint32_t size)
{
	uint64_t v = 0;

	for (uint32_t i = size; i-- > 0;)
		v = v << 8 | p[i];
	return v;
}

/* A field of bytes, not a number: wider than 8 bytes, or a partition's name. */
static bool
is_bytes(const lm_state_field_t *f)
{
	size_t n = strlen(f->name);

	return f->size > 8u || (n >= 4u && strcmp(f->name + n - 4u, "name") == 0);
}

static void
print_value(const lm_state_field_t *f, const uint8_t *p)
{
	if (is_bytes(f)) {
		putchar(' ');
		for (uint32_t i = 0; i < f->size; i++)
			printf("%02x", p[i]);
	} else if (f->kind == LM_STATE_CHECKED) {
		printf(" %" PRIu64, little_endian(p, f->size));
	} else {
		printf(" %#" PRIo64, little_endian(p, f->size));
	}
}

/* The fields of a fixed layout, at a and b, element by element. */
static void
diff_fields(diff_t *d, const char *section, const lm_state_field_t *fields, uint32_t nfields,
            const uint8_t *a, const uint8_t *b)
{
	for (uint32_t i = 0; i < nfields; i++) {
		const lm_state_field_t *f = &fields[i];

		for (uint32_t e = 0; e < f->count; e++) {
			uint32_t at = f->offset + e * f->size;

			if (memcmp(a + at, b + at, f->size) == 0 || !count_shown(d))
				continue;
			printf("%s %s", section, f->name);
			if (f->count > 1u)
				printf("[%#" PRIo32 "]", e);
			print_value(f, a + at);
			print_value(f, b + at);
			putchar('\n');
		}
	}
}

/* Section i of both views; true when both hold it, else counts the one-sided section. */
static bool
both_hold_section(diff_t *d, const lm_state_view_t *a, const lm_state_view_t *b, uint32_t i)
{
	const char *tag = lm_state_sections[i].tag;

	if (a->payload[i] != NULL && b->payload[i] != NULL)
		return true;
	if ((a->payload[i] != NULL || b->payload[i] != NULL) && count_shown(d))
		printf("%.4s only in %s\n", tag, a->payload[i] != NULL ? "A" : "B");
	return false;
}

static const uint8_t zero_frame[LM_STATE_FRAME_WORDS * 4u];

/*
 * Frame number in a (wa) and b (wb), NULL where that image does not
 * record it. Absent means all zero when both images are complete.
 */
static void
diff_frame(diff_t *d, bool complete, uint32_t number, const uint8_t *wa, const uint8_t *wb)
{
	if (!complete && (wa == NULL || wb == NULL)) {
		if (count_shown(d))
			printf("PMEM frame %#" PRIo32 " only in %s\n", number, wa != NULL ? "A" : "B");
		return;
	}
	wa = wa != NULL ? wa : zero_frame;
	wb = wb != NULL ? wb : zero_frame;
	for (uint32_t k = 0; k < LM_STATE_FRAME_WORDS; k++) {
		if (memcmp(wa + 4u * k, wb + 4u * k, 4) == 0 || !count_shown(d))
			continue;
		printf("PMEM frame %#" PRIo32 " word %#" PRIo32 " %#" PRIo64 " %#" PRIo64 "\n", number, k,
		       little_endian(wa + 4u * k, 4), little_endian(wb + 4u * k, 4));
	}
}

static void
diff_block(diff_t *d, uint32_t number, const uint8_t *ba, const uint8_t *bb)
{
	if (ba == NULL || bb == NULL) {
		if (count_shown(d))
			printf("DISK block %" PRIu32 " only in %s\n", number, ba != NULL ? "A" : "B");
		return;
	}
	for (uint32_t k = 0; k < LM_STATE_BLOCK_BYTES; k++)
		if (ba[k] != bb[k] && count_shown(d))
			printf("DISK block %" PRIu32 " byte %" PRIu32 " %#o %#o\n", number, k, (unsigned)ba[k], (unsigned)bb[k]);
}

typedef const uint8_t *record_fn(const lm_state_view_t *, uint32_t, uint32_t *);
typedef uint32_t record_count_fn(const lm_state_view_t *);

/*
 * The records of section (LM_STATE_SECTION_PMEM, frames, or
 * LM_STATE_SECTION_DISK, blocks) of both views, walked together in number
 * order: the reader holds each list strictly increasing (rules P4, K4).
 */
static void
diff_records(diff_t *d, const lm_state_view_t *a, const lm_state_view_t *b, uint32_t section)
{
	bool frames = section == LM_STATE_SECTION_PMEM;
	record_fn *record = frames ? lm_state_view_frame : lm_state_view_block;
	record_count_fn *records = frames ? lm_state_view_frames : lm_state_view_blocks;
	uint32_t na = records(a), nb = records(b);
	bool complete = !lm_state_view_partial(a) && !lm_state_view_partial(b);
	uint32_t i = 0, j = 0;

	while (i < na || j < nb) {
		uint32_t number_a = UINT32_MAX, number_b = UINT32_MAX, number;
		const uint8_t *ra = i < na ? record(a, i, &number_a) : NULL;
		const uint8_t *rb = j < nb ? record(b, j, &number_b) : NULL;

		number = number_a < number_b ? number_a : number_b;
		ra = number_a == number ? ra : NULL;
		rb = number_b == number ? rb : NULL;
		i += ra != NULL;
		j += rb != NULL;
		if (frames)
			diff_frame(d, complete, number, ra, rb);
		else
			diff_block(d, number, ra, rb);
	}
}

/*
 * True when diff_devs's reads stay inside the record: every field lies
 * inside its block, and the blocks (each a 4-byte tag, a u32 length and
 * its fields) add up to the record's length. The generator guarantees
 * more (no gap or overlap); this checks only what the reads rely on.
 */
static bool
devs_layout_covers_record(void)
{
	uint64_t at = 8; /* the record version and its reserved word */

	for (uint32_t i = 0; i < LM_STATE_DEVS_BLOCKS; i++) {
		const lm_state_devs_block_t *block = &lm_state_devs_blocks[i];

		for (uint32_t n = 0; n < block->nfields; n++) {
			const lm_state_devs_field_t *f = &lm_state_devs_fields[block->first + n];

			if ((uint64_t)f->word + f->count > block->field_words)
				return false;
		}
		at += 8u + 4u * (uint64_t)block->field_words;
	}
	return at == LM_STATE_DEVS_BYTES;
}

/* The device records, block by block and field by field (devices.dl devs). */
static void
diff_devs(diff_t *d, const uint8_t *a, const uint8_t *b)
{
	uint64_t at = 8; /* the record version and its reserved word */

	for (uint32_t i = 0; i < LM_STATE_DEVS_BLOCKS; i++) {
		const lm_state_devs_block_t *block = &lm_state_devs_blocks[i];
		uint64_t fields = at + 8u;

		at = fields + 4u * (uint64_t)block->field_words;
		for (uint32_t n = 0; n < block->nfields; n++) {
			const lm_state_devs_field_t *f = &lm_state_devs_fields[block->first + n];

			for (uint32_t e = 0; e < f->count; e++) {
				uint64_t w = fields + 4u * ((uint64_t)f->word + e);

				if (memcmp(a + w, b + w, 4) == 0 || !count_shown(d))
					continue;
				printf("DEVS %s", f->name);
				if (f->count > 1u)
					printf("[%#" PRIo32 "]", e);
				printf(" %#" PRIo64 " %#" PRIo64 "\n", little_endian(a + w, 4), little_endian(b + w, 4));
			}
		}
	}
}

/* Compares two accepted images. */
static void
diff_images(diff_t *d, const lm_file_bytes_t *fa, const lm_state_view_t *a, const lm_file_bytes_t *fb,
            const lm_state_view_t *b)
{
	for (uint32_t i = 0; i < LM_STATE_SECTION_DEVS; i++) {
		const lm_state_section_layout_t *s = &lm_state_sections[i];
		char tag[5] = {0};

		memcpy(tag, s->tag, 4);
		if (!both_hold_section(d, a, b, i))
			continue;
		/* The fixed payload, or PMEM's and DISK's fixed part before their records. */
		diff_fields(d, tag, s->fields, s->nfields, a->payload[i], b->payload[i]);
	}
	diff_records(d, a, b, LM_STATE_SECTION_PMEM);
	diff_records(d, a, b, LM_STATE_SECTION_DISK);
	diff_devs(d, lm_state_view_devs(a), lm_state_view_devs(b));
	/*
	 * The header, section headers and END follow from the sections, so
	 * no difference found means identical bytes; anything else is a
	 * field this tool does not compare, and it is not called equal.
	 */
	if (d->count == 0 && (fa->size != fb->size || memcmp(fa->bytes, fb->bytes, fa->size) != 0) &&
	    count_shown(d))
		puts("the images differ outside the compared fields");
}

int
lm_state_diff_main(const lm_cli_args_t *args)
{
	diff_t d = {.max = DEFAULT_MAX};
	lm_file_bytes_t fa = {0}, fb = {0};
	lm_state_view_t a, b;
	int status = 2;

	/* --max, the one option, at most once. */
	if (args->noperands != 2 || args->noptions > 1)
		return LM_EXIT_USAGE;
	for (size_t i = 0; i < args->noptions; i++) {
		switch ((lm_state_diff_option_t)args->options[i].id) {
		case LM_STATE_DIFF_OPT_MAX:
			if (!lm_parse_count(args->options[i].value, &d.max))
				return LM_EXIT_USAGE;
			break;
		}
	}
	/* A build defect, refused before anything is read by the tables. */
	if (!devs_layout_covers_record()) {
		fputs("lm state-diff: the device record layout does not cover DEVS\n", stderr);
		return 2;
	}
	if (!lm_state_read_view("lm state-diff", args->operands[0], &fa, &a) ||
	    !lm_state_read_view("lm state-diff", args->operands[1], &fb, &b))
		goto out;
	diff_images(&d, &fa, &a, &fb, &b);
	printf("differences %" PRIu64 "\n", d.count);
	status = d.count == 0 ? 0 : 1;
out:
	free(fa.bytes);
	free(fb.bytes);
	return status;
}
