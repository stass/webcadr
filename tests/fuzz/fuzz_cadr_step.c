/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * libFuzzer target for T0 (docs/microcode-engine.md 8.3): the run loop
 * (lm_cadr_run) from arbitrary control-store and dispatch-memory contents
 * and register state, in a machine of 4 frames with every device model
 * attached and a disk of 8 blocks reading as zeros, the state-image
 * samples' machine. Every stop is a valid outcome; the target looks for
 * crashes and sanitizer reports. The run is SLICES calls of SLICE_UNITS
 * budget units each (engine 9.3), so at most SLICES x SLICE_UNITS steps,
 * a step's disk work bounded by the 8 blocks. A lookup that computes the
 * control store's digest charges more units than a slice holds, so a
 * slice that computes it ends before its step and the next goes on: the
 * digest, which the first DISPATCH or deterministic time computes, costs
 * one slice rather than the run.
 *
 * Input, little-endian, short input reading as zeros:
 *
 *   0       flags: FLAG_DETERMINISTIC, FLAG_PROM, FLAG_ROUND_TRIP
 *   1-2     the first address executed (pending unpc; power-on inhibits
 *           the first step)
 *   3-10    the register seed: 0 keeps power-on's registers and zero
 *           memory, any other value seeds A, M, the PDL buffer, the SPC
 *           stack, both maps, the registers, the mode register's other bits
 *           and physical memory from a generator (each within its width)
 *   11-12   D, dispatch-memory words that follow (at most 2048)
 *   13-14   the control-store address of the first word that follows
 *   15-     D dispatch-memory words of 4 bytes, from address 0
 *   then    control-store words of 6 bytes, from the address above,
 *           wrapping, at most 16,384
 *
 * With FLAG_ROUND_TRIP, when the first half of the slices ends BUDGET the
 * machine is saved, runs WINDOW steps, is loaded from the image and runs
 * them again. The loaded machine must equal the saved one, and after the
 * steps the stops, the image and the machine's state, compared directly
 * and not through the image writer (snapshot_t), must agree, also at a
 * terminal stop, which allows no image (docs/state-contract.md 7). The
 * rest of the slices then run on from the loaded machine. A round trip
 * saves three images of about 340 KB, loads one and copies three states of
 * about 350 KB, so such an input costs tens of times another. The PROM is the
 * committed fixture, read at start-up from $LM_PROM or
 * tests/fixtures/100/microload/promh.mcr. The corpus is
 * tests/fuzz/cadr-step-seeds.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lm/cadr.h"
#include "lm/disk_overlay.h"
#include "lm/state_core.h"

#define FRAMES 4u
#define DISK_BLOCKS 8u
#define SLICES 4u
#define SLICE_UNITS 512u
#define WINDOW 16u
#define IMAGE_LIMIT (1u << 20)

#define FLAG_DETERMINISTIC 1u /* deterministic time, else interactive */
#define FLAG_PROM 2u          /* start fetching from the PROM, else the control store */
#define FLAG_ROUND_TRIP 4u

#define MODE_PROM_DISABLE (UINT32_C(1) << LM_CADR_MODE_PROMDISABLE_POS)

_Static_assert(SLICE_UNITS < LM_CADR_DIGEST_UNITS, "a slice that computes the digest takes no step");

int LLVMFuzzerInitialize(int *argc, char ***argv);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

/* The machine and everything it names; cleared before each input. */
static struct {
	lm_cadr_t cpu;
	lm_cadr_measure_t measure;
	lm_cadr_memory_t memory;
	lm_cadr_disk_t disk;
	lm_cadr_iob_t iob;
	lm_cadr_tv_t tv;
	lm_cadr_chaos_t chaos;
	uint32_t words[FRAMES * LM_STATE_FRAME_WORDS];
	lm_disk_label_t label;
	uint32_t slots[DISK_BLOCKS];
	uint8_t overlay[DISK_BLOCKS][LM_DISK_BLOCK_BYTES];
	lm_state_core_t core;
	lm_cadr_bus_t bus;
} rig;

static lm_cadr_fetch_t *fetch;
static uint8_t prom_image[LM_CADR_PROM_IMAGE_BYTES + 1u]; /* one more, to refuse a longer file */
static uint64_t prom[LM_CADR_PROM_WORDS];
static size_t prom_count;
static uint8_t start_image[IMAGE_LIMIT], image[IMAGE_LIMIT], uncut_image[IMAGE_LIMIT];

