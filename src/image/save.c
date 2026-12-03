/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * lm_save: a machine into a state image (lm/save.h), lm_load's inverse.
 */

#include "lm/save.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../core/profile_id.h"
#include "lm/address_layout.h"
#include "lm/devices.h"
#include "lm/disk_layout.h"
#include "lm/interp_layout.h"
#include "lm/mem.h"
#include "lm/pager.h"
#include "lm/sha256.h"
#include "lm/state_layout.h"
#include "lm/word.h"

_Static_assert(LM_STATE_A_WORDS == LM_A_MEMORY_WORDS,
    "AMEM is the machine's A-memory");
_Static_assert(LM_M_MEM_AP < LM_STATE_A_WORDS &&
    LM_A_MEM_V_PAGE_TABLE_AREA < LM_STATE_A_WORDS &&
    LM_A_MEM_PHT_INDEX_MASK < LM_STATE_A_WORDS &&
    LM_A_MEM_PHT_INDEX_LIMIT < LM_STATE_A_WORDS &&
    LM_A_MEM_QLPDLO < LM_STATE_A_WORDS && LM_A_MEM_QLPDLH < LM_STATE_A_WORDS &&
    LM_A_MEM_QLBNDO < LM_STATE_A_WORDS && LM_A_MEM_QLBNDH < LM_STATE_A_WORDS &&
    LM_A_MEM_V_CONSTANTS_AREA < LM_STATE_A_WORDS &&
    LM_A_MEM_V_NIL < LM_STATE_A_WORDS && LM_A_MEM_V_TRUE < LM_STATE_A_WORDS &&
    LM_A_MEM_LOCALP < LM_STATE_A_WORDS && LM_AM_A_VERSION < LM_STATE_A_WORDS &&
    LM_AM_A_DISK_OFFSET < LM_STATE_A_WORDS &&
    LM_AM_A_DISK_MAXIMUM < LM_STATE_A_WORDS,
    "the registers lm_save writes are in the image's A-memory");
/* The offset of A-LOCALP from M-AP that marks the local block unknown. */
#define LOCALP_UNKNOWN 0400u

_Static_assert(LM_STATE_BLOCK_BYTES == LM_DISK_BLOCK_BYTES,
    "a recorded block is a disk block");

/* --- IDNT ---------------------------------------------------------------- */

/* Hashes blocks [first, first + count) of base into digest. */
static bool
hash_blocks(const lm_disk_t *base, uint32_t first, uint32_t count,
    uint8_t digest[LM_SHA256_BYTES])
{
	uint8_t block[LM_DISK_BLOCK_BYTES];
	lm_sha256_t ctx;

	if (first > base->blocks || count > base->blocks - first)
		return false;
	lm_sha256_init(&ctx);
	for (uint32_t b = first; b < first + count; b++) {
		if (base->read(base->ctx, b, 1, block) != 0)
			return false;
		lm_sha256_update(&ctx, block, sizeof block);
	}
	lm_sha256_final(&ctx, digest);
	return true;
}

/* Partition `index` of the label: its name's first four bytes NUL-padded
 * (the reader checks them), its extent and its digest. */
static bool
partition(const lm_disk_t *base, const lm_disk_label_t *label,
    uint32_t index, lm_state_partition_t *out)
{
	const lm_disk_partition_t *p = &label->partitions[index];
	const uint8_t *name = lm_disk_string(label, p->name);

	*out = (lm_state_partition_t){.first = p->start, .blocks = p->size};
	for (uint32_t i = 0; i < p->name.length && i < LM_STATE_NAME_BYTES; i++)
		out->name[i] = name[i];
	return hash_blocks(base, p->start, p->size, out->sha256);
}

bool
lm_save_ident(const lm_t *vm, const lm_disk_t *base,
    const lm_boot_info_t *info, lm_state_ident_t *ident)
{
	static const char profile[] = LM_PROFILE_NAME;

	_Static_assert(sizeof profile <= LM_STATE_PROFILE_BYTES,
	    "the profile name fits IDNT");
	*ident = (lm_state_ident_t){
		.microcode_version = vm->a_memory[LM_AM_A_VERSION],
		.block_bytes = LM_DISK_BLOCK_BYTES,
		.disk_blocks = info->label.blocks,
	};
	for (size_t i = 0; i + 1 < sizeof profile; i++)
		ident->profile[i] = (uint8_t)profile[i];
	return hash_blocks(base, 0, base->blocks, ident->disk_sha256) &&
	    partition(base, &info->label, info->band, &ident->band) &&
	    partition(base, &info->label, info->microload, &ident->microload);
}

