/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Loading and saving a machine's state image (lm/state_core.h;
 * docs/state-contract.md section 5). The image's checks all come first;
 * only then does the load write, so a refusal changes nothing.
 */

#include "lm/state_core.h"

#include <stddef.h>

#include "lm/disk_overlay.h"
#include "lm/sha256.h"

/*
 * The DEVS blocks, in devices.dl devs order, and the model state each
 * one is: its fields in the block's order, the block's pad, where it has
 * one, not stored (device contract 2).
 */
enum { BLOCK_BUSI, BLOCK_DSKC, BLOCK_IOBD, BLOCK_TVDS, BLOCK_CHAO };

_Static_assert(LM_STATE_DEVS_BLOCKS == 5u, "the five device blocks");
_Static_assert(sizeof(lm_cadr_busi_t) == 4u * 2u && LM_STATE_DEVS_BUSI_ERROR_STATUS == 1u,
               "BUSI is the bus interface's registers");
_Static_assert(sizeof(lm_cadr_dskc_t) == 4u * LM_STATE_DEVS_DSKC_PAD, "DSKC is the controller's state and a pad");
_Static_assert(sizeof(lm_cadr_iobd_t) == 4u * (LM_STATE_DEVS_IOBD_LINE_CLOCK + 1u), "IOBD is the board's state");
_Static_assert(sizeof(lm_cadr_tvds_t) == 4u * LM_STATE_DEVS_TVDS_PAD, "TVDS is the TV's state and a pad");
_Static_assert(sizeof(lm_cadr_chao_t) == 4u * (LM_STATE_DEVS_CHAO_TRANSMIT_BUFFER + LM_CADR_CHAOS_BUFFER_WORDS),
               "CHAO is the interface's state");

/* Each state structure holds its block's fields at their words (devices.dl devs_fields). */
#define AT(type, field, word) (offsetof(type, field) == 4u * (word))
_Static_assert(AT(lm_cadr_busi_t, interrupt_status, LM_STATE_DEVS_BUSI_INTERRUPT_STATUS) &&
                   AT(lm_cadr_busi_t, error_status, LM_STATE_DEVS_BUSI_ERROR_STATUS),
               "BUSI field order");
_Static_assert(AT(lm_cadr_dskc_t, command, LM_STATE_DEVS_DSKC_COMMAND) &&
                   AT(lm_cadr_dskc_t, clp, LM_STATE_DEVS_DSKC_CLP) &&
                   AT(lm_cadr_dskc_t, disk_address, LM_STATE_DEVS_DSKC_DISK_ADDRESS) &&
                   AT(lm_cadr_dskc_t, flags, LM_STATE_DEVS_DSKC_FLAGS) &&
                   AT(lm_cadr_dskc_t, memory_address, LM_STATE_DEVS_DSKC_MEMORY_ADDRESS),
               "DSKC field order");
_Static_assert(AT(lm_cadr_iobd_t, csr, LM_STATE_DEVS_IOBD_CSR) &&
                   AT(lm_cadr_iobd_t, keyboard_word, LM_STATE_DEVS_IOBD_KEYBOARD_WORD) &&
                   AT(lm_cadr_iobd_t, mouse_y, LM_STATE_DEVS_IOBD_MOUSE_Y) &&
                   AT(lm_cadr_iobd_t, mouse_x, LM_STATE_DEVS_IOBD_MOUSE_X) &&
                   AT(lm_cadr_iobd_t, microsecond_latch, LM_STATE_DEVS_IOBD_MICROSECOND_LATCH) &&
                   AT(lm_cadr_iobd_t, line_clock, LM_STATE_DEVS_IOBD_LINE_CLOCK),
               "IOBD field order");
_Static_assert(AT(lm_cadr_tvds_t, mode, LM_STATE_DEVS_TVDS_MODE) &&
                   AT(lm_cadr_tvds_t, sync_pointer, LM_STATE_DEVS_TVDS_SYNC_POINTER) &&
                   AT(lm_cadr_tvds_t, vertical_spacing, LM_STATE_DEVS_TVDS_VERTICAL_SPACING) &&
                   AT(lm_cadr_tvds_t, sync_ram, LM_STATE_DEVS_TVDS_SYNC_RAM) &&
                   AT(lm_cadr_tvds_t, memory, LM_STATE_DEVS_TVDS_MEMORY),
               "TVDS field order");
