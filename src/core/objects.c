/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The object walker (lm/objects.h): region lists, object sizes and print
 * names, each step a rule of the generated objects table
 * (lm/objects_table.h, from profiles/100/strata/objects.dl). The size of an
 * object follows the microcode's STRUCTURE-INFO dispatches: on the
 * region's representation type, then in a list region on each word's
 * CDR code, in a structure region on the first word's data type and from
 * there on the header or array type. An entry the table marks illegal is
 * an error, never a guess.
 *
 * All arithmetic on guest values is done in 64 bits or checked against
 * the region's end before an address is formed, so a hostile length can
 * neither wrap nor name a word outside the region.
 */

#include "lm/objects.h"

#include "lm/address_layout.h"
#include "lm/band.h"
#include "lm/disk_layout.h"
#include "lm/objects_table.h"

_Static_assert(LM_OBJ_REPRESENTATIONS == 1u << LM_OBJ_REPRESENTATION_SIZE,
    "the representation dispatch covers the representation field");
_Static_assert(sizeof(lm_obj_list_words_rules) / sizeof(lm_obj_rule_t) ==
    LM_CDR_CODE_COUNT, "the list dispatch covers the CDR codes");
_Static_assert(sizeof(lm_obj_first_word_rules) / sizeof(lm_obj_rule_t) ==
    1u << LM_Q_DATA_TYPE_SIZE, "the first-word dispatch covers the data types");
_Static_assert(sizeof(lm_obj_header_types_rules) / sizeof(lm_obj_rule_t) ==
    1u << LM_HEADER_TYPE_FIELD_SIZE, "the header dispatch covers the header types");
_Static_assert(sizeof(lm_obj_array_types_rules) / sizeof(lm_obj_rule_t) ==
    1u << LM_ARRAY_TYPE_FIELD_SIZE, "the array dispatch covers the array types");
_Static_assert(LM_OBJ_CHAIN_END_POS + LM_OBJ_CHAIN_END_SIZE <= 32 &&
    LM_OBJ_CHAIN_NUMBER_POS + LM_OBJ_CHAIN_NUMBER_SIZE <= 32,
    "the chain fields lie in a word");
_Static_assert(LM_OBJ_STRING_CHARS_PER_WORD == 4,
    "print names are read a byte at a time");

static uint32_t
field(uint32_t word, unsigned position, unsigned size)
{
	return (uint32_t)(((uint64_t)word >> position) & ((UINT64_C(1) << size) - 1));
}

static lm_obj_error_t
read_word(lm_word_reader_t reader, uint64_t addr, lm_q_t *out)
{
	if (addr >= LM_VADDR_LIMIT)
		return LM_OBJ_EREAD;
	return reader.read(reader.ctx, (uint32_t)addr, out) == 0 ? LM_OBJ_OK : LM_OBJ_EREAD;
}

/* Entry `index` of the region table whose address REGION-ORIGIN's entry
 * `table_region` holds; the caller bounds `index`. */
static lm_obj_error_t
table_entry(const lm_obj_tables_t *t, uint32_t table_region, uint32_t index,
    lm_q_t *out)
{
	lm_q_t base;
	lm_obj_error_t error;

	error = read_word(t->reader, (uint64_t)t->origin_table + table_region, &base);
	if (error != LM_OBJ_OK)
		return error;
	return read_word(t->reader, (uint64_t)field(base,
	    LM_BAND_POINTER_FIELD_POSITION, LM_BAND_POINTER_FIELD_SIZE) + index, out);
}

