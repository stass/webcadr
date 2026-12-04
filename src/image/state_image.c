/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The state image reader and writer, version 3 (lm/state_image.h,
 * docs/state-contract.md 2 to 4). The reader's order is the contract's:
 * framing, the digest, then each section in file order; within a section
 * its length, R1 and W1 on its fixed fields from the generated tables,
 * its own rules, then its elements or records. No field is used as a
 * length, count or offset before the rule that bounds it has passed, and
 * every sum of fields is formed in 64 bits after its operands are bounded.
 */

#include "lm/state_image.h"

#define SECTION_HEADER_BYTES LM_STATE_SECTION_SIZE
#define RECORD_BYTES LM_STATE_FRAME_SIZE

_Static_assert(LM_STATE_FRAME_SIZE == LM_STATE_BLOCK_SIZE, "frame and block records differ in size");
_Static_assert(LM_STATE_IMAGE_FIXED_BYTES == LM_STATE_HEADER_SIZE + 11u * LM_STATE_SECTION_SIZE +
    LM_STATE_IDNT_SIZE + LM_STATE_CPU_SIZE + LM_STATE_AMEM_SIZE + LM_STATE_PDLB_SIZE +
    LM_STATE_MAPS_SIZE + LM_STATE_IMEM_SIZE + LM_STATE_DMEM_SIZE + LM_STATE_PMEM_SIZE +
    LM_STATE_DISK_SIZE + LM_STATE_END_SIZE, "the fixed size of section 2");
_Static_assert(LM_STATE_FRAME_WORDS == LM_CADR_PAGE_WORDS, "a frame is a page");

#ifdef LM_STATE_SEEDED
lm_state_rule_t lm_state_seed_skip;
bool lm_state_seed_drop_md;
#define BROKEN(rule, cond) ((rule) != lm_state_seed_skip && (cond))
#define WRITTEN_MD(m) (lm_state_seed_drop_md ? 0u : (m)->md)
#else
#define BROKEN(rule, cond) (cond)
#define WRITTEN_MD(m) ((m)->md)
#endif

