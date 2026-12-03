/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The object walker (lm/objects.h) on synthetic memory: region tables and
 * region lists, each size rule of the objects table and each refusal, and
 * print names.
 */

#include <string.h>

#include "lm/disk_layout.h"
#include "lm/objects.h"
#include "lm/objects_table.h"
#include "lm_test.h"

#define WORDS 4096u
#define REGIONS 32u
#define ORIGIN_TABLE 0x100u
#define REGION_TABLE(role) (ORIGIN_TABLE + 0x20u * ((role) - LM_BAND_ORIGIN_REGION))
#define THREAD_TABLE 0x180u
#define AREA_TABLE 0x1a0u
#define CODE 0x400u /* a structure region's words */

/* Words 0 to WORDS - 1, but for `unreadable`; any other address cannot
 * be read. */
static lm_q_t memory[WORDS];
static uint32_t unreadable = WORDS;

static int
read_memory(void *ctx, uint32_t vaddr, lm_q_t *out)
{
	(void)ctx;
	if (vaddr >= WORDS || vaddr == unreadable)
		return -1;
	*out = memory[vaddr];
	return 0;
}

static const lm_word_reader_t reader = { read_memory, NULL };
static const lm_obj_tables_t tables = { { read_memory, NULL }, ORIGIN_TABLE, REGIONS };

static lm_q_t
q(uint32_t data_type, uint32_t pointer)
{
	return lm_q_make(LM_CDR_NORMAL, data_type, pointer);
}

static lm_q_t
header(uint32_t type, uint32_t rest)
{
	return q(LM_DTP_HEADER, (type << LM_HEADER_TYPE_FIELD_POS) | rest);
}

static lm_q_t
array(uint32_t type, uint32_t dimensions, uint32_t length, uint32_t flags)
{
	return q(LM_DTP_ARRAY_HEADER, (type << LM_ARRAY_TYPE_FIELD_POS) |
	    (dimensions << LM_ARRAY_NUMBER_DIMENSIONS_POS) | flags | length);
}

static lm_q_t
link_to(uint32_t number)
{
	return q(LM_DTP_FIX, number);
}

static lm_q_t
chain_end(uint32_t area)
{
	return q(LM_DTP_FIX, (1u << LM_OBJ_CHAIN_END_POS) | area);
}

static void
set_region(uint32_t r, uint32_t origin, uint32_t length, uint32_t used,
    uint32_t representation)
{
	memory[REGION_TABLE(LM_BAND_ORIGIN_REGION) + r] = q(LM_DTP_FIX, origin);
	memory[REGION_TABLE(LM_BAND_LENGTH_REGION) + r] = q(LM_DTP_FIX, length);
	memory[REGION_TABLE(LM_BAND_FREE_POINTER_REGION) + r] = q(LM_DTP_FIX, used);
	memory[REGION_TABLE(LM_BAND_BITS_REGION) + r] = q(LM_DTP_FIX,
	    (2u << LM_BAND_SPACE_TYPE_POSITION) |
	    (representation << LM_OBJ_REPRESENTATION_POS));
}

/* The four region tables (regions 4-7), the thread and area tables
 * (regions 12 and 14) and nothing else. */
static void
reset(void)
{
	memset(memory, 0, sizeof(memory));
	unreadable = WORDS;
	for (uint32_t role = LM_BAND_ORIGIN_REGION; role <= LM_BAND_FREE_POINTER_REGION; role++)
		set_region(role, REGION_TABLE(role), REGIONS, REGIONS, 1);
	set_region(LM_OBJ_THREAD_TABLE_AREA, THREAD_TABLE, REGIONS, REGIONS, 0);
	set_region(LM_OBJ_AREA_TABLE_AREA, AREA_TABLE, REGIONS, REGIONS, 0);
	for (uint32_t a = 0; a < REGIONS; a++)
		memory[AREA_TABLE + a] = chain_end(a);
}

typedef struct visits {
	uint32_t count;
	uint32_t number[8];
	uint32_t stop_after;
} visits_t;

