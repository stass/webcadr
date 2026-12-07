/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The observation reader (docs/inside-view.md 3.3, 3.4, 13): each part
 * over hand-built memory, the reader's bounds, the record's layout, and
 * that a reading changes nothing.
 *
 * The rig is the boundary test's (test_cadr_boundary.c): the control
 * store holds the committed MCR1 contents, PROM-disable is in force and
 * upc is at the boundary DISPATCH, and one lookup has made the digest
 * current. Physical memory is 16 frames; frame 1 holds a page hash table
 * of 32 entries (A 376 400, A 306 100, A 305 176), and each guest page
 * the tests read is entered there or in the map. Numbers are octal as in
 * profiles/100/evidence/machine-observe.md.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "lm/address_layout.h"
#include "lm/cadr.h"
#include "lm/cadr_memory.h"
#include "lm/observe.h"
#include "lm/word.h"
#include "lm_test.h"

#define MCR1 "tests/fixtures/100/microload/mcr1.imem"
#define FRAMES 16u
#define BOUNDARY_UPC 0166u
#define PROM_DISABLE (UINT32_C(1) << LM_CADR_MODE_PROMDISABLE_POS)

#define PHT_BASE  0400u
#define PHT_LIMIT 0100u
#define PHT_MASK  0176u

/* An array header's fields: its array type, its dimensions, and the length or flag bits. */
#define ARRAY_HEADER(type, dims, low) \
	((type) << LM_ARRAY_TYPE_FIELD_POS | (dims) << LM_ARRAY_NUMBER_DIMENSIONS_POS | (low))
/* An ART-STRING header: one dimension, not displaced. */
#define STRING_HEADER(low) ARRAY_HEADER(LM_ART_STRING, 1u, (low))

/* The guest's objects and the frames that hold their pages. */
#define FEF        012330075u
#define FEF_FRAME  2u
#define SYM        02105571u
#define SYM_FRAME  3u
#define NAME       01700506u
#define NAME_FRAME 4u
#define LIST       04400100u
#define LIST_FRAME 11u
#define SYM2       04400200u /* a second symbol, on the list's page */
#define NAME2      04400300u
#define COMM       0400u
#define COMM_FRAME 10u
#define PC         0314u /* halfwords from the FEF */
#define THREAD       0130000u /* REGION-LIST-THREAD */
#define THREAD_FRAME 12u
#define AREAS        0131000u /* AREA-NAME */
#define AREAS_FRAME  13u
#define AREA_SYM     0132000u /* area 0's name symbol and its print name */
#define AREA_NAME    0132100u
#define AREA_FRAME   14u
#define AWAY_SYM     0140000u /* area 1's name symbol, on a page not in core */
#define CHAIN_END(area) lisp(LM_DTP_FIX, (UINT32_C(1) << 24) + (area)) /* the most negative fixnum + the area */

static const uint32_t region_tables[5] = {03400u, 04000u, 04400u, 05000u, 0126000u};
static const uint32_t region_a[5] = {0372u, 0373u, 0374u, 0375u, 0401u};

static uint64_t fetch_storage[20000];
static lm_cadr_fetch_t *fetch_source;
static uint64_t mcr1[LM_CADR_CONTROL_STORE_WORDS];
static uint32_t memory_words[FRAMES * LM_CADR_PAGE_WORDS];
static lm_cadr_memory_t memory;
static lm_cadr_t machine;
static lm_cadr_measure_t measure;
static uint8_t record[16384];

static uint32_t
lisp(uint32_t type, uint32_t pointer)
{
	return type << 25 | (pointer & 0177777777u);
}

static void
read_mcr1(void)
{
	FILE *f = fopen(MCR1, "rb");
	uint8_t bytes[8];

	LM_CHECK(f != NULL);
	if (f == NULL)
		return;
	for (size_t i = 0; i < LM_CADR_CONTROL_STORE_WORDS; i++) {
		uint64_t w = 0;

		LM_CHECK(fread(bytes, 1, sizeof(bytes), f) == sizeof(bytes));
		for (unsigned b = 0; b < 8; b++)
			w |= (uint64_t)bytes[b] << (8u * b);
		mcr1[i] = w;
	}
	fclose(f);
}

/* Enters virtual page v in the page hash table, at frame, as the guest's search would find it. */
static void
enter_page(uint32_t v, uint32_t frame)
{
	uint32_t h = (((v >> 4) & ~017u) ^ (v >> 14)) & PHT_MASK;

	if (h >= PHT_LIMIT)
		h -= PHT_LIMIT;
	while (memory_words[PHT_BASE + h] & 0100u)
		h = (h + 2u) % PHT_LIMIT;
	memory_words[PHT_BASE + h] = ((v >> 8) & 0177777u) << 8 | 0100u | 1u;
	memory_words[PHT_BASE + h + 1u] = frame;
}

static void
poke(uint32_t frame, uint32_t v, uint32_t word)
{
	memory_words[frame * LM_CADR_PAGE_WORDS + (v & 0377u)] = word;
}

/* An ART-STRING at array (short length), its characters packed four a word. */
static void
poke_string(uint32_t frame, uint32_t array, const char *s)
{
	uint32_t n = (uint32_t)strlen(s);

	poke(frame, array, lisp(LM_DTP_ARRAY_HEADER, STRING_HEADER(n)));
	for (uint32_t i = 0; i < n; i += 4u) {
		uint32_t w = 0;

		for (uint32_t b = 0; b < 4u && i + b < n; b++)
			w |= (uint32_t)(uint8_t)s[i + b] << (8u * b);
		poke(frame, array + 1u + i / 4u, w);
	}
}

