/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * lm_save (lm/save.h): a machine booted from the synthetic disk of
 * boot_disk.h, saved, read back by the state image reader and by lm_load.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lm/address_layout.h"
#include "lm/boot.h"
#include "lm/devices.h"
#include "lm/interp_layout.h"
#include "lm/load.h"
#include "lm/mem.h"
#include "lm/pager.h"
#include "lm/save.h"
#include "lm/sha256.h"
#include "lm/state_image.h"
#include "lm/state_layout.h"
#include "lm/word.h"
#include "boot_disk.h"
#include "lm_test.h"

#define CAPACITY 64u
#define STORE_WORDS (LM_BOOT_FRAMES * LM_PAGE_SIZE)

static uint32_t slots[PACK_BLOCKS];
static uint8_t overlay[CAPACITY][LM_DISK_BLOCK_BYTES];
static lm_boot_info_t info;
static lm_t vm, loaded;
static lm_state_ident_t ident;
static lm_state_image_t image, read_back;
static uint8_t bytes[1u << 21];
static size_t size;
static lm_q_t store[STORE_WORDS];

/* Boots the synthetic disk; true when it booted, else the stop printed. */
static bool
boot(void)
{
	lm_boot_config_t c = {
		.base = &boot_disk_base, .slots = slots, .slot_count = PACK_BLOCKS,
		.overlay = overlay, .capacity = CAPACITY, .frames = LM_BOOT_FRAMES,
		.deterministic = true,
	};

	boot_disk_build();
	if (lm_boot(&vm, &c, &info))
		return true;
	fprintf(stderr, "lm_boot stopped: %s: %s\n",
	    lm_run_name(vm.state.stop.reason), vm.state.stop.what);
	return false;
}

/* Boots and saves into bytes; true when both succeeded. */
static bool
boot_and_save(void)
{
	lm_state_error_t e;

	if (!boot() || !lm_save_ident(&vm, &boot_disk_base, &info, &ident) ||
	    !lm_save_describe(&vm, &ident, &image) ||
	    lm_state_image_size(&image) > sizeof bytes)
		return false;
	e = lm_save_write(&image, bytes, sizeof bytes, &size);
	if (e != LM_STATE_OK)
		fprintf(stderr, "lm_save_write: %s\n", lm_state_strerror(e));
	return e == LM_STATE_OK;
}

/* Copies the whole store into `store`. */
static void
snapshot_store(void)
{
	LM_CHECK(lm_mem_store_words() == STORE_WORDS);
	for (uint32_t i = 0; i < STORE_WORDS; i++)
		LM_CHECK(lm_mem_read_phys(i, &store[i]) == LM_MEM_OK);
}

static bool
store_equals_snapshot(void)
{
	lm_q_t q;

	if (lm_mem_store_words() != STORE_WORDS)
		return false;
	for (uint32_t i = 0; i < STORE_WORDS; i++)
		if (lm_mem_read_phys(i, &q) != LM_MEM_OK || q != store[i])
			return false;
	return true;
}

static bool
states_equal(const lm_state_t *a, const lm_state_t *b)
{
	return a->icount == b->icount && a->vtime == b->vtime &&
	    a->next_tick == b->next_tick && a->timer_due == b->timer_due &&
	    a->events_delivered == b->events_delivered && a->fef == b->fef &&
	    a->pc == b->pc && a->ap == b->ap && a->ipmark == b->ipmark &&
	    a->sp == b->sp && a->sb == b->sb && a->t == b->t &&
	    a->trap_ap_level == b->trap_ap_level &&
	    a->sb_request == b->sb_request &&
	    memcmp(a->scons_cache, b->scons_cache, sizeof a->scons_cache) == 0 &&
	    memcmp(a->lcons_cache, b->lcons_cache, sizeof a->lcons_cache) == 0 &&
	    a->findcore_scan == b->findcore_scan &&
	    a->aging_scan == b->aging_scan &&
	    memcmp(a->scav, b->scav, sizeof a->scav) == 0 &&
	    a->tv_clock_counter == b->tv_clock_counter &&
	    a->bus_status == b->bus_status &&
	    a->catch_count == b->catch_count &&
	    a->catch_action == b->catch_action;
}

