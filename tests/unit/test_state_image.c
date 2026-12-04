/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The C state image reader and writer (lm/state_image.h) against the
 * reader-rule samples of docs/state-contract.md section 4, which
 * tests/fuzz/state-image-seeds writes and make check-unit names in
 * LM_STATE_IMAGE_SEEDS: both base images are accepted, every sample is
 * rejected with its rule, and an image read and written again is
 * byte-identical, with and without every pending item present. The
 * samples run in a core of 4 frames, the host declaring V's base disk of
 * 8 blocks, and the host limit the absolute maximum unless a sample gives
 * its own.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lm/cadr.h"
#include "lm/state_image.h"
#include "lm_test.h"

#define FRAMES 4u
#define DISK_BLOCKS 8u
#define IMAGE_MAX (UINT64_C(1) << 24) /* far above any sample */

static uint8_t *
read_seed(const char *name, size_t *size)
{
	const char *dir = getenv("LM_STATE_IMAGE_SEEDS");
	char path[1024];
	uint8_t *bytes;
	FILE *f;
	long n;

	if (dir == NULL || snprintf(path, sizeof path, "%s/%s.lmstate", dir, name) >= (int)sizeof path)
		return NULL;
	if ((f = fopen(path, "rb")) == NULL)
		return NULL;
	if (fseek(f, 0, SEEK_END) != 0 || (n = ftell(f)) < 0 || (uint64_t)n > IMAGE_MAX ||
	    fseek(f, 0, SEEK_SET) != 0 || (bytes = malloc((size_t)n + 1)) == NULL) {
		fclose(f);
		return NULL;
	}
	*size = fread(bytes, 1, (size_t)n, f);
	fclose(f);
	return bytes;
}

static lm_state_rule_t
read_with(const uint8_t *image, size_t size, uint64_t limit, lm_state_view_t *view)
{
	lm_state_bounds_t bounds = { .limit = limit, .frames = FRAMES, .disk_blocks = DISK_BLOCKS };

	return lm_state_image_read(image, size, &bounds, view);
}

LM_TEST(state_image_accepts_both_base_images)
{
	static const char *const bases[] = { "V", "Vp" };

	for (size_t i = 0; i < 2; i++) {
		size_t size = 0;
		uint8_t *image = read_seed(bases[i], &size);
		lm_state_view_t view;

		LM_CHECK(image != NULL);
		if (image == NULL)
			continue;
		LM_CHECK(read_with(image, size, UINT64_MAX, &view) == LM_STATE_OK);
		LM_CHECK(lm_state_view_partial(&view) == (i == 1));
		LM_CHECK(lm_state_view_frames(&view) == 2 && lm_state_view_blocks(&view) == 2);
		free(image);
	}
}

static uint64_t
le(const uint8_t *p, uint32_t size)
{
	uint64_t v = 0;

	for (uint32_t b = size; b-- > 0;)
		v = v << 8 | p[b];
	return v;
}

/* Nothing relates vtime to icount (state contract 1.4): Vt has icount 7 and vtime 6. */
LM_TEST(state_image_accepts_vtime_below_icount)
{
	size_t size = 0;
	uint8_t *image = read_seed("Vt", &size);
	lm_state_view_t view;

	LM_CHECK(image != NULL);
	if (image == NULL)
		return;
	LM_CHECK(read_with(image, size, UINT64_MAX, &view) == LM_STATE_OK);
	LM_CHECK(le(view.payload[LM_STATE_SECTION_CPU] + LM_STATE_CPU_ICOUNT_AT, 8) == 7u);
	LM_CHECK(le(view.payload[LM_STATE_SECTION_CPU] + LM_STATE_CPU_VTIME_AT, 8) == 6u);
	free(image);
}

LM_TEST(state_image_rejects_every_sample_with_its_rule)
{
	const char *dir = getenv("LM_STATE_IMAGE_SEEDS");
	char path[1024], line[256];
	unsigned samples = 0;
	FILE *manifest;

	/* make check-unit sets LM_STATE_IMAGE_SEEDS to the samples it writes. */
	LM_CHECK(dir != NULL && snprintf(path, sizeof path, "%s/MANIFEST", dir) < (int)sizeof path);
	if (dir == NULL || (manifest = fopen(path, "r")) == NULL) {
		LM_CHECK(false);
		return;
	}
	while (fgets(line, sizeof line, manifest) != NULL) {
		char name[128], rule[16], limit[32];
		size_t size = 0;
		uint8_t *image;
		lm_state_view_t view;
		lm_state_rule_t got;

		if (sscanf(line, "%127s %15s %31s", name, rule, limit) != 3) {
			LM_CHECK(false);
			continue;
		}
		image = read_seed(name, &size);
		LM_CHECK(image != NULL);
		if (image == NULL)
			continue;
		got = read_with(image, size, strcmp(limit, "-") == 0 ? UINT64_MAX : strtoull(limit, NULL, 10), &view);
		if (strcmp(lm_state_rule_name(got), rule) != 0)
			fprintf(stderr, "state image sample %s: %s, want %s\n", name, lm_state_rule_name(got), rule);
		LM_CHECK(strcmp(lm_state_rule_name(got), rule) == 0);
		samples++;
		free(image);
	}
	fclose(manifest);
	LM_CHECK(samples > 100);
}