static int
visit(void *ctx, const lm_obj_region_t *region)
{
	visits_t *v = ctx;

	if (v->count < 8)
		v->number[v->count] = region->number;
	v->count++;
	return v->stop_after != 0 && v->count == v->stop_after;
}

LM_TEST(objects_region_reads_the_four_tables)
{
	lm_obj_region_t r;

	reset();
	set_region(20, 0x800, 0x100, 0x40, 1);
	LM_CHECK(lm_obj_region(&tables, 20, &r) == LM_OBJ_OK);
	LM_CHECK(r.number == 20 && r.origin == 0x800 && r.length == 0x100 &&
	    r.used == 0x40 && r.space_type == 2 && r.representation == 1);
	LM_CHECK(lm_obj_region(&tables, REGIONS, &r) == LM_OBJ_EREGION);
	set_region(21, 0x800, 0x10, 0x11, 1);
	LM_CHECK(lm_obj_region(&tables, 21, &r) == LM_OBJ_EREGION_EXTENT);
	set_region(22, LM_Q_POINTER_MASK, 0x10, 0, 1);
	LM_CHECK(lm_obj_region(&tables, 22, &r) == LM_OBJ_EREGION_EXTENT);
}

LM_TEST(objects_area_regions_follow_the_chain_to_the_end_marker)
{
	visits_t v = { 0 };

	reset();
	set_region(21, 0x800, 0x100, 0, 1);
	set_region(22, 0x900, 0x100, 0, 0);
	memory[AREA_TABLE + 20] = link_to(21);
	memory[THREAD_TABLE + 21] = link_to(22);
	memory[THREAD_TABLE + 22] = chain_end(20);
	LM_CHECK(lm_obj_area_regions(&tables, 20, visit, &v) == LM_OBJ_OK);
	LM_CHECK(v.count == 2 && v.number[0] == 21 && v.number[1] == 22);

	/* A visitor stops the walk. */
	v = (visits_t){ .stop_after = 1 };
	LM_CHECK(lm_obj_area_regions(&tables, 20, visit, &v) == LM_OBJ_ESTOPPED);
	LM_CHECK(v.count == 1);
}

LM_TEST(objects_an_empty_area_visits_nothing)
{
	visits_t v = { 0 };

	reset();
	LM_CHECK(lm_obj_area_regions(&tables, 25, visit, &v) == LM_OBJ_OK);
	LM_CHECK(v.count == 0);
}

LM_TEST(objects_refuses_bad_chains)
{
	visits_t v = { 0 };

	reset();
	set_region(23, 0x800, 0x10, 0, 1);
	set_region(24, 0x900, 0x10, 0, 1);
	/* A loop stops after as many steps as there are regions, before any
	 * region is visited. */
	memory[AREA_TABLE + 26] = link_to(23);
	memory[THREAD_TABLE + 23] = link_to(24);
	memory[THREAD_TABLE + 24] = link_to(23);
	LM_CHECK(lm_obj_area_regions(&tables, 26, visit, &v) == LM_OBJ_ECHAIN_LOOP);
	LM_CHECK(v.count == 0);
	/* An end marker naming another area. */
	memory[AREA_TABLE + 27] = chain_end(5);
	LM_CHECK(lm_obj_area_regions(&tables, 27, visit, &v) == LM_OBJ_ECHAIN_END);
	/* A region number past the tables, an area past the area table. */
	memory[AREA_TABLE + 28] = link_to(REGIONS + 8);
	LM_CHECK(lm_obj_area_regions(&tables, 28, visit, &v) == LM_OBJ_EREGION);
	LM_CHECK(lm_obj_area_regions(&tables, REGIONS, visit, &v) == LM_OBJ_EAREA);
	/* A thread table that cannot be read. */
	set_region(LM_OBJ_THREAD_TABLE_AREA, WORDS, REGIONS, 0, 0);
	memory[AREA_TABLE + 29] = link_to(23);
	LM_CHECK(lm_obj_area_regions(&tables, 29, visit, &v) == LM_OBJ_EREAD);
}