_Static_assert(AT(lm_cadr_chao_t, csr, LM_STATE_DEVS_CHAO_CSR) &&
                   AT(lm_cadr_chao_t, host_address, LM_STATE_DEVS_CHAO_HOST_ADDRESS) &&
                   AT(lm_cadr_chao_t, receive_size, LM_STATE_DEVS_CHAO_RECEIVE_SIZE) &&
                   AT(lm_cadr_chao_t, receive_pointer, LM_STATE_DEVS_CHAO_RECEIVE_POINTER) &&
                   AT(lm_cadr_chao_t, transmit_pointer, LM_STATE_DEVS_CHAO_TRANSMIT_POINTER) &&
                   AT(lm_cadr_chao_t, flags, LM_STATE_DEVS_CHAO_FLAGS) &&
                   AT(lm_cadr_chao_t, receive_buffer, LM_STATE_DEVS_CHAO_RECEIVE_BUFFER) &&
                   AT(lm_cadr_chao_t, transmit_buffer, LM_STATE_DEVS_CHAO_TRANSMIT_BUFFER),
               "CHAO field order");
#undef AT

#define VERSION_BYTES 8u
#define BLOCK_HEADER_BYTES 8u

static uint32_t
get32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void
put32(uint8_t *p, uint32_t v)
{
	for (uint32_t i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> (8 * i));
}

static bool
same(const uint8_t *a, const uint8_t *b, size_t n)
{
	uint8_t diff = 0;

	for (size_t i = 0; i < n; i++)
		diff |= (uint8_t)(a[i] ^ b[i]);
	return diff == 0;
}

static bool
all_zero(const uint8_t *p, size_t n)
{
	uint8_t any = 0;

	for (size_t i = 0; i < n; i++)
		any |= p[i];
	return any == 0;
}

/*
 * The model state block b is, and how many u32 words it stores. The
 * states are structures of u32 fields only (the assertions above), read
 * and written word by word through their bytes.
 */
static void *
block_state(const lm_state_core_t *c, uint32_t b, uint32_t *words)
{
	switch (b) {
	case BLOCK_BUSI:
		*words = sizeof c->memory->busi / 4u;
		return &c->memory->busi;
	case BLOCK_DSKC:
		*words = sizeof c->disk->state / 4u;
		return &c->disk->state;
	case BLOCK_IOBD:
		*words = sizeof c->iob->state / 4u;
		return &c->iob->state;
	case BLOCK_TVDS:
		*words = sizeof c->tv->state / 4u;
		return &c->tv->state;
	default:
		*words = sizeof c->chaos->state / 4u;
		return &c->chaos->state;
	}
}

static uint32_t
state_word(const void *state, uint32_t w)
{
	const uint8_t *from = (const uint8_t *)state + 4u * w;
	uint32_t v;
	uint8_t *to = (uint8_t *)&v;

	for (uint32_t i = 0; i < 4; i++)
		to[i] = from[i];
	return v;
}

static void
set_state_word(void *state, uint32_t w, uint32_t v)
{
	const uint8_t *from = (const uint8_t *)&v;
	uint8_t *to = (uint8_t *)state + 4u * w;

	for (uint32_t i = 0; i < 4; i++)
		to[i] = from[i];
}

/* ---- Saving ---- */

/* Writes the device record of core's models; a pad is 0. */
static void
devs_out(lm_state_core_t *c)
{
	uint8_t *p = c->devs;

	put32(p, LM_STATE_DEVS_VERSION);
	put32(p + 4, 0);
	p += VERSION_BYTES;
	for (uint32_t b = 0; b < LM_STATE_DEVS_BLOCKS; b++) {
		const lm_state_devs_block_t *block = &lm_state_devs_blocks[b];
		uint32_t stored;
		const void *state = block_state(c, b, &stored);

		for (uint32_t i = 0; i < 4; i++)
			p[i] = (uint8_t)block->tag[i];
		put32(p + 4, 4u * block->field_words);
		p += BLOCK_HEADER_BYTES;
		for (uint32_t w = 0; w < block->field_words; w++)
			put32(p + 4u * w, w < stored ? state_word(state, w) : 0u);
		p += 4u * block->field_words;
	}
}

