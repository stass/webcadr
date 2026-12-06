/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The observation reader (docs/inside-view.md 3.3, 3.4; lm/observe.h).
 * Addresses and formats are microcode 323's and System 100's, as
 * profiles/100/evidence/machine-observe.md records them (numbers octal);
 * they are used only while the control store holds a microload record.
 */

#include "lm/observe.h"

#include <stdbool.h>

#include "lm/address_layout.h"
#include "lm/fef_layout.h"
#include "lm/objects.h"
#include "lm/word.h"

/* A word's pointer as a virtual address: its low LM_MAPPED_BITS bits. */
#define WORD_ADDRESS(w) ((w) & ((UINT32_C(1) << LM_MAPPED_BITS) - 1u))
/* A word without its cdr code, to compare it with another. */
#define WORD_NO_CDR(w)  ((w) & ~LM_Q_CDR_CODE_MASK)

/* A memory and M memory (note sections 3, 4, 4a). */
#define A_QCSTKG             046u
#define A_INHIBIT_SCAVENGING 064u
#define A_GC_FLIP_READY      073u
#define A_COUNTER_FIRST      0146u
#define A_COUNTER_LAST       0214u
#define A_SYSTEM_COMMUNICATION 0367u
#define A_REGION_ORIGIN      0372u
#define A_REGION_LENGTH      0373u
#define A_REGION_BITS        0374u
#define A_REGION_FREE        0375u
#define A_REGION_GC          0401u
#define GENERATION_INDEX     9u /* %GC-GENERATION-NUMBER in the communication area; provisional (I8) */
#define M_FLAGS              026u
#define COUNTER_WORDS        (A_COUNTER_LAST - A_COUNTER_FIRST + 1u)

/* The page hash table (note section 1): word 1 valid bit 6, virtual page 23-8; word 2 frame 13-0. */
#define PHT_VALID(w1)  (((w1) >> 6) & 1u)
#define PHT_VPAGE(w1)  (((w1) >> 8) & 0177777u)
#define PHT_FRAME(w2)  ((w2) & 037777u)
#define PHT_DUMMY      0177777u
/* A level-2 map entry: read access 23, frame 13-0. */
#define MAP_READ(e)    (((e) >> 23) & 1u)
#define MAP_FRAME(e)   ((e) & 037777u)

/* Name bounds (3.4). */
#define LIST_DEPTH    3u
#define LIST_ELEMENTS 8u

/* Body sizes in bytes. */
#define FUNCTION_BYTES   (6u * 4u + LM_OBSERVE_NAME_BYTES)
#define COUNTS_BYTES     (COUNTER_WORDS * 4u)
#define COLLECTOR_BYTES  (3u * 4u)
#define REGION_ROW_BYTES (5u * 4u)
#define MACRO_BYTES      (8u * 4u)
#define PROCESSOR_BYTES  ((9u + LM_CADR_SPC_STACK_WORDS) * 4u)

/* Pages resolved in one call (3.4), so a walk that returns costs one search. */
#define SEEN_PAGES 16u

/* Where a virtual word is. */
typedef enum where {
	WHERE_OK,
	WHERE_NOT_RESIDENT, /* in neither the map nor the page hash table */
	WHERE_UNAVAILABLE   /* a check failed, the address is beyond memory or absent, or the budget is spent */
} where_t;

typedef struct seen {
	uint32_t vpage;
	where_t where;
	uint32_t frame;
} seen_t;

/* One call's reading: the machine, the table bounds once checked, the budget and the pages seen. */
typedef struct reader {
	const lm_cadr_t *m;
	const lm_cadr_physical_t *physical;
	uint32_t memory_words;
	bool pht_usable;
	uint32_t pht_base, pht_limit, pht_mask;
	uint32_t probes;
	seen_t seen[SEEN_PAGES];
	uint32_t seen_count;
	uint32_t seen_next;
} reader_t;

/* The output buffer and how much of it the record uses. */
typedef struct writer {
	uint8_t *out;
	size_t capacity;
	size_t used;
} writer_t;