static const lm_obj_region_t structure = { 20, CODE, 0x200, 0x200, 2, 1 };
static const lm_obj_region_t list_region = { 21, CODE, 0x200, 0x200, 2, 0 };

/* The size of the object at CODE + `offset`, or 0 on an error. */
static uint32_t
size_at(const lm_obj_region_t *region, uint32_t offset)
{
	uint32_t size = 0;

	return lm_obj_size(reader, region, CODE + offset, &size) == LM_OBJ_OK ? size : 0;
}

static lm_obj_error_t
error_at(const lm_obj_region_t *region, uint32_t offset)
{
	uint32_t size;

	return lm_obj_size(reader, region, CODE + offset, &size);
}

LM_TEST(objects_structure_sizes_follow_each_rule)
{
	reset();
	memory[CODE] = q(LM_DTP_SYMBOL_HEADER, 0x10);
	LM_CHECK(size_at(&structure, 0) == 5);

	memory[CODE] = header(LM_HEADER_TYPE_FEF, 0);
	memory[CODE + 1] = q(LM_DTP_FIX, 12);
	LM_CHECK(size_at(&structure, 0) == 12);

	/* A leader of 3 words, then a one-dimensional ART-Q of 4 elements. */
	memory[CODE] = header(LM_HEADER_TYPE_ARRAY_LEADER, 3);
	memory[CODE + 3] = array(7, 1, 4, 0);
	LM_CHECK(size_at(&structure, 0) == 3 + 1 + 4);

	memory[CODE] = header(LM_HEADER_TYPE_FLONUM, 0);
	LM_CHECK(size_at(&structure, 0) == 2);
	memory[CODE] = header(LM_HEADER_TYPE_COMPLEX, 0);
	LM_CHECK(size_at(&structure, 0) == 3);
	memory[CODE] = header(LM_HEADER_TYPE_RATIONAL, 0);
	LM_CHECK(size_at(&structure, 0) == 3);
	memory[CODE] = header(LM_HEADER_TYPE_BIGNUM, 3);
	LM_CHECK(size_at(&structure, 0) == 4);

	/* An instance: word 2 of its descriptor holds its size. */
	memory[CODE] = q(LM_DTP_INSTANCE_HEADER, 0x300);
	memory[0x302] = q(LM_DTP_FIX, 6);
	LM_CHECK(size_at(&structure, 0) == 6);
}

LM_TEST(objects_array_sizes_follow_the_array_type)
{
	reset();
	/* ART-STRING, four characters a word: 5 characters, 2 words. */
	memory[CODE] = array(LM_OBJ_STRING_ARRAY_TYPE, 1, 5, 0);
	LM_CHECK(size_at(&structure, 0) == 1 + 2);
	/* ART-1B with a long length of 33: header, length word, 2 words. */
	memory[CODE] = array(1, 1, 0, LM_ARRAY_LONG_LENGTH_FLAG);
	memory[CODE + 1] = q(LM_DTP_FIX, 33);
	LM_CHECK(size_at(&structure, 0) == 1 + 1 + 2);
	/* Two dimensions add a word; ART-Q, one word an element. */
	memory[CODE] = array(7, 2, 6, 0);
	LM_CHECK(size_at(&structure, 0) == 2 + 6);
	/* ART-FLOAT, two words an element. */
	memory[CODE] = array(14, 1, 3, 0);
	LM_CHECK(size_at(&structure, 0) == 1 + 6);
	/* Displaced: index-length boxed words whatever the type. */
	memory[CODE] = array(1, 1, 2, LM_ARRAY_DISPLACED_BIT);
	LM_CHECK(size_at(&structure, 0) == 1 + 2);
}