/* The facts of lm_t an image carries (lm/load.h). */
static bool
facts_equal(const lm_t *a, const lm_t *b)
{
	return a->pdl_origin == b->pdl_origin && a->pdl_limit == b->pdl_limit &&
	    a->special_pdl_origin == b->special_pdl_origin &&
	    a->special_pdl_limit == b->special_pdl_limit &&
	    a->special_pdl_end == b->special_pdl_end &&
	    a->constants_known == b->constants_known &&
	    a->constants_origin == b->constants_origin &&
	    a->localp_known == b->localp_known &&
	    a->nil_known == b->nil_known && a->nil == b->nil &&
	    a->true_known == b->true_known && a->true_value == b->true_value &&
	    memcmp(a->a_memory, b->a_memory, sizeof a->a_memory) == 0;
}

static bool
tables_equal(lm_mem_page_table_t a, lm_mem_page_table_t b)
{
	return a.first == b.first && a.words == b.words && a.mask == b.mask &&
	    a.wired == b.wired;
}

LM_TEST(save_round_trips_a_booted_machine_through_lm_load)
{
	lm_mem_page_table_t table;

	LM_CHECK(boot_and_save());
	snapshot_store();
	table = lm_mem_page_table();
	LM_CHECK(lm_load(&loaded, bytes, size, &read_back));
	LM_CHECK(states_equal(&vm.state, &loaded.state));
	LM_CHECK(facts_equal(&vm, &loaded));
	LM_CHECK(!loaded.localp_known);
	LM_CHECK(tables_equal(table, lm_mem_page_table()));
	LM_CHECK(store_equals_snapshot());
	LM_CHECK(memcmp(&read_back.ident, &ident, sizeof ident) == 0);
}

LM_TEST(save_ident_hashes_the_disk_band_and_microload)
{
	uint8_t digest[LM_SHA256_BYTES];

	LM_CHECK(boot_and_save());
	LM_CHECK(memcmp(ident.profile, "100\0\0\0\0\0\0\0\0\0\0\0\0\0",
	    LM_STATE_PROFILE_BYTES) == 0);
	LM_CHECK(ident.microcode_version == FIX(LM_MICROCODE_VERSION));
	LM_CHECK(ident.block_bytes == LM_DISK_BLOCK_BYTES &&
	    ident.disk_blocks == PACK_BLOCKS);
	lm_sha256(boot_disk, sizeof boot_disk, digest);
	LM_CHECK(memcmp(ident.disk_sha256, digest, sizeof digest) == 0);
	LM_CHECK(memcmp(ident.band.name, "LOD1", 4) == 0 &&
	    ident.band.first == BAND_START && ident.band.blocks == BAND_SIZE);
	lm_sha256(boot_disk[BAND_START], BAND_SIZE * LM_DISK_BLOCK_BYTES, digest);
	LM_CHECK(memcmp(ident.band.sha256, digest, sizeof digest) == 0);
	LM_CHECK(memcmp(ident.microload.name, "MCR1", 4) == 0 &&
	    ident.microload.first == MCR_START &&
	    ident.microload.blocks == MCR_SIZE);
	lm_sha256(boot_disk[MCR_START], MCR_SIZE * LM_DISK_BLOCK_BYTES, digest);
	LM_CHECK(memcmp(ident.microload.sha256, digest, sizeof digest) == 0);
}

LM_TEST(save_ident_fails_when_the_base_cannot_read_a_partition)
{
	const lm_disk_t short_base = {
		.read = boot_disk_base.read, .ctx = boot_disk_base.ctx,
		.blocks = BAND_START + BAND_SIZE - 1,
	};

	LM_CHECK(boot());
	LM_CHECK(!lm_save_ident(&vm, &short_base, &info, &ident));
}

/* The reader's sink: counts frames and checks each block is the overlay's. */
typedef struct seen {
	uint32_t frames, blocks, last_block;
	bool blocks_match;
} seen_t;