lm_obj_error_t
lm_obj_region(const lm_obj_tables_t *t, uint32_t number, lm_obj_region_t *out)
{
	lm_q_t origin, length, bits, free_pointer;
	lm_obj_error_t error;

	if (number >= t->regions)
		return LM_OBJ_EREGION;
	if ((error = table_entry(t, LM_BAND_ORIGIN_REGION, number, &origin)) != LM_OBJ_OK ||
	    (error = table_entry(t, LM_BAND_LENGTH_REGION, number, &length)) != LM_OBJ_OK ||
	    (error = table_entry(t, LM_BAND_BITS_REGION, number, &bits)) != LM_OBJ_OK ||
	    (error = table_entry(t, LM_BAND_FREE_POINTER_REGION, number, &free_pointer)) != LM_OBJ_OK)
		return error;
	out->number = number;
	out->origin = field(origin, LM_BAND_POINTER_FIELD_POSITION, LM_BAND_POINTER_FIELD_SIZE);
	out->length = field(length, LM_BAND_POINTER_FIELD_POSITION, LM_BAND_POINTER_FIELD_SIZE);
	out->used = field(free_pointer, LM_BAND_POINTER_FIELD_POSITION, LM_BAND_POINTER_FIELD_SIZE);
	out->space_type = field(bits, LM_BAND_SPACE_TYPE_POSITION, LM_BAND_SPACE_TYPE_SIZE);
	out->representation = field(bits, LM_OBJ_REPRESENTATION_POS, LM_OBJ_REPRESENTATION_SIZE);
	if (!lm_band_region_extent_valid(out->origin, out->length, out->used))
		return LM_OBJ_EREGION_EXTENT;
	return LM_OBJ_OK;
}

static int
chain_ends(lm_q_t word)
{
	return field(word, LM_OBJ_CHAIN_END_POS, LM_OBJ_CHAIN_END_SIZE) != 0;
}

/* The number field, without the end bit when that lies inside it. */
static uint32_t
chain_number(lm_q_t word)
{
	uint32_t end = (uint32_t)(((UINT64_C(1) << LM_OBJ_CHAIN_END_SIZE) - 1) << LM_OBJ_CHAIN_END_POS);

	return field(word & ~end, LM_OBJ_CHAIN_NUMBER_POS, LM_OBJ_CHAIN_NUMBER_SIZE);
}

/* Entry `index` of a list table, which fixed area (and region) `area`
 * holds, bounded by that region's length. */
static lm_obj_error_t
list_entry(const lm_obj_tables_t *t, uint32_t area, uint32_t index,
    lm_obj_error_t past, lm_q_t *out)
{
	lm_obj_region_t table;
	lm_obj_error_t error;

	if ((error = lm_obj_region(t, area, &table)) != LM_OBJ_OK)
		return error;
	if (index >= table.length)
		return past;
	return read_word(t->reader, (uint64_t)table.origin + index, out);
}

/* Follows area `area`'s chain to its end, calling `visit` (when not NULL)
 * on each region. */
static lm_obj_error_t
follow_chain(const lm_obj_tables_t *t, uint32_t area,
    lm_obj_region_visit_t visit, void *ctx)
{
	lm_obj_region_t region;
	lm_obj_error_t error;
	lm_q_t link;

	error = list_entry(t, LM_OBJ_AREA_TABLE_AREA, area, LM_OBJ_EAREA, &link);
	for (uint32_t steps = 0; error == LM_OBJ_OK && !chain_ends(link); steps++) {
		if (steps == t->regions)
			return LM_OBJ_ECHAIN_LOOP;
		if ((error = lm_obj_region(t, chain_number(link), &region)) != LM_OBJ_OK)
			return error;
		if (visit != NULL && visit(ctx, &region) != 0)
			return LM_OBJ_ESTOPPED;
		error = list_entry(t, LM_OBJ_THREAD_TABLE_AREA, region.number,
		    LM_OBJ_EREGION, &link);
	}
	if (error != LM_OBJ_OK)
		return error;
	return chain_number(link) == area ? LM_OBJ_OK : LM_OBJ_ECHAIN_END;
}

/*
 * The chain is followed once to its end before any region is visited: a
 * link depends only on the region it follows, so a chain that ends
 * repeats no region, and a cycle is refused before a caller sees a
 * region twice.
 */
lm_obj_error_t
lm_obj_area_regions(const lm_obj_tables_t *t, uint32_t area,
    lm_obj_region_visit_t visit, void *ctx)
{
	lm_obj_error_t error = follow_chain(t, area, NULL, NULL);

	return error != LM_OBJ_OK ? error : follow_chain(t, area, visit, ctx);
}

/* Checks that the object is at least one word and ends at or before
 * `end`. */
static lm_obj_error_t
fits(uint32_t addr, uint32_t end, uint64_t size, uint32_t *out)
{
	if (size == 0)
		return LM_OBJ_EEMPTY;
	if (size > end - addr)
		return LM_OBJ_EEXTENT;
	*out = (uint32_t)size;
	return LM_OBJ_OK;
}

/* A list region's object: a header-forward's forward_words, else the
 * words up to the first whose CDR code ends the object. */
