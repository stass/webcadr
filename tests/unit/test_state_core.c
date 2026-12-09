/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Loading and saving state images (lm/state_core.h; docs/state-contract.md
 * 5 and 7): the facts of a prefix, every load refusal with the machine and
 * the overlay byte-identical before and after, the save refusals, a load
 * and save that gives the image back, the held interrupt request presented
 * after a load, and the cut-at-every-step harness from power-on. The
 * images are the samples tests/fuzz/state-image-seeds writes
 * (LM_STATE_IMAGE_SEEDS): V and Vp, of 4 frames and a disk of 8 blocks.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "lm/disk_overlay.h"
#include "lm/sha256.h"
#include "lm/state_core.h"
#include "lm_test.h"
#include "small_disk.h"
#include "../../tools/lm/cut.h"
#include "../../tools/lm/file.h"

#define PROM "tests/fixtures/100/microload/promh.mcr"
#define DISK_BLOCKS 8u
#define MAX_FRAMES 8u
#define LIMIT UINT64_MAX

static bool
read_named(const char *name, lm_file_bytes_t *out)
{
	const char *dir = getenv("LM_STATE_IMAGE_SEEDS");
	char path[1024];

	return dir != NULL && snprintf(path, sizeof path, "%s/%s.lmstate", dir, name) < (int)sizeof path &&
	       lm_read_file(path, UINT64_C(1) << 24, out);
}

/* A machine of the samples' shape: the core and everything it names. */
typedef struct rig {
	lm_cadr_t cpu;
	lm_cadr_measure_t measure;
	lm_cadr_memory_t memory;
	lm_cadr_disk_t disk;
	lm_cadr_iob_t iob;
	lm_cadr_tv_t tv;
	lm_cadr_chaos_t chaos;
	void *fetch;
	uint32_t words[MAX_FRAMES * LM_STATE_FRAME_WORDS];
	lm_disk_label_t label;
	uint32_t slots[DISK_BLOCKS];
	uint8_t overlay[DISK_BLOCKS][LM_DISK_BLOCK_BYTES];
	lm_state_core_t core;
} rig_t;

static rig_t rig;
static lm_file_bytes_t prom;

static bool
store_read(void *context, uint32_t block, uint8_t bytes[LM_CADR_DISK_BLOCK_BYTES])
{
	(void)context;
	return lm_disk_read_block(block, bytes);
}

static bool
store_write(void *context, uint32_t block, const uint8_t bytes[LM_CADR_DISK_BLOCK_BYTES])
{
	(void)context;
	return lm_disk_write_block(block, bytes);
}

/*
 * Powers rig on with frames frames and an overlay of capacity blocks,
 * declaring as its base the disk image identifies.
 */
static bool
rig_power_on(uint32_t frames, uint32_t capacity, const lm_file_bytes_t *image)
{
	uint64_t words[LM_CADR_PROM_WORDS];
	size_t count;
	lm_state_view_t view;
	lm_cadr_disk_store_t store = {.read = store_read, .write = store_write, .cylinders = 1, .heads = 1,
	                              .blocks_per_track = DISK_BLOCKS, .blocks = DISK_BLOCKS};

	if ((prom.bytes == NULL && !lm_read_file(PROM, LM_CADR_PROM_IMAGE_BYTES, &prom)) ||
	    !lm_cadr_prom_read(prom.bytes, prom.size, words, &count))
		return false;
	free(rig.fetch);
	memset(&rig, 0, sizeof rig);
	rig.label = (lm_disk_label_t){.cylinders = 1, .heads = 1, .blocks_per_track = DISK_BLOCKS,
	                              .blocks_per_cylinder = DISK_BLOCKS, .blocks = DISK_BLOCKS};
	if ((rig.fetch = malloc(lm_cadr_fetch_size())) == NULL ||
	    !lm_cadr_memory_init(&rig.memory, rig.words, frames * LM_STATE_FRAME_WORDS, frames) ||
	    !lm_cadr_power_on(&rig.cpu, lm_cadr_fetch_init(rig.fetch, lm_cadr_fetch_size()), &rig.measure, words,
	                      count) ||
	    !lm_disk_attach(&(lm_disk_config_t){.label = &rig.label, .slots = rig.slots,
	                                        .overlay = rig.overlay, .capacity = capacity}) ||
	    !lm_cadr_disk_init(&rig.disk, &rig.memory, &store) ||
	    !lm_cadr_iob_init(&rig.iob, &rig.cpu, &rig.memory, &(lm_cadr_iob_host_t){.click = NULL}) ||
	    !lm_cadr_tv_init(&rig.tv, &rig.memory) ||
	    !lm_cadr_chaos_init(&rig.chaos, &rig.memory, &rig.label, NULL, &(lm_cadr_chaos_host_t){.transmit = NULL}) ||
	    lm_state_image_read(image->bytes, image->size, &(lm_state_bounds_t){LIMIT, 4, DISK_BLOCKS}, &view) !=
	        LM_STATE_OK)
		return false;
	rig.cpu.deterministic = true;
	rig.core = (lm_state_core_t){.cpu = &rig.cpu, .measure = &rig.measure, .memory = &rig.memory,
	                             .disk = &rig.disk, .iob = &rig.iob, .tv = &rig.tv, .chaos = &rig.chaos};
	lm_state_view_identity(&view, &rig.core.identity);
	return true;
}