/*
 * The overlay's blocks in increasing number order, for the writer, which
 * asks for them in order: the cursor scans forward from the last one.
 */
typedef struct block_cursor {
	uint32_t next;  /* the block number the scan resumes at */
	uint32_t index; /* the record the scan gives next */
} block_cursor_t;

static const uint8_t *
overlay_record(const void *context, uint32_t i, uint32_t *number)
{
	block_cursor_t *cursor = (block_cursor_t *)(uintptr_t)context;
	uint32_t blocks = lm_disk_blocks();

	if (i != cursor->index)
		return NULL;
	for (uint32_t b = cursor->next; b < blocks; b++) {
		const uint8_t *bytes = lm_disk_find_overlay(b);

		if (bytes != NULL) {
			cursor->next = b + 1u;
			cursor->index++;
			*number = b;
			return bytes;
		}
	}
	return NULL;
}

static lm_state_source_t
source_of(lm_state_core_t *c, block_cursor_t *cursor)
{
	bool own = all_zero(c->overlay_id, LM_STATE_OVERLAY_BYTES);
	lm_state_source_t s = {
		.identity = &c->identity,
		.cpu = c->cpu,
		.memory = &c->memory->physical,
		.partial = c->partial,
		.disk = { .generation = lm_disk_write_generation() },
		.blocks = { .count = own ? lm_disk_overlay_used() : 0u, .context = cursor,
		            .record = overlay_record },
		.devs = c->devs,
	};

	for (uint32_t i = 0; i < LM_STATE_OVERLAY_BYTES; i++)
		s.disk.overlay[i] = c->overlay_id[i];
	/* A section stays omitted only while the contents are the ones a load can be given again. */
	if (c->omit_imem || c->omit_dmem) {
		uint8_t imem[LM_SHA256_BYTES], dmem[LM_SHA256_BYTES];

		lm_state_memory_digests(c->cpu, imem, dmem);
		s.omit_imem = c->omit_imem && same(imem, c->imem_sha256, LM_SHA256_BYTES);
		s.omit_dmem = c->omit_dmem && same(dmem, c->dmem_sha256, LM_SHA256_BYTES);
	}
	return s;
}

/*
 * The partition the label's string `current` names, as IDNT records it:
 * its name, place and the SHA-256 of its blocks in base. False when the
 * label names no partition it holds.
 */
static bool
current_partition(const lm_disk_t *base, const lm_disk_label_t *label, lm_disk_string_t current,
                  lm_state_partition_t *out)
{
	for (uint32_t i = 0; i < label->partition_count; i++) {
		const lm_disk_partition_t *p = &label->partitions[i];
		const uint8_t *name = lm_disk_string(label, p->name);

		if (p->name.length == 0 || p->name.length > LM_STATE_NAME_BYTES ||
		    current.length != p->name.length ||
		    !same(name, lm_disk_string(label, current), current.length))
			continue;
		*out = (lm_state_partition_t){.first = p->start, .length = p->size};
		for (uint32_t k = 0; k < p->name.length; k++)
			out->name[k] = (char)name[k];
		return lm_disk_sha256(base, p->start, p->size, out->sha256);
	}
	return false;
}

/* The identity but the base digest: the disk blocks, the PROM digest and the current partitions. */
static bool
identify_partitions(const lm_disk_t *base, const lm_disk_label_t *label, lm_state_identity_t *id)
{
	id->disk_blocks = label->blocks;
	for (size_t i = 0; i < LM_SHA256_BYTES; i++)
		id->prom_sha256[i] = lm_cadr_prom_sha256[i];
	return current_partition(base, label, label->current_band, &id->band) &&
	       current_partition(base, label, label->current_microload, &id->microload);
}

bool
lm_state_identify(const lm_disk_t *base, const lm_disk_label_t *label, lm_state_identity_t *id)
{
	return lm_disk_sha256(base, 0, base->blocks, id->disk_sha256) && identify_partitions(base, label, id);
}