static lm_obj_error_t
list_size(lm_word_reader_t reader, uint32_t addr, uint32_t end, uint32_t *size)
{
	lm_q_t word;
	lm_obj_error_t error;

	if ((error = read_word(reader, addr, &word)) != LM_OBJ_OK)
		return error;
	if (lm_q_data_type(word) == LM_DTP_HEADER_FORWARD)
		return fits(addr, end, LM_OBJ_LIST_FORWARD_WORDS, size);
	for (uint32_t a = addr; a < end; a++) {
		if (a != addr && (error = read_word(reader, a, &word)) != LM_OBJ_OK)
			return error;
		if (lm_obj_list_words_rules[lm_q_cdr_code(word)].kind == LM_OBJ_END)
			return fits(addr, end, (uint64_t)a - addr + 1, size);
	}
	return LM_OBJ_EEXTENT;
}

/* A forwarded structure from its header-forward at `addr`: that word and
 * each following DTP-BODY-FORWARD that points at it, up to `end`. */
static lm_obj_error_t
forwarded_size(lm_word_reader_t reader, uint32_t addr, uint32_t end,
    uint64_t *size)
{
	lm_q_t word;
	lm_obj_error_t error;
	uint32_t a = addr + 1;

	for (; a < end; a++) {
		if ((error = read_word(reader, a, &word)) != LM_OBJ_OK)
			return error;
		if (lm_q_data_type(word) != LM_DTP_BODY_FORWARD || lm_q_pointer(word) != addr)
			break;
	}
	*size = a - addr;
	return LM_OBJ_OK;
}

/* An array from its header `header` at `addr`: the header words, then
 * its data words by its array type (a displaced array: index-length boxed
 * words). */
static lm_obj_error_t
array_size(lm_word_reader_t reader, uint32_t addr, uint32_t end, lm_q_t header,
    uint64_t *size)
{
	const lm_obj_rule_t *rule = &lm_obj_array_types_rules[LM_FIELD_GET(header, ARRAY_TYPE_FIELD)];
	uint32_t dimensions = LM_FIELD_GET(header, ARRAY_NUMBER_DIMENSIONS);
	uint32_t long_length = LM_FIELD_GET(header, ARRAY_LONG_LENGTH_FLAG);
	uint64_t length, data;
	lm_q_t word;
	lm_obj_error_t error;

	if (rule->kind != LM_OBJ_ELEMENTS)
		return LM_OBJ_EARRAY_TYPE;
	if (dimensions == 0)
		return LM_OBJ_EDIMENSIONS;
	if (long_length != 0) {
		/* The long-length word must lie in the region too. */
		if (end - addr < 2)
			return LM_OBJ_EEXTENT;
		if ((error = read_word(reader, (uint64_t)addr + 1, &word)) != LM_OBJ_OK)
			return error;
		length = lm_q_pointer(word);
	} else {
		length = LM_FIELD_GET(header, ARRAY_INDEX_LENGTH_IF_SHORT);
	}
	if (LM_FIELD_GET(header, ARRAY_DISPLACED_BIT) != 0)
		data = length;
	else if (rule->elements_per_q > 0)
		data = (length + (uint64_t)rule->elements_per_q - 1) / (uint64_t)rule->elements_per_q;
	else
		data = length * (uint64_t)-rule->elements_per_q;
	*size = dimensions + long_length + data;
	return LM_OBJ_OK;
}