/* The digest of everything a load may change: the machine, its fetch source and the overlay. */
static void
snapshot(uint8_t digest[LM_SHA256_BYTES])
{
	lm_sha256_t ctx;
	uint64_t generation = lm_disk_write_generation();
	uint32_t used = lm_disk_overlay_used();

	lm_sha256_init(&ctx);
	lm_sha256_update(&ctx, &rig, offsetof(rig_t, label));
	lm_sha256_update(&ctx, rig.fetch, lm_cadr_fetch_size());
	lm_sha256_update(&ctx, rig.slots, sizeof rig.slots);
	lm_sha256_update(&ctx, rig.overlay, sizeof rig.overlay);
	lm_sha256_update(&ctx, &generation, sizeof generation);
	lm_sha256_update(&ctx, &used, sizeof used);
	lm_sha256_update(&ctx, &rig.core, sizeof rig.core);
	lm_sha256_final(&ctx, digest);
}

/* Loads image and requires want, and for a refusal that nothing changed. */
static void
check_load_sized(const lm_file_bytes_t *image, const uint8_t *prom_bytes, const uint8_t *imem, size_t imem_size,
                 const uint8_t *dmem, lm_state_rule_t want)
{
	uint8_t before[LM_SHA256_BYTES], after[LM_SHA256_BYTES];
	lm_state_rule_t got;

	snapshot(before);
	got = lm_load_state(&rig.core, image->bytes, image->size, LIMIT, prom_bytes, LM_CADR_PROM_IMAGE_BYTES, imem,
	                    imem_size, dmem, LM_STATE_DMEM_SIZE);
	snapshot(after);
	if (got != want)
		fprintf(stderr, "load: %s, want %s\n", lm_state_rule_name(got), lm_state_rule_name(want));
	LM_CHECK(got == want);
	LM_CHECK(want == LM_STATE_OK || memcmp(before, after, sizeof before) == 0);
}

static void
check_load(const lm_file_bytes_t *image, const uint8_t *prom_bytes, const uint8_t *imem, const uint8_t *dmem,
           lm_state_rule_t want)
{
	check_load_sized(image, prom_bytes, imem, LM_STATE_IMEM_SIZE, dmem, want);
}

