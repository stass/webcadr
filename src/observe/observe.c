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
#include "lm/fef.h"
#include "lm/fef_layout.h"
#include "lm/objects.h"
#include "lm/objects_table.h"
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
#define A_REGION_LIST_THREAD 0402u
#define A_AREA_NAME          0403u
#define GENERATION_INDEX     9u /* %GC-GENERATION-NUMBER in the communication area; provisional (I8) */
#define M_FLAGS              026u
#define COUNTER_WORDS        (A_COUNTER_LAST - A_COUNTER_FIRST + 1u)

/* The page hash table (note section 1): word 1 valid bit 6, virtual page 23-8; word 2 frame 13-0. */
#define PHT_VALID(w1)  (((w1) >> 6) & 1u)
#define PHT_VPAGE(w1)  (((w1) >> 8) & 0177777u)
#define PHT_FRAME(w2)  ((w2) & 037777u)
#define PHT_DUMMY      0177777u
/* Note section 4: word 1 bit 5 modified; word 2 bits 22-20 the map status, 4 read/write modified. */
#define PHT_MODIFIED(w1)    (((w1) >> 5) & 1u)
#define PHT_MAP_STATUS(w2)  (((w2) >> 20) & 07u)
#define MAP_STATUS_MODIFIED 4u
/* A Frames row keeps word 1's bits 23-8, 6 and 4-0 (lm/observe.h). */
#define FRAME_ROW_BITS UINT32_C(0x00ffff5f)
/*
 * Note section 4a: a region chain ends at a negative fixnum whose
 * pointer's low 24 bits are the area number; the area tables have 400
 * (256 decimal) entries; REGION-BITS bits 12-9 are the space type, 0 a
 * free region slot.
 */
#define CHAIN_AREA(p)    ((p) & 077777777u)
#define AREAS            0400u
#define SPACE_TYPE(bits) (((bits) >> 9) & 017u)
#define SPACE_FREE       0u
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
#define FRAMES_BYTES     4u
#define AREAS_BYTES      (2u * 4u)
#define AREA_ROW_BYTES   (4u * 4u + LM_OBSERVE_NAME_BYTES)
#define LISTING_BYTES    (8u * 4u + LM_OBSERVE_NAME_BYTES)
#define LISTING_ROW_HEAD (3u * 4u)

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
	uint32_t limit; /* searches stop at this many probes: the call's budget, or a reading's own bound below it */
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
 * call's budget, no probe is made past the reader's limit, and one search
 * makes at most LM_OBSERVE_PROBE_CAP.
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

		if (r->probes >= r->limit)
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