/*
 * The machine's architectural state, copied out of the rig for a direct
 * comparison, so a writer or loader fault that the image comparison would
 * repeat on both sides shows. What it leaves out is what docs/state-contract.md
 * 6 says no image holds, and nothing else: the fetch source's generation
 * and digest, T0's measurement structure, the stop record (the stops are
 * compared as reports), the bus's work count and the host's keyboard queue.
 * The time mode is compared: a load keeps it. Everything else of the processor,
 * physical memory and the device models is here, so a field a later
 * change adds to one of those structures is compared without an edit.
 */
typedef struct snapshot {
	lm_cadr_t cpu;
	uint64_t control_store[LM_CADR_CONTROL_STORE_WORDS];
	uint32_t mode;
	bool prom_disable_due;
	uint32_t words[FRAMES * LM_STATE_FRAME_WORDS];
	uint8_t absent[sizeof rig.memory.physical.absent];
	lm_cadr_busi_t busi;
	lm_cadr_dskc_t disk;
	lm_cadr_iobd_t iob;
	lm_cadr_tvds_t tv;
	lm_cadr_chao_t chaos;
	uint8_t blocks[DISK_BLOCKS][LM_DISK_BLOCK_BYTES];
	uint64_t write_generation; /* the overlay's, which the image holds */
	bool overlaid[DISK_BLOCKS]; /* the blocks it records, zero or not */
} snapshot_t;

static snapshot_t start_state, loaded_state, uncut_state, cut_state;

/* A broken property, not a stop the machine may make. */
static _Noreturn void
fail(const char *what, const char *detail)
{
	fprintf(stderr, "fuzz-cadr-step: %s%s\n", what, detail);
	abort();
}

/* The input, read from the front; past its end every byte is 0. */
typedef struct input {
	const uint8_t *data;
	size_t size;
	size_t at;
} input_t;

static uint64_t
take(input_t *in, unsigned bytes)
{
	uint64_t v = 0;

	for (unsigned i = 0; i < bytes; i++, in->at++)
		if (in->at < in->size)
			v |= (uint64_t)in->data[in->at] << (8 * i);
	return v;
}

/* splitmix64: a register seed's values. */
static uint64_t
next(uint64_t *state)
{
	uint64_t z = (*state += UINT64_C(0x9e3779b97f4a7c15));

	z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
	z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
	return z ^ (z >> 31);
}

static uint32_t
bits(uint64_t *state, unsigned width)
{
	return (uint32_t)next(state) & LM_CADR_INDEX_MASK(width);
}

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

int
LLVMFuzzerInitialize(int *argc, char ***argv)
{
	const char *path = getenv("LM_PROM");
	size_t align = lm_cadr_fetch_align();
	size_t storage = (lm_cadr_fetch_size() + align - 1u) / align * align;
	void *bytes = aligned_alloc(align, storage);
	FILE *f;
	size_t got;

	(void)argc;
	(void)argv;
	if (path == NULL || path[0] == '\0')
		path = "tests/fixtures/100/microload/promh.mcr";
	if ((f = fopen(path, "rb")) == NULL) {
		fprintf(stderr, "fuzz-cadr-step: cannot open the PROM %s (set LM_PROM)\n", path);
		abort();
	}
	got = fread(prom_image, 1, sizeof prom_image, f);
	fclose(f);
	if (!lm_cadr_prom_read(prom_image, got, prom, &prom_count)) {
		fprintf(stderr, "fuzz-cadr-step: %s is not the profile's PROM\n", path);
		abort();
	}
	if (bytes == NULL || (fetch = lm_cadr_fetch_init(bytes, storage)) == NULL)
		fail("out of memory for the fetch source", "");
	return 0;
}

/* The base disk: DISK_BLOCKS blocks that read as zeros, so a disk read reaches the model. */
static int
read_zeros(void *context, uint32_t block, uint32_t count, void *bytes)
{
	(void)context;
	(void)block;
	memset(bytes, 0, (size_t)count * LM_DISK_BLOCK_BYTES);
	return 0;
}

static const lm_disk_t base = {.read = read_zeros, .blocks = DISK_BLOCKS};