LM_TEST(state_facts_reads_both_base_prefixes_and_rejects_by_their_rules)
{
	static const struct {
		const char *name;
		lm_state_rule_t rule;
		uint64_t limit;
	} rejected[] = {{"size-over-max", LM_STATE_F2, LIMIT}, {"size-over-limit", LM_STATE_F2, 0},
	                {"frames-0", LM_STATE_P2, LIMIT}, {"disk-blocks-0", LM_STATE_I3, LIMIT}};
	lm_file_bytes_t v, vp;
	lm_state_facts_t facts;

	LM_CHECK(read_named("V", &v) && read_named("Vp", &vp));
	if (v.bytes == NULL || vp.bytes == NULL)
		return;
	/* Both are longer than the prefix: their devices' record alone is 180,368 bytes. */
	LM_CHECK(v.size > LM_STATE_PREFIX_BYTES && vp.size > LM_STATE_PREFIX_BYTES);
	LM_CHECK(lm_state_facts(v.bytes, LM_STATE_PREFIX_BYTES, LIMIT, &facts) == LM_STATE_OK);
	LM_CHECK(facts.file_size == v.size && facts.frames == 4 && facts.disk_blocks == DISK_BLOCKS);
	LM_CHECK(!facts.partial && facts.imem && facts.dmem);
	LM_CHECK(lm_state_facts(vp.bytes, LM_STATE_PREFIX_BYTES, LIMIT, &facts) == LM_STATE_OK);
	LM_CHECK(facts.partial && !facts.imem && !facts.dmem && facts.frames == 4);
	/* A prefix other than min(file size, LM_STATE_PREFIX_BYTES) is F1. */
	LM_CHECK(lm_state_facts(v.bytes, v.size, LIMIT, &facts) == LM_STATE_F1);
	LM_CHECK(lm_state_facts(vp.bytes, LM_STATE_PREFIX_BYTES - 8, LIMIT, &facts) == LM_STATE_F1);
	for (size_t i = 0; i < sizeof rejected / sizeof rejected[0]; i++) {
		lm_file_bytes_t s;
		uint64_t limit = rejected[i].limit != 0 ? rejected[i].limit : v.size - 8;
		size_t prefix;

		LM_CHECK(read_named(rejected[i].name, &s));
		if (s.bytes == NULL)
			continue;
		prefix = s.size < LM_STATE_PREFIX_BYTES ? s.size : LM_STATE_PREFIX_BYTES;
		LM_CHECK(lm_state_facts(s.bytes, prefix, limit, &facts) == rejected[i].rule);
		free(s.bytes);
	}
	free(v.bytes);
	free(vp.bytes);
}