static const lm_cadr_microload_t *
rig(void)
{
	lm_cadr_t *m = &machine;

	if (fetch_source == NULL) {
		fetch_source = lm_cadr_fetch_init(fetch_storage, sizeof(fetch_storage));
		read_mcr1();
	}
	LM_CHECK(lm_cadr_power_on(m, fetch_source, &measure, NULL, 0));
	for (uint32_t i = 0; i < LM_CADR_CONTROL_STORE_WORDS; i++)
		lm_cadr_fetch_store(m->fetch, i, mcr1[i]);
	lm_cadr_fetch_load_mode(m->fetch, PROM_DISABLE, false);
	m->upc = BOUNDARY_UPC;
	m->pending = (lm_cadr_pending_t){.unpc = BOUNDARY_UPC + 1u};
	memset(memory_words, 0, sizeof(memory_words));
	LM_CHECK(lm_cadr_memory_init(&memory, memory_words, FRAMES * LM_CADR_PAGE_WORDS, FRAMES));

	const lm_cadr_microload_t *r = lm_cadr_fetch_lookup(m->fetch, NULL);

	LM_CHECK(r != NULL);
	if (r == NULL)
		return NULL;

	/* The page hash table and the booleans. */
	m->a_memory[LM_A_MEM_V_PAGE_TABLE_AREA] = PHT_BASE;
	m->a_memory[LM_A_MEM_PHT_INDEX_LIMIT] = PHT_LIMIT;
	m->a_memory[LM_A_MEM_PHT_INDEX_MASK] = PHT_MASK;
	m->a_memory[LM_A_MEM_V_NIL] = lisp(LM_DTP_SYMBOL, 0);
	m->a_memory[LM_A_MEM_V_TRUE] = lisp(LM_DTP_SYMBOL, 5);

	/* The frame: M-AP 3, the function a FEF named by a symbol, LC at PC. */
	m->m_memory[r->m_ap] = 3;
	m->pdl[3] = lisp(LM_DTP_FEF_POINTER, FEF);
	m->lc = 4u * FEF + 2u * PC + 2u;
	enter_page(FEF, FEF_FRAME);
	poke(FEF_FRAME, FEF + 2u, lisp(LM_DTP_SYMBOL, SYM));
	enter_page(SYM, SYM_FRAME);
	poke(SYM_FRAME, SYM, lisp(LM_DTP_SYMBOL_HEADER, NAME));
	enter_page(NAME, NAME_FRAME);
	poke_string(NAME_FRAME, NAME, "PRINT-NAME");

	/*
	 * The collector's words and the region tables, region i of origin
	 * 1000 * i and space type new (2) but region 10, a free slot.
	 */
	m->a_memory[064] = lisp(LM_DTP_SYMBOL, 5);
	m->a_memory[073] = lisp(LM_DTP_SYMBOL, 0);
	m->a_memory[0367] = COMM;
	enter_page(COMM, COMM_FRAME);
	poke(COMM_FRAME, COMM + 9u, lisp(LM_DTP_FIX, 7));
	for (uint32_t t = 0; t < 5u; t++) {
		m->a_memory[region_a[t]] = region_tables[t];
		enter_page(region_tables[t], 5u + t);
		for (uint32_t i = 0; i < LM_OBSERVE_REGIONS; i++)
			poke(5u + t, region_tables[t] + i, lisp(LM_DTP_FIX, t == 0 ? 01000u * i : t == 2 ? 02000u + i : t * 0100u + i));
	}
	for (uint32_t a = 0146u; a <= 0214u; a++)
		m->a_memory[a] = 0x01000000u + a;

	/*
	 * The region chains: area 0 holds regions 0 and 3, area 1 region 1,
	 * area 2 regions 6 and up; region 2's word is not a fixnum, 4 and 5
	 * loop, 7 names a region past the tables, 8's word (its pointer cut to
	 * 25 bits) joins that loop, 10 is free and threads to region 0, 11 ends
	 * at area 400, past the tables, 12 is the positive 2^23 + 1 the sources
	 * describe and 13 ends at area 377, the last. Area 0 is named, area 1's name is not resident and area 2's word is
	 * not a symbol.
	 */
	m->a_memory[0402] = THREAD;
	m->a_memory[0403] = AREAS;
	enter_page(THREAD, THREAD_FRAME);
	enter_page(AREAS, AREAS_FRAME);
	enter_page(AREA_SYM, AREA_FRAME);
	for (uint32_t i = 0; i < LM_OBSERVE_REGIONS; i++)
		poke(THREAD_FRAME, THREAD + i, CHAIN_END(2u));
	poke(THREAD_FRAME, THREAD + 0u, lisp(LM_DTP_FIX, 3));
	poke(THREAD_FRAME, THREAD + 1u, CHAIN_END(1u));
	poke(THREAD_FRAME, THREAD + 2u, lisp(LM_DTP_SYMBOL, 5));
	poke(THREAD_FRAME, THREAD + 3u, CHAIN_END(0u));
	poke(THREAD_FRAME, THREAD + 4u, lisp(LM_DTP_FIX, 5));
	poke(THREAD_FRAME, THREAD + 5u, lisp(LM_DTP_FIX, 4));
	poke(THREAD_FRAME, THREAD + 7u, lisp(LM_DTP_FIX, 0400));
	poke(THREAD_FRAME, THREAD + 8u, lisp(LM_DTP_FIX, 0140000005u));
	poke(5u + 2u, region_tables[2] + 10u, lisp(LM_DTP_FIX, 0));
	poke(THREAD_FRAME, THREAD + 10u, lisp(LM_DTP_FIX, 0));
	poke(THREAD_FRAME, THREAD + 11u, CHAIN_END(0400u));
	poke(THREAD_FRAME, THREAD + 12u, lisp(LM_DTP_FIX, (UINT32_C(1) << 23) + 1u));
	poke(THREAD_FRAME, THREAD + 13u, CHAIN_END(0377u));
	poke(AREAS_FRAME, AREAS + 0u, lisp(LM_DTP_SYMBOL, AREA_SYM));
	poke(AREAS_FRAME, AREAS + 1u, lisp(LM_DTP_SYMBOL, AWAY_SYM));
	poke(AREAS_FRAME, AREAS + 2u, lisp(LM_DTP_FIX, 2));
	poke(AREA_FRAME, AREA_SYM, lisp(LM_DTP_SYMBOL_HEADER, AREA_NAME));
	poke_string(AREA_FRAME, AREA_NAME, "WORKING-STORAGE-AREA");
	return r;
}

