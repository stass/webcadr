/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * `lm census IMAGE BAND`: the FEF census of a band (plan.md S1.8). It
 * decodes band partition BAND (pages.h), walks the regions of area
 * MACRO-COMPILED-PROGRAM object by object, checks each FEF with
 * lm_fef_open, walks its instructions with the decoder and prints a text
 * report in a fixed order, the same for the same band.
 *
 * Finding FEFs. The region lists give the area's regions in chain order
 * and the objects table each object's size (lm/objects.h), so the census
 * steps from object to object through each region's used words and never
 * guesses where an object starts. In a structure region an object whose
 * first word is a DTP-HEADER of header type FEF must pass lm_fef_open; any
 * other object is counted by its header type, or as having none. A list
 * region's objects are counted. A walk that meets a word the table does
 * not size (a fast-FEF header type is one: the table marks those
 * illegal) stops that region with the error and its address, and the
 * census goes on with the next region.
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
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include "catalog_rows.h"
#include "census.h"
#include "lm/decode.h"
#include "lm/fef.h"
#include "lm/objects.h"
#include "lm/objects_table.h"
#include "names.h"
#include "pages.h"

#define HALFWORDS (UINT32_C(1) << 16)
#define HEADER_TYPES (UINT32_C(1) << LM_HEADER_TYPE_FIELD_SIZE)
#define MISC_NUMBERS 1024u
#define STATUSES 3u

_Static_assert(LM_OP_LEGAL == 0 && LM_OP_UNDEFINED == 1 && LM_OP_INVALID == STATUSES - 1,
    "the census counts three instruction statuses");
_Static_assert(LM_HEADER_TYPE_FAST_FEF_VAR_ARGS_WITH_LOCALS -
    LM_HEADER_TYPE_FAST_FEF_FIXED_ARGS_NO_LOCALS == 3,
    "the four fast-FEF header types are consecutive");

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
	uint64_t regions, stopped, words;
	uint64_t list_objects, structure_objects, no_header;
	uint64_t headers[HEADER_TYPES]; /* structure objects by header type */
	uint64_t fast_fefs;             /* walks stopped at a fast-FEF header */
	uint64_t fefs, fef_words, adl_entries, length_differs;
	bool     have_first_fef;
	uint32_t first_fef;             /* the first FEF in chain order */
	lm_q_t   first_fef_name;        /* and its name word */
	uint64_t refused[LM_FEF_ERROR_COUNT];
	uint64_t walk_failed[LM_FEF_ERROR_COUNT];
	uint64_t instructions, halfwords, truncated;
	uint64_t by_status[STATUSES];
	uint64_t misc[MISC_NUMBERS];
	/* Instructions by first halfword, for each status. */
	uint64_t words_by_status[STATUSES][HALFWORDS];
	/* Instructions by catalog row, and the halfwords in no row or in
	 * several (match_rows). */
	uint64_t row_counts[ROW_COUNT];
	uint64_t unmatched[HALFWORDS];
	uint8_t  matches[HALFWORDS];
} census_t;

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