/* Text cut at its bound, with every character printable. */
typedef struct text {
	char bytes[LM_OBSERVE_NAME_BYTES];
	uint32_t length;
	bool cut;
} text_t;

static uint32_t
a_word(const reader_t *r, uint32_t i)
{
	return r->m->a_memory[i & LM_CADR_INDEX_MASK(LM_CADR_A_MEMORY_INDEX_BITS)];
}

static uint32_t
m_word(const reader_t *r, uint32_t i)
{
	return r->m->m_memory[i & LM_CADR_INDEX_MASK(LM_CADR_M_MEMORY_INDEX_BITS)];
}

/* --- Physical and virtual words (3.4) ------------------------------------ */

/* A word of physical memory: below the configured memory and in a present frame. */
static where_t
physical_word(const reader_t *r, uint32_t address, uint32_t *word)
{
	if (address >= r->memory_words)
		return WHERE_UNAVAILABLE;
	return lm_cadr_physical_read(r->physical, address, word) == LM_CADR_PHYSICAL_OK ? WHERE_OK
	                                                                                 : WHERE_UNAVAILABLE;
}

/*
 * The guest's page hash table bounds, checked before use: the length
 * (A 306, words) even, nonzero and at most two entries a configured
 * frame; the hash mask (A 305) even and below twice the length, so one
 * subtraction brings a hash inside; the table (from A 376) inside
 * physical memory. The table lies where its virtual and physical
 * addresses are equal (the note's experiment).
 */
static void
check_page_hash_table(reader_t *r)
{
	uint32_t base = WORD_ADDRESS(a_word(r, LM_A_MEM_V_PAGE_TABLE_AREA));
	uint32_t limit = WORD_ADDRESS(a_word(r, LM_A_MEM_PHT_INDEX_LIMIT));
	uint32_t mask = WORD_ADDRESS(a_word(r, LM_A_MEM_PHT_INDEX_MASK));

	r->pht_usable = limit != 0 && limit % 2u == 0 && limit <= 4u * r->physical->frames && mask % 2u == 0 &&
	                mask < 2u * limit && base < r->memory_words && limit <= r->memory_words - base;
	r->pht_base = base;
	r->pht_limit = limit;
	r->pht_mask = mask;
}

/*
 * The page hash table's search (note section 1): from the hash, every
 * second word, wrapping at the length, until an entry that is not valid
 * (not resident) or one for the page. Each probe is charged to the
 * call's budget, and one search makes at most LM_OBSERVE_PROBE_CAP.
 */
static where_t
search_page_hash_table(reader_t *r, uint32_t v, uint32_t *frame)
{
	uint32_t h = (((v >> 4) & ~UINT32_C(017)) ^ (v >> 14)) & r->pht_mask;

	if (!r->pht_usable)
		return WHERE_UNAVAILABLE;
	if (h >= r->pht_limit)
		h -= r->pht_limit;
	for (uint32_t n = 0; n < LM_OBSERVE_PROBE_CAP; n++) {
		uint32_t w1, w2;

		if (r->probes >= LM_OBSERVE_PROBE_BUDGET)
			return WHERE_UNAVAILABLE;
		r->probes++;
		if (physical_word(r, r->pht_base + h, &w1) != WHERE_OK)
			return WHERE_UNAVAILABLE;
		if (!PHT_VALID(w1))
			return WHERE_NOT_RESIDENT;
		/* A dummy entry, page 177777, holds a free frame: never a match. */
		if (PHT_VPAGE(w1) == v >> 8 && PHT_VPAGE(w1) != PHT_DUMMY) {
			if (physical_word(r, r->pht_base + h + 1u, &w2) != WHERE_OK)
				return WHERE_UNAVAILABLE;
			*frame = PHT_FRAME(w2);
			return WHERE_OK;
		}
		h += 2u;
		if (h >= r->pht_limit)
			h = 0;
	}
	return WHERE_UNAVAILABLE;
}