static bool
seen_frame(void *ctx, uint32_t frame, const lm_q_t words[LM_STATE_FRAME_WORDS])
{
	(void)frame;
	(void)words;
	((seen_t *)ctx)->frames++;
	return true;
}

static bool
seen_block(void *ctx, uint32_t block, const uint8_t b[LM_STATE_BLOCK_BYTES])
{
	seen_t *s = ctx;
	const uint8_t *copy = lm_disk_find_overlay(block);

	s->blocks_match = s->blocks_match && copy != NULL &&
	    memcmp(copy, b, LM_STATE_BLOCK_BYTES) == 0;
	s->last_block = block;
	s->blocks++;
	return true;
}

LM_TEST(save_records_nonzero_frames_and_the_overlay)
{
	seen_t s = {.blocks_match = true};
	lm_state_sink_t sink = {
		.frame = seen_frame, .block = seen_block, .ctx = &s,
	};
	uint32_t nonzero = 0;

	LM_CHECK(boot_and_save());
	snapshot_store();
	for (uint32_t f = 0; f < LM_BOOT_FRAMES; f++) {
		bool zero = true;

		for (uint32_t w = 0; w < LM_PAGE_SIZE; w++)
			zero = zero && store[f * LM_PAGE_SIZE + w] == 0;
		nonzero += !zero;
	}
	LM_CHECK(lm_state_image_read(bytes, size, &read_back, &sink) ==
	    LM_STATE_OK);
	LM_CHECK(read_back.configured_frames == LM_BOOT_FRAMES);
	LM_CHECK(s.frames == nonzero && nonzero < LM_BOOT_FRAMES);
	/* B3 and B5: block 1 and eight band pages in PAGE, nine writes. */
	LM_CHECK(read_back.write_generation == 9 && s.blocks == 9 &&
	    s.blocks_match);
	LM_CHECK(s.last_block == PAGE_START + DYNAMIC_PAGE + 1);
	LM_CHECK(memcmp(read_back.overlay, (uint8_t[LM_STATE_OVERLAY_BYTES]){0},
	    LM_STATE_OVERLAY_BYTES) == 0);
}

LM_TEST(save_writes_mach_and_the_registers_lm_load_reads)
{
	const lm_q_t *a = image.a_memory;
	lm_mem_page_table_t t;

	LM_CHECK(boot_and_save());
	t = lm_mem_page_table();
	LM_CHECK(image.mach.flags == LM_STATE_FLAG_DETERMINISTIC &&
	    image.mach.processor_flags == 0);
	LM_CHECK(image.mach.next_tick == vm.state.next_tick &&
	    image.mach.bus_status == vm.state.bus_status);
	/* Tagged as the CADR holds them (docs/state-contract.md 6.2). */
	LM_CHECK(a[LM_A_MEM_V_PAGE_TABLE_AREA] == FIX(t.first) &&
	    a[LM_A_MEM_PHT_INDEX_MASK] == t.mask &&
	    a[LM_A_MEM_PHT_INDEX_LIMIT] == t.words);
	LM_CHECK(a[LM_A_MEM_QLPDLO] == vm.pdl_origin &&
	    a[LM_A_MEM_QLPDLH] == vm.pdl_limit &&
	    a[LM_A_MEM_QLBNDO] == vm.special_pdl_origin &&
	    a[LM_A_MEM_QLBNDH] == vm.special_pdl_limit &&
	    a[LM_AM_A_QLBNDRH] == vm.special_pdl_end);
	LM_CHECK(a[LM_A_MEM_V_CONSTANTS_AREA] ==
	    FIX(LM_AREA_ORIGIN_CONSTANTS_AREA));
	LM_CHECK(a[LM_A_MEM_V_NIL] == NIL && a[LM_A_MEM_V_TRUE] == TRUE_WORD);
	/* M-AP 3 as in the S0.7 boot export; the local block unknown (D7). */
	LM_CHECK(a[LM_M_MEM_AP] == 3 && a[LM_A_MEM_LOCALP] == 3u + 0400u);
	/* Every other word is the machine's A-memory. */
	LM_CHECK(a[LM_AM_A_VERSION] == vm.a_memory[LM_AM_A_VERSION] &&
	    a[0216] == vm.a_memory[0216] && a[01600] == vm.a_memory[01600]);
}