static uint32_t
get32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* The body of the part with bit number part, or NULL; *bytes its length. */
static const uint8_t *
section(const uint8_t *out, uint32_t part, uint32_t *bytes)
{
	uint32_t length = get32(out);

	for (uint32_t at = LM_OBSERVE_HEAD_BYTES; at + LM_OBSERVE_SECTION_BYTES <= length;) {
		uint32_t n = get32(out + at + 4u);

		if (get32(out + at) == part) {
			*bytes = n;
			return out + at + LM_OBSERVE_SECTION_BYTES;
		}
		at += LM_OBSERVE_SECTION_BYTES + n;
	}
	return NULL;
}

/* Whether the last record's Function part marks its name cut. */
static bool
name_cut(void)
{
	uint32_t bytes = 0;
	const uint8_t *f = section(record, 0, &bytes);

	return f != NULL && (get32(f + 8) & LM_OBSERVE_FUNCTION_NAME_CUT) != 0;
}

/* The Function part's name status, with its text in name. */
static uint32_t
observe_name(char name[LM_OBSERVE_NAME_BYTES + 1u])
{
	uint32_t bytes = 0;
	const uint8_t *f;

	memset(name, 0, LM_OBSERVE_NAME_BYTES + 1u);
	LM_CHECK(lm_observe(&machine, &memory.physical, LM_OBSERVE_FUNCTION, record, sizeof(record)) > 0);
	f = section(record, 0, &bytes);
	LM_CHECK(f != NULL && bytes == 6u * 4u + LM_OBSERVE_NAME_BYTES);
	if (f == NULL)
		return UINT32_MAX;
	memcpy(name, f + 24, get32(f + 20) <= LM_OBSERVE_NAME_BYTES ? get32(f + 20) : 0);
	return get32(f + 16);
}

LM_TEST(observe_function_reads_the_fef_pc_and_print_name_through_the_page_hash_table)
{
	char name[LM_OBSERVE_NAME_BYTES + 1u];
	uint32_t bytes;
	const uint8_t *f;

	LM_CHECK(rig() != NULL);
	LM_CHECK(observe_name(name) == LM_OBSERVE_NAME_TEXT);
	LM_CHECK(strcmp(name, "PRINT-NAME") == 0);
	f = section(record, 0, &bytes);
	LM_CHECK(f != NULL && get32(f) == LM_DTP_FEF_POINTER && get32(f + 4) == FEF);
	LM_CHECK(f != NULL && get32(f + 8) == LM_OBSERVE_FUNCTION_PC && get32(f + 12) == PC);
	LM_CHECK(get32(record + 4) == LM_OBSERVE_FUNCTION && get32(record + 8) == 0);
	LM_CHECK(get32(record + 12) > 0); /* probes */
}

LM_TEST(observe_function_reads_a_page_the_map_holds_without_a_search)
{
	char name[LM_OBSERVE_NAME_BYTES + 1u];

	LM_CHECK(rig() != NULL);
	memset(memory_words + PHT_BASE, 0, PHT_LIMIT * 4u); /* no table entry for anything */
	for (uint32_t v = FEF, i = 0; i < 3u; v = i == 0 ? SYM : NAME, i++) {
		uint32_t l1 = 1u + i;

		machine.map_1[v >> 13 & 03777u] = l1;
		machine.map_2[l1 << 5 | (v >> 8 & 037u)] = 1u << 23 | (FEF_FRAME + i);
	}
	LM_CHECK(observe_name(name) == LM_OBSERVE_NAME_TEXT && strcmp(name, "PRINT-NAME") == 0);
	LM_CHECK(get32(record + 12) == 0);
}

LM_TEST(observe_function_name_is_not_resident_when_a_page_is_in_neither_place)
{
	char name[LM_OBSERVE_NAME_BYTES + 1u];

	LM_CHECK(rig() != NULL);
	memset(memory_words + PHT_BASE, 0, PHT_LIMIT * 4u);
	enter_page(FEF, FEF_FRAME);
	enter_page(SYM, SYM_FRAME); /* the print name's page is on disk */
	LM_CHECK(observe_name(name) == LM_OBSERVE_NAME_NOT_RESIDENT && name[0] == '\0');
}