/* The frame of the page holding virtual address v: the map, else the page hash table. */
static where_t
resolve_page(reader_t *r, uint32_t v, uint32_t *frame)
{
	uint32_t vpage = v >> 8;

	for (uint32_t i = 0; i < r->seen_count; i++)
		if (r->seen[i].vpage == vpage) {
			*frame = r->seen[i].frame;
			return r->seen[i].where;
		}

	uint32_t l1 = r->m->map_1[(v >> 13) & LM_CADR_INDEX_MASK(LM_CADR_MAP_LEVEL_1_INDEX_BITS)] & 037u;
	uint32_t e = r->m->map_2[((l1 << 5) | ((v >> 8) & 037u)) &
	                         LM_CADR_INDEX_MASK(LM_CADR_MAP_LEVEL_2_INDEX_BITS)];
	where_t where;

	*frame = 0;
	if (MAP_READ(e)) {
		*frame = MAP_FRAME(e);
		where = WHERE_OK;
	} else {
		where = search_page_hash_table(r, v, frame);
	}
	r->seen[r->seen_next] = (seen_t){.vpage = vpage, .where = where, .frame = *frame};
	r->seen_next = (r->seen_next + 1u) % SEEN_PAGES;
	if (r->seen_count < SEEN_PAGES)
		r->seen_count++;
	return where;
}

/* The word at virtual address v (its low 24 bits). */
static where_t
virtual_word(reader_t *r, uint32_t v, uint32_t *word)
{
	uint32_t frame;

	v = WORD_ADDRESS(v);
	where_t where = resolve_page(r, v, &frame);

	if (where != WHERE_OK)
		return where;
	return physical_word(r, frame * LM_CADR_PAGE_WORDS + (v & 0377u), word);
}

/* --- Names (note section 1; 3.4) ------------------------------------------ */

static void
put_char(text_t *t, uint32_t c)
{
	if (t->length == LM_OBSERVE_NAME_BYTES) {
		t->cut = true;
		return;
	}
	t->bytes[t->length++] = c >= 040u && c < 0177u ? (char)c : '?';
}

static void
put_string(text_t *t, const char *s)
{
	for (; *s != '\0'; s++)
		put_char(t, (uint8_t)*s);
}

/* lm_obj_print_name's word reader over this call's memory, which keeps why the last read failed. */
typedef struct name_reader {
	reader_t *r;
	where_t where;
} name_reader_t;

static int
name_read(void *ctx, uint32_t v, lm_q_t *out)
{
	name_reader_t *n = ctx;

	n->where = virtual_word(n->r, v, out);
	return n->where == WHERE_OK ? 0 : -1;
}

/*
 * The print name of `symbol` (a DTP-SYMBOL word), decoded by
 * lm_obj_print_name through the budgeted reads above. Only the
 * characters that fit are read. Nothing is put unless the result is
 * WHERE_OK. A read lm_obj_print_name refuses itself, before asking the
 * reader, counts as unavailable.
 */
static where_t
symbol_name(reader_t *r, uint32_t symbol, text_t *t)
{
	name_reader_t n = {.r = r, .where = WHERE_UNAVAILABLE};
	lm_word_reader_t reader = {.read = name_read, .ctx = &n};
	uint8_t chars[LM_OBSERVE_NAME_BYTES];
	uint32_t room = LM_OBSERVE_NAME_BYTES - t->length;
	uint32_t length;

	switch (lm_obj_print_name(reader, symbol, chars, room, &length)) {
	case LM_OBJ_OK:
		break;
	case LM_OBJ_EREAD:
		return n.where == WHERE_NOT_RESIDENT ? WHERE_NOT_RESIDENT : WHERE_UNAVAILABLE;
	default:
		return WHERE_UNAVAILABLE;
	}

	uint32_t count = length < room ? length : room;

	for (uint32_t i = 0; i < count; i++)
		put_char(t, chars[i]);
	if (length > count)
		t->cut = true;
	return WHERE_OK;
}

static where_t name_of(reader_t *r, uint32_t word, uint32_t depth, text_t *t);

/*
 * A list name such as (:METHOD flavor op), cdr-coded: CDR-NEXT goes on to
 * the next word, CDR-NIL ends, CDR-NORMAL takes the next word as the cdr.
 * At most LIST_ELEMENTS elements, LIST_DEPTH lists deep: past either bound
 * it shows "..." and marks the text cut. An element or cdr that cannot be
 * read also shows as "...", but is not a cut.
 */