LM_TEST(state_load_refuses_every_section_5_sample_changing_nothing)
{
	lm_file_bytes_t v, vp, with_id;
	lm_state_view_t view;
	uint8_t prom_other[LM_CADR_PROM_IMAGE_BYTES], imem[LM_STATE_IMEM_SIZE], dmem[LM_STATE_DMEM_SIZE];
	uint8_t imem_other[LM_STATE_IMEM_SIZE], dmem_other[LM_STATE_DMEM_SIZE], block[LM_DISK_BLOCK_BYTES] = {0};
	size_t written;

	LM_CHECK(read_named("V", &v) && read_named("Vp", &vp));
	if (v.bytes == NULL || vp.bytes == NULL || !rig_power_on(4, DISK_BLOCKS, &v) ||
	    lm_state_image_read(v.bytes, v.size, &(lm_state_bounds_t){LIMIT, 4, DISK_BLOCKS}, &view) != LM_STATE_OK) {
		LM_CHECK(false);
		return;
	}
	memcpy(prom_other, prom.bytes, sizeof prom_other);
	prom_other[100] ^= 1;
	memcpy(imem, view.payload[LM_STATE_SECTION_IMEM], sizeof imem);
	memcpy(dmem, view.payload[LM_STATE_SECTION_DMEM], sizeof dmem);
	memcpy(imem_other, imem, sizeof imem);
	imem_other[8] ^= 1;
	memcpy(dmem_other, dmem, sizeof dmem);
	dmem_other[4] ^= 1;

	check_load(&v, prom_other, NULL, NULL, LM_STATE_PROM_OTHER);
	check_load(&vp, prom.bytes, NULL, dmem, LM_STATE_IMEM_MISSING);
	check_load(&vp, prom.bytes, imem, NULL, LM_STATE_DMEM_MISSING);
	check_load(&vp, prom.bytes, imem_other, dmem, LM_STATE_IMEM_OTHER);
	check_load(&vp, prom.bytes, imem, dmem_other, LM_STATE_DMEM_OTHER);
	check_load_sized(&vp, prom.bytes, imem, LM_STATE_IMEM_SIZE - 8, dmem, LM_STATE_IMEM_OTHER);
	rig.core.identity.disk_sha256[0] ^= 1;
	check_load(&v, prom.bytes, NULL, NULL, LM_STATE_DISK_OTHER);
	LM_CHECK(rig_power_on(8, DISK_BLOCKS, &v));
	check_load(&v, prom.bytes, NULL, NULL, LM_STATE_FRAMES_OTHER);
	LM_CHECK(rig_power_on(4, 1, &v));
	check_load(&v, prom.bytes, NULL, NULL, LM_STATE_OVERLAY_CAPACITY);
	LM_CHECK(rig_power_on(4, DISK_BLOCKS, &v) && lm_disk_write_block(3, block));
	check_load(&v, prom.bytes, NULL, NULL, LM_STATE_OVERLAY_NOT_EMPTY);

	/* A persistent overlay's image: refused at another generation, loaded at its own. */
	LM_CHECK(rig_power_on(4, DISK_BLOCKS, &v));
	check_load(&v, prom.bytes, NULL, NULL, LM_STATE_OK);
	rig.core.overlay_id[0] = 7;
	with_id.size = (size_t)lm_save_state_size(&rig.core);
	LM_CHECK((with_id.bytes = malloc(with_id.size)) != NULL);
	if (with_id.bytes == NULL)
		return;
	LM_CHECK(lm_save_state(&rig.core, with_id.bytes, with_id.size, &written) == LM_STATE_OK);
	LM_CHECK(lm_disk_reset_overlay(lm_disk_write_generation() + 1u, false));
	check_load(&with_id, prom.bytes, NULL, NULL, LM_STATE_OVERLAY_GENERATION);
	rig.core.overlay_id[0] = 8;
	LM_CHECK(lm_disk_reset_overlay(lm_disk_write_generation() - 1u, false));
	check_load(&with_id, prom.bytes, NULL, NULL, LM_STATE_OVERLAY_GENERATION);
	rig.core.overlay_id[0] = 7;
	check_load(&with_id, prom.bytes, NULL, NULL, LM_STATE_OK);
	/* An image that records its own blocks never loads into a persistent overlay. */
	check_load(&v, prom.bytes, NULL, NULL, LM_STATE_OVERLAY_GENERATION);

	/* The partial image loads with its control store and dispatch memory supplied. */
	LM_CHECK(rig_power_on(4, DISK_BLOCKS, &vp));
	check_load(&vp, prom.bytes, imem, dmem, LM_STATE_OK);
	LM_CHECK(rig.core.partial && lm_disk_overlay_used() == 2);
	free(with_id.bytes);
	free(v.bytes);
	free(vp.bytes);
}

LM_TEST(state_load_then_save_gives_the_image_back)
{
	lm_file_bytes_t v;
	uint8_t *out;
	size_t written = 0;
	uint64_t generation;

	LM_CHECK(read_named("V", &v));
	if (v.bytes == NULL || !rig_power_on(4, DISK_BLOCKS, &v) || (out = malloc(v.size)) == NULL) {
		LM_CHECK(false);
		return;
	}
	generation = lm_cadr_fetch_generation(rig.cpu.fetch);
	rig.cpu.stopped.status = LM_CADR_FAULT;
	rig.measure.h12[0] = 5;
	check_load(&v, prom.bytes, NULL, NULL, LM_STATE_OK);
	LM_CHECK(lm_cadr_fetch_generation(rig.cpu.fetch) > generation);
	LM_CHECK(rig.cpu.stopped.status == LM_CADR_OK && rig.measure.h12[0] == 0 && rig.cpu.deterministic);
	LM_CHECK(lm_save_state_size(&rig.core) == v.size);
	LM_CHECK(lm_save_state(&rig.core, out, v.size, &written) == LM_STATE_OK);
	LM_CHECK(written == v.size && memcmp(out, v.bytes, v.size) == 0);
	free(out);
	free(v.bytes);
}