LM_TEST(objects_forwarded_structures_run_over_their_body_forwards)
{
	reset();
	memory[CODE] = q(LM_DTP_HEADER_FORWARD, 0x900);
	memory[CODE + 1] = q(LM_DTP_BODY_FORWARD, CODE);
	memory[CODE + 2] = q(LM_DTP_BODY_FORWARD, CODE);
	memory[CODE + 3] = q(LM_DTP_BODY_FORWARD, CODE + 1);
	LM_CHECK(size_at(&structure, 0) == 3);

	/* A body-forward below its header-forward: up to it, then its run. */
	memory[CODE + 0x10] = q(LM_DTP_BODY_FORWARD, CODE + 0x12);
	memory[CODE + 0x11] = q(LM_DTP_BODY_FORWARD, CODE + 0x12);
	memory[CODE + 0x12] = q(LM_DTP_HEADER_FORWARD, 0x900);
	memory[CODE + 0x13] = q(LM_DTP_BODY_FORWARD, CODE + 0x12);
	LM_CHECK(size_at(&structure, 0x10) == 4);

	/* A run of body-forwards stops at the free pointer. */
	for (uint32_t i = 1; i < 0x10; i++)
		memory[CODE + 0x1f0 + i] = q(LM_DTP_BODY_FORWARD, CODE + 0x1f0);
	memory[CODE + 0x1f0] = q(LM_DTP_HEADER_FORWARD, 0x900);
	LM_CHECK(size_at(&structure, 0x1f0) == 0x10);

	/* Refused: pointing below itself, past the region, or at no
	 * header-forward. */
	memory[CODE + 0x20] = q(LM_DTP_BODY_FORWARD, CODE);
	LM_CHECK(error_at(&structure, 0x20) == LM_OBJ_EFORWARD);
	memory[CODE + 0x20] = q(LM_DTP_BODY_FORWARD, CODE + 0x200);
	LM_CHECK(error_at(&structure, 0x20) == LM_OBJ_EFORWARD);
	memory[CODE + 0x20] = q(LM_DTP_BODY_FORWARD, CODE + 0x21);
	LM_CHECK(error_at(&structure, 0x20) == LM_OBJ_EFORWARD);
}

LM_TEST(objects_forwarded_structures_refuse_an_unreadable_body)
{
	uint32_t size = 0x55;

	reset();
	/* A header-forward, then a word that cannot be read. */
	memory[CODE] = q(LM_DTP_HEADER_FORWARD, 0x900);
	unreadable = CODE + 1;
	LM_CHECK(lm_obj_size(reader, &structure, CODE, &size) == LM_OBJ_EREAD);
	LM_CHECK(size == 0x55);
	/* A body-forward to a readable header-forward, then the same. */
	memory[CODE] = q(LM_DTP_BODY_FORWARD, CODE + 2);
	memory[CODE + 1] = q(LM_DTP_BODY_FORWARD, CODE + 2);
	memory[CODE + 2] = q(LM_DTP_HEADER_FORWARD, 0x900);
	unreadable = CODE + 3;
	LM_CHECK(lm_obj_size(reader, &structure, CODE, &size) == LM_OBJ_EREAD);
	LM_CHECK(size == 0x55);
}