LM_TEST(observe_reads_nothing_beyond_memory_in_an_absent_frame_or_through_bad_table_bounds)
{
	char name[LM_OBSERVE_NAME_BYTES + 1u];

	/* A map entry whose frame lies beyond the configured memory. */
	LM_CHECK(rig() != NULL);
	machine.map_1[NAME >> 13 & 03777u] = 7;
	machine.map_2[7u << 5 | (NAME >> 8 & 037u)] = 1u << 23 | 037777u;
	LM_CHECK(observe_name(name) == LM_OBSERVE_NAME_ABSENT);

	/* A frame a partial image does not record. */
	LM_CHECK(rig() != NULL);
	lm_cadr_physical_reset_frame(&memory.physical, NAME_FRAME, false);
	LM_CHECK(observe_name(name) == LM_OBSERVE_NAME_ABSENT);

	/* Table bounds: an odd length, a mask past twice the length, a table past memory, too long. */
	static const uint32_t bad[4][3] = {{PHT_BASE, PHT_LIMIT + 1u, PHT_MASK},
	                                   {PHT_BASE, PHT_LIMIT, 2u * PHT_LIMIT},
	                                   {FRAMES * LM_CADR_PAGE_WORDS - 2u, PHT_LIMIT, PHT_MASK},
	                                   {PHT_BASE, 4u * FRAMES + 2u, PHT_MASK}};

	for (size_t i = 0; i < 4; i++) {
		LM_CHECK(rig() != NULL);
		machine.a_memory[LM_A_MEM_V_PAGE_TABLE_AREA] = bad[i][0];
		machine.a_memory[LM_A_MEM_PHT_INDEX_LIMIT] = bad[i][1];
		machine.a_memory[LM_A_MEM_PHT_INDEX_MASK] = bad[i][2];
		LM_CHECK(observe_name(name) == LM_OBSERVE_NAME_ABSENT);
		LM_CHECK(get32(record + 12) == 0);
	}
}

LM_TEST(observe_search_ends_at_the_cap_and_a_call_at_its_probe_budget)
{
	char name[LM_OBSERVE_NAME_BYTES + 1u];
	uint32_t bytes;
	const uint8_t *c;

	/* A table with every entry valid and none for the pages wanted. */
	LM_CHECK(rig() != NULL);
	for (uint32_t h = 0; h < PHT_LIMIT; h += 2u) {
		memory_words[PHT_BASE + h] = 0177777u << 8 | 0100u;
		memory_words[PHT_BASE + h + 1u] = 0;
	}
	LM_CHECK(observe_name(name) == LM_OBSERVE_NAME_ABSENT);
	LM_CHECK(get32(record + 12) == LM_OBSERVE_PROBE_CAP);

	/* Function, then the Collector's searches: the budget ends them, and what was read is returned. */
	LM_CHECK(lm_observe(&machine, &memory.physical, LM_OBSERVE_FUNCTION | LM_OBSERVE_COLLECTOR, record,
	                    sizeof(record)) > 0);
	LM_CHECK(get32(record + 12) == LM_OBSERVE_PROBE_BUDGET);
	c = section(record, 2, &bytes);
	LM_CHECK(c != NULL && bytes == 12u && get32(c + 8) == 0);
	LM_CHECK(get32(record + 4) == (LM_OBSERVE_FUNCTION | LM_OBSERVE_COLLECTOR));
	LM_CHECK(get32(record + 8) == LM_OBSERVE_COLLECTOR);
}