/* --- MACH and AMEM ------------------------------------------------------- */

static lm_q_t
fixnum(uint32_t n)
{
	return lm_q_make(LM_CDR_NORMAL, LM_DTP_FIX, n);
}

static void
save_mach(const lm_state_t *s, lm_state_mach_t *m)
{
	*m = (lm_state_mach_t){
		.icount = s->icount, .vtime = s->vtime, .next_tick = s->next_tick,
		.timer_due = s->timer_due, .events_delivered = s->events_delivered,
		.flags = s->next_tick != 0 ? LM_STATE_FLAG_DETERMINISTIC : 0,
		.fef = s->fef, .pc = s->pc, .ap = s->ap, .ipmark = s->ipmark,
		.sp = s->sp, .sb = s->sb, .t = s->t,
		.trap_ap_level = s->trap_ap_level,
		.processor_flags = s->sb_request ? LM_STATE_PROCESSOR_SB_REQUEST : 0,
		.findcore_scan = s->findcore_scan, .aging_scan = s->aging_scan,
		.tv_clock_counter = s->tv_clock_counter,
		.bus_status = s->bus_status,
	};
	for (size_t i = 0; i < LM_STATE_CONS_CACHE_WORDS; i++) {
		m->scons_cache[i] = s->scons_cache[i];
		m->lcons_cache[i] = s->lcons_cache[i];
	}
	for (size_t i = 0; i < LM_STATE_SCAV_WORDS; i++)
		m->scav[i] = s->scav[i];
}

/*
 * A-LOCALP (lm/save.h): M-AP plus the frame's local block origin; else
 * M-AP plus 0400, which no 8-bit origin equals, so lm_load reads the
 * local block back as unknown.
 */
_Static_assert(LM_LP_ENS_MACRO_LOCAL_BLOCK_ORIGIN_MASK < LOCALP_UNKNOWN,
    "no local block origin reaches the unknown offset");

static lm_q_t
localp(const lm_t *vm, lm_q_t m_ap)
{
	lm_q_t entry;
	uint32_t origin = LOCALP_UNKNOWN;

	if (vm->localp_known && lm_mem_peek(vm->state.ap +
	    (uint32_t)(int32_t)LM_LP_ENTRY_STATE, &entry) == LM_MEM_OK)
		origin = LM_FIELD_GET(entry, LP_ENS_MACRO_LOCAL_BLOCK_ORIGIN);
	return (m_ap + origin) % LM_PDL_BUFFER_WORDS;
}

static void
save_a_memory(const lm_t *vm, lm_q_t *a)
{
	lm_mem_page_table_t t = lm_mem_page_table();
	const lm_pager_disk_t *partition = lm_pager_partition();

	for (size_t i = 0; i < LM_STATE_A_WORDS; i++)
		a[i] = vm->a_memory[i];
	a[LM_A_MEM_V_PAGE_TABLE_AREA] = fixnum(t.first);
	a[LM_A_MEM_PHT_INDEX_MASK] = t.mask;
	a[LM_A_MEM_PHT_INDEX_LIMIT] = t.words;
	a[LM_A_MEM_QLPDLO] = vm->pdl_origin;
	a[LM_A_MEM_QLPDLH] = vm->pdl_limit;
	a[LM_A_MEM_QLBNDO] = vm->special_pdl_origin;
	a[LM_A_MEM_QLBNDH] = vm->special_pdl_limit;
	a[LM_AM_A_QLBNDRH] = vm->special_pdl_end;
	a[LM_A_MEM_V_CONSTANTS_AREA] = vm->constants_known ?
	    fixnum(vm->constants_origin) : 0;
	a[LM_A_MEM_V_NIL] = vm->nil_known ? vm->nil : 0;
	a[LM_A_MEM_V_TRUE] = vm->true_known ? vm->true_value : 0;
	a[LM_M_MEM_AP] = (vm->state.ap - vm->pdl_origin) % LM_PDL_BUFFER_WORDS;
	a[LM_A_MEM_LOCALP] = localp(vm, a[LM_M_MEM_AP]);
	a[LM_AM_A_CATCH_COUNT] = vm->state.catch_count;
	a[LM_AM_A_CATCH_ACTION] = vm->state.catch_action;
	a[LM_AM_A_DISK_OFFSET] = partition != NULL ? partition->offset : 0;
	a[LM_AM_A_DISK_MAXIMUM] = partition != NULL ? partition->pages : 0;
}