/* Every rule is checked here, so a seeded build can leave out any one. */
#define REJECT_IF(rule, cond) \
	do { \
		if (BROKEN(LM_STATE_##rule, (cond))) \
			return LM_STATE_##rule; \
	} while (0)

#define TRY(expr) \
	do { \
		lm_state_rule_t e_ = (expr); \
		if (e_ != LM_STATE_OK) \
			return e_; \
	} while (0)

static const char *const rule_names[LM_STATE_RULES] = {
	"OK", "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11",
	"F12", "D1", "L1", "L2", "R1", "W1", "I1", "I2", "I3", "I4", "I5", "C1",
	"C2", "C3", "C4", "M1", "M2", "P1", "P2", "P3", "P4", "P5", "P6", "K1",
	"K2", "K3", "K4", "K5", "K6", "V1", "V2", "V3", "V4", "ESPACE", "ESOURCE",
	"prom-other", "imem-missing", "imem-other", "dmem-missing", "dmem-other",
	"frames-other", "disk-other", "overlay-generation", "overlay-capacity",
	"overlay-not-empty", "stopped",
};

const char *
lm_state_rule_name(lm_state_rule_t rule)
{
	return (unsigned)rule < LM_STATE_RULES ? rule_names[rule] : "?";
}

/* Byte helpers: the core builds freestanding, without string.h. */
static bool
same(const void *a, const void *b, uint64_t n)
{
	const uint8_t *x = a, *y = b;
	uint8_t diff = 0;

	for (uint64_t i = 0; i < n; i++)
		diff |= (uint8_t)(x[i] ^ y[i]);
	return diff == 0;
}

static void
copy(void *dst, const void *src, uint64_t n)
{
	uint8_t *d = dst;
	const uint8_t *s = src;

	for (uint64_t i = 0; i < n; i++)
		d[i] = s[i];
}

static void
zero(void *dst, uint64_t n)
{
	uint8_t *d = dst;

	for (uint64_t i = 0; i < n; i++)
		d[i] = 0;
}

static uint64_t
get(const uint8_t *p, uint32_t size)
{
	uint64_t v = 0;

	for (uint32_t i = size; i-- > 0;)
		v = (v << 8) | p[i];
	return v;
}

static uint32_t get32(const uint8_t *p) { return (uint32_t)get(p, 4); }
static uint64_t get64(const uint8_t *p) { return get(p, 8); }

static void
put(uint8_t *p, uint64_t v, uint32_t size)
{
	for (uint32_t i = 0; i < size; i++)
		p[i] = (uint8_t)(v >> (8 * i));
}

uint64_t
lm_state_image_max(uint32_t frames, uint32_t disk_blocks)
{
	return LM_STATE_IMAGE_FIXED_BYTES +
	    (uint64_t)RECORD_BYTES * ((uint64_t)frames + disk_blocks) +
	    LM_STATE_DEVS_BYTES;
}

static bool
all_zero(const uint8_t *p, uint64_t n)
{
	uint8_t any = 0;

	for (uint64_t i = 0; i < n; i++)
		any |= p[i];
	return any == 0;
}

/* ---- Framing (4.1) and digest (4.2) ---- */

/* The section a header names if the order allows it after expect, else -1. */
static int
next_section(uint32_t expect, const uint8_t *tag)
{
	for (uint32_t s = expect; s < LM_STATE_SECTIONS; s++) {
		if (same(tag, lm_state_sections[s].tag, 4))
			return (int)s;
		if (!lm_state_sections[s].optional)
			return -1;
	}
	return -1;
}

static lm_state_rule_t
framing(const uint8_t *b, size_t size, const lm_state_bounds_t *bounds,
    lm_state_view_t *v, uint64_t *end_header)
{
	uint64_t max = lm_state_image_max(bounds->frames, bounds->disk_blocks);
	uint64_t file, at = LM_STATE_HEADER_SIZE;
	uint32_t count, expect = 0;

	REJECT_IF(F1, size < LM_STATE_HEADER_SIZE);
	file = get64(b + LM_STATE_HEADER_SIZE_AT);
	if (bounds->limit < max)
		max = bounds->limit;
	REJECT_IF(F2, file > max);
	REJECT_IF(F1, file != size);
	REJECT_IF(F3, !same(b + LM_STATE_HEADER_MAGIC_AT, "LMSTATE", 8));
	REJECT_IF(F4, get32(b + LM_STATE_HEADER_VERSION_AT) != LM_STATE_IMAGE_VERSION);
	REJECT_IF(F5, get64(b + LM_STATE_HEADER_RESERVED_AT) != 0);
	count = get32(b + LM_STATE_HEADER_COUNT_AT);
	REJECT_IF(F6, count < LM_STATE_SECTIONS - 2 || count > LM_STATE_SECTIONS);
	for (uint32_t i = 0; i < count; i++) {
		const uint8_t *h = b + at;
		uint64_t length;
		int s;

		REJECT_IF(F7, size - at < SECTION_HEADER_BYTES);
		length = get64(h + LM_STATE_SECTION_LENGTH_AT);
		REJECT_IF(F7, length > size - at - SECTION_HEADER_BYTES);
		REJECT_IF(F8, length % 8 != 0);
		REJECT_IF(F9, get32(h + LM_STATE_SECTION_RESERVED_AT) != 0);
		s = next_section(expect, h + LM_STATE_SECTION_TAG_AT);
		REJECT_IF(F10, s < 0);
		REJECT_IF(F10, (s == (int)LM_STATE_SECTION_END) != (i == count - 1));
		v->payload[s] = h + SECTION_HEADER_BYTES;
		v->length[s] = length;
		*end_header = at; /* the last section's, END's, once the loop ends */
		expect = (uint32_t)s + 1;
		at += SECTION_HEADER_BYTES + length;
	}
	REJECT_IF(F11, v->length[LM_STATE_SECTION_END] != LM_STATE_END_SIZE);
	REJECT_IF(F12, at != size);
	return LM_STATE_OK;
}

static lm_state_rule_t
digest(const uint8_t *b, uint64_t end_header, const uint8_t *end)
{
	uint8_t sum[LM_SHA256_BYTES];

	lm_sha256(b, (size_t)end_header, sum);
	REJECT_IF(D1, !same(sum, end + LM_STATE_END_SHA256_AT, LM_SHA256_BYTES));
	return LM_STATE_OK;
}

/* ---- Section contents (4.3) ---- */

/* R1 and W1 over a layout's fields at p. */
static lm_state_rule_t
fields(const uint8_t *p, const lm_state_field_t *f, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++) {
		if (f[i].kind == LM_STATE_RESERVED)
			REJECT_IF(R1, !all_zero(p + f[i].offset, (uint64_t)f[i].size * f[i].count));
		if (f[i].kind != LM_STATE_VALUE)
			continue;
		for (uint32_t e = 0; e < f[i].count; e++)
			REJECT_IF(W1, (get(p + f[i].offset + e * f[i].size, f[i].size) & ~f[i].mask) != 0);
	}
	return LM_STATE_OK;
}

/* L1 or L2, then R1 and W1 on the section's fixed fields. */
static lm_state_rule_t
fixed(const lm_state_view_t *v, uint32_t s)
{
	const lm_state_section_layout_t *l = &lm_state_sections[s];

	if (l->variable)
		REJECT_IF(L2, v->length[s] < l->bytes);
	else
		REJECT_IF(L1, v->length[s] != l->bytes);
	return l->fields ? fields(v->payload[s], l->fields, l->nfields) : LM_STATE_OK;
}

/* 1 to 4 printable characters, then NULs. */
static bool
partition_name(const uint8_t *name)
{
	uint32_t n = 0;

	while (n < LM_STATE_NAME_BYTES && name[n] >= 32 && name[n] <= 126)
		n++;
	return n > 0 && all_zero(name + n, LM_STATE_NAME_BYTES - n);
}

static lm_state_rule_t
partition(const uint8_t *p, uint32_t name, uint32_t first, uint32_t length, uint32_t disk_blocks)
{
	REJECT_IF(I4, !partition_name(p + name));
	REJECT_IF(I4, (uint64_t)get32(p + first) + get32(p + length) > disk_blocks);
	return LM_STATE_OK;
}

static lm_state_rule_t
identity(const lm_state_view_t *v)
{
	static const uint8_t profile[16] = { '1', '0', '0' };
	const uint8_t *p = v->payload[LM_STATE_SECTION_IDNT];
	uint32_t blocks;

	TRY(fixed(v, LM_STATE_SECTION_IDNT));
	REJECT_IF(I1, !same(p + LM_STATE_IDNT_PROFILE_AT, profile, sizeof profile));
	REJECT_IF(I2, get32(p + LM_STATE_IDNT_BLOCK_BYTES_AT) != LM_STATE_BLOCK_BYTES);
	blocks = get32(p + LM_STATE_IDNT_DISK_BLOCKS_AT);
	REJECT_IF(I3, blocks == 0 || blocks > LM_STATE_MAX_DISK_BLOCKS);
	TRY(partition(p, LM_STATE_IDNT_BAND_NAME_AT, LM_STATE_IDNT_BAND_FIRST_AT,
	    LM_STATE_IDNT_BAND_LENGTH_AT, blocks));
	TRY(partition(p, LM_STATE_IDNT_MICROLOAD_NAME_AT, LM_STATE_IDNT_MICROLOAD_FIRST_AT,
	    LM_STATE_IDNT_MICROLOAD_LENGTH_AT, blocks));
	REJECT_IF(I5, !same(p + LM_STATE_IDNT_PROM_SHA256_AT, lm_cadr_prom_sha256, LM_SHA256_BYTES));
	return LM_STATE_OK;
}

#define CPU_BIT_INHIBIT 0u
#define CPU_BIT_NEED_FETCH 1u
#define CPU_BIT_HALT 2u
#define CPU_BIT_PAGE_FAULT 3u
#define CPU_BIT_ADVANCE_DUE 4u
#define CPU_BIT_CS_WRITE_DUE 5u
#define CPU_BIT_PROM_DISABLE_DUE 6u
#define CPU_FLAG_PARTIAL 1u

static uint64_t cpu64(const uint8_t *p, uint32_t at) { return get64(p + at); }

static lm_state_rule_t
cpu(const lm_state_view_t *v)
{
	const uint8_t *p = v->payload[LM_STATE_SECTION_CPU];
	uint32_t bits, md_due;
	uint64_t tick, vtime;
	bool partial;

	TRY(fixed(v, LM_STATE_SECTION_CPU));
	md_due = p[LM_STATE_CPU_MD_DUE_AT];
	bits = get32(p + LM_STATE_CPU_BITS_AT);
	REJECT_IF(C1, md_due > 2);
	REJECT_IF(C2, md_due == 0 && get32(p + LM_STATE_CPU_MD_WORD_AT) != 0);
	REJECT_IF(C2, (bits >> CPU_BIT_CS_WRITE_DUE & 1u) == 0 &&
	    (get(p + LM_STATE_CPU_CS_ADDRESS_AT, 2) != 0 || cpu64(p, LM_STATE_CPU_CS_WORD_AT) != 0));
	tick = cpu64(p, LM_STATE_CPU_NEXT_TICK_AT);
	vtime = cpu64(p, LM_STATE_CPU_VTIME_AT);
	REJECT_IF(C3, tick == 0 || tick % LM_STATE_TICK_US != 0);
	REJECT_IF(C3, tick - LM_STATE_TICK_US > vtime);
	REJECT_IF(C4, cpu64(p, LM_STATE_CPU_STEPS_AT) >= LM_STATE_COUNT_LIMIT);
	REJECT_IF(C4, cpu64(p, LM_STATE_CPU_ICOUNT_AT) >= LM_STATE_COUNT_LIMIT);
	REJECT_IF(C4, vtime >= LM_STATE_COUNT_LIMIT);
	REJECT_IF(C4, cpu64(p, LM_STATE_CPU_TIMER_DUE_AT) >= LM_STATE_COUNT_LIMIT);
	REJECT_IF(C4, cpu64(p, LM_STATE_CPU_EVENTS_DELIVERED_AT) >= LM_STATE_COUNT_LIMIT);
	partial = (get32(p + LM_STATE_CPU_FLAGS_AT) & CPU_FLAG_PARTIAL) != 0;
	REJECT_IF(M1, !partial && (v->payload[LM_STATE_SECTION_IMEM] == NULL ||
	    v->payload[LM_STATE_SECTION_DMEM] == NULL));
	return LM_STATE_OK;
}

/* IMEM or DMEM: L1, W1 on each word, then M2 against IDNT's digest. */
static lm_state_rule_t
memory(const lm_state_view_t *v, uint32_t s, uint32_t digest_at)
{
	uint8_t sum[LM_SHA256_BYTES];

	if (v->payload[s] == NULL)
		return LM_STATE_OK;
	TRY(fixed(v, s));
	lm_sha256(v->payload[s], (size_t)v->length[s], sum);
	REJECT_IF(M2, !same(sum, v->payload[LM_STATE_SECTION_IDNT] + digest_at, LM_SHA256_BYTES));
	return LM_STATE_OK;
}

static lm_state_rule_t
pmem(const lm_state_view_t *v)
{
	const uint8_t *p = v->payload[LM_STATE_SECTION_PMEM];
	bool partial = lm_state_view_partial(v);
	uint32_t frames, recorded;
	uint64_t last = UINT64_MAX;

	TRY(fixed(v, LM_STATE_SECTION_PMEM));
	REJECT_IF(P1, get32(p + LM_STATE_PMEM_FRAME_WORDS_AT) != LM_STATE_FRAME_WORDS);
	frames = get32(p + LM_STATE_PMEM_FRAMES_AT);
	REJECT_IF(P2, frames == 0 || frames > LM_STATE_MAX_FRAMES);
	recorded = get32(p + LM_STATE_PMEM_RECORDED_AT);
	REJECT_IF(P3, v->length[LM_STATE_SECTION_PMEM] !=
	    LM_STATE_PMEM_SIZE + (uint64_t)RECORD_BYTES * recorded);
	for (uint32_t i = 0; i < recorded; i++) {
		const uint8_t *r = p + LM_STATE_PMEM_RECORDS + (uint64_t)RECORD_BYTES * i;
		uint32_t number = get32(r + LM_STATE_FRAME_NUMBER_AT);

		TRY(fields(r, lm_state_fields_frame, LM_STATE_FIELDS_FRAME));
		REJECT_IF(P4, last != UINT64_MAX && number <= last);
		REJECT_IF(P5, number >= frames);
		REJECT_IF(P6, !partial && all_zero(r + LM_STATE_FRAME_WORDS_AT, 4u * LM_STATE_FRAME_WORDS));
		last = number;
	}
	return LM_STATE_OK;
}

static lm_state_rule_t
disk(const lm_state_view_t *v)
{
	const uint8_t *p = v->payload[LM_STATE_SECTION_DISK];
	uint32_t blocks = get32(v->payload[LM_STATE_SECTION_IDNT] + LM_STATE_IDNT_DISK_BLOCKS_AT);
	bool partial = lm_state_view_partial(v), own;
	uint32_t recorded;
	uint64_t generation, last = UINT64_MAX;

	TRY(fixed(v, LM_STATE_SECTION_DISK));
	REJECT_IF(K1, get32(p + LM_STATE_DISK_BLOCK_BYTES_AT) != LM_STATE_BLOCK_BYTES);
	recorded = get32(p + LM_STATE_DISK_RECORDED_AT);
	REJECT_IF(K2, v->length[LM_STATE_SECTION_DISK] !=
	    LM_STATE_DISK_SIZE + (uint64_t)RECORD_BYTES * recorded);
	generation = get64(p + LM_STATE_DISK_GENERATION_AT);
	REJECT_IF(C4, generation >= LM_STATE_COUNT_LIMIT);
	own = all_zero(p + LM_STATE_DISK_OVERLAY_AT, LM_STATE_OVERLAY_BYTES);
	REJECT_IF(K5, own && !partial && generation < recorded);
	REJECT_IF(K6, !own && (recorded > 0 || partial));
	for (uint32_t i = 0; i < recorded; i++) {
		const uint8_t *r = p + LM_STATE_DISK_RECORDS + (uint64_t)RECORD_BYTES * i;
		uint32_t number = get32(r + LM_STATE_BLOCK_NUMBER_AT);

		TRY(fields(r, lm_state_fields_block, LM_STATE_FIELDS_BLOCK));
		REJECT_IF(K3, last != UINT64_MAX && number <= last);
		REJECT_IF(K4, number >= blocks);
		last = number;
	}
	return LM_STATE_OK;
}

#define DSKC_RESET 0x1u
#define DSKC_RESET_CLEARS 0x1eu /* flags 1-4 */
#define DSKC_CCW 0x8u
#define DSKC_NXM 0x10u
#define CHAO_RECEIVE_EMPTY 0x1u
#define CHAO_CSR_RECEIVE_DONE 0x8000u

/* The cross-field rules of device contract 2 and 2.1 on a block's fields f. */
static lm_state_rule_t
device_rules(const lm_state_devs_block_t *b, const uint8_t *f)
{
#define FIELD(tag, name) get32(f + 4u * LM_STATE_DEVS_##tag##_##name)
	if (same(b->tag, "DSKC", 4)) {
		uint32_t flags = FIELD(DSKC, FLAGS);
		bool reset = (flags & DSKC_RESET) != 0;

		REJECT_IF(V4, reset && (FIELD(DSKC, COMMAND) | FIELD(DSKC, CLP) | FIELD(DSKC, DISK_ADDRESS)) != 0);
		REJECT_IF(V4, reset && (flags & DSKC_RESET_CLEARS) != 0);
		REJECT_IF(V4, (flags & DSKC_CCW) != 0 && (flags & DSKC_NXM) == 0);
	} else if (same(b->tag, "CHAO", 4)) {
		uint32_t size = FIELD(CHAO, RECEIVE_SIZE), pointer = FIELD(CHAO, RECEIVE_POINTER);
		bool empty = (FIELD(CHAO, FLAGS) & CHAO_RECEIVE_EMPTY) != 0;

		REJECT_IF(V4, size != 0 && pointer > size);
		REJECT_IF(V4, size != 0 && (pointer == size) != empty);
		REJECT_IF(V4, size != 0 && (FIELD(CHAO, CSR) & CHAO_CSR_RECEIVE_DONE) == 0);
	}
#undef FIELD
	return LM_STATE_OK;
}

/* V2 at the block header, R1 and V3 on each field, then V4. */
static lm_state_rule_t
device_block(const uint8_t *p, uint64_t length, uint64_t *at, const lm_state_devs_block_t *b)
{
	const uint8_t *f;

	REJECT_IF(V2, length - *at < 8);
	REJECT_IF(V2, !same(p + *at, b->tag, 4));
	REJECT_IF(V2, get32(p + *at + 4) != 4u * b->field_words);
	REJECT_IF(V2, length - *at - 8 < 4u * b->field_words);
	f = p + *at + 8;
	for (uint32_t i = 0; i < b->nfields; i++) {
		const lm_state_devs_field_t *d = &lm_state_devs_fields[b->first + i];

		for (uint32_t e = 0; e < d->count; e++) {
			uint32_t w = get32(f + 4u * (d->word + e));

			REJECT_IF(R1, d->reserved && w != 0);
			REJECT_IF(V3, (w & ~d->mask) != 0);
		}
	}
	for (uint32_t i = 0; i < b->nfields; i++) {
		const lm_state_devs_field_t *d = &lm_state_devs_fields[b->first + i];

		REJECT_IF(V4, d->bounded && get32(f + 4u * d->word) > d->max);
	}
	TRY(device_rules(b, f));
	*at += 8u + 4u * b->field_words;
	return LM_STATE_OK;
}

static lm_state_rule_t
devs(const lm_state_view_t *v)
{
	const uint8_t *p = v->payload[LM_STATE_SECTION_DEVS];
	uint64_t length = v->length[LM_STATE_SECTION_DEVS], at = 8;

	TRY(fixed(v, LM_STATE_SECTION_DEVS));
	REJECT_IF(V1, get32(p) != LM_STATE_DEVS_VERSION || get32(p + 4) != 0);
	for (uint32_t i = 0; i < LM_STATE_DEVS_BLOCKS; i++)
		TRY(device_block(p, length, &at, &lm_state_devs_blocks[i]));
	REJECT_IF(V2, at != length);
	return LM_STATE_OK;
}

lm_state_rule_t
lm_state_image_read(const uint8_t *image, size_t size, const lm_state_bounds_t *bounds,
    lm_state_view_t *view)
{
	lm_state_view_t v = { 0 };
	uint64_t end_header = 0;

	TRY(framing(image, size, bounds, &v, &end_header));
	TRY(digest(image, end_header, v.payload[LM_STATE_SECTION_END]));
	TRY(identity(&v));
	TRY(cpu(&v));
	TRY(fixed(&v, LM_STATE_SECTION_AMEM));
	TRY(fixed(&v, LM_STATE_SECTION_PDLB));
	TRY(fixed(&v, LM_STATE_SECTION_MAPS));
	TRY(memory(&v, LM_STATE_SECTION_IMEM, LM_STATE_IDNT_IMEM_SHA256_AT));
	TRY(memory(&v, LM_STATE_SECTION_DMEM, LM_STATE_IDNT_DMEM_SHA256_AT));
	TRY(pmem(&v));
	TRY(disk(&v));
	TRY(devs(&v));
	*view = v;
	return LM_STATE_OK;
}

/* ---- The facts of a prefix (section 5) ---- */

/*
 * The framing rules over the sections up to PMEM, which must lie inside
 * the prefix b[0, size): every payload before PMEM whole, and PMEM's
 * section header and fixed part.
 */
static lm_state_rule_t
prefix_framing(const uint8_t *b, size_t size, uint64_t limit, lm_state_view_t *v)
{
	uint64_t max = lm_state_image_max(LM_STATE_MAX_FRAMES, LM_STATE_MAX_DISK_BLOCKS);
	uint64_t file, at = LM_STATE_HEADER_SIZE;
	uint32_t count, expect = 0;

	REJECT_IF(F1, size < LM_STATE_HEADER_SIZE);
	file = get64(b + LM_STATE_HEADER_SIZE_AT);
	if (limit < max)
		max = limit;
	REJECT_IF(F2, file > max);
	REJECT_IF(F1, size != (file < LM_STATE_PREFIX_BYTES ? file : LM_STATE_PREFIX_BYTES));
	REJECT_IF(F3, !same(b + LM_STATE_HEADER_MAGIC_AT, "LMSTATE", 8));
	REJECT_IF(F4, get32(b + LM_STATE_HEADER_VERSION_AT) != LM_STATE_IMAGE_VERSION);
	REJECT_IF(F5, get64(b + LM_STATE_HEADER_RESERVED_AT) != 0);
	count = get32(b + LM_STATE_HEADER_COUNT_AT);
	REJECT_IF(F6, count < LM_STATE_SECTIONS - 2 || count > LM_STATE_SECTIONS);
	/* PMEM is at most the ninth section and never optional: the loop reaches it or fails F10. */
	for (uint32_t i = 0; i < count; i++) {
		const uint8_t *h = b + at;
		uint64_t length;
		int s;

		REJECT_IF(F7, size - at < SECTION_HEADER_BYTES);
		length = get64(h + LM_STATE_SECTION_LENGTH_AT);
		/* size <= file, so the payload lies inside the file when it lies inside the prefix. */
		REJECT_IF(F7, length > file - at - SECTION_HEADER_BYTES);
		REJECT_IF(F8, length % 8 != 0);
		REJECT_IF(F9, get32(h + LM_STATE_SECTION_RESERVED_AT) != 0);
		s = next_section(expect, h + LM_STATE_SECTION_TAG_AT);
		REJECT_IF(F10, s < 0);
		v->payload[s] = h + SECTION_HEADER_BYTES;
		v->length[s] = length;
		if (s == (int)LM_STATE_SECTION_PMEM) {
			REJECT_IF(L2, length < LM_STATE_PMEM_SIZE);
			REJECT_IF(F7, size - at - SECTION_HEADER_BYTES < LM_STATE_PMEM_SIZE);
			return LM_STATE_OK;
		}
		REJECT_IF(F7, length > size - at - SECTION_HEADER_BYTES);
		expect = (uint32_t)s + 1;
		at += SECTION_HEADER_BYTES + length;
	}
	return LM_STATE_F10; /* unreachable: F6 leaves at least PMEM's place */
}

lm_state_rule_t
lm_state_facts(const uint8_t *prefix, size_t size, uint64_t limit, lm_state_facts_t *out)
{
	lm_state_view_t v = { 0 };
	const uint8_t *idnt, *pmem;
	uint32_t blocks, frames;

	TRY(prefix_framing(prefix, size, limit, &v));
	for (uint32_t s = 0; s < LM_STATE_SECTION_PMEM; s++)
		if (v.payload[s] != NULL)
			TRY(fixed(&v, s));
	TRY(fixed(&v, LM_STATE_SECTION_PMEM));
	idnt = v.payload[LM_STATE_SECTION_IDNT];
	REJECT_IF(I2, get32(idnt + LM_STATE_IDNT_BLOCK_BYTES_AT) != LM_STATE_BLOCK_BYTES);
	blocks = get32(idnt + LM_STATE_IDNT_DISK_BLOCKS_AT);
	REJECT_IF(I3, blocks == 0 || blocks > LM_STATE_MAX_DISK_BLOCKS);
	pmem = v.payload[LM_STATE_SECTION_PMEM];
	REJECT_IF(P1, get32(pmem + LM_STATE_PMEM_FRAME_WORDS_AT) != LM_STATE_FRAME_WORDS);
	frames = get32(pmem + LM_STATE_PMEM_FRAMES_AT);
	REJECT_IF(P2, frames == 0 || frames > LM_STATE_MAX_FRAMES);
	*out = (lm_state_facts_t){
		.file_size = get64(prefix + LM_STATE_HEADER_SIZE_AT),
		.frames = frames,
		.disk_blocks = blocks,
		.partial = lm_state_view_partial(&v),
		.imem = v.payload[LM_STATE_SECTION_IMEM] != NULL,
		.dmem = v.payload[LM_STATE_SECTION_DMEM] != NULL,
	};
	return LM_STATE_OK;
}

/* ---- Supplying an omitted IMEM or DMEM (section 5) ---- */

/* Whether contents for section s hold its widths and hash to IDNT's digest at digest_at. */
static bool
supplied_matches(const lm_state_view_t *v, uint32_t s, const uint8_t *contents, size_t size,
    uint32_t digest_at)
{
	const lm_state_section_layout_t *l = &lm_state_sections[s];
	uint8_t sum[LM_SHA256_BYTES];

	if (size != l->bytes || fields(contents, l->fields, l->nfields) != LM_STATE_OK)
		return false;
	lm_sha256(contents, l->bytes, sum);
	return same(sum, v->payload[LM_STATE_SECTION_IDNT] + digest_at, LM_SHA256_BYTES);
}

lm_state_rule_t
lm_state_view_supply(lm_state_view_t *v, const uint8_t *imem, size_t imem_size, const uint8_t *dmem,
    size_t dmem_size)
{
	bool need_imem = v->payload[LM_STATE_SECTION_IMEM] == NULL;
	bool need_dmem = v->payload[LM_STATE_SECTION_DMEM] == NULL;

	if (need_imem && imem == NULL)
		return LM_STATE_IMEM_MISSING;
	if (need_imem && !supplied_matches(v, LM_STATE_SECTION_IMEM, imem, imem_size, LM_STATE_IDNT_IMEM_SHA256_AT))
		return LM_STATE_IMEM_OTHER;
	if (need_dmem && dmem == NULL)
		return LM_STATE_DMEM_MISSING;
	if (need_dmem && !supplied_matches(v, LM_STATE_SECTION_DMEM, dmem, dmem_size, LM_STATE_IDNT_DMEM_SHA256_AT))
		return LM_STATE_DMEM_OTHER;
	if (need_imem) {
		v->payload[LM_STATE_SECTION_IMEM] = imem;
		v->length[LM_STATE_SECTION_IMEM] = LM_STATE_IMEM_SIZE;
	}
	if (need_dmem) {
		v->payload[LM_STATE_SECTION_DMEM] = dmem;
		v->length[LM_STATE_SECTION_DMEM] = LM_STATE_DMEM_SIZE;
	}
	return LM_STATE_OK;
}

/* ---- Reading an accepted view ---- */

bool
lm_state_view_partial(const lm_state_view_t *v)
{
	return (get32(v->payload[LM_STATE_SECTION_CPU] + LM_STATE_CPU_FLAGS_AT) & CPU_FLAG_PARTIAL) != 0;
}

static void
partition_out(const uint8_t *p, lm_state_partition_t *out)
{
	copy(out->name, p + LM_STATE_PARTITION_NAME_AT, LM_STATE_NAME_BYTES);
	out->first = get32(p + LM_STATE_PARTITION_FIRST_AT);
	out->length = get32(p + LM_STATE_PARTITION_LENGTH_AT);
	copy(out->sha256, p + LM_STATE_PARTITION_SHA256_AT, LM_SHA256_BYTES);
}

void
lm_state_view_identity(const lm_state_view_t *v, lm_state_identity_t *out)
{
	const uint8_t *p = v->payload[LM_STATE_SECTION_IDNT];

	zero(out, sizeof *out);
	out->disk_blocks = get32(p + LM_STATE_IDNT_DISK_BLOCKS_AT);
	copy(out->disk_sha256, p + LM_STATE_IDNT_DISK_SHA256_AT, LM_SHA256_BYTES);
	partition_out(p + LM_STATE_IDNT_BAND_NAME_AT, &out->band);
	partition_out(p + LM_STATE_IDNT_MICROLOAD_NAME_AT, &out->microload);
	copy(out->prom_sha256, p + LM_STATE_IDNT_PROM_SHA256_AT, LM_SHA256_BYTES);
}

void
lm_state_view_disk(const lm_state_view_t *v, lm_state_disk_t *out)
{
	const uint8_t *p = v->payload[LM_STATE_SECTION_DISK];

	out->generation = get64(p + LM_STATE_DISK_GENERATION_AT);
	copy(out->overlay, p + LM_STATE_DISK_OVERLAY_AT, LM_STATE_OVERLAY_BYTES);
}

uint32_t
lm_state_view_configured_frames(const lm_state_view_t *v)
{
	return get32(v->payload[LM_STATE_SECTION_PMEM] + LM_STATE_PMEM_FRAMES_AT);
}

uint32_t
lm_state_view_frames(const lm_state_view_t *v)
{
	return get32(v->payload[LM_STATE_SECTION_PMEM] + LM_STATE_PMEM_RECORDED_AT);
}

uint32_t
lm_state_view_blocks(const lm_state_view_t *v)
{
	return get32(v->payload[LM_STATE_SECTION_DISK] + LM_STATE_DISK_RECORDED_AT);
}

const uint8_t *
lm_state_view_frame(const lm_state_view_t *v, uint32_t i, uint32_t *number)
{
	const uint8_t *r = v->payload[LM_STATE_SECTION_PMEM] + LM_STATE_PMEM_RECORDS +
	    (uint64_t)RECORD_BYTES * i;

	*number = get32(r + LM_STATE_FRAME_NUMBER_AT);
	return r + LM_STATE_FRAME_WORDS_AT;
}

const uint8_t *
lm_state_view_block(const lm_state_view_t *v, uint32_t i, uint32_t *number)
{
	const uint8_t *r = v->payload[LM_STATE_SECTION_DISK] + LM_STATE_DISK_RECORDS +
	    (uint64_t)RECORD_BYTES * i;

	*number = get32(r + LM_STATE_BLOCK_NUMBER_AT);
	return r + LM_STATE_BLOCK_BYTES_AT;
}

const uint8_t *
lm_state_view_devs(const lm_state_view_t *v)
{
	return v->payload[LM_STATE_SECTION_DEVS];
}

void
lm_state_view_memory(const lm_state_view_t *v, lm_cadr_physical_t *memory)
{
	bool partial = lm_state_view_partial(v);

	for (uint32_t f = 0; f < memory->frames; f++)
		lm_cadr_physical_reset_frame(memory, f, !partial);
	for (uint32_t i = 0; i < lm_state_view_frames(v); i++) {
		uint32_t number;
		const uint8_t *w = lm_state_view_frame(v, i, &number);

		lm_cadr_physical_reset_frame(memory, number, true);
		for (uint32_t k = 0; k < LM_STATE_FRAME_WORDS; k++)
			(void)lm_cadr_physical_write(memory, number * LM_STATE_FRAME_WORDS + k, get32(w + 4u * k));
	}
}

static void
words_in(uint32_t *dst, const uint8_t *src, uint32_t count, uint32_t size)
{
	for (uint32_t i = 0; i < count; i++)
		dst[i] = (uint32_t)get(src + i * size, size);
}

void
lm_state_view_cpu(const lm_state_view_t *v, lm_cadr_t *m)
{
	const uint8_t *p = v->payload[LM_STATE_SECTION_CPU];
	const uint8_t *imem = v->payload[LM_STATE_SECTION_IMEM];
	const uint8_t *dmem = v->payload[LM_STATE_SECTION_DMEM];
	uint32_t bits = get32(p + LM_STATE_CPU_BITS_AT);

#define BIT(n) ((bits >> (n) & 1u) != 0)
	m->counts.steps = get64(p + LM_STATE_CPU_STEPS_AT);
	m->counts.icount = get64(p + LM_STATE_CPU_ICOUNT_AT);
	m->counts.vtime = get64(p + LM_STATE_CPU_VTIME_AT);
	m->counts.next_tick = get64(p + LM_STATE_CPU_NEXT_TICK_AT);
	m->counts.timer_due = get64(p + LM_STATE_CPU_TIMER_DUE_AT);
	m->counts.events_delivered = get64(p + LM_STATE_CPU_EVENTS_DELIVERED_AT);
	m->pending.oa = get64(p + LM_STATE_CPU_OA_AT);
	m->pending.cs_write_word = get64(p + LM_STATE_CPU_CS_WORD_AT);
	m->pending.inhibit = BIT(CPU_BIT_INHIBIT);
	m->need_fetch = BIT(CPU_BIT_NEED_FETCH);
	m->halted = BIT(CPU_BIT_HALT);
	m->page_fault = BIT(CPU_BIT_PAGE_FAULT);
	m->pending.advance_due = BIT(CPU_BIT_ADVANCE_DUE);
	m->pending.cs_write_due = BIT(CPU_BIT_CS_WRITE_DUE);
	m->q = get32(p + LM_STATE_CPU_Q_AT);
	m->vma = get32(p + LM_STATE_CPU_VMA_AT);
	m->md = get32(p + LM_STATE_CPU_MD_AT);
	m->pending.md_word = get32(p + LM_STATE_CPU_MD_WORD_AT);
	m->lc = get32(p + LM_STATE_CPU_LC_AT);
	m->interrupt_control = get32(p + LM_STATE_CPU_INTCTL_AT);
	m->upc = (uint32_t)get(p + LM_STATE_CPU_UPC_AT, 2);
	m->pending.unpc = (uint32_t)get(p + LM_STATE_CPU_UNPC_AT, 2);
	m->pending.cs_write_address = (uint32_t)get(p + LM_STATE_CPU_CS_ADDRESS_AT, 2);
	m->dispatch_constant = (uint32_t)get(p + LM_STATE_CPU_DISPATCH_CONSTANT_AT, 2);
	m->pdl_pointer = (uint32_t)get(p + LM_STATE_CPU_PDL_POINTER_AT, 2);
	m->pdl_index = (uint32_t)get(p + LM_STATE_CPU_PDL_INDEX_AT, 2);
	m->spc_pointer = p[LM_STATE_CPU_SPC_POINTER_AT];
	m->pending.md_due = p[LM_STATE_CPU_MD_DUE_AT];
	words_in(m->opc, p + LM_STATE_CPU_OPC_AT, LM_STATE_CPU_OPC_COUNT, 2);
	words_in(m->spc, p + LM_STATE_CPU_SPC_AT, LM_STATE_CPU_SPC_COUNT, 4);
	words_in(m->m_memory, p + LM_STATE_CPU_M_AT, LM_STATE_CPU_M_COUNT, 4);
	words_in(m->a_memory, v->payload[LM_STATE_SECTION_AMEM], LM_STATE_AMEM_WORDS_COUNT, 4);
	words_in(m->pdl, v->payload[LM_STATE_SECTION_PDLB], LM_STATE_PDLB_WORDS_COUNT, 4);
	words_in(m->map_1, v->payload[LM_STATE_SECTION_MAPS] + LM_STATE_MAPS_LEVEL_1_AT,
	    LM_STATE_MAPS_LEVEL_1_COUNT, 1);
	words_in(m->map_2, v->payload[LM_STATE_SECTION_MAPS] + LM_STATE_MAPS_LEVEL_2_AT,
	    LM_STATE_MAPS_LEVEL_2_COUNT, 4);
	if (dmem != NULL)
		words_in(m->dmem, dmem, LM_STATE_DMEM_WORDS_COUNT, 4);
	if (imem != NULL)
		for (uint32_t i = 0; i < LM_STATE_IMEM_WORDS_COUNT; i++)
			lm_cadr_fetch_store(m->fetch, i, get64(imem + 8u * i));
	lm_cadr_fetch_load_mode(m->fetch, p[LM_STATE_CPU_MODE_AT], BIT(CPU_BIT_PROM_DISABLE_DUE));
#undef BIT
}

_Static_assert(LM_STATE_CPU_OPC_COUNT == LM_CADR_OPC_REGISTERS, "OPC registers");
_Static_assert(LM_STATE_CPU_SPC_COUNT == LM_CADR_SPC_STACK_WORDS, "SPC stack");
_Static_assert(LM_STATE_CPU_M_COUNT == LM_CADR_M_MEMORY_WORDS, "M-memory");
_Static_assert(LM_STATE_AMEM_WORDS_COUNT == LM_CADR_A_MEMORY_WORDS, "A-memory");
_Static_assert(LM_STATE_PDLB_WORDS_COUNT == LM_CADR_PDL_BUFFER_WORDS, "PDL buffer");
_Static_assert(LM_STATE_MAPS_LEVEL_1_COUNT == LM_CADR_MAP_LEVEL_1_WORDS, "level-1 map");
_Static_assert(LM_STATE_MAPS_LEVEL_2_COUNT == LM_CADR_MAP_LEVEL_2_WORDS, "level-2 map");
_Static_assert(LM_STATE_DMEM_WORDS_COUNT == LM_CADR_DISPATCH_MEMORY_WORDS, "dispatch memory");
_Static_assert(LM_STATE_IMEM_WORDS_COUNT == LM_CADR_CONTROL_STORE_WORDS, "control store");

/* ---- The writer ---- */

/* A partial image records the present frames, a complete one the nonzero frames. */
static bool
frame_recorded(const lm_state_source_t *s, uint32_t f)
{
	if (s->partial)
		return lm_cadr_physical_page(s->memory, f * LM_STATE_FRAME_WORDS) == LM_CADR_PHYSICAL_OK;
	return !all_zero((const uint8_t *)(s->memory->words + (uint64_t)f * LM_STATE_FRAME_WORDS),
	    4u * LM_STATE_FRAME_WORDS);
}

/*
 * A complete image has no absent frame: it would record one as zero, and
 * the frame would come back present. Only a partial image can carry one.
 */
static bool
frames_fit_image(const lm_state_source_t *s)
{
	if (s->partial)
		return true;
	for (uint32_t f = 0; f < s->memory->frames; f++) {
		if (lm_cadr_physical_page(s->memory, f * LM_STATE_FRAME_WORDS) == LM_CADR_PHYSICAL_ABSENT)
			return false;
	}
	return true;
}

static uint32_t
recorded_frames(const lm_state_source_t *s)
{
	uint32_t n = 0;

	for (uint32_t f = 0; f < s->memory->frames; f++)
		n += frame_recorded(s, f);
	return n;
}

static bool omit(const lm_state_source_t *s, uint32_t sec)
{
	return (sec == LM_STATE_SECTION_IMEM && s->omit_imem) ||
	    (sec == LM_STATE_SECTION_DMEM && s->omit_dmem);
}

static uint64_t
payload_bytes(const lm_state_source_t *s, uint32_t sec, uint32_t frames)
{
	switch (sec) {
	case LM_STATE_SECTION_PMEM:
		return LM_STATE_PMEM_SIZE + (uint64_t)RECORD_BYTES * frames;
	case LM_STATE_SECTION_DISK:
		return LM_STATE_DISK_SIZE + (uint64_t)RECORD_BYTES * s->blocks.count;
	case LM_STATE_SECTION_DEVS:
		return LM_STATE_DEVS_BYTES;
	default:
		return lm_state_sections[sec].bytes;
	}
}

uint64_t
lm_state_image_size(const lm_state_source_t *s)
{
	uint32_t frames = recorded_frames(s);
	uint64_t n = LM_STATE_HEADER_SIZE;

	for (uint32_t sec = 0; sec < LM_STATE_SECTIONS; sec++)
		if (!omit(s, sec))
			n += SECTION_HEADER_BYTES + payload_bytes(s, sec, frames);
	return n;
}

static void
partition_put(uint8_t *p, const lm_state_partition_t *in)
{
	copy(p + LM_STATE_PARTITION_NAME_AT, in->name, LM_STATE_NAME_BYTES);
	put(p + LM_STATE_PARTITION_FIRST_AT, in->first, 4);
	put(p + LM_STATE_PARTITION_LENGTH_AT, in->length, 4);
	copy(p + LM_STATE_PARTITION_SHA256_AT, in->sha256, LM_SHA256_BYTES);
}

static void
words_out(uint8_t *dst, const uint32_t *src, uint32_t count, uint32_t size)
{
	for (uint32_t i = 0; i < count; i++)
		put(dst + i * size, src[i], size);
}

/*
 * The SHA-256 of the IMEM and DMEM payloads the machine's contents make,
 * whether the image holds them or omits them.
 */
void
lm_state_memory_digests(const lm_cadr_t *m, uint8_t imem[LM_SHA256_BYTES], uint8_t dmem[LM_SHA256_BYTES])
{
	lm_sha256_t ctx;
	uint8_t word[8];

	lm_sha256_init(&ctx);
	for (uint32_t i = 0; i < LM_STATE_IMEM_WORDS_COUNT; i++) {
		put(word, lm_cadr_fetch_control_word(m->fetch, i), 8);
		lm_sha256_update(&ctx, word, 8);
	}
	lm_sha256_final(&ctx, imem);
	lm_sha256_init(&ctx);
	for (uint32_t i = 0; i < LM_STATE_DMEM_WORDS_COUNT; i++) {
		put(word, m->dmem[i], 4);
		lm_sha256_update(&ctx, word, 4);
	}
	lm_sha256_final(&ctx, dmem);
}

static void
put_identity(uint8_t *p, const lm_state_source_t *s)
{
	const lm_state_identity_t *id = s->identity;

	copy(p + LM_STATE_IDNT_PROFILE_AT, "100", 3);
	put(p + LM_STATE_IDNT_BLOCK_BYTES_AT, LM_STATE_BLOCK_BYTES, 4);
	put(p + LM_STATE_IDNT_DISK_BLOCKS_AT, id->disk_blocks, 4);
	copy(p + LM_STATE_IDNT_DISK_SHA256_AT, id->disk_sha256, LM_SHA256_BYTES);
	partition_put(p + LM_STATE_IDNT_BAND_NAME_AT, &id->band);
	partition_put(p + LM_STATE_IDNT_MICROLOAD_NAME_AT, &id->microload);
	copy(p + LM_STATE_IDNT_PROM_SHA256_AT, id->prom_sha256, LM_SHA256_BYTES);
	lm_state_memory_digests(s->cpu, p + LM_STATE_IDNT_IMEM_SHA256_AT, p + LM_STATE_IDNT_DMEM_SHA256_AT);
}

static void
put_cpu(uint8_t *p, const lm_state_source_t *s)
{
	const lm_cadr_t *m = s->cpu;
	uint32_t bits = (uint32_t)m->pending.inhibit << CPU_BIT_INHIBIT |
	    (uint32_t)m->need_fetch << CPU_BIT_NEED_FETCH |
	    (uint32_t)m->halted << CPU_BIT_HALT |
	    (uint32_t)m->page_fault << CPU_BIT_PAGE_FAULT |
	    (uint32_t)m->pending.advance_due << CPU_BIT_ADVANCE_DUE |
	    (uint32_t)m->pending.cs_write_due << CPU_BIT_CS_WRITE_DUE |
	    (uint32_t)lm_cadr_fetch_prom_disable_due(m->fetch) << CPU_BIT_PROM_DISABLE_DUE;

	put(p + LM_STATE_CPU_STEPS_AT, m->counts.steps, 8);
	put(p + LM_STATE_CPU_ICOUNT_AT, m->counts.icount, 8);
	put(p + LM_STATE_CPU_VTIME_AT, m->counts.vtime, 8);
	put(p + LM_STATE_CPU_NEXT_TICK_AT, m->counts.next_tick, 8);
	put(p + LM_STATE_CPU_TIMER_DUE_AT, m->counts.timer_due, 8);
	put(p + LM_STATE_CPU_EVENTS_DELIVERED_AT, m->counts.events_delivered, 8);
	put(p + LM_STATE_CPU_OA_AT, m->pending.oa, 8);
	put(p + LM_STATE_CPU_CS_WORD_AT, m->pending.cs_write_word, 8);
	put(p + LM_STATE_CPU_FLAGS_AT, s->partial ? CPU_FLAG_PARTIAL : 0u, 4);
	put(p + LM_STATE_CPU_BITS_AT, bits, 4);
	put(p + LM_STATE_CPU_Q_AT, m->q, 4);
	put(p + LM_STATE_CPU_VMA_AT, m->vma, 4);
	put(p + LM_STATE_CPU_MD_AT, WRITTEN_MD(m), 4);
	put(p + LM_STATE_CPU_MD_WORD_AT, m->pending.md_word, 4);
	put(p + LM_STATE_CPU_LC_AT, m->lc, 4);
	put(p + LM_STATE_CPU_INTCTL_AT, m->interrupt_control, 4);
	put(p + LM_STATE_CPU_UPC_AT, m->upc, 2);
	put(p + LM_STATE_CPU_UNPC_AT, m->pending.unpc, 2);
	put(p + LM_STATE_CPU_CS_ADDRESS_AT, m->pending.cs_write_address, 2);
	put(p + LM_STATE_CPU_DISPATCH_CONSTANT_AT, m->dispatch_constant, 2);
	put(p + LM_STATE_CPU_PDL_POINTER_AT, m->pdl_pointer, 2);
	put(p + LM_STATE_CPU_PDL_INDEX_AT, m->pdl_index, 2);
	put(p + LM_STATE_CPU_SPC_POINTER_AT, m->spc_pointer, 1);
	put(p + LM_STATE_CPU_MD_DUE_AT, m->pending.md_due, 1);
	put(p + LM_STATE_CPU_MODE_AT, lm_cadr_fetch_mode(m->fetch), 1);
	words_out(p + LM_STATE_CPU_OPC_AT, m->opc, LM_STATE_CPU_OPC_COUNT, 2);
	words_out(p + LM_STATE_CPU_SPC_AT, m->spc, LM_STATE_CPU_SPC_COUNT, 4);
	words_out(p + LM_STATE_CPU_M_AT, m->m_memory, LM_STATE_CPU_M_COUNT, 4);
}

static void
put_pmem(uint8_t *p, const lm_state_source_t *s, uint32_t frames)
{
	uint8_t *r = p + LM_STATE_PMEM_RECORDS;

	put(p + LM_STATE_PMEM_FRAME_WORDS_AT, LM_STATE_FRAME_WORDS, 4);
	put(p + LM_STATE_PMEM_FRAMES_AT, s->memory->frames, 4);
	put(p + LM_STATE_PMEM_RECORDED_AT, frames, 4);
	for (uint32_t f = 0; f < s->memory->frames; f++) {
		if (!frame_recorded(s, f))
			continue;
		put(r + LM_STATE_FRAME_NUMBER_AT, f, 4);
		words_out(r + LM_STATE_FRAME_WORDS_AT, s->memory->words + (uint64_t)f * LM_STATE_FRAME_WORDS,
		    LM_STATE_FRAME_WORDS, 4);
		r += RECORD_BYTES;
	}
}

static lm_state_rule_t
put_disk(uint8_t *p, const lm_state_source_t *s)
{
	put(p + LM_STATE_DISK_BLOCK_BYTES_AT, LM_STATE_BLOCK_BYTES, 4);
	put(p + LM_STATE_DISK_RECORDED_AT, s->blocks.count, 4);
	put(p + LM_STATE_DISK_GENERATION_AT, s->disk.generation, 8);
	copy(p + LM_STATE_DISK_OVERLAY_AT, s->disk.overlay, LM_STATE_OVERLAY_BYTES);
	for (uint32_t i = 0; i < s->blocks.count; i++) {
		uint8_t *r = p + LM_STATE_DISK_RECORDS + (uint64_t)RECORD_BYTES * i;
		uint32_t number = 0;
		const uint8_t *bytes = s->blocks.record(s->blocks.context, i, &number);

		if (bytes == NULL)
			return LM_STATE_ESOURCE;
		put(r + LM_STATE_BLOCK_NUMBER_AT, number, 4);
		copy(r + LM_STATE_BLOCK_BYTES_AT, bytes, LM_STATE_BLOCK_BYTES);
	}
	return LM_STATE_OK;
}

lm_state_rule_t
lm_state_image_write(const lm_state_source_t *s, uint8_t *out, size_t capacity, size_t *size)
{
	uint32_t frames = recorded_frames(s);
	uint64_t total = lm_state_image_size(s), at = LM_STATE_HEADER_SIZE, end_header = 0;
	uint32_t count = 0;
	uint8_t *payload[LM_STATE_SECTIONS] = { 0 };
	lm_state_view_t view;

	if (total > capacity)
		return LM_STATE_ESPACE;
	if ((s->blocks.count > 0 && s->blocks.record == NULL) || s->devs == NULL || !frames_fit_image(s))
		return LM_STATE_ESOURCE;
	zero(out, total);
	for (uint32_t sec = 0; sec < LM_STATE_SECTIONS; sec++) {
		uint64_t length = payload_bytes(s, sec, frames);

		if (omit(s, sec))
			continue;
		copy(out + at + LM_STATE_SECTION_TAG_AT, lm_state_sections[sec].tag, 4);
		put(out + at + LM_STATE_SECTION_LENGTH_AT, length, 8);
		payload[sec] = out + at + SECTION_HEADER_BYTES;
		end_header = at;
		at += SECTION_HEADER_BYTES + length;
		count++;
	}
	copy(out + LM_STATE_HEADER_MAGIC_AT, "LMSTATE", 8);
	put(out + LM_STATE_HEADER_VERSION_AT, LM_STATE_IMAGE_VERSION, 4);
	put(out + LM_STATE_HEADER_COUNT_AT, count, 4);
	put(out + LM_STATE_HEADER_SIZE_AT, total, 8);

	put_cpu(payload[LM_STATE_SECTION_CPU], s);
	words_out(payload[LM_STATE_SECTION_AMEM], s->cpu->a_memory, LM_STATE_AMEM_WORDS_COUNT, 4);
	words_out(payload[LM_STATE_SECTION_PDLB], s->cpu->pdl, LM_STATE_PDLB_WORDS_COUNT, 4);
	words_out(payload[LM_STATE_SECTION_MAPS] + LM_STATE_MAPS_LEVEL_1_AT, s->cpu->map_1,
	    LM_STATE_MAPS_LEVEL_1_COUNT, 1);
	words_out(payload[LM_STATE_SECTION_MAPS] + LM_STATE_MAPS_LEVEL_2_AT, s->cpu->map_2,
	    LM_STATE_MAPS_LEVEL_2_COUNT, 4);
	if (payload[LM_STATE_SECTION_IMEM] != NULL)
		for (uint32_t i = 0; i < LM_STATE_IMEM_WORDS_COUNT; i++)
			put(payload[LM_STATE_SECTION_IMEM] + 8u * i, lm_cadr_fetch_control_word(s->cpu->fetch, i), 8);
	if (payload[LM_STATE_SECTION_DMEM] != NULL)
		words_out(payload[LM_STATE_SECTION_DMEM], s->cpu->dmem, LM_STATE_DMEM_WORDS_COUNT, 4);
	put_identity(payload[LM_STATE_SECTION_IDNT], s);
	put_pmem(payload[LM_STATE_SECTION_PMEM], s, frames);
	TRY(put_disk(payload[LM_STATE_SECTION_DISK], s));
	copy(payload[LM_STATE_SECTION_DEVS], s->devs, LM_STATE_DEVS_BYTES);
	lm_sha256(out, (size_t)end_header, payload[LM_STATE_SECTION_END] + LM_STATE_END_SHA256_AT);

	TRY(lm_state_image_read(out, (size_t)total, &(lm_state_bounds_t){
	    .limit = total, .frames = s->memory->frames, .disk_blocks = s->identity->disk_blocks }, &view));
	*size = (size_t)total;
	return LM_STATE_OK;
}
