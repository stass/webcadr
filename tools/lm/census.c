/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * `lm census IMAGE BAND`: the FEF census of a band (plan.md S1.8). It
 * decodes band partition BAND (pages.h), finds every FEF in the words the
 * band carries, checks each with lm_fef_open, walks its instructions with
 * the decoder and prints a text report in a fixed order, the same for the
 * same band. A word in several regions is scanned once.
 *
 * Finding FEFs. The band's region tables give each region's origin, free
 * pointer and space type, but no fact the profile tables hold says which
 * area a region belongs to (the REGION-LIST-THREAD and AREA-REGION-LIST
 * encodings are not recorded) nor where one object ends and the next
 * begins in a structure region. So the census does not walk
 * MACRO-COMPILED-PROGRAM object by object: it scans the used words of
 * every live region, and each DTP-HEADER word whose header type is a FEF
 * or fast-FEF type is a candidate that lm_fef_open must accept. An
 * accepted FEF is skipped whole; a refused candidate is counted by its
 * error and the scan goes on at the next word. Unboxed words that happen
 * to look like a header (in code or numeric arrays) show up as refusals,
 * and as header words in the header-type counts, which therefore bound
 * the true counts from above.
 *
 * Instruction words are counted by their first halfword. A halfword is
 * matched against the operation catalog's rows (catalog_rows.h, from
 * catalog.json) by the disassembler's opcode (lm_insn_opcode) and the
 * row's selecting field; the report counts each row, and lists every
 * halfword that matched no row or more than one. The catalog reads only
 * the first halfword, so each is decoded alone (second halfword 0): an
 * AREFI word with an extended address would take its register from that
 * zero, and is then counted under register 0's row.
 */

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#include "catalog_rows.h"
#include "census.h"
#include "lm/address_layout.h"
#include "lm/decode.h"
#include "lm/disk_layout.h"
#include "lm/fef.h"
#include "pages.h"

#define HALFWORDS (UINT32_C(1) << 16)
#define HEADER_TYPES (UINT32_C(1) << LM_HEADER_TYPE_FIELD_SIZE)
#define MISC_NUMBERS 1024u
#define STATUSES 3u

_Static_assert(LM_OP_LEGAL == 0 && LM_OP_UNDEFINED == 1 && LM_OP_INVALID == STATUSES - 1,
    "the census counts three instruction statuses");

typedef enum row_kind { OPCODE, SUBOP, REG, MISC, DISP_FIELD } row_kind_t;

typedef struct row {
	const char *id;
	unsigned opcode;
	row_kind_t kind;
	unsigned value, position, size, below;
} row_t;

#define ROW(id, opcode, kind, value, position, size, below) \
	{ id, opcode, kind, value, position, size, below },
static const row_t rows[] = { LM_CATALOG_ROWS(ROW) };
#undef ROW
#define ROW_COUNT (sizeof(rows) / sizeof(rows[0]))

typedef struct census {
	lm_word_reader_t reader;
	uint64_t regions, words, uncarried, bad_regions;
	uint64_t headers[HEADER_TYPES];
	uint64_t candidates, fefs, fef_words, adl_entries, past_region;
	uint32_t first_fef;   /* the first FEF the scan accepts, if any */
	uint64_t refused[LM_FEF_ERROR_COUNT];
	uint64_t walk_failed[LM_FEF_ERROR_COUNT];
	uint64_t instructions, halfwords, truncated;
	uint64_t by_status[STATUSES];
	uint64_t misc[MISC_NUMBERS];
	/* Each word scanned once, though regions may overlap. */
	uint8_t scanned[LM_VADDR_LIMIT / 8];
	/* Instructions by first halfword, for each status. */
	uint64_t words_by_status[STATUSES][HALFWORDS];
} census_t;

static uint32_t
band_field(lm_q_t word, unsigned position, unsigned size)
{
	return (word >> position) & ((UINT32_C(1) << size) - 1);
}

/* Reads entry `r` of the region table at `table`; -1 when unreadable. */
static int
table_entry(const census_t *c, uint32_t table, uint32_t r, lm_q_t *out)
{
	if (table > LM_Q_POINTER_MASK - r)
		return -1;
	return c->reader.read(c->reader.ctx, table + r, out);
}

static void
count_instruction(census_t *c, const lm_op_t *op)
{
	c->instructions++;
	c->halfwords += op->len;
	c->by_status[op->status]++;
	c->words_by_status[op->status][op->raw]++;
	if (op->form == LM_FORM_MISC && op->misc < MISC_NUMBERS)
		c->misc[op->misc]++;
}