LM_TEST(objects_refuses_what_the_table_does_not_size)
{
	reset();
	memory[CODE] = q(LM_DTP_FIX, 1);
	LM_CHECK(error_at(&structure, 0) == LM_OBJ_EFIRST_WORD);
	memory[CODE] = header(LM_HEADER_TYPE_UNUSED, 0);
	LM_CHECK(error_at(&structure, 0) == LM_OBJ_EHEADER_TYPE);
	memory[CODE] = header(LM_HEADER_TYPE_FAST_FEF_VAR_ARGS_NO_LOCALS, 0);
	LM_CHECK(error_at(&structure, 0) == LM_OBJ_EHEADER_TYPE);
	memory[CODE] = array(0, 1, 1, 0);
	LM_CHECK(error_at(&structure, 0) == LM_OBJ_EARRAY_TYPE);
	memory[CODE] = array(7, 0, 1, 0);
	LM_CHECK(error_at(&structure, 0) == LM_OBJ_EDIMENSIONS);

	/* Leaders: of no words, or not followed by an array header. */
	memory[CODE] = header(LM_HEADER_TYPE_ARRAY_LEADER, 0);
	LM_CHECK(error_at(&structure, 0) == LM_OBJ_ELEADER);
	memory[CODE] = header(LM_HEADER_TYPE_ARRAY_LEADER, 2);
	memory[CODE + 2] = q(LM_DTP_FIX, 0);
	LM_CHECK(error_at(&structure, 0) == LM_OBJ_ELEADER);

	/* Sizes of no words, or past the free pointer, however large. */
	memory[CODE] = header(LM_HEADER_TYPE_FEF, 0);
	memory[CODE + 1] = q(LM_DTP_FIX, 1);
	LM_CHECK(error_at(&structure, 0) == LM_OBJ_EEMPTY);
	memory[CODE + 1] = q(LM_DTP_FIX, LM_Q_POINTER_MASK);
	LM_CHECK(error_at(&structure, 0) == LM_OBJ_EEXTENT);
	LM_CHECK(error_at(&structure, 0x1ff) == LM_OBJ_EFIRST_WORD);
	memory[CODE + 0x1ff] = header(LM_HEADER_TYPE_FEF, 0);
	LM_CHECK(error_at(&structure, 0x1ff) == LM_OBJ_EEXTENT);
	memory[CODE] = array(14, 1, 0, LM_ARRAY_LONG_LENGTH_FLAG);
	memory[CODE + 1] = q(LM_DTP_FIX, LM_Q_POINTER_MASK);
	LM_CHECK(error_at(&structure, 0) == LM_OBJ_EEXTENT);
	/* A long-length word past the free pointer is not read. */
	memory[CODE + 0x1ff] = array(7, 1, 0, LM_ARRAY_LONG_LENGTH_FLAG);
	memory[CODE + 0x200] = q(LM_DTP_FIX, 0);
	LM_CHECK(error_at(&structure, 0x1ff) == LM_OBJ_EEXTENT);
	memory[CODE] = q(LM_DTP_INSTANCE_HEADER, 0x300);
	memory[0x302] = q(LM_DTP_FIX, 0);
	LM_CHECK(error_at(&structure, 0) == LM_OBJ_EEMPTY);

	/* A descriptor that cannot be read. */
	memory[CODE] = q(LM_DTP_INSTANCE_HEADER, WORDS);
	LM_CHECK(error_at(&structure, 0) == LM_OBJ_EREAD);

	/* An address outside the used words; an illegal representation. */
	LM_CHECK(error_at(&structure, 0x200) == LM_OBJ_EADDRESS);
	LM_CHECK(lm_obj_size(reader, &structure, CODE - 1, &(uint32_t){0}) == LM_OBJ_EADDRESS);
	lm_obj_region_t odd = structure;
	odd.representation = 2;
	LM_CHECK(error_at(&odd, 0) == LM_OBJ_EREPRESENTATION);
}

LM_TEST(objects_list_objects_end_at_their_cdr_code)
{
	reset();
	memory[CODE] = lm_q_make(LM_CDR_NEXT, LM_DTP_FIX, 1);
	memory[CODE + 1] = lm_q_make(LM_CDR_NEXT, LM_DTP_FIX, 2);
	memory[CODE + 2] = lm_q_make(LM_CDR_NIL, LM_DTP_FIX, 3);
	LM_CHECK(size_at(&list_region, 0) == 3);
	memory[CODE] = lm_q_make(LM_CDR_NORMAL, LM_DTP_FIX, 1);
	memory[CODE + 1] = lm_q_make(LM_CDR_ERROR, LM_DTP_LIST, CODE);
	LM_CHECK(size_at(&list_region, 0) == 2);
	/* A header-forward is forward_words words, whatever its CDR code. */
	memory[CODE] = lm_q_make(LM_CDR_NIL, LM_DTP_HEADER_FORWARD, 0x900);
	LM_CHECK(size_at(&list_region, 0) == LM_OBJ_LIST_FORWARD_WORDS);
	memory[CODE + 0x1ff] = lm_q_make(LM_CDR_NIL, LM_DTP_HEADER_FORWARD, 0x900);
	LM_CHECK(error_at(&list_region, 0x1ff) == LM_OBJ_EEXTENT);
	/* A run of CDR-NEXT words up to the free pointer. */
	memory[CODE + 0x1fe] = lm_q_make(LM_CDR_NEXT, LM_DTP_FIX, 1);
	memory[CODE + 0x1ff] = lm_q_make(LM_CDR_NEXT, LM_DTP_FIX, 1);
	LM_CHECK(error_at(&list_region, 0x1fe) == LM_OBJ_EEXTENT);
}