/* The control store and dispatch memory Vp omits: V's, which it was cut from. */
static bool
omitted_memories(uint8_t imem[LM_STATE_IMEM_SIZE], uint8_t dmem[LM_STATE_DMEM_SIZE])
{
	lm_file_bytes_t v = {0};
	lm_state_view_t view;
	bool ok = read_named("V", &v) &&
	          lm_state_image_read(v.bytes, v.size, &(lm_state_bounds_t){LIMIT, 4, DISK_BLOCKS}, &view) == LM_STATE_OK;

	if (ok) {
		memcpy(imem, view.payload[LM_STATE_SECTION_IMEM], LM_STATE_IMEM_SIZE);
		memcpy(dmem, view.payload[LM_STATE_SECTION_DMEM], LM_STATE_DMEM_SIZE);
	}
	free(v.bytes);
	return ok;
}

/* Loads Vp into a fresh rig; vp holds the image, which the caller frees. */
static bool
load_vp(lm_file_bytes_t *vp)
{
	static uint8_t imem[LM_STATE_IMEM_SIZE], dmem[LM_STATE_DMEM_SIZE];

	*vp = (lm_file_bytes_t){0};
	if (!read_named("Vp", vp) || !omitted_memories(imem, dmem) || !rig_power_on(4, DISK_BLOCKS, vp))
		return false;
	check_load(vp, prom.bytes, imem, dmem, LM_STATE_OK);
	return true;
}

/* Whether core saves as exactly the bytes of image. */
static bool
saves_as(const lm_file_bytes_t *image)
{
	uint8_t *out = malloc(image->size);
	size_t written = 0;
	bool same = out != NULL && lm_save_state_size(&rig.core) == image->size &&
	            lm_save_state(&rig.core, out, image->size, &written) == LM_STATE_OK && written == image->size &&
	            memcmp(out, image->bytes, image->size) == 0;

	free(out);
	return same;
}

/* A loaded partial image saves back as itself: its omitted sections stay omitted. */
LM_TEST(state_partial_load_then_save_gives_the_image_back)
{
	lm_file_bytes_t vp;

	LM_CHECK(load_vp(&vp));
	LM_CHECK(saves_as(&vp));
	free(vp.bytes);
}

/*
 * A control store changed since the load is saved, not omitted: the image
 * then loads with only the dispatch memory supplied, and the change is
 * kept.
 */
LM_TEST(state_partial_save_keeps_a_changed_control_store)
{
	static uint8_t imem[LM_STATE_IMEM_SIZE], dmem[LM_STATE_DMEM_SIZE];
	lm_file_bytes_t vp, saved = {0};
	size_t written = 0;
	uint64_t word;

	LM_CHECK(load_vp(&vp) && omitted_memories(imem, dmem));
	word = lm_cadr_fetch_control_word(rig.cpu.fetch, 5) ^ 1u;
	lm_cadr_fetch_store(rig.cpu.fetch, 5, word);
	saved.size = (size_t)lm_save_state_size(&rig.core);
	LM_CHECK(saved.size > vp.size + LM_STATE_IMEM_SIZE && (saved.bytes = malloc(saved.size)) != NULL);
	if (saved.bytes != NULL) {
		LM_CHECK(lm_save_state(&rig.core, saved.bytes, saved.size, &written) == LM_STATE_OK);
		LM_CHECK(rig_power_on(4, DISK_BLOCKS, &vp));
		check_load(&saved, prom.bytes, NULL, dmem, LM_STATE_OK);
		LM_CHECK(lm_cadr_fetch_control_word(rig.cpu.fetch, 5) == word);
	}
	free(saved.bytes);
	free(vp.bytes);
}

/*
 * Vp records frames 0 and 1 of its 4: frames 2 and 3 are absent, and the
 * memory side's access to them, read or write, stops FAULT naming it and
 * writes nothing.
 */