LM_TEST(observe_names_are_bounded_checked_and_lists_are_cut)
{
	char name[LM_OBSERVE_NAME_BYTES + 1u];

	/* A long-length string of 100 characters is cut at 64. */
	LM_CHECK(rig() != NULL);
	poke(NAME_FRAME, NAME, lisp(LM_DTP_ARRAY_HEADER, STRING_HEADER(1u << LM_ARRAY_LONG_LENGTH_FLAG_POS)));
	poke(NAME_FRAME, NAME + 1u, lisp(LM_DTP_FIX, 100));
	for (uint32_t i = 0; i < 25u; i++)
		poke(NAME_FRAME, NAME + 2u + i, 0x41414141u);
	LM_CHECK(observe_name(name) == LM_OBSERVE_NAME_TEXT && strlen(name) == LM_OBSERVE_NAME_BYTES);
	LM_CHECK(name_cut());

	/*
	 * A header that is not an ART-STRING, a displaced or a two-dimensional
	 * string, and a symbol word that is not a header.
	 */
	poke(NAME_FRAME, NAME, lisp(LM_DTP_ARRAY_HEADER, ARRAY_HEADER(LM_ART_STRING - 1u, 1u, 3u)));
	LM_CHECK(observe_name(name) == LM_OBSERVE_NAME_ABSENT);
	poke(NAME_FRAME, NAME, lisp(LM_DTP_ARRAY_HEADER, STRING_HEADER(3u) | LM_ARRAY_DISPLACED_BIT_MASK));
	LM_CHECK(observe_name(name) == LM_OBSERVE_NAME_ABSENT);
	poke(NAME_FRAME, NAME, lisp(LM_DTP_ARRAY_HEADER, ARRAY_HEADER(LM_ART_STRING, 2u, 3u)));
	LM_CHECK(observe_name(name) == LM_OBSERVE_NAME_ABSENT);
	LM_CHECK(rig() != NULL);
	poke(SYM_FRAME, SYM, lisp(LM_DTP_FIX, NAME));
	LM_CHECK(observe_name(name) == LM_OBSERVE_NAME_ABSENT);

	/* Unprintable characters are shown as '?'. */
	LM_CHECK(rig() != NULL);
	poke_string(NAME_FRAME, NAME, "A\x01<b>");
	LM_CHECK(observe_name(name) == LM_OBSERVE_NAME_TEXT && strcmp(name, "A?<b>") == 0);

	/* (PRINT-NAME FOO): two CDR-NEXT cells, the second CDR-NIL. */
	LM_CHECK(rig() != NULL);
	enter_page(LIST, LIST_FRAME);
	poke(FEF_FRAME, FEF + 2u, lisp(LM_DTP_LIST, LIST));
	poke(LIST_FRAME, LIST, (uint32_t)LM_CDR_NEXT << 30 | lisp(LM_DTP_SYMBOL, SYM));
	poke(LIST_FRAME, LIST + 1u, (uint32_t)LM_CDR_NIL << 30 | lisp(LM_DTP_SYMBOL, SYM2));
	poke(LIST_FRAME, SYM2, lisp(LM_DTP_SYMBOL_HEADER, NAME2));
	poke_string(LIST_FRAME, NAME2, "FOO");
	LM_CHECK(observe_name(name) == LM_OBSERVE_NAME_TEXT && strcmp(name, "(PRINT-NAME FOO)") == 0);
	LM_CHECK(!name_cut());

	/* A CDR-NORMAL cell whose cdr points back at itself ends after eight elements, cut. */
	poke(LIST_FRAME, LIST, (uint32_t)LM_CDR_NORMAL << 30 | lisp(LM_DTP_SYMBOL, SYM2));
	poke(LIST_FRAME, LIST + 1u, lisp(LM_DTP_LIST, LIST));
	LM_CHECK(observe_name(name) == LM_OBSERVE_NAME_TEXT &&
	         strcmp(name, "(FOO FOO FOO FOO FOO FOO FOO FOO...)") == 0);
	LM_CHECK(name_cut());

	/* A list whose car is itself nests three levels, then shows "...", cut. */
	poke(LIST_FRAME, LIST, (uint32_t)LM_CDR_NIL << 30 | lisp(LM_DTP_LIST, LIST));
	LM_CHECK(observe_name(name) == LM_OBSERVE_NAME_TEXT && strcmp(name, "(((...)))") == 0);
	LM_CHECK(name_cut());

	/* The depth cut ends only the nested list: the elements after it still show. */
	poke(LIST_FRAME, LIST, (uint32_t)LM_CDR_NEXT << 30 | lisp(LM_DTP_LIST, LIST + 2u));
	poke(LIST_FRAME, LIST + 1u, (uint32_t)LM_CDR_NIL << 30 | lisp(LM_DTP_SYMBOL, SYM2));
	poke(LIST_FRAME, LIST + 2u, (uint32_t)LM_CDR_NIL << 30 | lisp(LM_DTP_LIST, LIST + 2u));
	LM_CHECK(observe_name(name) == LM_OBSERVE_NAME_TEXT && strcmp(name, "(((...)) FOO)") == 0);
	LM_CHECK(name_cut());

	/* An element that is not a name, and a cdr that is not a list: unreadable, not cut. */
	poke(LIST_FRAME, LIST, (uint32_t)LM_CDR_NORMAL << 30 | lisp(LM_DTP_FIX, 1));
	poke(LIST_FRAME, LIST + 1u, lisp(LM_DTP_FIX, 2));
	LM_CHECK(observe_name(name) == LM_OBSERVE_NAME_TEXT && strcmp(name, "(... . ...)") == 0);
	LM_CHECK(!name_cut());
}

LM_TEST(observe_counts_collector_and_registers_hold_their_words)
{
	const lm_cadr_microload_t *r = rig();
	uint32_t bytes;
	const uint8_t *p;

	LM_CHECK(r != NULL);
	if (r == NULL)
		return;
	machine.spc[5] = 012345u;
	machine.m_memory[026] = 0777u;
	LM_CHECK(lm_observe(&machine, &memory.physical, 037u, record, sizeof(record)) == get32(record));
	LM_CHECK(get32(record + 4) == 037u && get32(record + 8) == 0);

	p = section(record, 1, &bytes);
	LM_CHECK(p != NULL && bytes == 39u * 4u && get32(p) == 0x01000000u + 0146u && get32(p + 38u * 4u) == 0x01000000u + 0214u);

	p = section(record, 2, &bytes);
	LM_CHECK(p != NULL && bytes == 12u + 256u * 20u);
	LM_CHECK(p != NULL && get32(p) == (LM_OBSERVE_COLLECTOR_INHIBITED | LM_OBSERVE_COLLECTOR_GENERATION));
	LM_CHECK(p != NULL && get32(p + 4) == 7u && get32(p + 8) == 256u);
	LM_CHECK(p != NULL && get32(p + 12 + 255u * 20u) == 01000u * 255u && get32(p + 12 + 20u + 16u) == 0401u);

	p = section(record, 3, &bytes);
	LM_CHECK(p != NULL && bytes == 32u && get32(p) == machine.lc && get32(p + 12) == 3u);
	LM_CHECK(p != NULL && get32(p + 20) == 0777u);

	p = section(record, 4, &bytes);
	LM_CHECK(p != NULL && bytes == (9u + LM_CADR_SPC_STACK_WORDS) * 4u && get32(p) == BOUNDARY_UPC);
	LM_CHECK(p != NULL && get32(p + 36u + 5u * 4u) == 012345u);
}