/* --- Records ------------------------------------------------------------- */

/* Reads frame `frame` of the store; false when it is absent. */
static bool
read_frame(uint32_t frame, lm_q_t words[LM_STATE_FRAME_WORDS])
{
	for (uint32_t w = 0; w < LM_STATE_FRAME_WORDS; w++)
		if (lm_mem_read_phys(frame * LM_STATE_FRAME_WORDS + w,
		    &words[w]) != LM_MEM_OK)
			return false;
	return true;
}

static bool
all_zero(const lm_q_t words[LM_STATE_FRAME_WORDS])
{
	for (uint32_t w = 0; w < LM_STATE_FRAME_WORDS; w++)
		if (words[w] != 0)
			return false;
	return true;
}

bool
lm_save_describe(const lm_t *vm, const lm_state_ident_t *ident,
    lm_state_image_t *image)
{
	lm_q_t words[LM_STATE_FRAME_WORDS];
	lm_state_ident_t id = *ident;
	uint8_t *bytes = (uint8_t *)image;

	/* Zeroed in place: with its device record the image is too large for
	 * a compound literal's temporary on a small stack. */
	for (size_t i = 0; i < sizeof *image; i++)
		bytes[i] = 0;
	image->ident = id;
	image->configured_frames = lm_mem_store_words() / LM_STATE_FRAME_WORDS;
	image->write_generation = lm_disk_write_generation();
	save_mach(&vm->state, &image->mach);
	save_a_memory(vm, image->a_memory);
	/* DEVS when every part of the device state is known (contract 6.3). */
	image->has_devices = lm_devices_save(&image->devices);
	for (uint32_t f = 0; f < image->configured_frames; f++) {
		if (!read_frame(f, words))
			return false;
		if (!all_zero(words))
			image->frames_recorded++;
	}
	for (uint32_t b = 0; b < image->ident.disk_blocks; b++)
		if (lm_disk_find_overlay(b) != NULL)
			image->blocks_recorded++;
	return true;
}

/*
 * The writer asks for records in index order (lm/state_image.h), so each
 * callback resumes its scan where the last one stopped; `index` is
 * checked against the records handed out.
 */
typedef struct cursor {
	const lm_state_image_t *image;
	uint32_t frames;      /* frames handed out */
	uint32_t next_frame;  /* where the frame scan resumes */
	uint32_t blocks;
	uint32_t next_block;
} cursor_t;

static bool
next_frame(void *ctx, uint32_t index, uint32_t *frame,
    lm_q_t words[LM_STATE_FRAME_WORDS])
{
	cursor_t *c = ctx;

	if (index != c->frames)
		return false;
	for (; c->next_frame < c->image->configured_frames; c->next_frame++) {
		if (!read_frame(c->next_frame, words))
			return false;
		if (!all_zero(words)) {
			*frame = c->next_frame++;
			c->frames++;
			return true;
		}
	}
	return false;
}

static bool
next_block(void *ctx, uint32_t index, uint32_t *block,
    uint8_t bytes[LM_STATE_BLOCK_BYTES])
{
	cursor_t *c = ctx;

	if (index != c->blocks)
		return false;
	for (; c->next_block < c->image->ident.disk_blocks; c->next_block++) {
		const uint8_t *copy = lm_disk_find_overlay(c->next_block);

		if (copy != NULL) {
			for (uint32_t i = 0; i < LM_STATE_BLOCK_BYTES; i++)
				bytes[i] = copy[i];
			*block = c->next_block++;
			c->blocks++;
			return true;
		}
	}
	return false;
}

lm_state_error_t
lm_save_write(const lm_state_image_t *image, uint8_t *out, size_t capacity,
    size_t *size)
{
	cursor_t c = {.image = image};
	lm_state_source_t source = {
		.frame = next_frame, .block = next_block, .ctx = &c,
	};
	lm_state_error_t e = lm_state_image_write(image, &source, out, capacity,
	    size);
	lm_q_t words[LM_STATE_FRAME_WORDS];
	uint32_t block;
	uint8_t bytes[LM_STATE_BLOCK_BYTES];

	/* The scans found exactly the counted records: none is left over. */
	if (e == LM_STATE_OK && (next_frame(&c, c.frames, &block, words) ||
	    next_block(&c, c.blocks, &block, bytes)))
		return LM_STATE_ESOURCE;
	return e;
}