/* Powers the machine on afresh, as the state-image samples' machine. */
static void
power_on(void)
{
	lm_cadr_disk_store_t store = {.read = store_read, .write = store_write, .cylinders = 1, .heads = 1,
	                              .blocks_per_track = DISK_BLOCKS, .blocks = DISK_BLOCKS};

	memset(&rig, 0, sizeof rig);
	rig.label = (lm_disk_label_t){.cylinders = 1, .heads = 1, .blocks_per_track = DISK_BLOCKS,
	                              .blocks_per_cylinder = DISK_BLOCKS, .blocks = DISK_BLOCKS};
	lm_disk_set_paging(NULL);
	if (!lm_cadr_memory_init(&rig.memory, rig.words, FRAMES * LM_STATE_FRAME_WORDS, FRAMES) ||
	    !lm_cadr_power_on(&rig.cpu, fetch, &rig.measure, prom, prom_count) ||
	    !lm_disk_attach(&(lm_disk_config_t){.label = &rig.label, .base = &base, .slots = rig.slots,
	                                        .overlay = rig.overlay, .capacity = DISK_BLOCKS}) ||
	    !lm_cadr_disk_init(&rig.disk, &rig.memory, &store) ||
	    !lm_cadr_iob_init(&rig.iob, &rig.cpu, &rig.memory, &(lm_cadr_iob_host_t){.click = NULL}) ||
	    !lm_cadr_tv_init(&rig.tv, &rig.memory) ||
	    !lm_cadr_chaos_init(&rig.chaos, &rig.memory, 1, &(lm_cadr_chaos_host_t){.transmit = NULL}))
		fail("the machine refuses to power on", "");
	rig.bus = lm_cadr_memory_bus(&rig.memory);
	rig.core = (lm_state_core_t){.cpu = &rig.cpu, .measure = &rig.measure, .memory = &rig.memory,
	                             .disk = &rig.disk, .iob = &rig.iob, .tv = &rig.tv, .chaos = &rig.chaos};
	/*
	 * What a save names, with partition names rule I4 accepts. A load
	 * compares the declared base digest with the image's, never hashes the
	 * disk, so all zero serves both.
	 */
	rig.core.identity.disk_blocks = DISK_BLOCKS;
	rig.core.identity.microload = (lm_state_partition_t){.name = {'M', 'C', 'R', '1'}, .first = 1, .length = 1};
	rig.core.identity.band = (lm_state_partition_t){.name = {'L', 'O', 'D', '1'}, .first = 2, .length = DISK_BLOCKS - 2};
	memcpy(rig.core.identity.prom_sha256, lm_cadr_prom_sha256, LM_SHA256_BYTES);
}

/* The registers and memories a non-zero seed sets, each within its width (cadr.h). */
static void
seed_registers(uint64_t seed)
{
	lm_cadr_t *m = &rig.cpu;

	for (uint32_t i = 0; i < LM_CADR_A_MEMORY_WORDS; i++)
		*lm_cadr_a(m, i) = (uint32_t)next(&seed);
	for (uint32_t i = 0; i < LM_CADR_M_MEMORY_WORDS; i++)
		*lm_cadr_m(m, i) = (uint32_t)next(&seed);
	for (uint32_t i = 0; i < LM_CADR_PDL_BUFFER_WORDS; i++)
		*lm_cadr_pdl(m, i) = (uint32_t)next(&seed);
	for (uint32_t i = 0; i < LM_CADR_SPC_STACK_WORDS; i++)
		*lm_cadr_spc(m, i) = bits(&seed, LM_CADR_SPC_STACK_WORD_BITS);
	for (uint32_t i = 0; i < LM_CADR_MAP_LEVEL_1_WORDS; i++)
		*lm_cadr_map_1(m, i) = bits(&seed, LM_CADR_MAP_LEVEL_1_WORD_BITS);
	for (uint32_t i = 0; i < LM_CADR_MAP_LEVEL_2_WORDS; i++)
		*lm_cadr_map_2(m, i) = bits(&seed, LM_CADR_MAP_LEVEL_2_WORD_BITS);
	for (uint32_t i = 0; i < FRAMES * LM_STATE_FRAME_WORDS; i++)
		rig.words[i] = (uint32_t)next(&seed);
	m->pdl_pointer = bits(&seed, LM_CADR_PDL_BUFFER_INDEX_BITS);
	m->pdl_index = bits(&seed, LM_CADR_PDL_BUFFER_INDEX_BITS);
	m->spc_pointer = bits(&seed, LM_CADR_SPC_STACK_INDEX_BITS);
	m->q = (uint32_t)next(&seed);
	m->vma = (uint32_t)next(&seed);
	m->md = (uint32_t)next(&seed);
	m->lc = (uint32_t)next(&seed) & LM_CADR_LC_MASK;
	m->dispatch_constant = bits(&seed, 10);
	m->interrupt_control = bits(&seed, 4) << 26;
	lm_cadr_fetch_load_mode(fetch, bits(&seed, 8) & ~MODE_PROM_DISABLE, false);
}