static where_t
list_name(reader_t *r, uint32_t cell, uint32_t depth, text_t *t)
{
	uint32_t word;
	where_t where = virtual_word(r, cell, &word);

	if (where != WHERE_OK)
		return where;
	put_char(t, '(');
	for (uint32_t n = 0;; n++) {
		if (t->length == LM_OBSERVE_NAME_BYTES)
			break;
		if (n == LIST_ELEMENTS) {
			t->cut = true;
			put_string(t, "...");
			break;
		}
		if (n > 0)
			put_char(t, ' ');
		if (name_of(r, word, depth + 1u, t) != WHERE_OK)
			put_string(t, "...");

		uint32_t cdr = lm_q_cdr_code(word);
		uint32_t next;

		if (cdr == LM_CDR_NIL)
			break;
		if (cdr == LM_CDR_NEXT) {
			cell = WORD_ADDRESS(cell + 1u);
		} else if (cdr == LM_CDR_NORMAL && virtual_word(r, cell + 1u, &next) == WHERE_OK) {
			if (WORD_NO_CDR(next) == WORD_NO_CDR(a_word(r, LM_A_MEM_V_NIL)))
				break;
			if (lm_q_data_type(next) != LM_DTP_LIST) {
				put_string(t, " . ...");
				break;
			}
			cell = WORD_ADDRESS(next);
		} else {
			put_string(t, " ...");
			break;
		}
		if (virtual_word(r, cell, &word) != WHERE_OK) {
			put_string(t, " ...");
			break;
		}
	}
	put_char(t, ')');
	return WHERE_OK;
}

/* The name a word stands for: a symbol's print name, or a list of names. */
static where_t
name_of(reader_t *r, uint32_t word, uint32_t depth, text_t *t)
{
	switch (lm_q_data_type(word)) {
	case LM_DTP_SYMBOL:
		return symbol_name(r, word, t);
	case LM_DTP_LIST:
		if (depth < LIST_DEPTH)
			return list_name(r, WORD_ADDRESS(word), depth, t);
		t->cut = true;
		return WHERE_UNAVAILABLE;
	default:
		return WHERE_UNAVAILABLE;
	}
}

/* --- The record ------------------------------------------------------------ */

static void
put32(writer_t *w, uint32_t v)
{
	for (unsigned b = 0; b < 4u; b++)
		w->out[w->used++] = (uint8_t)(v >> (8u * b));
}

static void
put32_at(uint8_t *out, size_t at, uint32_t v)
{
	for (unsigned b = 0; b < 4u; b++)
		out[at + b] = (uint8_t)(v >> (8u * b));
}

static size_t
room(const writer_t *w)
{
	return w->capacity - w->used;
}

/*
 * Function: kind, address, flags, pc (halfwords from the FEF), name
 * status (lm_observe_name_t), name length, then the name's bytes.
 */
static void
function_part(reader_t *r, const lm_cadr_microload_t *record, writer_t *w)
{
	uint32_t function = r->m->pdl[m_word(r, record->m_ap) & LM_CADR_INDEX_MASK(LM_CADR_PDL_BUFFER_INDEX_BITS)];
	uint32_t kind = lm_q_data_type(function);
	uint32_t address = WORD_ADDRESS(function);
	uint32_t flags = 0, pc = 0;
	lm_observe_name_t status = LM_OBSERVE_NAME_ABSENT;
	text_t t = {.length = 0};

	if (kind == LM_DTP_FEF_POINTER) {
		uint32_t byte_pc = (r->m->lc - 2u) & LM_CADR_LC_MASK;
		uint32_t name;
		where_t where;

		if (byte_pc >= 4u * address) {
			pc = (byte_pc - 4u * address) / 2u;
			flags |= LM_OBSERVE_FUNCTION_PC;
		}
		where = virtual_word(r, address + LM_FEFHI_FCTN_NAME, &name);
		if (where == WHERE_OK)
			where = name_of(r, name, 0, &t);
		if (where == WHERE_OK)
			status = LM_OBSERVE_NAME_TEXT;
		else if (where == WHERE_NOT_RESIDENT)
			status = LM_OBSERVE_NAME_NOT_RESIDENT;
	}
	if (status != LM_OBSERVE_NAME_TEXT)
		t = (text_t){.length = 0};
	if (t.cut)
		flags |= LM_OBSERVE_FUNCTION_NAME_CUT;

	put32(w, kind);
	put32(w, address);
	put32(w, flags);
	put32(w, pc);
	put32(w, status);
	put32(w, t.length);
	for (uint32_t i = 0; i < t.length; i++)
		w->out[w->used + i] = (uint8_t)t.bytes[i];
	w->used += LM_OBSERVE_NAME_BYTES; /* the rest of the name field stays clear */
}