bool
lm_state_identify_declared(const lm_disk_t *base, const lm_disk_label_t *label,
    const uint8_t disk_sha256[LM_SHA256_BYTES], lm_state_identity_t *id)
{
	for (size_t i = 0; i < LM_SHA256_BYTES; i++)
		id->disk_sha256[i] = disk_sha256[i];
	return identify_partitions(base, label, id);
}

uint64_t
lm_save_state_size(lm_state_core_t *c)
{
	block_cursor_t cursor = { 0 };
	lm_state_source_t s = source_of(c, &cursor);

	return lm_state_image_size(&s);
}

/* The image of core as it stands, stopped or not. */
static lm_state_rule_t
write_image(lm_state_core_t *c, uint8_t *out, size_t capacity, size_t *size)
{
	block_cursor_t cursor = { 0 };
	lm_state_source_t s = source_of(c, &cursor);

	if (lm_state_image_size(&s) > capacity)
		return LM_STATE_ESPACE;
	devs_out(c);
	return lm_state_image_write(&s, out, capacity, size);
}

lm_state_rule_t
lm_save_state(lm_state_core_t *c, uint8_t *out, size_t capacity, size_t *size)
{
	if (c->cpu->stopped.status == LM_CADR_FAULT || c->cpu->stopped.status == LM_CADR_UNIMPLEMENTED)
		return LM_STATE_STOPPED;
	return write_image(c, out, capacity, size);
}

lm_state_rule_t
lm_state_digest(lm_state_core_t *c, uint8_t *scratch, size_t capacity, uint8_t digest[LM_SHA256_BYTES])
{
	size_t size = 0;
	lm_state_rule_t rule = write_image(c, scratch, capacity, &size);

	if (rule == LM_STATE_OK)
		lm_sha256(scratch, size, digest);
	/* No loadable image of a stopped machine is left behind. */
	for (size_t i = 0; i < size; i++)
		scratch[i] = 0;
	return rule;
}

/* ---- Loading ---- */

/* Every refusal of section 5 after the reader's and the supply's, in the contract's order. */
static lm_state_rule_t
refusal(const lm_state_core_t *c, const lm_state_view_t *v)
{
	lm_state_identity_t id;
	lm_state_disk_t disk;

	lm_state_view_identity(v, &id);
	lm_state_view_disk(v, &disk);
	if (lm_state_view_configured_frames(v) != c->memory->physical.frames)
		return LM_STATE_FRAMES_OTHER;
	if (id.disk_blocks != c->identity.disk_blocks ||
	    !same(id.disk_sha256, c->identity.disk_sha256, LM_SHA256_BYTES) ||
	    !lm_disk_attached() || lm_disk_blocks() != c->identity.disk_blocks)
		return LM_STATE_DISK_OTHER;
	/*
	 * An image of a persistent overlay names it: the attached overlay must
	 * be that one at that generation, and holds the blocks itself. An
	 * image that records its own blocks loads only into the in-memory
	 * overlay, whose identifier is zero, so its blocks never enter a
	 * persistent overlay behind the host's write path.
	 */
	if (!all_zero(disk.overlay, LM_STATE_OVERLAY_BYTES) || !all_zero(c->overlay_id, LM_STATE_OVERLAY_BYTES)) {
		if (!same(disk.overlay, c->overlay_id, LM_STATE_OVERLAY_BYTES) ||
		    disk.generation != lm_disk_write_generation())
			return LM_STATE_OVERLAY_GENERATION;
		return LM_STATE_OK;
	}
	if (lm_state_view_blocks(v) > lm_disk_overlay_capacity())
		return LM_STATE_OVERLAY_CAPACITY;
	if (lm_disk_overlay_used() > 0)
		return LM_STATE_OVERLAY_NOT_EMPTY;
	return LM_STATE_OK;
}