/* Whether the call's probes are spent, so a read that failed may have failed for want of them. */
static bool
budget_spent(const reader_t *r)
{
	return r->probes >= LM_OBSERVE_PROBE_BUDGET;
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

/* A name's status for a reading that ended at where; a text that is not the name is cleared. */
static lm_observe_name_t
name_status(where_t where, text_t *t)
{
	if (where == WHERE_OK)
		return LM_OBSERVE_NAME_TEXT;
	*t = (text_t){.length = 0};
	return where == WHERE_NOT_RESIDENT ? LM_OBSERVE_NAME_NOT_RESIDENT : LM_OBSERVE_NAME_ABSENT;
}

/* A name's fields: its status, its length, then its LM_OBSERVE_NAME_BYTES bytes, the unused ones clear. */
static void
put_name(writer_t *w, lm_observe_name_t status, const text_t *t)
{
	put32(w, status);
	put32(w, t->length);
	for (uint32_t i = 0; i < t->length; i++)
		w->out[w->used + i] = (uint8_t)t->bytes[i];
	w->used += LM_OBSERVE_NAME_BYTES; /* the rest of the name field stays clear */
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
		status = name_status(where, &t);
	}
	if (t.cut)
		flags |= LM_OBSERVE_FUNCTION_NAME_CUT;

	put32(w, kind);
	put32(w, address);
	put32(w, flags);
	put32(w, pc);
	put_name(w, status, &t);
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
 * Frames: rows, then a row per physical frame from frame 0 (lm/observe.h
 * LM_OBSERVE_FRAME_*), from one pass over the page hash table rather than
 * a search per frame (the frame's own table word is provisional, 3.6).
 * lm_observe charges the pass to the budget, a probe an entry, before it
 * begins. An entry naming a frame past the rows is skipped; of two naming
 * one frame, the later stands. The rows end at what fits, and the part is
 * cut there, or where an entry lies in a frame a partial image does not
 * record.
 */
static bool
frames_part(reader_t *r, writer_t *w)
{
	size_t fit = (room(w) - FRAMES_BYTES) / 4u;
	uint32_t frames = r->physical->frames;
	uint32_t rows = frames <= fit ? frames : (uint32_t)fit;
	bool cut = rows < frames;
	size_t at;

	put32(w, rows);
	at = w->used;
	w->used += (size_t)rows * 4u; /* cleared: a frame no entry names */
	r->probes += r->pht_limit / 2u;
	for (uint32_t i = 0; i < r->pht_limit; i += 2u) {
		uint32_t w1, w2 = 0;

		if (physical_word(r, r->pht_base + i, &w1) != WHERE_OK ||
		    (PHT_VALID(w1) && physical_word(r, r->pht_base + i + 1u, &w2) != WHERE_OK)) {
			cut = true;
			continue;
		}
		if (!PHT_VALID(w1) || PHT_FRAME(w2) >= rows)
			continue;

		bool dirty = PHT_MODIFIED(w1) || PHT_MAP_STATUS(w2) == MAP_STATUS_MODIFIED;

		put32_at(w->out, at + 4u * PHT_FRAME(w2), (w1 & FRAME_ROW_BITS) | (dirty ? LM_OBSERVE_FRAME_DIRTY : 0));
	}
	return cut;
}

/*
 * The area each region's chain ends in (note section 4a), into area_of
 * for the regions below rows and those their chains pass. A live
 * region's REGION-LIST-THREAD word (A 402) is a fixnum: the next region
 * of its area's chain, or at the chain's end a negative fixnum, the most
 * negative + the area number. Each region is walked once: a walk that
 * reaches a resolved region takes its answer. A walk ends unknown at a
 * word that cannot be read or is not a fixnum, a free region (whose word
 * threads the free list, not an area), a region number past the tables,
 * an area number past them, or a region it has passed (a loop), and
 * every region it passed takes its answer. Returns whether a read failed
 * with the budget spent.
 */
static bool
region_areas(reader_t *r, uint32_t rows, uint32_t area_of[LM_OBSERVE_REGIONS])
{
	enum { UNSEEN, WALKING, RESOLVED } state[LM_OBSERVE_REGIONS] = {UNSEEN};
	uint32_t path[LM_OBSERVE_REGIONS];
	uint32_t thread = a_word(r, A_REGION_LIST_THREAD), bits = a_word(r, A_REGION_BITS);
	bool spent = false;

	for (uint32_t first = 0; first < rows; first++) {
		uint32_t n = 0, region = first, area = LM_OBSERVE_AREA_UNKNOWN;

		while (state[region] == UNSEEN) {
			uint32_t word, kind;

			state[region] = WALKING;
			path[n++] = region;
			if (virtual_word(r, bits + region, &kind) != WHERE_OK ||
			    virtual_word(r, thread + region, &word) != WHERE_OK) {
				spent |= budget_spent(r);
				break;
			}
			if (SPACE_TYPE(lm_q_pointer(kind)) == SPACE_FREE || lm_q_data_type(word) != LM_DTP_FIX)
				break;
			if (lm_q_fixnum_value(word) < 0) {
				if (CHAIN_AREA(lm_q_pointer(word)) < AREAS)
					area = CHAIN_AREA(lm_q_pointer(word));
				break;
			}
			if (lm_q_pointer(word) >= LM_OBSERVE_REGIONS)
				break;
			region = lm_q_pointer(word);
		}
		/* Every break leaves region WALKING; the loop ends otherwise only at a region walked before. */
		if (state[region] == RESOLVED)
			area = area_of[region];
		for (uint32_t i = 0; i < n; i++) {
			state[path[i]] = RESOLVED;
			area_of[path[i]] = area;
		}
	}
	return spent;
}

/*
 * Areas: rows, then each region's area number from region 0
 * (LM_OBSERVE_AREA_UNKNOWN where its chain could not be followed); then
 * the number of area rows, then for each area the rows name, in the order
 * they first name it, its number, flags (LM_OBSERVE_AREA_NAME_CUT), name
 * status, name length and the name's bytes. The name is the AREA-NAME
 * word (A 403) at the area's number, a symbol; region_areas gives only
 * numbers below AREAS, so the word is within the table. The rows end at what fits;
 * the part is cut there, at an area row that does not fit, or where a
 * read failed with the budget spent.
 */
static bool
areas_part(reader_t *r, writer_t *w)
{
	uint32_t area_of[LM_OBSERVE_REGIONS], areas[LM_OBSERVE_REGIONS];
	size_t fit = (room(w) - AREAS_BYTES) / 4u;
	uint32_t rows = fit < LM_OBSERVE_REGIONS ? (uint32_t)fit : LM_OBSERVE_REGIONS;
	uint32_t count = 0, named = 0;
	bool cut = rows < LM_OBSERVE_REGIONS;
	size_t named_at;

	cut |= region_areas(r, rows, area_of);
	put32(w, rows);
	for (uint32_t i = 0; i < rows; i++) {
		uint32_t k = 0;

		put32(w, area_of[i]);
		while (k < count && areas[k] != area_of[i])
			k++;
		if (k == count && area_of[i] != LM_OBSERVE_AREA_UNKNOWN)
			areas[count++] = area_of[i];
	}
	named_at = w->used;
	put32(w, 0);
	for (; named < count; named++) {
		text_t t = {.length = 0};
		uint32_t word;
		where_t where;

		if (room(w) < AREA_ROW_BYTES) {
			cut = true;
			break;
		}
		where = virtual_word(r, a_word(r, A_AREA_NAME) + areas[named], &word);
		if (where == WHERE_OK)
			where = lm_q_data_type(word) == LM_DTP_SYMBOL ? symbol_name(r, word, &t) : WHERE_UNAVAILABLE;
		if (where != WHERE_OK && budget_spent(r))
			cut = true;

		lm_observe_name_t status = name_status(where, &t);

		put32(w, areas[named]);
		put32(w, t.cut ? LM_OBSERVE_AREA_NAME_CUT : 0);
		put_name(w, status, &t);
	}
	put32_at(w->out, named_at, named);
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

/*
 * One walk of the Listing part: where the rows go, how many there are and
 * whether one did not fit; the call's reader, and the reader the callee
 * names use, a copy of it with its own remembered pages and limit, with the
 * probes the names have spent.
 */
typedef struct listing_walk {
	writer_t *w;
	uint32_t rows;
	bool cut;
	reader_t *r;
	reader_t names;
	uint32_t name_probes;
} listing_walk_t;

/*
 * The Listing part's namer (lm_fef_namer_t; 3.3). It names an operand
 * whose word is an external-value-cell pointer to a symbol's function
 * cell, word 2: the symbol is two words before it, and symbol_name reads
 * its print name, refusing a word 0 that is not a symbol header. Any other
 * word, a name not read and one longer than `size` get no name (0).
 *
 * The names read through their own copy of the reader, so they never
 * disturb the pages the rows remember or the rows' limit. Its probes are
 * charged to the call, and its limit is the call's budget or the names'
 * own, LM_OBSERVE_LISTING_NAME_PROBES for the listing, whichever is less.
 */
static size_t
callee_name(void *ctx, lm_q_t word, char *name, size_t size)
{
	listing_walk_t *l = ctx;
	reader_t *n = &l->names;
	const uint32_t cell = WORD_ADDRESS(word);
	const uint32_t start = l->r->probes;
	const uint32_t room = start < l->r->limit ? l->r->limit - start : 0;
	const uint32_t left =
	    l->name_probes < LM_OBSERVE_LISTING_NAME_PROBES ? LM_OBSERVE_LISTING_NAME_PROBES - l->name_probes : 0;
	text_t t = {.length = 0};
	where_t where;

	if (lm_q_data_type(word) != LM_DTP_EXTERNAL_VALUE_CELL_POINTER || cell < LM_OBJ_SYMBOL_FUNCTION_WORD ||
	    left == 0)
		return 0;
	n->probes = start;
	n->limit = start + (left < room ? left : room);
	where = symbol_name(n, lm_q_make(LM_CDR_NORMAL, LM_DTP_SYMBOL, cell - LM_OBJ_SYMBOL_FUNCTION_WORD), &t);
	l->name_probes += n->probes - start;
	l->r->probes = n->probes;
	if (where != WHERE_OK || t.cut || t.length > size)
		return 0;
	for (uint32_t i = 0; i < t.length; i++)
		name[i] = t.bytes[i];
	return t.length;
}

/*
 * A Listing row: the PC, the PC after the instruction, the line's length,
 * then its bytes, printable and padded with zeros to a whole word. Stops the
 * walk, and marks it cut, at a row that does not fit or one past
 * LM_OBSERVE_LISTING_LINES.
 */
static int
listing_row(void *ctx, uint32_t pc, uint32_t next, const char *line)
{
	listing_walk_t *l = ctx;
	writer_t *w = l->w;
	size_t length = 0;

	while (line[length] != '\0')
		length++;
	size_t bytes = LISTING_ROW_HEAD + ((length + 3u) & ~(size_t)3u);

	if (l->rows == LM_OBSERVE_LISTING_LINES || room(w) < bytes) {
		l->cut = true;
		return 1;
	}
	put32(w, pc);
	put32(w, next);
	put32(w, (uint32_t)length);
	for (size_t i = 0; i < length; i++) {
		uint8_t c = (uint8_t)line[i];

		w->out[w->used + i] = c >= 040u && c < 0177u ? c : (uint8_t)'?';
	}
	w->used += bytes - LISTING_ROW_HEAD; /* the padding stays clear */
	l->rows++;
	return 0;
}

/* How the walk ended, from lm_fef_open's answer or, once it opened the FEF, lm_fef_disassemble's. */
static lm_observe_listing_end_t
listing_end(lm_fef_error_t error, bool opened)
{
	switch (error) {
	case LM_FEF_OK:
	case LM_FEF_ESTOPPED: /* only listing_row stops the walk, and it marks the part cut */
		return LM_OBSERVE_LISTING_COMPLETE;
	case LM_FEF_ETRUNCATED:
		return LM_OBSERVE_LISTING_TRUNCATED;
	case LM_FEF_EREAD:
		return LM_OBSERVE_LISTING_NOT_READ;
	default:
		return opened ? LM_OBSERVE_LISTING_NOT_READ : LM_OBSERVE_LISTING_NOT_FEF;
	}
}

/*
 * Listing: the selected address, flags (LM_OBSERVE_LISTING_NAME_CUT), how
 * the walk ended (lm_observe_listing_end_t), the start and limit PCs, the
 * FEF's name status, length and bytes, the number of rows, then a row per
 * instruction from the start PC (listing_row), each line as
 * lm_fef_format_line writes it with callee_name. Every word is read through
 * this call's budgeted reader, so the rows of a FEF partly paged out end
 * where its first unreadable halfword lies, and nothing is fetched. Returns
 * whether the rows were cut.
 */
static bool
listing_part(reader_t *r, uint32_t selected, writer_t *w)
{
	name_reader_t n = {.r = r, .where = WHERE_OK};
	lm_fef_t fef;
	lm_fef_error_t error = lm_fef_open((lm_word_reader_t){.read = name_read, .ctx = &n}, selected, &fef);
	const bool opened = error == LM_FEF_OK;
	writer_t head = *w;
	listing_walk_t walk = {.w = w, .r = r, .names = *r};
	const lm_fef_namer_t namer = {.name = callee_name, .ctx = &walk};
	lm_observe_name_t status = LM_OBSERVE_NAME_ABSENT;
	text_t t = {.length = 0};

	w->used += LISTING_BYTES; /* the head is written once the rows are known */
	if (opened) {
		status = name_status(name_of(r, fef.name, 0, &t), &t);
		error = lm_fef_disassemble(&fef, &namer, listing_row, &walk);
	}

	put32(&head, selected);
	put32(&head, t.cut ? LM_OBSERVE_LISTING_NAME_CUT : 0);
	put32(&head, listing_end(error, opened));
	put32(&head, opened ? fef.start_pc : 0);
	put32(&head, opened ? fef.limit_pc : 0);
	put_name(&head, status, &t);
	put32(&head, walk.rows);
	return walk.cut;
}

/* The body sizes a part needs before it is begun: the whole body, or the head of one with rows. */
static const uint32_t part_bytes[LM_OBSERVE_PART_COUNT] = {
	FUNCTION_BYTES, COUNTS_BYTES, COLLECTOR_BYTES, MACRO_BYTES, PROCESSOR_BYTES, FRAMES_BYTES, AREAS_BYTES, LISTING_BYTES};

size_t
lm_observe(const lm_cadr_t *m, const lm_cadr_physical_t *physical, uint32_t parts, uint32_t selected,
           uint8_t *out, size_t capacity)
{
	if (out == NULL || capacity < LM_OBSERVE_HEAD_BYTES)
		return 0;
	for (size_t i = 0; i < capacity; i++)
		out[i] = 0;

	/* Macro-level parts need a boundary; the A-memory addresses need the record. */
	const lm_cadr_microload_t *boundary = lm_cadr_boundary_held(m);
	const lm_cadr_microload_t *held = lm_cadr_fetch_held(m->fetch);
	reader_t r = {.m = m,
	              .physical = physical,
	              .memory_words = physical->frames * LM_CADR_PAGE_WORDS,
	              .limit = LM_OBSERVE_PROBE_BUDGET};
	writer_t w = {.out = out, .capacity = capacity, .used = LM_OBSERVE_HEAD_BYTES};
	uint32_t present = 0, cut = 0;
	check_page_hash_table(&r);

	/* The Frames part also needs a page hash table that passes its checks, since it reads it whole. */
	const bool valid[LM_OBSERVE_PART_COUNT] = {
		[0] = boundary != NULL,                 /* Function */
		[1] = held != NULL,                     /* Counts */
		[2] = boundary != NULL,                 /* Collector */
		[3] = boundary != NULL,                 /* Macro registers */
		[4] = true,                             /* Processor registers */
		[5] = boundary != NULL && r.pht_usable, /* Frames */
		[6] = boundary != NULL,                 /* Areas */
		[7] = boundary != NULL,                 /* Listing */
	};

	for (uint32_t part = 0; part < LM_OBSERVE_PART_COUNT; part++) {
		uint32_t bit = UINT32_C(1) << part;

		if ((parts & bit) == 0 || !valid[part])
			continue;
		/* Not begun when it does not fit, or for the Frames part when the budget cannot pay its pass. */
		if (room(&w) < LM_OBSERVE_SECTION_BYTES + part_bytes[part] ||
		    (bit == LM_OBSERVE_FRAMES && LM_OBSERVE_PROBE_BUDGET - r.probes < r.pht_limit / 2u)) {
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
		case LM_OBSERVE_FRAMES:
			if (frames_part(&r, &w))
				cut |= bit;
			break;
		case LM_OBSERVE_AREAS:
			if (areas_part(&r, &w))
				cut |= bit;
			break;
		case LM_OBSERVE_LISTING:
			if (listing_part(&r, selected, &w))
				cut |= bit;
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