/* Counts: the counter block's words, raw, A 146 to A 214. */
static void
counts_part(reader_t *r, writer_t *w)
{
	for (uint32_t a = A_COUNTER_FIRST; a <= A_COUNTER_LAST; a++)
		put32(w, a_word(r, a));
}

static bool
is_nil(const reader_t *r, uint32_t word)
{
	return WORD_NO_CDR(word) == WORD_NO_CDR(a_word(r, LM_A_MEM_V_NIL));
}

/*
 * Collector: flags, generation, rows, then per region origin, length,
 * bits, free pointer and GC pointer (each the word's pointer field). The
 * rows end, and the part is cut, at the first region whose words cannot
 * all be read or that does not fit.
 */
static bool
collector_part(reader_t *r, writer_t *w)
{
	static const uint32_t tables[5] = {A_REGION_ORIGIN, A_REGION_LENGTH, A_REGION_BITS, A_REGION_FREE,
	                                   A_REGION_GC};
	uint32_t flags = 0, generation = 0, word;
	size_t rows_at;
	uint32_t rows = 0;
	bool cut = false;

	if (!is_nil(r, a_word(r, A_INHIBIT_SCAVENGING)))
		flags |= LM_OBSERVE_COLLECTOR_INHIBITED;
	if (!is_nil(r, a_word(r, A_GC_FLIP_READY)))
		flags |= LM_OBSERVE_COLLECTOR_FLIP_READY;
	if (virtual_word(r, a_word(r, A_SYSTEM_COMMUNICATION) + GENERATION_INDEX, &word) == WHERE_OK &&
	    lm_q_data_type(word) == LM_DTP_FIX) {
		flags |= LM_OBSERVE_COLLECTOR_GENERATION;
		generation = lm_q_pointer(word);
	}
	put32(w, flags);
	put32(w, generation);
	rows_at = w->used;
	put32(w, 0);
	for (uint32_t region = 0; region < LM_OBSERVE_REGIONS; region++) {
		uint32_t row[5];
		bool read = room(w) >= REGION_ROW_BYTES;

		for (uint32_t i = 0; read && i < 5u; i++)
			read = virtual_word(r, a_word(r, tables[i]) + region, &row[i]) == WHERE_OK;
		if (!read) {
			cut = true;
			break;
		}
		for (uint32_t i = 0; i < 5u; i++)
			put32(w, lm_q_pointer(row[i]));
		rows++;
	}
	put32_at(w->out, rows_at, rows);
	return cut;
}

/*
 * Macro registers, facts of the macro machine at a boundary (note
 * section 3): LC, interrupt control, PDL pointer, M-AP, M-INST-BUFFER,
 * M-FLAGS, A-QCSTKG, and the frame's virtual address from M-AP.
 */
static void
macro_part(reader_t *r, const lm_cadr_microload_t *record, writer_t *w)
{
	uint32_t ap = m_word(r, record->m_ap);
	uint32_t base = a_word(r, record->a_pdl_virtual_address);
	uint32_t head = a_word(r, record->a_pdl_head);

	put32(w, r->m->lc);
	put32(w, r->m->interrupt_control);
	put32(w, r->m->pdl_pointer);
	put32(w, ap);
	put32(w, m_word(r, record->m_inst_buffer));
	put32(w, m_word(r, M_FLAGS));
	put32(w, a_word(r, A_QCSTKG));
	put32(w, WORD_ADDRESS(base + ((ap - head) & LM_CADR_INDEX_MASK(LM_CADR_PDL_BUFFER_INDEX_BITS))));
}