/* A structure headed by DTP-HEADER `header` at `addr`, by header type. */
static lm_obj_error_t
header_size(lm_word_reader_t reader, uint32_t addr, uint32_t end,
    lm_q_t header, uint64_t *size)
{
	const lm_obj_rule_t *rule = &lm_obj_header_types_rules[LM_FIELD_GET(header, HEADER_TYPE_FIELD)];
	uint32_t leader;
	lm_q_t word;
	lm_obj_error_t error;

	switch (rule->kind) {
	case LM_OBJ_FEF:
		if (end - addr <= LM_OBJ_FEF_LENGTH_WORD)
			return LM_OBJ_EEXTENT;
		if ((error = read_word(reader, (uint64_t)addr + LM_OBJ_FEF_LENGTH_WORD, &word)) != LM_OBJ_OK)
			return error;
		*size = lm_q_pointer(word);
		return *size > LM_OBJ_FEF_LENGTH_WORD ? LM_OBJ_OK : LM_OBJ_EEMPTY;
	case LM_OBJ_LEADER:
		leader = field(header, LM_OBJ_LEADER_LENGTH_POS, LM_OBJ_LEADER_LENGTH_SIZE);
		if (leader == 0)
			return LM_OBJ_ELEADER;
		if (leader >= end - addr)
			return LM_OBJ_EEXTENT;
		if ((error = read_word(reader, (uint64_t)addr + leader, &word)) != LM_OBJ_OK)
			return error;
		if (lm_q_data_type(word) != LM_DTP_ARRAY_HEADER)
			return LM_OBJ_ELEADER;
		if ((error = array_size(reader, addr + leader, end, word, size)) != LM_OBJ_OK)
			return error;
		*size += leader;
		return LM_OBJ_OK;
	case LM_OBJ_CONSTANT:
		*size = rule->words;
		return LM_OBJ_OK;
	case LM_OBJ_BIGNUM:
		*size = (uint64_t)field(header, LM_OBJ_BIGNUM_LENGTH_POS,
		    LM_OBJ_BIGNUM_LENGTH_SIZE) + LM_OBJ_BIGNUM_PLUS;
		return LM_OBJ_OK;
	default:
		return LM_OBJ_EHEADER_TYPE;
	}
}

/* A structure region's object, by its first word's data type. */
static lm_obj_error_t
structure_size(lm_word_reader_t reader, uint32_t addr, uint32_t end, uint32_t *size)
{
	lm_q_t first, word;
	lm_obj_error_t error;
	uint64_t n;
	uint32_t target;

	if ((error = read_word(reader, addr, &first)) != LM_OBJ_OK)
		return error;
	switch (lm_obj_first_word_rules[lm_q_data_type(first)].kind) {
	case LM_OBJ_SYMBOL:
		n = lm_obj_first_word_rules[lm_q_data_type(first)].words;
		break;
	case LM_OBJ_HEADER:
		error = header_size(reader, addr, end, first, &n);
		break;
	case LM_OBJ_ARRAY:
		error = array_size(reader, addr, end, first, &n);
		break;
	case LM_OBJ_HEADER_FORWARD:
		error = forwarded_size(reader, addr, end, &n);
		break;
	case LM_OBJ_BODY_FORWARD:
		/* The words up to the header-forward above, then its extent. */
		target = lm_q_pointer(first);
		if (target <= addr || target >= end)
			return LM_OBJ_EFORWARD;
		if ((error = read_word(reader, target, &word)) != LM_OBJ_OK)
			return error;
		if (lm_q_data_type(word) != LM_DTP_HEADER_FORWARD)
			return LM_OBJ_EFORWARD;
		if ((error = forwarded_size(reader, target, end, &n)) != LM_OBJ_OK)
			return error;
		n += target - addr;
		break;
	case LM_OBJ_INSTANCE:
		/* The instance descriptor's size word. */
		if ((error = read_word(reader, (uint64_t)lm_q_pointer(first) +
		    LM_OBJ_INSTANCE_SIZE_WORD, &word)) != LM_OBJ_OK)
			return error;
		n = lm_q_pointer(word);
		break;
	default:
		return LM_OBJ_EFIRST_WORD;
	}
	if (error != LM_OBJ_OK)
		return error;
	return fits(addr, end, n, size);
}

lm_obj_error_t
lm_obj_size(lm_word_reader_t reader, const lm_obj_region_t *region,
    uint32_t addr, uint32_t *size)
{
	uint32_t end = region->origin + region->used;

	/* lm_obj_region bounds origin + length, and so origin + used; a
	 * region built by hand is checked again. */
	if ((uint64_t)region->origin + region->used > LM_VADDR_LIMIT ||
	    addr < region->origin || addr >= end)
		return LM_OBJ_EADDRESS;
	if (region->representation >= LM_OBJ_REPRESENTATIONS)
		return LM_OBJ_EREPRESENTATION;
	switch (lm_obj_representation_rules[region->representation].kind) {
	case LM_OBJ_LIST:
		return list_size(reader, addr, end, size);
	case LM_OBJ_STRUCTURE:
		return structure_size(reader, addr, end, size);
	default:
		return LM_OBJ_EREPRESENTATION;
	}
}