LM_TEST(state_partial_load_faults_on_an_absent_frame)
{
	lm_file_bytes_t vp;
	lm_cadr_access_t access = {0};
	uint32_t word = 0;

	LM_CHECK(load_vp(&vp));
	LM_CHECK(lm_cadr_memory_read(&rig.cpu, &rig.memory, 2 * LM_CADR_PAGE_WORDS + 5, &word, &access) ==
	         LM_CADR_BUS_FAULT);
	LM_CHECK(access.address == 2 * LM_CADR_PAGE_WORDS + 5 && access.write == 0);
	LM_CHECK(lm_cadr_memory_write(&rig.cpu, &rig.memory, 3 * LM_CADR_PAGE_WORDS, 42, &access) ==
	         LM_CADR_BUS_FAULT);
	LM_CHECK(access.address == 3 * LM_CADR_PAGE_WORDS && access.write == 1);
	LM_CHECK(lm_cadr_memory_read(&rig.cpu, &rig.memory, LM_CADR_PAGE_WORDS + 5, &word, &access) ==
	         LM_CADR_BUS_OK);
	LM_CHECK(saves_as(&vp));
	free(vp.bytes);
}

LM_TEST(state_save_refuses_a_machine_stopped_fault_or_unimplemented)
{
	static const struct {
		lm_cadr_status_t status;
		lm_state_rule_t want;
	} cases[] = {{LM_CADR_FAULT, LM_STATE_STOPPED}, {LM_CADR_UNIMPLEMENTED, LM_STATE_STOPPED},
	             {LM_CADR_HALT, LM_STATE_OK}};
	lm_file_bytes_t v;
	uint8_t *out;
	size_t written = 0;

	LM_CHECK(read_named("V", &v));
	if (v.bytes == NULL || !rig_power_on(4, DISK_BLOCKS, &v) || (out = malloc(v.size)) == NULL) {
		LM_CHECK(false);
		return;
	}
	check_load(&v, prom.bytes, NULL, NULL, LM_STATE_OK);
	for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
		rig.cpu.stopped.status = cases[i].status;
		LM_CHECK(lm_save_state(&rig.core, out, v.size, &written) == cases[i].want);
	}
	LM_CHECK(lm_save_state(&rig.core, out, v.size - 1, &written) == LM_STATE_ESPACE);
	free(out);
	free(v.bytes);
}

/*
 * The digest of a machine stopped FAULT is the digest of the image it
 * would save running, and the scratch it was written to is cleared: no
 * loadable image of the stopped machine is left behind.
 */
LM_TEST(state_digest_of_a_stopped_machine_leaves_no_image_in_its_scratch)
{
	lm_file_bytes_t v;
	uint8_t *out, *scratch;
	uint8_t want[LM_SHA256_BYTES], got[LM_SHA256_BYTES];
	size_t written = 0;
	bool cleared = true;

	LM_CHECK(read_named("V", &v));
	if (v.bytes == NULL || !rig_power_on(4, DISK_BLOCKS, &v) || (out = malloc(v.size)) == NULL ||
	    (scratch = malloc(v.size)) == NULL) {
		LM_CHECK(false);
		return;
	}
	check_load(&v, prom.bytes, NULL, NULL, LM_STATE_OK);
	LM_CHECK(lm_save_state(&rig.core, out, v.size, &written) == LM_STATE_OK && written == v.size);
	lm_sha256(out, written, want);
	memset(scratch, 0xa5, v.size);
	rig.cpu.stopped.status = LM_CADR_FAULT;
	LM_CHECK(lm_state_digest(&rig.core, scratch, v.size, got) == LM_STATE_OK);
	LM_CHECK(memcmp(got, want, sizeof want) == 0);
	for (size_t i = 0; i < v.size; i++)
		cleared = cleared && scratch[i] == 0;
	LM_CHECK(cleared);
	LM_CHECK(lm_save_state(&rig.core, out, v.size, &written) == LM_STATE_STOPPED);
	free(scratch);
	free(out);
	free(v.bytes);
}