LM_TEST(save_keeps_a_known_local_block_through_lm_load)
{
	lm_q_t entry = 0;
	uint32_t origin;

	LM_CHECK(boot());
	LM_CHECK(lm_mem_peek(vm.state.ap + (uint32_t)(int32_t)LM_LP_ENTRY_STATE,
	    &entry) == LM_MEM_OK);
	origin = LM_FIELD_GET(entry, LP_ENS_MACRO_LOCAL_BLOCK_ORIGIN);
	vm.localp_known = true;
	LM_CHECK(lm_save_ident(&vm, &boot_disk_base, &info, &ident) &&
	    lm_save_describe(&vm, &ident, &image));
	LM_CHECK(image.a_memory[LM_A_MEM_LOCALP] ==
	    (image.a_memory[LM_M_MEM_AP] + origin) % LM_PDL_BUFFER_WORDS);
	LM_CHECK(lm_save_write(&image, bytes, sizeof bytes, &size) ==
	    LM_STATE_OK);
	LM_CHECK(lm_load(&loaded, bytes, size, &read_back));
	LM_CHECK(loaded.localp_known);
}

LM_TEST(save_refuses_a_store_changed_after_describe)
{
	/* The last frame, zero after the boot, now holds a word: one record
	 * more than counted. */
	LM_CHECK(boot_and_save());
	LM_CHECK(lm_mem_write_phys(STORE_WORDS - 1, 1) == LM_MEM_OK);
	LM_CHECK(lm_save_write(&image, bytes, sizeof bytes, &size) ==
	    LM_STATE_ESOURCE);
	/* Frame 0, the band's first page, is now zero: one record fewer. */
	LM_CHECK(boot_and_save());
	for (uint32_t w = 0; w < LM_PAGE_SIZE; w++)
		LM_CHECK(lm_mem_write_phys(w, 0) == LM_MEM_OK);
	LM_CHECK(lm_save_write(&image, bytes, sizeof bytes, &size) ==
	    LM_STATE_ESOURCE);
}

LM_TEST(save_describe_refuses_an_absent_frame)
{
	LM_CHECK(boot());
	LM_CHECK(lm_mem_init_partial(LM_BOOT_FRAMES) == LM_MEM_OK);
	LM_CHECK(!lm_save_describe(&vm, &ident, &image));
}

/*
 * Writes the synthetic disk where the `lm boot` test reads it
 * (tests/integration/test_lm_boot.rb); make check-unit sets LM_BOOT_DISK.
 */
LM_TEST(save_writes_the_disk_the_lm_boot_test_boots)
{
	const char *path = getenv("LM_BOOT_DISK");
	FILE *f = path != NULL ? fopen(path, "wb") : NULL;

	LM_CHECK(f != NULL);
	if (f == NULL)
		return;
	boot_disk_build();
	LM_CHECK(fwrite(boot_disk, sizeof boot_disk, 1, f) == 1);
	LM_CHECK(fclose(f) == 0);
}

/* --- Catch fields and the device record (state contract 6.1, 6.3) ------- */

LM_TEST(boot_sets_catch_count_past_the_band_partition)
{
	const lm_disk_partition_t *band;

	LM_CHECK(boot());
	band = &info.label.partitions[info.band];
	LM_CHECK(vm.state.catch_count == band->start + band->size);
	LM_CHECK(vm.state.catch_action == 0);
}