LM_TEST(observe_boundary_parts_are_absent_off_a_boundary_and_counts_without_a_record)
{
	LM_CHECK(rig() != NULL);
	machine.pending.inhibit = true; /* not a boundary */
	LM_CHECK(lm_observe(&machine, &memory.physical, 037u, record, sizeof(record)) > 0);
	LM_CHECK(get32(record + 4) == (LM_OBSERVE_COUNTS | LM_OBSERVE_PROCESSOR_REGISTERS));

	/* In the PROM there is no record: only the processor's registers. */
	LM_CHECK(rig() != NULL);
	lm_cadr_fetch_load_mode(machine.fetch, 0, false);
	LM_CHECK(lm_observe(&machine, &memory.physical, 037u, record, sizeof(record)) > 0);
	LM_CHECK(get32(record + 4) == LM_OBSERVE_PROCESSOR_REGISTERS);
	LM_CHECK(lm_observe_micro_pc(&machine) == (BOUNDARY_UPC | 1u << 14));

	/* A control-store write leaves the held digest stale: the reader computes none. */
	LM_CHECK(rig() != NULL);
	lm_cadr_fetch_store(machine.fetch, 0, mcr1[0]);
	LM_CHECK(lm_observe(&machine, &memory.physical, 037u, record, sizeof(record)) > 0);
	LM_CHECK(get32(record + 4) == LM_OBSERVE_PROCESSOR_REGISTERS);
	LM_CHECK(lm_observe_micro_pc(&machine) == BOUNDARY_UPC);
}

LM_TEST(observe_record_is_cleared_cut_at_a_whole_row_and_refused_below_its_head)
{
	size_t n;
	uint32_t bytes;
	const uint8_t *c;

	LM_CHECK(rig() != NULL);
	memset(record, 0xa5, sizeof(record));
	n = lm_observe(&machine, &memory.physical, 037u, record, sizeof(record));
	for (size_t i = n; i < sizeof(record); i++)
		if (record[i] != 0) {
			LM_CHECK(record[i] == 0); /* every byte past the record is cleared */
			break;
		}
	/* The Function part's unused name bytes are 0. */
	c = section(record, 0, &bytes);
	LM_CHECK(c != NULL && c[24 + 10] == 0 && c[24 + 63] == 0);

	/* Head, Function, Counts and the Collector's head with 3 rows and part of a fourth. */
	size_t capacity = 16u + (8u + 88u) + (8u + 156u) + (8u + 12u) + 3u * 20u + 10u;

	memset(record, 0xa5, sizeof(record));
	n = lm_observe(&machine, &memory.physical, 037u, record, capacity);
	LM_CHECK(n == capacity - 10u);
	LM_CHECK(get32(record + 4) == 07u);
	LM_CHECK(get32(record + 8) == (LM_OBSERVE_COLLECTOR | LM_OBSERVE_MACRO_REGISTERS |
	                               LM_OBSERVE_PROCESSOR_REGISTERS));
	c = section(record, 2, &bytes);
	LM_CHECK(c != NULL && get32(c + 8) == 3u && bytes == 12u + 60u);
	LM_CHECK(record[capacity - 1u] == 0 && record[capacity] == 0xa5);

	memset(record, 0xa5, sizeof(record));
	LM_CHECK(lm_observe(&machine, &memory.physical, 037u, record, LM_OBSERVE_HEAD_BYTES - 1u) == 0);
	LM_CHECK(record[0] == 0xa5); /* refused: nothing written */
	LM_CHECK(lm_observe(&machine, &memory.physical, 037u, record, LM_OBSERVE_HEAD_BYTES) == 16u);
	LM_CHECK(get32(record + 4) == 0 && get32(record + 8) == 037u);
}

/* The page hash table's first free slot gets the entry (w1, w2). */
static void
put_entry(uint32_t w1, uint32_t w2)
{
	uint32_t h = 0;

	while (memory_words[PHT_BASE + h] & 0100u)
		h += 2u;
	LM_CHECK(h < PHT_LIMIT);
	memory_words[PHT_BASE + h] = w1;
	memory_words[PHT_BASE + h + 1u] = w2;
}

/* The page hash table entry for virtual page v becomes a dummy entry that matches no page. */
static void
drop_page(uint32_t v)
{
	for (uint32_t h = 0; h < PHT_LIMIT; h += 2u)
		if ((memory_words[PHT_BASE + h] & 0100u) && (memory_words[PHT_BASE + h] >> 8) == ((v >> 8) & 0177777u))
			memory_words[PHT_BASE + h] = 0177777u << 8 | 0100u;
}

/* The row the Frames part gives a frame that page v's normal entry names. */
static uint32_t
listed(uint32_t v)
{
	return ((v >> 8) & 0177777u) << 8 | LM_OBSERVE_FRAME_LISTED | 1u;
}