/* A machine filled from a view, and the writer's source over it. */
typedef struct machine {
	lm_cadr_t cpu;
	uint32_t words[FRAMES * LM_STATE_FRAME_WORDS];
	lm_cadr_physical_t memory;
	lm_state_identity_t identity;
	lm_state_source_t source;
} machine_t;

static machine_t machine_a, machine_b;
static uint8_t out[1u << 20];

static const uint8_t *
view_block(const void *context, uint32_t i, uint32_t *number)
{
	return lm_state_view_block(context, i, number);
}

static void
load(machine_t *m, const lm_state_view_t *view, lm_cadr_fetch_t *fetch)
{
	lm_cadr_init(&m->cpu, fetch);
	lm_state_view_cpu(view, &m->cpu);
	m->memory = (lm_cadr_physical_t){ .words = m->words, .frames = lm_state_view_configured_frames(view) };
	lm_state_view_memory(view, &m->memory);
	lm_state_view_identity(view, &m->identity);
	m->source = (lm_state_source_t){
		.identity = &m->identity, .cpu = &m->cpu, .memory = &m->memory,
		.partial = lm_state_view_partial(view),
		.omit_imem = view->payload[LM_STATE_SECTION_IMEM] == NULL,
		.omit_dmem = view->payload[LM_STATE_SECTION_DMEM] == NULL,
		.blocks = { .count = lm_state_view_blocks(view), .context = view, .record = view_block },
		.devs = lm_state_view_devs(view),
	};
	lm_state_view_disk(view, &m->source.disk);
}

static lm_cadr_fetch_t *
new_fetch(void)
{
	void *storage = malloc(lm_cadr_fetch_size());

	return storage == NULL ? NULL : lm_cadr_fetch_init(storage, lm_cadr_fetch_size());
}

/*
 * What a load of a partial image is given for its omitted sections: the
 * control store and dispatch memory of the complete image v.
 */
static void
supply(lm_cadr_t *m, const lm_state_view_t *v)
{
	for (uint32_t i = 0; i < LM_STATE_IMEM_WORDS_COUNT; i++)
		lm_cadr_fetch_store(m->fetch, i, le(v->payload[LM_STATE_SECTION_IMEM] + 8u * i, 8));
	for (uint32_t i = 0; i < LM_STATE_DMEM_WORDS_COUNT; i++)
		m->dmem[i] = (uint32_t)le(v->payload[LM_STATE_SECTION_DMEM] + 4u * i, 4);
}

LM_TEST(state_image_round_trips_both_base_images_byte_for_byte)
{
	static const char *const bases[] = { "V", "Vp" };
	lm_cadr_fetch_t *fetch = new_fetch();
	size_t complete_size = 0;
	uint8_t *complete = read_seed("V", &complete_size);
	lm_state_view_t v;

	LM_CHECK(fetch != NULL && complete != NULL);
	if (complete == NULL || read_with(complete, complete_size, UINT64_MAX, &v) != LM_STATE_OK) {
		LM_CHECK(false);
		goto out;
	}
	for (size_t i = 0; fetch != NULL && i < 2; i++) {
		size_t size = 0, written = 0;
		uint8_t *image = read_seed(bases[i], &size);
		lm_state_view_t view;

		if (image == NULL || read_with(image, size, UINT64_MAX, &view) != LM_STATE_OK) {
			LM_CHECK(false);
			free(image);
			continue;
		}
		load(&machine_a, &view, fetch);
		if (view.payload[LM_STATE_SECTION_IMEM] == NULL)
			supply(&machine_a.cpu, &v);
		LM_CHECK(lm_state_image_size(&machine_a.source) == size);
		memset(out, 0xa5, sizeof out);
		LM_CHECK(lm_state_image_write(&machine_a.source, out, sizeof out, &written) == LM_STATE_OK);
		LM_CHECK(written == size && memcmp(out, image, size) == 0);
		free(image);
	}
out:
	free(complete);
	free(fetch);
}