/* The device models from DEVS, which the reader has checked field by field. */
static void
devs_in(lm_state_core_t *c, const lm_state_view_t *v)
{
	const uint8_t *p = lm_state_view_devs(v) + VERSION_BYTES;

	for (uint32_t b = 0; b < LM_STATE_DEVS_BLOCKS; b++) {
		uint32_t stored;
		void *state = block_state(c, b, &stored);

		p += BLOCK_HEADER_BYTES;
		for (uint32_t w = 0; w < stored; w++)
			set_state_word(state, w, get32(p + 4u * w));
		p += 4u * lm_state_devs_blocks[b].field_words;
	}
	/*
	 * A record can hold a request with interrupt-status bit 10 set and bit
	 * 15 clear, a state no operation leaves; presenting every held request
	 * now gives it the bus interface as the next write of 766040 would.
	 */
	for (uint32_t d = 0; d < LM_CADR_DEVICE_COUNT; d++)
		lm_cadr_interrupt_present(c->memory, (lm_cadr_device_t)d);
}

/* The overlay from DISK: its records, at the image's write generation. Checked by refusal(). */
static void
overlay_in(const lm_state_view_t *v, const lm_state_disk_t *disk)
{
	if (!all_zero(disk->overlay, LM_STATE_OVERLAY_BYTES))
		return; /* the attached persistent overlay holds the blocks */
	(void)lm_disk_reset_overlay(disk->generation, lm_state_view_partial(v));
	for (uint32_t i = 0; i < lm_state_view_blocks(v); i++) {
		uint32_t number;
		const uint8_t *bytes = lm_state_view_block(v, i, &number);

		/* K3 and K4 make the numbers distinct and on the disk; refusal() the room. */
		(void)lm_disk_record(number, bytes);
	}
}

lm_state_rule_t
lm_load_state(lm_state_core_t *c, const uint8_t *image, size_t size, uint64_t limit,
    const uint8_t *prom, size_t prom_size, const uint8_t *imem, size_t imem_size,
    const uint8_t *dmem, size_t dmem_size)
{
	lm_state_bounds_t bounds = { .limit = limit, .frames = c->memory->physical.frames,
	                             .disk_blocks = c->identity.disk_blocks };
	uint64_t prom_words[LM_CADR_PROM_WORDS];
	size_t prom_count;
	lm_state_view_t v;
	lm_state_disk_t disk;
	bool omit_imem, omit_dmem;
	lm_cadr_fetch_t *fetch = c->cpu->fetch;
	bool deterministic = c->cpu->deterministic;
	lm_state_rule_t rule;

	if ((rule = lm_state_image_read(image, size, &bounds, &v)) != LM_STATE_OK)
		return rule;
	if (prom == NULL || !lm_cadr_prom_read(prom, prom_size, prom_words, &prom_count))
		return LM_STATE_PROM_OTHER;
	/* What the image omits, before the supply fills the view: a save omits it again. */
	omit_imem = v.payload[LM_STATE_SECTION_IMEM] == NULL;
	omit_dmem = v.payload[LM_STATE_SECTION_DMEM] == NULL;
	if ((rule = lm_state_view_supply(&v, imem, imem_size, dmem, dmem_size)) != LM_STATE_OK ||
	    (rule = refusal(c, &v)) != LM_STATE_OK)
		return rule;

	/* Nothing above wrote; from here the load cannot fail. */
	lm_cadr_fetch_power_on(fetch);
	(void)lm_cadr_fetch_load_prom(fetch, prom_words, prom_count);
	lm_cadr_init(c->cpu, fetch);
	c->cpu->deterministic = deterministic;
	lm_state_view_cpu(&v, c->cpu);
	/* Not in the image: the position in a log of every input the saving run delivered. */
	c->cpu->log_position = c->cpu->counts.events_delivered;
	for (size_t i = 0; i < sizeof *c->measure; i++)
		((uint8_t *)c->measure)[i] = 0;
	lm_state_view_memory(&v, &c->memory->physical);
	c->partial = lm_state_view_partial(&v);
	c->omit_imem = omit_imem;
	c->omit_dmem = omit_dmem;
	/* The supply held both to IDNT's digests, which a save compares the contents with. */
	if (omit_imem || omit_dmem)
		lm_state_memory_digests(c->cpu, c->imem_sha256, c->dmem_sha256);
	devs_in(c, &v);
	lm_state_view_disk(&v, &disk);
	overlay_in(&v, &disk);
	lm_state_view_identity(&v, &c->identity);
	return LM_STATE_OK;
}