lm_obj_error_t
lm_obj_print_name(lm_word_reader_t reader, lm_q_t symbol, uint8_t *buf,
    uint32_t cap, uint32_t *length)
{
	lm_q_t header, string, word;
	lm_obj_error_t error;
	uint32_t pname, long_length;
	uint64_t data, n;

	if (lm_q_data_type(symbol) != LM_DTP_SYMBOL)
		return LM_OBJ_ENOT_SYMBOL;
	if ((error = read_word(reader, (uint64_t)lm_q_pointer(symbol) +
	    LM_OBJ_SYMBOL_PRINT_NAME_WORD, &header)) != LM_OBJ_OK)
		return error;
	if (lm_q_data_type(header) != LM_DTP_SYMBOL_HEADER)
		return LM_OBJ_ENAME;
	pname = lm_q_pointer(header);
	if ((error = read_word(reader, pname, &string)) != LM_OBJ_OK)
		return error;
	if (lm_q_data_type(string) != LM_DTP_ARRAY_HEADER ||
	    LM_FIELD_GET(string, ARRAY_TYPE_FIELD) != LM_OBJ_STRING_ARRAY_TYPE ||
	    LM_FIELD_GET(string, ARRAY_NUMBER_DIMENSIONS) != 1 ||
	    LM_FIELD_GET(string, ARRAY_DISPLACED_BIT) != 0)
		return LM_OBJ_ENAME;
	long_length = LM_FIELD_GET(string, ARRAY_LONG_LENGTH_FLAG);
	if (long_length != 0) {
		if ((error = read_word(reader, (uint64_t)pname + 1, &word)) != LM_OBJ_OK)
			return error;
		n = lm_q_pointer(word);
	} else {
		n = LM_FIELD_GET(string, ARRAY_INDEX_LENGTH_IF_SHORT);
	}
	data = (uint64_t)pname + 1 + long_length;
	for (uint32_t i = 0; i < n && i < cap; i++) {
		if (i % LM_OBJ_STRING_CHARS_PER_WORD == 0 &&
		    (error = read_word(reader, data + i / LM_OBJ_STRING_CHARS_PER_WORD, &word)) != LM_OBJ_OK)
			return error;
		buf[i] = (uint8_t)(word >> (8 * (i % LM_OBJ_STRING_CHARS_PER_WORD)));
	}
	*length = (uint32_t)n;
	return LM_OBJ_OK;
}

const char *
lm_obj_strerror(lm_obj_error_t error)
{
	static const char *const messages[LM_OBJ_ERROR_COUNT] = {
		[LM_OBJ_OK] = "no error",
		[LM_OBJ_EREAD] = "a word that was needed could not be read",
		[LM_OBJ_EREGION] = "a region number past the region tables",
		[LM_OBJ_EREGION_EXTENT] = "a region's used words exceed its length or the address space",
		[LM_OBJ_EAREA] = "an area number past the area table",
		[LM_OBJ_ECHAIN_LOOP] = "an area's region chain is longer than the region count",
		[LM_OBJ_ECHAIN_END] = "an area's region chain ends with another area's number",
		[LM_OBJ_EREPRESENTATION] = "an illegal region representation type",
		[LM_OBJ_EADDRESS] = "the address is not in the region's used words",
		[LM_OBJ_EFIRST_WORD] = "the first word's data type starts no object",
		[LM_OBJ_EHEADER_TYPE] = "an illegal header type",
		[LM_OBJ_EARRAY_TYPE] = "an illegal array type",
		[LM_OBJ_EDIMENSIONS] = "an array header of no dimension",
		[LM_OBJ_ELEADER] = "an array leader of no words or not followed by an array header",
		[LM_OBJ_EFORWARD] = "a body-forward not pointing at a header-forward above it",
		[LM_OBJ_EEMPTY] = "an object of no words, or too short to hold its own size word",
		[LM_OBJ_EEXTENT] = "the object runs past the region's free pointer",
		[LM_OBJ_ENOT_SYMBOL] = "the word is not a symbol",
		[LM_OBJ_ENAME] = "the print name is not a one-dimensional ART-STRING",
		[LM_OBJ_ESTOPPED] = "a callback stopped the walk",
	};

	if ((unsigned)error >= LM_OBJ_ERROR_COUNT || messages[error] == NULL)
		return "unknown error";
	return messages[error];
}