LM_TEST(state_image_round_trips_every_pending_item)
{
	lm_cadr_fetch_t *fa = new_fetch(), *fb = new_fetch();
	size_t size = 0, written = 0, again = 0;
	uint8_t *image = read_seed("V", &size);
	static uint8_t second[1u << 20];
	lm_state_view_t view, back;
	lm_cadr_t *a = &machine_a.cpu, *b = &machine_b.cpu;

	if (fa == NULL || fb == NULL || image == NULL || read_with(image, size, UINT64_MAX, &view) != LM_STATE_OK) {
		LM_CHECK(false);
		goto out;
	}
	load(&machine_a, &view, fa);
	a->pending.inhibit = true;
	a->pending.oa = UINT64_C(0x123456789abc);
	a->pending.md_due = 2;
	a->pending.md_word = 0xdeadbeefu;
	a->pending.cs_write_due = true;
	a->pending.cs_write_address = 0x3fffu;
	a->pending.cs_write_word = UINT64_C(0xfedcba987654);
	a->pending.unpc = 0x1234u;
	a->pending.advance_due = true;
	a->halted = a->page_fault = a->need_fetch = true;
	a->counts.timer_due = 33334u;
	/* Every other CPU field distinct and nonzero, so a dropped one shows. */
	a->counts.steps = 101u;
	a->counts.icount = 102u;
	a->counts.vtime = 103u;
	a->counts.events_delivered = 104u;
	a->q = 105u;
	a->vma = 106u;
	a->md = 107u;
	a->lc = 108u;
	a->interrupt_control = 0x14000000u;
	a->upc = 109u;
	a->dispatch_constant = 110u;
	a->pdl_pointer = 111u;
	a->pdl_index = 112u;
	a->spc_pointer = 13u;
	a->opc[7] = 114u;
	a->spc[31] = 115u;
	a->m_memory[31] = 116u;
	lm_cadr_fetch_load_mode(a->fetch, 0x20u, true);
	LM_CHECK(lm_state_image_write(&machine_a.source, out, sizeof out, &written) == LM_STATE_OK);
	LM_CHECK(read_with(out, written, UINT64_MAX, &back) == LM_STATE_OK);
	load(&machine_b, &back, fb);
	LM_CHECK(b->pending.inhibit && b->pending.oa == a->pending.oa && b->pending.md_due == 2);
	LM_CHECK(b->pending.md_word == a->pending.md_word && b->pending.cs_write_due && b->pending.advance_due);
	LM_CHECK(b->pending.cs_write_address == 0x3fffu && b->pending.cs_write_word == a->pending.cs_write_word);
	LM_CHECK(b->pending.unpc == 0x1234u && b->halted && b->page_fault && b->need_fetch);
	LM_CHECK(b->counts.timer_due == 33334u);
	LM_CHECK(b->counts.steps == 101u && b->counts.icount == 102u && b->counts.vtime == 103u);
	LM_CHECK(b->counts.events_delivered == 104u && b->q == 105u && b->vma == 106u && b->md == 107u);
	LM_CHECK(b->lc == 108u && b->interrupt_control == 0x14000000u && b->upc == 109u);
	LM_CHECK(b->dispatch_constant == 110u && b->pdl_pointer == 111u && b->pdl_index == 112u);
	LM_CHECK(b->spc_pointer == 13u && b->opc[7] == 114u && b->spc[31] == 115u && b->m_memory[31] == 116u);
	LM_CHECK(lm_cadr_fetch_mode(b->fetch) == 0x20u && lm_cadr_fetch_prom_disable_due(b->fetch));
	LM_CHECK(lm_state_image_write(&machine_b.source, second, sizeof second, &again) == LM_STATE_OK);
	LM_CHECK(again == written && memcmp(second, out, written) == 0);
out:
	free(image);
	free(fa);
	free(fb);
}

/* A bus that grants every request; a read answers a fixed word. */
static lm_cadr_bus_result_t
grant(void *context, lm_cadr_t *m, lm_cadr_request_t request, uint32_t *value,
      lm_cadr_access_t *access)
{
	(void)context;
	(void)m;
	(void)request;
	(void)access;
	*value = 0x5a5au;
	return LM_CADR_BUS_OK;
}

/* One step of a machine; true if it ran on. */
static bool
step_one(lm_cadr_t *m)
{
	static const lm_cadr_bus_t bus = { .call = grant };
	lm_cadr_measure_t measure = { 0 };
	lm_cadr_stop_t stop;

	return lm_step(m, &measure, &bus, &stop) == LM_CADR_OK;
}

/*
 * 1.3, resume after any step: saved between a main-loop return and the
 * step that makes the advance it made due, loaded into a fresh core and
 * run on, the machine equals the one that was never saved.
 */