/* Walks the code of an accepted FEF. */
static void
count_fef(census_t *c, const lm_fef_t *fef)
{
	lm_op_t op;
	lm_fef_error_t error;

	c->fefs++;
	c->fef_words += fef->length;
	c->adl_entries += fef->adl_length;
	for (uint32_t pc = fef->start_pc; pc < fef->limit_pc; pc += op.len) {
		error = lm_fef_insn(fef, pc, &op);
		if (error == LM_FEF_ETRUNCATED) {
			c->truncated++;
			return;
		}
		if (error != LM_FEF_OK) {
			c->walk_failed[error]++;
			return;
		}
		count_instruction(c, &op);
	}
}

/*
 * Scans words [addr, end) of one region. Returns the address after the
 * candidate at `addr`: past an accepted FEF that ends inside the region,
 * else the next word.
 */
static uint32_t
scan_word(census_t *c, uint32_t addr, uint32_t end)
{
	lm_q_t word;
	lm_fef_t fef;
	lm_fef_error_t error;
	uint32_t type;

	if (c->scanned[addr / 8] & (1u << (addr % 8)))
		return addr + 1;
	c->scanned[addr / 8] |= (uint8_t)(1u << (addr % 8));
	if (c->reader.read(c->reader.ctx, addr, &word) != 0) {
		c->uncarried++;
		return addr + 1;
	}
	c->words++;
	if (lm_q_data_type(word) != LM_DTP_HEADER)
		return addr + 1;
	type = LM_FIELD_GET(word, HEADER_TYPE_FIELD);
	c->headers[type]++;
	error = lm_fef_open(c->reader, addr, &fef);
	if (error == LM_FEF_EHEADER_TYPE)
		return addr + 1;
	c->candidates++;
	if (error != LM_FEF_OK) {
		c->refused[error]++;
		return addr + 1;
	}
	if (fef.length > end - addr) {
		c->past_region++;
		return addr + 1;
	}
	if (c->fefs == 0)
		c->first_fef = addr;
	count_fef(c, &fef);
	for (uint32_t a = addr; a < addr + fef.length; a++)
		c->scanned[a / 8] |= (uint8_t)(1u << (a % 8));
	return addr + fef.length;
}

/*
 * Scans the used words of every live region: REGION-ORIGIN's entry gives
 * the origin, REGION-FREE-POINTER's the words used, REGION-BITS's the
 * space type (docs/band-format.md). A region whose tables cannot be read
 * or whose used words leave the address space is counted, not scanned.
 */
static void
scan_regions(census_t *c, const lm_band_info_t *info)
{
	uint32_t origin_table = info->origin_table, bits_table, free_table;
	lm_q_t word;

	if (table_entry(c, origin_table, LM_BAND_BITS_REGION, &word) != 0) {
		c->bad_regions = info->regions;
		return;
	}
	bits_table = band_field(word, LM_BAND_POINTER_FIELD_POSITION, LM_BAND_POINTER_FIELD_SIZE);
	if (table_entry(c, origin_table, LM_BAND_FREE_POINTER_REGION, &word) != 0) {
		c->bad_regions = info->regions;
		return;
	}
	free_table = band_field(word, LM_BAND_POINTER_FIELD_POSITION, LM_BAND_POINTER_FIELD_SIZE);

	for (uint32_t r = 0; r < info->regions; r++) {
		uint32_t origin, used, addr, end;
		lm_q_t bits, free_pointer;

		if (table_entry(c, bits_table, r, &bits) != 0 ||
		    table_entry(c, origin_table, r, &word) != 0 ||
		    table_entry(c, free_table, r, &free_pointer) != 0) {
			c->bad_regions++;
			continue;
		}
		if (band_field(bits, LM_BAND_SPACE_TYPE_POSITION,
		    LM_BAND_SPACE_TYPE_SIZE) == LM_BAND_SPACE_TYPE_FREE)
			continue;
		origin = band_field(word, LM_BAND_POINTER_FIELD_POSITION, LM_BAND_POINTER_FIELD_SIZE);
		used = band_field(free_pointer, LM_BAND_POINTER_FIELD_POSITION, LM_BAND_POINTER_FIELD_SIZE);
		if (origin > LM_VADDR_LIMIT || used > LM_VADDR_LIMIT - origin) {
			c->bad_regions++;
			continue;
		}
		c->regions++;
		end = origin + used;
		for (addr = origin; addr < end; )
			addr = scan_word(c, addr, end);
	}
}