LM_TEST(observe_frames_gives_each_frame_its_page_hash_table_entry)
{
	uint32_t bytes;
	const uint8_t *p;

	LM_CHECK(rig() != NULL);
	/* A free frame (a dummy entry) dirty by its map status, a modified page, and a frame past memory. */
	put_entry(0177777u << 8 | 0100u, 4u << 20 | 0u);
	put_entry(0777u << 8 | 0100u | 040u | 2u << 3 | 2u, 15u);
	put_entry(0776u << 8 | 0100u | 1u, 037777u);
	LM_CHECK(lm_observe(&machine, &memory.physical, LM_OBSERVE_FRAMES, record, sizeof(record)) == get32(record));
	LM_CHECK(get32(record + 4) == LM_OBSERVE_FRAMES && get32(record + 8) == 0);
	LM_CHECK(get32(record + 12) == PHT_LIMIT / 2u); /* the pass costs a probe an entry */
	p = section(record, 5, &bytes);
	LM_CHECK(p != NULL && bytes == 4u + FRAMES * 4u && get32(p) == FRAMES);
	if (p == NULL)
		return;
	LM_CHECK(get32(p + 4u * (1u + 0u)) == (0177777u << 8 | LM_OBSERVE_FRAME_LISTED | LM_OBSERVE_FRAME_DIRTY));
	LM_CHECK(get32(p + 4u * (1u + 1u)) == 0); /* the table's own frame: no entry names it */
	LM_CHECK(get32(p + 4u * (1u + FEF_FRAME)) == listed(FEF));
	LM_CHECK(get32(p + 4u * (1u + THREAD_FRAME)) == listed(THREAD));
	LM_CHECK(get32(p + 4u * (1u + 15u)) == (0777u << 8 | LM_OBSERVE_FRAME_LISTED | LM_OBSERVE_FRAME_DIRTY | 2u << 3 | 2u));
}

LM_TEST(observe_frames_is_cut_at_a_row_absent_for_a_bad_table_and_off_a_boundary)
{
	uint32_t bytes;
	const uint8_t *p;

	/* Room for the head, the section and 5 rows, and part of a sixth. */
	LM_CHECK(rig() != NULL);
	LM_CHECK(lm_observe(&machine, &memory.physical, LM_OBSERVE_FRAMES, record, 16u + 8u + 4u + 5u * 4u + 3u) ==
	         16u + 8u + 4u + 5u * 4u);
	LM_CHECK(get32(record + 4) == LM_OBSERVE_FRAMES && get32(record + 8) == LM_OBSERVE_FRAMES);
	p = section(record, 5, &bytes);
	LM_CHECK(p != NULL && get32(p) == 5u && bytes == 4u + 5u * 4u && get32(p + 4u * (1u + FEF_FRAME)) == listed(FEF));

	/* A table that fails its checks is not read: absent, not cut. */
	LM_CHECK(rig() != NULL);
	machine.a_memory[LM_A_MEM_PHT_INDEX_LIMIT] = PHT_LIMIT + 1u;
	LM_CHECK(lm_observe(&machine, &memory.physical, LM_OBSERVE_FRAMES, record, sizeof(record)) == 16u);
	LM_CHECK(get32(record + 4) == 0 && get32(record + 8) == 0);
	LM_CHECK(rig() != NULL);
	machine.a_memory[LM_A_MEM_V_PAGE_TABLE_AREA] = FRAMES * LM_CADR_PAGE_WORDS - PHT_LIMIT + 2u;
	LM_CHECK(lm_observe(&machine, &memory.physical, LM_OBSERVE_FRAMES, record, sizeof(record)) == 16u);

	/* An entry in a frame a partial image does not record: the part is cut. */
	LM_CHECK(rig() != NULL);
	lm_cadr_physical_reset_frame(&memory.physical, 1u, false);
	LM_CHECK(lm_observe(&machine, &memory.physical, LM_OBSERVE_FRAMES, record, sizeof(record)) > 16u);
	LM_CHECK(get32(record + 8) == LM_OBSERVE_FRAMES);

	LM_CHECK(rig() != NULL);
	machine.pending.inhibit = true; /* not a boundary */
	LM_CHECK(lm_observe(&machine, &memory.physical, LM_OBSERVE_FRAMES | LM_OBSERVE_AREAS, record, sizeof(record)) == 16u);
}

/* The Areas part's area-name row for the k'th area: its number, flags, status and name. */
static uint32_t
area_row(const uint8_t *p, uint32_t k, uint32_t *area, char name[LM_OBSERVE_NAME_BYTES + 1u])
{
	const uint8_t *row = p + 4u + 4u * get32(p) + 4u + k * (16u + LM_OBSERVE_NAME_BYTES);

	memset(name, 0, LM_OBSERVE_NAME_BYTES + 1u);
	*area = get32(row);
	memcpy(name, row + 16, get32(row + 12) <= LM_OBSERVE_NAME_BYTES ? get32(row + 12) : 0);
	return get32(row + 8);
}