LM_TEST(save_carries_the_catch_fields_through_lm_load)
{
	const lm_q_t count = lm_q_make(0, LM_DTP_FIX, 3);
	const lm_q_t action = lm_q_make(LM_CDR_NIL, LM_DTP_LIST, 01234567);

	LM_CHECK(boot());
	vm.state.catch_count = count;
	vm.state.catch_action = action;
	LM_CHECK(lm_save_ident(&vm, &boot_disk_base, &info, &ident));
	LM_CHECK(lm_save_describe(&vm, &ident, &image));
	/* Whole words at A 440 and 441 (state contract 6.2). */
	LM_CHECK(image.a_memory[LM_AM_A_CATCH_COUNT] == count &&
	    image.a_memory[LM_AM_A_CATCH_ACTION] == action);
	LM_CHECK(lm_save_write(&image, bytes, sizeof bytes, &size) ==
	    LM_STATE_OK);
	LM_CHECK(lm_load(&loaded, bytes, size, &read_back));
	LM_CHECK(loaded.state.catch_count == count &&
	    loaded.state.catch_action == action);
	/* Fields, not A-memory: the machine's A 440 stays unheld. */
	LM_CHECK(loaded.a_memory[LM_AM_A_CATCH_COUNT] == 0);
}

/* Saves vm into bytes and loads it into `loaded`; true when both ran. */
static bool
save_and_load(void)
{
	return lm_save_ident(&vm, &boot_disk_base, &info, &ident) &&
	    lm_save_describe(&vm, &ident, &image) &&
	    lm_save_write(&image, bytes, sizeof bytes, &size) == LM_STATE_OK &&
	    lm_load(&loaded, bytes, size, &read_back);
}

LM_TEST(save_carries_the_paging_partition_through_lm_load)
{
	const lm_pager_disk_t *p;

	LM_CHECK(boot());
	/* lm_boot declares PAGE (boot contract B11). */
	p = lm_pager_partition();
	LM_CHECK(p != NULL && p->offset == PAGE_START &&
	    p->pages == PAGE_SIZE_BLOCKS);
	LM_CHECK(save_and_load());
	/* Untyped words at A 314 and 315 (state contract 6.2). */
	LM_CHECK(image.a_memory[LM_AM_A_DISK_OFFSET] == PAGE_START &&
	    image.a_memory[LM_AM_A_DISK_MAXIMUM] == PAGE_SIZE_BLOCKS);
	/* The load declares the same partition, over the disk transfer. */
	p = lm_pager_partition();
	LM_CHECK(p != NULL && p->offset == PAGE_START &&
	    p->pages == PAGE_SIZE_BLOCKS &&
	    p->transfer == lm_pager_disk_transfer);
	/* A declaration, not A-memory: the machine's A 314 stays unheld. */
	LM_CHECK(loaded.a_memory[LM_AM_A_DISK_OFFSET] == 0 &&
	    loaded.a_memory[LM_AM_A_DISK_MAXIMUM] == 0);
}

LM_TEST(save_writes_no_partition_as_zero_and_lm_load_declares_none)
{
	LM_CHECK(boot());
	lm_pager_attach(&vm, NULL);
	LM_CHECK(save_and_load());
	LM_CHECK(image.a_memory[LM_AM_A_DISK_OFFSET] == 0 &&
	    image.a_memory[LM_AM_A_DISK_MAXIMUM] == 0);
	LM_CHECK(lm_pager_partition() == NULL);
}

LM_TEST(load_refused_forgets_an_earlier_partition)
{
	static const uint8_t junk[16];

	LM_CHECK(boot() && lm_pager_partition() != NULL);
	LM_CHECK(!lm_load(&loaded, junk, sizeof junk, &read_back));
	LM_CHECK(lm_pager_partition() == NULL);
}

/* Saves vm with A 314 and 315 replaced and loads it into `loaded`. */
static bool
load_with_partition_words(lm_q_t offset, lm_q_t maximum)
{
	if (!lm_save_ident(&vm, &boot_disk_base, &info, &ident) ||
	    !lm_save_describe(&vm, &ident, &image))
		return false;
	image.a_memory[LM_AM_A_DISK_OFFSET] = offset;
	image.a_memory[LM_AM_A_DISK_MAXIMUM] = maximum;
	return lm_save_write(&image, bytes, sizeof bytes, &size) ==
	    LM_STATE_OK && lm_load(&loaded, bytes, size, &read_back);
}