/* Walks the code of an accepted FEF of `size` words. */
static void
count_fef(census_t *c, const lm_fef_t *fef, uint32_t size)
{
	lm_op_t op;
	lm_fef_error_t error;

	if (!c->have_first_fef) {
		c->have_first_fef = true;
		c->first_fef = fef->addr;
		c->first_fef_name = fef->name;
	}
	c->fefs++;
	c->fef_words += fef->length;
	c->adl_entries += fef->adl_length;
	if (fef->length != size)
		c->length_differs++;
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

/* Counts a structure object of `size` words at `addr`, whose first word
 * lm_obj_size has read. */
static void
count_structure(census_t *c, uint32_t addr, uint32_t size)
{
	lm_q_t first;
	lm_fef_t fef;
	lm_fef_error_t error;
	uint32_t type;

	c->structure_objects++;
	if (c->reader.read(c->reader.ctx, addr, &first) != 0 ||
	    lm_q_data_type(first) != LM_DTP_HEADER) {
		c->no_header++;
		return;
	}
	type = LM_FIELD_GET(first, HEADER_TYPE_FIELD);
	c->headers[type]++;
	if (type != LM_HEADER_TYPE_FEF)
		return;
	error = lm_fef_open(c->reader, addr, &fef);
	if (error != LM_FEF_OK)
		c->refused[error]++;
	else
		count_fef(c, &fef, size);
}

/* Whether the word at `addr` is a DTP-HEADER of a fast-FEF header type. */
static bool
is_fast_fef(const census_t *c, uint32_t addr)
{
	lm_q_t word;
	uint32_t type;

	if (c->reader.read(c->reader.ctx, addr, &word) != 0 ||
	    lm_q_data_type(word) != LM_DTP_HEADER)
		return false;
	type = LM_FIELD_GET(word, HEADER_TYPE_FIELD);
	return type >= LM_HEADER_TYPE_FAST_FEF_FIXED_ARGS_NO_LOCALS &&
	    type <= LM_HEADER_TYPE_FAST_FEF_VAR_ARGS_WITH_LOCALS;
}

/* Walks one region of the area object by object and prints its line
 * (lm_obj_region_visit_t). */
static int
walk_region(void *ctx, const lm_obj_region_t *region)
{
	census_t *c = ctx;
	bool list = region->representation < LM_OBJ_REPRESENTATIONS &&
	    lm_obj_representation_rules[region->representation].kind == LM_OBJ_LIST;
	uint32_t end = region->origin + region->used, addr, size;
	uint64_t objects = 0;
	lm_obj_error_t error = LM_OBJ_OK;

	for (addr = region->origin; addr < end; addr += size) {
		error = lm_obj_size(c->reader, region, addr, &size);
		if (error != LM_OBJ_OK)
			break;
		objects++;
		if (list)
			c->list_objects++;
		else
			count_structure(c, addr, size);
	}
	c->regions++;
	c->words += addr - region->origin;
	printf("region %" PRIu32 ": origin %" PRIo32 ", %" PRIu32
	    " words used, %s, %" PRIu64 " objects\n", region->number,
	    region->origin, region->used, list ? "list" : "structure", objects);
	if (error != LM_OBJ_OK) {
		c->stopped++;
		if (error == LM_OBJ_EHEADER_TYPE && is_fast_fef(c, addr))
			c->fast_fefs++;
		printf("region %" PRIu32 ": stopped at %" PRIo32 ": %s\n",
		    region->number, addr, lm_obj_strerror(error));
	}
	return 0;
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

const char *
lm_catalog_row(const lm_op_t *op)
{
	const char *found = NULL;

	for (size_t r = 0; r < ROW_COUNT; r++) {
		if (!row_matches(&rows[r], op))
			continue;
		if (found != NULL)
			return NULL;
		found = rows[r].id;
	}
	return found;
}

/* Counts the instructions by catalog row, and records each counted
 * halfword's number of matching rows. */
static void
match_rows(census_t *c)
{
	for (uint32_t w = 0; w < HALFWORDS; w++) {
		uint64_t n = 0;
		lm_op_t op;

		for (unsigned s = 0; s < STATUSES; s++)
			n += c->words_by_status[s][w];
		if (n == 0)
			continue;
		op = lm_decode((uint16_t)w, 0);
		c->unmatched[w] = n;
		c->matches[w] = 0;
		for (size_t r = 0; r < ROW_COUNT; r++) {
			if (row_matches(&rows[r], &op)) {
				c->row_counts[r] += n;
				if (c->matches[w] < UINT8_MAX)
					c->matches[w]++;
			}
		}
		if (c->matches[w] == 1)
			c->unmatched[w] = 0;
	}
}

static void
print_report(const census_t *c)
{
	static const char *const status_names[STATUSES] = {
		"legal", "undefined", "invalid"
	};

	printf("regions walked: %" PRIu64 "\n", c->regions);
	printf("regions stopped: %" PRIu64 "\n", c->stopped);
	printf("words walked: %" PRIu64 "\n", c->words);
	printf("list objects: %" PRIu64 "\n", c->list_objects);
	printf("structure objects: %" PRIu64 "\n", c->structure_objects);
	printf("structure objects without a DTP-HEADER: %" PRIu64 "\n", c->no_header);
	for (uint32_t t = 0; t < HEADER_TYPES; t++)
		if (c->headers[t] != 0)
			printf("structure objects of header type %" PRIu32 ": %" PRIu64 "\n",
			    t, c->headers[t]);
	printf("fast-FEF objects: %" PRIu64 "\n", c->fast_fefs);
	printf("FEFs: %" PRIu64 "\n", c->fefs);
	if (c->have_first_fef) {
		printf("first FEF at: %" PRIo32 "\n", c->first_fef);
		printf("first FEF name: ");
		lm_print_name(stdout, c->reader, c->first_fef_name);
		printf("\n");
	}
	printf("FEFs whose length is not their object size: %" PRIu64 "\n",
	    c->length_differs);
	printf("FEF words: %" PRIu64 "\n", c->fef_words);
	printf("ADL entries: %" PRIu64 "\n", c->adl_entries);
	for (unsigned e = 0; e < LM_FEF_ERROR_COUNT; e++)
		if (c->refused[e] != 0)
			printf("refused: %s: %" PRIu64 "\n", lm_fef_strerror(e),
			    c->refused[e]);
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
	for (uint32_t w = 0; w < HALFWORDS; w++)
		if (c->unmatched[w] != 0)
			printf("word %06" PRIo32 " in %u rows: %" PRIu64 "\n", w,
			    c->matches[w], c->unmatched[w]);
	for (size_t r = 0; r < ROW_COUNT; r++)
		if (c->row_counts[r] != 0)
			printf("row %s: %" PRIu64 "\n", rows[r].id, c->row_counts[r]);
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
	lm_obj_tables_t tables;
	lm_obj_error_t error;
	census_t *c;

	if (pages == NULL)
		return 1;
	if ((c = calloc(1, sizeof(*c))) == NULL) {
		fprintf(stderr, "lm census: out of memory\n");
		lm_pages_free(pages);
		return 1;
	}
	c->reader = lm_pages_reader(pages);
	tables = (lm_obj_tables_t){ c->reader, pages->info.origin_table,
	    pages->info.regions };
	printf("area MACRO-COMPILED-PROGRAM: %u\n", LM_AREA_MACRO_COMPILED_PROGRAM);
	error = lm_obj_area_regions(&tables, LM_AREA_MACRO_COMPILED_PROGRAM,
	    walk_region, c);
	if (error != LM_OBJ_OK)
		printf("region chain stopped: %s\n", lm_obj_strerror(error));
	match_rows(c);
	print_report(c);
	free(c);
	lm_pages_free(pages);
	return 0;
}