LM_TEST(state_image_resumes_a_due_stream_advance)
{
	/* A JUMP that always returns (cadr.json fields, transfer_types). */
	static const uint64_t ret = (uint64_t)LM_CADR_CLASS_JUMP << LM_CADR_F_OPCODE_POS |
	    (uint64_t)LM_CADR_XFER_RETURN << LM_CADR_F_JUMP_TRANSFER_POS |
	    UINT64_C(1) << LM_CADR_F_JUMP_TEST_KIND_POS |
	    (uint64_t)LM_CADR_JCOND_JUMP_ALWAYS << LM_CADR_F_JUMP_TEST_POS;
	static uint8_t saved[1u << 20], resumed[1u << 20];
	lm_cadr_fetch_t *fa = new_fetch(), *fb = new_fetch();
	size_t size = 0, written = 0, again = 0;
	uint8_t *image = read_seed("V", &size);
	lm_state_view_t view, back;
	lm_cadr_t *a = &machine_a.cpu, *b = &machine_b.cpu;

	if (fa == NULL || fb == NULL || image == NULL || read_with(image, size, UINT64_MAX, &view) != LM_STATE_OK) {
		LM_CHECK(false);
		goto out;
	}
	load(&machine_a, &view, fa);
	lm_cadr_fetch_load_mode(a->fetch, UINT32_C(1) << LM_CADR_MODE_PROMDISABLE_POS, false);
	lm_cadr_fetch_store(a->fetch, 10, ret);
	lm_cadr_fetch_store(a->fetch, 11, 0); /* the word whose step makes the advance */
	a->upc = 10;
	a->pending = (lm_cadr_pending_t){ .unpc = 11 };
	a->halted = false;
	a->lc = 0x1234;
	a->need_fetch = true;
	a->spc_pointer = 1;
	a->spc[1] = UINT32_C(1) << 14 | 0x100;
	LM_CHECK(step_one(a) && a->pending.advance_due && a->lc == 0x1234);
	LM_CHECK(lm_state_image_write(&machine_a.source, saved, sizeof saved, &written) == LM_STATE_OK);
	LM_CHECK(read_with(saved, written, UINT64_MAX, &back) == LM_STATE_OK);
	LM_CHECK((back.payload[LM_STATE_SECTION_CPU][LM_STATE_CPU_BITS_AT] & 0x10u) != 0);
	load(&machine_b, &back, fb);
	LM_CHECK(b->pending.advance_due);
	LM_CHECK(step_one(a) && step_one(b));
	LM_CHECK(a->lc == 0x1236 && a->vma == 0x48d && !a->pending.advance_due);
	LM_CHECK(lm_state_image_write(&machine_a.source, saved, sizeof saved, &written) == LM_STATE_OK);
	LM_CHECK(lm_state_image_write(&machine_b.source, resumed, sizeof resumed, &again) == LM_STATE_OK);
	LM_CHECK(again == written && memcmp(saved, resumed, written) == 0);
out:
	free(image);
	free(fa);
	free(fb);
}

static const uint8_t *
reversed_block(const void *context, uint32_t i, uint32_t *number)
{
	const uint8_t *r = lm_state_view_block(context, 1 - i, number);

	return r;
}

LM_TEST(state_image_writer_reports_what_its_source_breaks)
{
	lm_cadr_fetch_t *fetch = new_fetch();
	size_t size = 0, written = 0;
	uint8_t *image = read_seed("V", &size);
	lm_state_view_t view;
	uint64_t next_tick;

	if (fetch == NULL || image == NULL || read_with(image, size, UINT64_MAX, &view) != LM_STATE_OK) {
		LM_CHECK(false);
		goto out;
	}
	load(&machine_a, &view, fetch);
	LM_CHECK(lm_state_image_write(&machine_a.source, out, size - 1, &written) == LM_STATE_ESPACE);
	machine_a.source.blocks.record = reversed_block;
	LM_CHECK(lm_state_image_write(&machine_a.source, out, sizeof out, &written) == LM_STATE_K3);
	machine_a.source.blocks.record = view_block;
	next_tick = machine_a.cpu.counts.next_tick;
	machine_a.cpu.counts.next_tick = 1;
	LM_CHECK(lm_state_image_write(&machine_a.source, out, sizeof out, &written) == LM_STATE_C3);
	machine_a.cpu.counts.next_tick = next_tick;
	LM_CHECK(lm_state_image_write(&machine_a.source, out, sizeof out, &written) == LM_STATE_OK);
	/* An absent frame has no contents, so a complete image cannot record it as zero. */
	lm_cadr_physical_reset_frame(&machine_a.memory, 2, false);
	LM_CHECK(lm_state_image_write(&machine_a.source, out, sizeof out, &written) == LM_STATE_ESOURCE);
out:
	free(image);
	free(fetch);
}