/* The run loop's devices; no event log. */
static const lm_cadr_run_t run = {.iob = &rig.iob, .tv = &rig.tv};

/*
 * count slices of SLICE_UNITS units, until one stops other than BUDGET;
 * returns the last stop's status.
 */
static lm_cadr_status_t
run_slices(unsigned count)
{
	lm_cadr_status_t status = LM_CADR_BUDGET;
	lm_cadr_stop_t stop;

	for (unsigned i = 0; i < count && status == LM_CADR_BUDGET; i++)
		status = lm_cadr_run(&rig.cpu, &rig.measure, &rig.bus, &run, SLICE_UNITS, &stop);
	return status;
}

/*
 * One step through the run loop. A one-unit call that computes the
 * control store's digest first ends before its step (engine 9.3), so a
 * second call steps; a third would mean a digest computed again with
 * nothing changed.
 */
static lm_cadr_status_t
step(lm_cadr_stop_t *stop)
{
	uint64_t before = rig.cpu.counts.steps;
	lm_cadr_status_t status = LM_CADR_BUDGET;

	for (int call = 0; call < 2 && status == LM_CADR_BUDGET && rig.cpu.counts.steps == before; call++)
		status = lm_cadr_run(&rig.cpu, &rig.measure, &rig.bus, &run, 1, stop);
	if (status == LM_CADR_BUDGET && rig.cpu.counts.steps == before)
		fail("two one-unit runs took no step", "");
	return status;
}

/*
 * Copies the rig's architectural state into *s (snapshot_t), memset first
 * so its padding is zero. The processor's own padding is compared as it
 * stands: power-on and the loader set the fields of a zeroed structure
 * alike on both sides.
 */
static void
capture(snapshot_t *s)
{
	memset(s, 0, sizeof *s);
	memcpy(&s->cpu, &rig.cpu, sizeof s->cpu);
	memset(&s->cpu.stopped, 0, sizeof s->cpu.stopped);
	for (uint32_t i = 0; i < LM_CADR_CONTROL_STORE_WORDS; i++)
		s->control_store[i] = lm_cadr_fetch_control_word(fetch, i);
	s->mode = lm_cadr_fetch_mode(fetch);
	s->prom_disable_due = lm_cadr_fetch_prom_disable_due(fetch);
	memcpy(s->words, rig.words, sizeof s->words);
	memcpy(s->absent, rig.memory.physical.absent, sizeof s->absent);
	memcpy(&s->busi, &rig.memory.busi, sizeof s->busi);
	memcpy(&s->disk, &rig.disk.state, sizeof s->disk);
	memcpy(&s->iob, &rig.iob.state, sizeof s->iob);
	memcpy(&s->tv, &rig.tv.state, sizeof s->tv);
	memcpy(&s->chaos, &rig.chaos.state, sizeof s->chaos);
	for (uint32_t b = 0; b < DISK_BLOCKS; b++) {
		if (!lm_disk_read_block(b, s->blocks[b]))
			fail("a block of the disk cannot be read", "");
		s->overlaid[b] = lm_disk_find_overlay(b) != NULL;
	}
	s->write_generation = lm_disk_write_generation();
}

/* Saves the machine to out; false when its stop refuses a save (FAULT, UNIMPLEMENTED). */
static bool
save(uint8_t *out, size_t *size)
{
	lm_state_rule_t rule = lm_save_state(&rig.core, out, IMAGE_LIMIT, size);

	if (rule == LM_STATE_STOPPED)
		return false;
	if (rule != LM_STATE_OK)
		fail("a save is refused: ", lm_state_rule_name(rule));
	return true;
}