LM_TEST(observe_areas_follows_each_region_chain_to_its_area_and_names_it)
{
	static const uint32_t expect[15] = {0, 1, LM_OBSERVE_AREA_UNKNOWN, 0, LM_OBSERVE_AREA_UNKNOWN,
	                                    LM_OBSERVE_AREA_UNKNOWN, 2, LM_OBSERVE_AREA_UNKNOWN,
	                                    LM_OBSERVE_AREA_UNKNOWN, 2, LM_OBSERVE_AREA_UNKNOWN,
	                                    LM_OBSERVE_AREA_UNKNOWN, LM_OBSERVE_AREA_UNKNOWN, 0377u, 2};
	char name[LM_OBSERVE_NAME_BYTES + 1u];
	uint32_t bytes, area;
	const uint8_t *p;

	LM_CHECK(rig() != NULL);
	LM_CHECK(lm_observe(&machine, &memory.physical, LM_OBSERVE_AREAS, record, sizeof(record)) == get32(record));
	LM_CHECK(get32(record + 4) == LM_OBSERVE_AREAS && get32(record + 8) == 0);
	p = section(record, 6, &bytes);
	LM_CHECK(p != NULL && get32(p) == 256u && bytes == 4u + 256u * 4u + 4u + 4u * (16u + LM_OBSERVE_NAME_BYTES));
	if (p == NULL)
		return;
	for (uint32_t i = 0; i < 15u; i++)
		LM_CHECK(get32(p + 4u + 4u * i) == expect[i]);
	LM_CHECK(get32(p + 4u + 4u * 255u) == 2u);
	LM_CHECK(get32(p + 4u + 4u * 256u) == 4u);
	LM_CHECK(area_row(p, 0, &area, name) == LM_OBSERVE_NAME_TEXT && area == 0 && strcmp(name, "WORKING-STORAGE-AREA") == 0);
	LM_CHECK(area_row(p, 1, &area, name) == LM_OBSERVE_NAME_NOT_RESIDENT && area == 1 && name[0] == 0);
	LM_CHECK(area_row(p, 2, &area, name) == LM_OBSERVE_NAME_ABSENT && area == 2 && name[0] == 0);
	LM_CHECK(area_row(p, 3, &area, name) == LM_OBSERVE_NAME_ABSENT && area == 0377u && name[0] == 0);
}

LM_TEST(observe_areas_is_cut_at_a_row_and_when_the_budget_is_spent)
{
	uint32_t bytes;
	const uint8_t *p;

	/* Room for 10 region rows and the area count: no area row fits. */
	LM_CHECK(rig() != NULL);
	LM_CHECK(lm_observe(&machine, &memory.physical, LM_OBSERVE_AREAS, record, 16u + 8u + 8u + 10u * 4u) ==
	         16u + 8u + 8u + 10u * 4u);
	LM_CHECK(get32(record + 4) == LM_OBSERVE_AREAS && get32(record + 8) == LM_OBSERVE_AREAS);
	p = section(record, 6, &bytes);
	LM_CHECK(p != NULL && get32(p) == 10u && get32(p + 4u + 4u * 3u) == 0 && get32(p + 4u + 40u) == 0);

	/*
	 * A table with no free slot makes each failed search probe to its cap:
	 * the Function part's print name and the Collector's generation spend
	 * the budget, so the Frames pass is not begun and the region chains
	 * are not read.
	 */
	LM_CHECK(rig() != NULL);
	drop_page(NAME);
	drop_page(COMM);
	drop_page(THREAD);
	for (uint32_t h = 0; h < PHT_LIMIT; h += 2u)
		if (!(memory_words[PHT_BASE + h] & 0100u))
			memory_words[PHT_BASE + h] = 0177777u << 8 | 0100u;
	LM_CHECK(lm_observe(&machine, &memory.physical, 0177u, record, sizeof(record)) > 0);
	LM_CHECK(get32(record + 12) == LM_OBSERVE_PROBE_BUDGET);
	LM_CHECK((get32(record + 4) & (LM_OBSERVE_FRAMES | LM_OBSERVE_AREAS)) == LM_OBSERVE_AREAS);
	LM_CHECK((get32(record + 8) & (LM_OBSERVE_FRAMES | LM_OBSERVE_AREAS)) == (LM_OBSERVE_FRAMES | LM_OBSERVE_AREAS));
	p = section(record, 6, &bytes);
	LM_CHECK(p != NULL && get32(p + 4u) == LM_OBSERVE_AREA_UNKNOWN && get32(p + 4u + 4u * 256u) == 0);
}

/* Every byte the machine, memory and fetch source hold, before and after a reading. */
static uint8_t before_machine[sizeof(lm_cadr_t)];
static uint8_t before_memory[sizeof(lm_cadr_memory_t)];
static uint32_t before_words[FRAMES * LM_CADR_PAGE_WORDS];
static uint64_t before_fetch[20000];

static void
save_all(void)
{
	memcpy(before_machine, &machine, sizeof(machine));
	memcpy(before_memory, &memory, sizeof(memory));
	memcpy(before_words, memory_words, sizeof(memory_words));
	memcpy(before_fetch, fetch_storage, sizeof(fetch_storage));
}

static bool
unchanged(void)
{
	return memcmp(before_machine, &machine, sizeof(machine)) == 0 &&
	       memcmp(before_memory, &memory, sizeof(memory)) == 0 &&
	       memcmp(before_words, memory_words, sizeof(memory_words)) == 0 &&
	       memcmp(before_fetch, fetch_storage, sizeof(fetch_storage)) == 0;
}

LM_TEST(observe_changes_no_byte_of_the_machine_for_any_part)
{
	for (uint32_t stale = 0; stale < 2u; stale++) {
		LM_CHECK(rig() != NULL);
		if (stale)
			lm_cadr_fetch_store(machine.fetch, 0, mcr1[0]); /* a lookup now would compute the digest */
		save_all();
		for (uint32_t parts = 0; parts < 0200u; parts++) {
			LM_CHECK(lm_observe(&machine, &memory.physical, parts, record, sizeof(record)) > 0);
			LM_CHECK(unchanged());
		}
		(void)lm_observe_micro_pc(&machine);
		LM_CHECK(unchanged());
	}
}