/* Whether catalog row `row` selects instruction `op`. */
static int
row_matches(const row_t *row, const lm_op_t *op)
{
	if (row->opcode != lm_insn_opcode(op->raw))
		return 0;
	switch (row->kind) {
	case OPCODE:
		return 1;
	case SUBOP:
	case REG:
		/* lm_op_t keeps the sub-opcode, or AREFI's register, in sub. */
		return op->sub == row->value;
	case MISC:
		return op->form == LM_FORM_MISC && op->misc == row->value;
	case DISP_FIELD:
		return op->form == LM_FORM_MISC && op->misc < row->below &&
		    ((op->misc >> row->position) &
		    ((1u << row->size) - 1)) == row->value;
	}
	return 0;
}

static void
print_report(const census_t *c)
{
	static uint64_t row_counts[ROW_COUNT];
	static const char *const status_names[STATUSES] = {
		"legal", "undefined", "invalid"
	};

	printf("regions scanned: %" PRIu64 "\n", c->regions);
	printf("regions unreadable: %" PRIu64 "\n", c->bad_regions);
	printf("words scanned: %" PRIu64 "\n", c->words);
	printf("words not carried: %" PRIu64 "\n", c->uncarried);
	for (uint32_t t = 0; t < HEADER_TYPES; t++)
		if (c->headers[t] != 0)
			printf("header words of type %" PRIu32 ": %" PRIu64 "\n",
			    t, c->headers[t]);
	printf("FEF candidates: %" PRIu64 "\n", c->candidates);
	printf("FEFs: %" PRIu64 "\n", c->fefs);
	if (c->fefs != 0)
		printf("first FEF at: %" PRIo32 "\n", c->first_fef);
	printf("FEF words: %" PRIu64 "\n", c->fef_words);
	printf("ADL entries: %" PRIu64 "\n", c->adl_entries);
	for (unsigned e = 0; e < LM_FEF_ERROR_COUNT; e++)
		if (c->refused[e] != 0)
			printf("refused: %s: %" PRIu64 "\n", lm_fef_strerror(e),
			    c->refused[e]);
	printf("refused: runs past its region's free pointer: %" PRIu64 "\n",
	    c->past_region);
	for (unsigned e = 0; e < LM_FEF_ERROR_COUNT; e++)
		if (c->walk_failed[e] != 0)
			printf("code walk stopped: %s: %" PRIu64 "\n",
			    lm_fef_strerror(e), c->walk_failed[e]);
	printf("instructions: %" PRIu64 "\n", c->instructions);
	printf("instruction halfwords: %" PRIu64 "\n", c->halfwords);
	printf("truncated last instructions: %" PRIu64 "\n", c->truncated);
	for (unsigned s = 0; s < STATUSES; s++)
		printf("instructions %s: %" PRIu64 "\n", status_names[s],
		    c->by_status[s]);

	/* Rows, and the halfwords in no row or in several. */
	for (uint32_t w = 0; w < HALFWORDS; w++) {
		uint64_t n = 0;
		unsigned matched = 0;
		lm_op_t op;

		for (unsigned s = 0; s < STATUSES; s++)
			n += c->words_by_status[s][w];
		if (n == 0)
			continue;
		op = lm_decode((uint16_t)w, 0);
		for (size_t r = 0; r < ROW_COUNT; r++) {
			if (row_matches(&rows[r], &op)) {
				row_counts[r] += n;
				matched++;
			}
		}
		if (matched != 1)
			printf("word %06" PRIo32 " in %u rows: %" PRIu64 "\n", w,
			    matched, n);
	}
	for (size_t r = 0; r < ROW_COUNT; r++)
		if (row_counts[r] != 0)
			printf("row %s: %" PRIu64 "\n", rows[r].id, row_counts[r]);
	for (unsigned m = 0; m < MISC_NUMBERS; m++)
		if (c->misc[m] != 0)
			printf("misc %u: %" PRIu64 "\n", m, c->misc[m]);
	for (unsigned s = 1; s < STATUSES; s++)
		for (uint32_t w = 0; w < HALFWORDS; w++)
			if (c->words_by_status[s][w] != 0)
				printf("%s word %06" PRIo32 ": %" PRIu64 "\n",
				    status_names[s], w, c->words_by_status[s][w]);
}

int
lm_census_main(const char *image, const char *band)
{
	lm_pages_t *pages = lm_pages_load("lm census", image, band);
	census_t *c;
	int status = 1;

	if (pages == NULL)
		return 1;
	if ((c = calloc(1, sizeof(*c))) == NULL) {
		fprintf(stderr, "lm census: out of memory\n");
		lm_pages_free(pages);
		return 1;
	}
	c->reader = lm_pages_reader(pages);
	scan_regions(c, &pages->info);
	print_report(c);
	if (fflush(stdout) != 0 || ferror(stdout))
		fprintf(stderr, "lm census: write error\n");
	else
		status = 0;
	free(c);
	lm_pages_free(pages);
	return status;
}