LM_TEST(load_declares_the_partition_from_the_pointer_fields)
{
	const lm_pager_disk_t *p;

	LM_CHECK(boot());
	/* A tagged word declares its pointer field. */
	LM_CHECK(load_with_partition_words(FIX(012), FIX(034)));
	p = lm_pager_partition();
	LM_CHECK(p != NULL && p->offset == 012 && p->pages == 034);
	/* A size of 0 declares none, whatever the offset. */
	LM_CHECK(boot());
	LM_CHECK(load_with_partition_words(012, 0));
	LM_CHECK(lm_pager_partition() == NULL);
}

/* A device state away from a booted machine's, as a valid record. */
static void
set_record(lm_device_record_t *r)
{
	memset(r, 0, sizeof *r);
	r->tv_control = 010;
	r->iob_csr = 5;
	r->mouse[0] = 0700;
	r->mouse[1] = 01234;
	r->chaos_address = 0401;
	r->chaos_enables = 040;
	r->rx_len = 2;
	r->rx_next = 1;
	r->rx_words[0] = 0123;
	r->rx_words[1] = 0177777;
	r->tx_len = 1;
	r->tx_words[0] = 0456;
	r->clock_latch = 0765432;
	r->tv[0] = 1;
	r->tv[LM_TV_MEMORY_WORDS - 1] = 0xffffffffu;
}

LM_TEST(save_writes_devs_and_lm_load_restores_it)
{
	static lm_device_record_t want, got;

	LM_CHECK(boot());
	/* A booted machine's device state is known: zero, the CSR unwritten. */
	LM_CHECK(lm_devices_save(&got) && got.iob_csr == 0 &&
	    got.tv_control == 0 && got.rx_len == 0);
	set_record(&want);
	lm_devices_restore(&want);
	LM_CHECK(lm_save_ident(&vm, &boot_disk_base, &info, &ident));
	LM_CHECK(lm_save_describe(&vm, &ident, &image));
	LM_CHECK(image.has_devices &&
	    memcmp(&image.devices, &want, sizeof want) == 0);
	LM_CHECK(lm_save_write(&image, bytes, sizeof bytes, &size) ==
	    LM_STATE_OK);
	LM_CHECK(lm_load(&loaded, bytes, size, &read_back));
	LM_CHECK(read_back.has_devices);
	memset(&got, 0, sizeof got);
	LM_CHECK(lm_devices_save(&got));
	LM_CHECK(memcmp(&got, &want, sizeof want) == 0);
	LM_CHECK(lm_tv_memory() != NULL && lm_tv_memory()[0] == 1);
}

LM_TEST(load_without_devs_saves_no_device_record)
{
	static lm_device_record_t got;
	lm_q_t q = 0;

	LM_CHECK(boot());
	LM_CHECK(lm_save_ident(&vm, &boot_disk_base, &info, &ident));
	LM_CHECK(lm_save_describe(&vm, &ident, &image));
	image.has_devices = false;
	LM_CHECK(lm_save_write(&image, bytes, sizeof bytes, &size) ==
	    LM_STATE_OK);
	LM_CHECK(lm_load(&loaded, bytes, size, &read_back));
	LM_CHECK(!read_back.has_devices);
	/* The no-record state: unknown parts, so no DEVS is written. */
	LM_CHECK(!lm_devices_save(&got) && lm_tv_memory() == NULL);
	/* The TV control, the mouse registers and the latch are unknown too. */
	LM_CHECK(lm_mem_read(0177377760u, &q) == LM_MEM_DEVICE_ERROR);
	LM_CHECK(lm_mem_read(0177400000u + 0764104u / 2u, &q) ==
	    LM_MEM_DEVICE_ERROR);
	LM_CHECK(lm_mem_read(0177400000u + 0764106u / 2u, &q) ==
	    LM_MEM_DEVICE_ERROR);
	LM_CHECK(lm_mem_read(0177400000u + 0764122u / 2u, &q) ==
	    LM_MEM_DEVICE_ERROR);
	LM_CHECK(lm_save_describe(&loaded, &ident, &image));
	LM_CHECK(!image.has_devices);
}