/*
 * WINDOW steps, their stops in stops[]; the image after them in out when
 * the last stop allows a save, and the machine's state after them in
 * *state whatever the last stop. Returns the steps taken.
 */
static uint32_t
window(lm_cadr_stop_t stops[WINDOW], uint8_t *out, size_t *size, snapshot_t *state)
{
	uint32_t n = 0;

	*size = 0;
	while (n < WINDOW) {
		lm_cadr_status_t status = step(&stops[n++]);

		if (status != LM_CADR_BUDGET)
			break;
	}
	if (!save(out, size))
		*size = 0;
	capture(state);
	return n;
}

/*
 * Loads bytes[0, size), after emptying the overlay as a fresh machine's:
 * a load of an image that records its blocks refuses a non-empty one
 * (LM_STATE_OVERLAY_NOT_EMPTY).
 */
static void
reload(const uint8_t *bytes, size_t size)
{
	lm_state_rule_t rule;

	(void)lm_disk_reset_overlay(0, false);
	rule = lm_load_state(&rig.core, bytes, size, IMAGE_LIMIT, prom_image, LM_CADR_PROM_IMAGE_BYTES, NULL, 0,
	                     NULL, 0);
	if (rule != LM_STATE_OK)
		fail("a saved image does not load: ", lm_state_rule_name(rule));
}

/* The cut of FLAG_ROUND_TRIP, at a machine that stopped BUDGET. */
static void
round_trip(void)
{
	lm_cadr_stop_t uncut[WINDOW], cut[WINDOW];
	size_t start_size, uncut_size, cut_size;
	uint32_t n, k;

	if (!save(start_image, &start_size))
		fail("a machine stopped BUDGET cannot be saved", "");
	capture(&start_state);
	memset(uncut, 0, sizeof uncut);
	memset(cut, 0, sizeof cut);
	n = window(uncut, uncut_image, &uncut_size, &uncut_state);
	reload(start_image, start_size);
	capture(&loaded_state);
	if (memcmp(&start_state, &loaded_state, sizeof loaded_state) != 0)
		fail("a loaded machine differs from the machine saved", "");
	k = window(cut, image, &cut_size, &cut_state);
	if (k != n || memcmp(uncut, cut, sizeof uncut) != 0 || cut_size != uncut_size ||
	    memcmp(image, uncut_image, cut_size) != 0)
		fail("the steps after a load differ from the steps before it", "");
	if (memcmp(&uncut_state, &cut_state, sizeof cut_state) != 0)
		fail("the machine after a load differs from the machine without one", "");
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	input_t in = {.data = data, .size = size};
	uint32_t flags = (uint32_t)take(&in, 1);
	uint32_t first = (uint32_t)take(&in, 2);
	uint64_t seed = take(&in, 8);
	uint32_t dwords = (uint32_t)take(&in, 2);
	uint32_t address = (uint32_t)take(&in, 2);
	if (dwords > LM_CADR_DISPATCH_MEMORY_WORDS)
		return 0;
	power_on();
	if (seed != 0)
		seed_registers(seed);
	rig.cpu.pending.unpc = first & LM_CADR_INDEX_MASK(LM_CADR_CONTROL_STORE_INDEX_BITS);
	/* An entry holds bits 16-0 (cadr.h), not the parity bit 17 a microload file carries. */
	for (uint32_t i = 0; i < dwords; i++)
		*lm_cadr_dmem(&rig.cpu, i) = (uint32_t)take(&in, 4) & LM_CADR_FIELD_MASK(17);
	for (uint32_t i = 0; i < LM_CADR_CONTROL_STORE_WORDS && in.at < size; i++)
		lm_cadr_fetch_store(fetch, address + i, take(&in, 6));
	if (!(flags & FLAG_PROM))
		lm_cadr_fetch_load_mode(fetch, lm_cadr_fetch_mode(fetch) | MODE_PROM_DISABLE, false);
	rig.cpu.deterministic = (flags & FLAG_DETERMINISTIC) != 0;

	if (!(flags & FLAG_ROUND_TRIP)) {
		(void)run_slices(SLICES);
		return 0;
	}
	if (run_slices(SLICES / 2) != LM_CADR_BUDGET)
		return 0;
	round_trip();
	(void)run_slices(SLICES - SLICES / 2);
	return 0;
}