/* A symbol at 0x600 whose print name, at 0x700, is `name`. */
static void
put_symbol(const char *name, uint32_t length)
{
	uint32_t data = 0x701;

	memory[0x600] = q(LM_DTP_SYMBOL_HEADER, 0x700);
	if (length > LM_ARRAY_MAX_SHORT_INDEX_LENGTH) {
		memory[0x700] = array(LM_OBJ_STRING_ARRAY_TYPE, 1, 0, LM_ARRAY_LONG_LENGTH_FLAG);
		memory[data++] = q(LM_DTP_FIX, length);
	} else {
		memory[0x700] = array(LM_OBJ_STRING_ARRAY_TYPE, 1, length, 0);
	}
	for (uint32_t i = 0; i < length; i++)
		memory[data + i / 4] |= (lm_q_t)(uint8_t)name[i % strlen(name)] << (8 * (i % 4));
}

LM_TEST(objects_print_name_unpacks_the_string)
{
	uint8_t buf[16];
	uint32_t length = 0;

	reset();
	put_symbol("SPE\\IAL", 7);
	LM_CHECK(lm_obj_print_name(reader, q(LM_DTP_SYMBOL, 0x600), buf, sizeof(buf), &length) == LM_OBJ_OK);
	LM_CHECK(length == 7 && memcmp(buf, "SPE\\IAL", 7) == 0);

	/* A long-length name is copied up to the buffer's size. */
	reset();
	put_symbol("ABCDEFGHIJ", 1100);
	LM_CHECK(lm_obj_print_name(reader, q(LM_DTP_SYMBOL, 0x600), buf, sizeof(buf), &length) == LM_OBJ_OK);
	LM_CHECK(length == 1100 && memcmp(buf, "ABCDEFGHIJABCDEF", 16) == 0);
}

LM_TEST(objects_print_name_refuses_what_is_no_symbol_or_string)
{
	uint8_t buf[8];
	uint32_t length;

	reset();
	put_symbol("NAME", 4);
	LM_CHECK(lm_obj_print_name(reader, q(LM_DTP_LIST, 0x600), buf, sizeof(buf), &length) == LM_OBJ_ENOT_SYMBOL);
	LM_CHECK(lm_obj_print_name(reader, q(LM_DTP_SYMBOL, WORDS), buf, sizeof(buf), &length) == LM_OBJ_EREAD);
	LM_CHECK(lm_obj_print_name(reader, q(LM_DTP_SYMBOL, 0x601), buf, sizeof(buf), &length) == LM_OBJ_ENAME);
	memory[0x700] = array(7, 1, 4, 0);
	LM_CHECK(lm_obj_print_name(reader, q(LM_DTP_SYMBOL, 0x600), buf, sizeof(buf), &length) == LM_OBJ_ENAME);
	memory[0x700] = array(LM_OBJ_STRING_ARRAY_TYPE, 2, 4, 0);
	LM_CHECK(lm_obj_print_name(reader, q(LM_DTP_SYMBOL, 0x600), buf, sizeof(buf), &length) == LM_OBJ_ENAME);
	memory[0x700] = array(LM_OBJ_STRING_ARRAY_TYPE, 1, 4, LM_ARRAY_DISPLACED_BIT);
	LM_CHECK(lm_obj_print_name(reader, q(LM_DTP_SYMBOL, 0x600), buf, sizeof(buf), &length) == LM_OBJ_ENAME);
}

LM_TEST(objects_every_error_has_a_message)
{
	for (unsigned e = 0; e < LM_OBJ_ERROR_COUNT; e++)
		LM_CHECK(strcmp(lm_obj_strerror(e), "unknown error") != 0);
	LM_CHECK(strcmp(lm_obj_strerror(LM_OBJ_ERROR_COUNT), "unknown error") == 0);
}