/*
 * Processor registers, valid at any stop: upc, LC, interrupt control, PDL
 * pointer and index, SPC pointer, VMA, MD, Q, then the SPC stack.
 */
static void
processor_part(const reader_t *r, writer_t *w)
{
	const lm_cadr_t *m = r->m;

	put32(w, m->upc);
	put32(w, m->lc);
	put32(w, m->interrupt_control);
	put32(w, m->pdl_pointer);
	put32(w, m->pdl_index);
	put32(w, m->spc_pointer);
	put32(w, m->vma);
	put32(w, m->md);
	put32(w, m->q);
	for (uint32_t i = 0; i < LM_CADR_SPC_STACK_WORDS; i++)
		put32(w, m->spc[i]);
}

/* The body sizes a part needs before it is begun: the whole body, or the Collector's head. */
static const uint32_t part_bytes[LM_OBSERVE_PART_COUNT] = {FUNCTION_BYTES, COUNTS_BYTES, COLLECTOR_BYTES,
                                                           MACRO_BYTES, PROCESSOR_BYTES};

size_t
lm_observe(const lm_cadr_t *m, const lm_cadr_physical_t *physical, uint32_t parts, uint8_t *out,
           size_t capacity)
{
	if (out == NULL || capacity < LM_OBSERVE_HEAD_BYTES)
		return 0;
	for (size_t i = 0; i < capacity; i++)
		out[i] = 0;

	/* Macro-level parts need a boundary; the A-memory addresses need the record. */
	const lm_cadr_microload_t *boundary = lm_cadr_boundary_held(m);
	const lm_cadr_microload_t *held = lm_cadr_fetch_held(m->fetch);
	reader_t r = {.m = m, .physical = physical, .memory_words = physical->frames * LM_CADR_PAGE_WORDS};
	writer_t w = {.out = out, .capacity = capacity, .used = LM_OBSERVE_HEAD_BYTES};
	uint32_t present = 0, cut = 0;
	const bool valid[LM_OBSERVE_PART_COUNT] = {boundary != NULL, held != NULL, boundary != NULL,
	                                           boundary != NULL, true};

	check_page_hash_table(&r);
	for (uint32_t part = 0; part < LM_OBSERVE_PART_COUNT; part++) {
		uint32_t bit = UINT32_C(1) << part;

		if ((parts & bit) == 0 || !valid[part])
			continue;
		if (room(&w) < LM_OBSERVE_SECTION_BYTES + part_bytes[part]) {
			cut |= bit;
			continue;
		}

		size_t section = w.used;

		put32(&w, part);
		put32(&w, 0);
		switch (bit) {
		case LM_OBSERVE_FUNCTION:
			function_part(&r, boundary, &w);
			break;
		case LM_OBSERVE_COUNTS:
			counts_part(&r, &w);
			break;
		case LM_OBSERVE_COLLECTOR:
			if (collector_part(&r, &w))
				cut |= bit;
			break;
		case LM_OBSERVE_MACRO_REGISTERS:
			macro_part(&r, boundary, &w);
			break;
		case LM_OBSERVE_PROCESSOR_REGISTERS:
			processor_part(&r, &w);
			break;
		default:
			break;
		}
		put32_at(out, section + 4u, (uint32_t)(w.used - section - LM_OBSERVE_SECTION_BYTES));
		present |= bit;
	}
	put32_at(out, 0, (uint32_t)w.used);
	put32_at(out, 4, present);
	put32_at(out, 8, cut);
	put32_at(out, 12, r.probes);
	return w.used;
}

uint32_t
lm_observe_micro_pc(const lm_cadr_t *m)
{
	return (m->upc & LM_CADR_INDEX_MASK(LM_CADR_CONTROL_STORE_INDEX_BITS)) |
	       (lm_cadr_fetch_from_prom(m->fetch) ? UINT32_C(1) << 14 : 0);
}