/* A record holding the Chaosnet request with bit 10 set and bit 15 clear: the load presents it. */
LM_TEST(state_load_presents_a_held_interrupt_request)
{
	lm_file_bytes_t v, held;
	size_t written = 0;

	LM_CHECK(read_named("V", &v));
	if (v.bytes == NULL || !rig_power_on(4, DISK_BLOCKS, &v)) {
		LM_CHECK(false);
		return;
	}
	check_load(&v, prom.bytes, NULL, NULL, LM_STATE_OK);
	rig.memory.busi.interrupt_status = UINT32_C(1) << 10;
	rig.chaos.state.csr |= LM_CADR_CHAOS_CSR_TRANSMIT_DONE | LM_CADR_CHAOS_CSR_TRANSMIT_ENABLE;
	held.size = (size_t)lm_save_state_size(&rig.core);
	LM_CHECK((held.bytes = malloc(held.size)) != NULL);
	if (held.bytes == NULL)
		return;
	LM_CHECK(lm_save_state(&rig.core, held.bytes, held.size, &written) == LM_STATE_OK);
	LM_CHECK(rig_power_on(4, DISK_BLOCKS, &v));
	check_load(&held, prom.bytes, NULL, NULL, LM_STATE_OK);
	LM_CHECK((rig.memory.busi.interrupt_status & (UINT32_C(1) << 15)) != 0);
	LM_CHECK((rig.memory.busi.interrupt_status & 01774u) == (LM_CADR_CHAOS_VECTOR & 01774u));
	free(held.bytes);
	free(v.bytes);
}

/*
 * The log's position is not in the image: the load sets it to the image's
 * events_delivered (docs/chaosnet-peer.md 3.1), whatever the machine's was,
 * and a save does not record it. A refused load changes nothing (check_load).
 */
LM_TEST(state_load_sets_the_log_position_to_the_images_events_delivered)
{
	lm_file_bytes_t v, counted;
	uint8_t *again;
	size_t written = 0;

	LM_CHECK(read_named("V", &v));
	if (v.bytes == NULL || !rig_power_on(4, DISK_BLOCKS, &v)) {
		LM_CHECK(false);
		return;
	}
	LM_CHECK(rig.cpu.log_position == 0);
	check_load(&v, prom.bytes, NULL, NULL, LM_STATE_OK);
	rig.cpu.counts.events_delivered = 7;
	rig.cpu.log_position = 3;
	counted.size = (size_t)lm_save_state_size(&rig.core);
	counted.bytes = malloc(counted.size);
	again = malloc(counted.size);
	LM_CHECK(counted.bytes != NULL && again != NULL);
	if (counted.bytes == NULL || again == NULL) {
		free(again);
		free(counted.bytes);
		free(v.bytes);
		return;
	}
	LM_CHECK(lm_save_state(&rig.core, counted.bytes, counted.size, &written) == LM_STATE_OK);
	rig.cpu.log_position = 40;
	LM_CHECK(lm_save_state(&rig.core, again, counted.size, &written) == LM_STATE_OK);
	LM_CHECK(memcmp(again, counted.bytes, counted.size) == 0);

	LM_CHECK(rig_power_on(4, DISK_BLOCKS, &v));
	rig.cpu.log_position = 40;
	check_load(&counted, prom.bytes, NULL, NULL, LM_STATE_OK);
	LM_CHECK(rig.cpu.counts.events_delivered == 7 && rig.cpu.log_position == 7);
	rig.cpu.log_position = 2;
	check_load(&counted, NULL, NULL, NULL, LM_STATE_PROM_OTHER);
	LM_CHECK(rig.cpu.log_position == 2);
	free(again);
	free(counted.bytes);
	free(v.bytes);
}

LM_TEST(state_cut_at_every_step_agrees_from_power_on)
{
	char path[1024], error[256];
	lm_micro_machine_t *vm;
	uint64_t checked = 0;

	if (!lm_test_small_disk(path, sizeof path)) {
		LM_CHECK(false);
		return;
	}
	vm = lm_micro_machine_power_on(PROM, path, NULL, error, sizeof error);
	if (vm == NULL)
		fprintf(stderr, "power-on: %s\n", error);
	LM_CHECK(vm != NULL);
	if (vm != NULL) {
		LM_CHECK(lm_cut_check(vm, 0, &checked, error, sizeof error) == LM_CUT_SAME);
		LM_CHECK(lm_cut_check(vm, 100, &checked, error, sizeof error) == LM_CUT_SAME && checked == 100);
	}
	lm_micro_machine_free(vm);
	unlink(path);
}
