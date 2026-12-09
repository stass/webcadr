/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The machine of lm dev micro-record (tools/lm/micro_machine.h) on the
 * committed PROM fixture, read relative to the repository root (where
 * `make check-unit` runs), and a sparse T-80 disk image holding a label
 * with no partitions and zeros.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "lm/disk_overlay.h"
#include "lm/disk_layout.h"
#include "lm/pack.h"
#include "lm_test.h"
#include "small_disk.h"
#include "../../tools/lm/cut.h"
#include "../../tools/lm/micro_machine.h"

#define PROM "tests/fixtures/100/microload/promh.mcr"

/* A Trident T-80: more blocks than any small fixed overlay holds. */
#define T80_CYLINDERS 815u
#define T80_HEADS 5u
#define T80_BLOCKS_PER_TRACK 17u
#define T80_BLOCKS (T80_CYLINDERS * T80_HEADS * T80_BLOCKS_PER_TRACK)

/*
 * Writes the T-80 image to a new temporary file and names it in path;
 * on failure no file is left behind.
 */
static bool
make_disk(char *path, size_t size)
{
	const char *dir = getenv("TMPDIR");
	uint32_t words[LM_DISK_BLOCK_WORDS] = {0};
	uint8_t block[LM_DISK_BLOCK_BYTES];
	int fd;
	bool ok;

	if (snprintf(path, size, "%s/lm-micro-machine.XXXXXX",
	        dir != NULL && dir[0] != '\0' ? dir : "/tmp") >= (int)size ||
	    (fd = mkstemp(path)) < 0)
		return false;
	words[LM_DISK_LABEL_CHECK_WORD] = 0x4c42414cu; /* "LABL" */
	words[LM_DISK_LABEL_VERSION_WORD] = 1;
	words[LM_DISK_LABEL_CYLINDERS_WORD] = T80_CYLINDERS;
	words[LM_DISK_LABEL_HEADS_WORD] = T80_HEADS;
	words[LM_DISK_LABEL_BLOCKS_PER_TRACK_WORD] = T80_BLOCKS_PER_TRACK;
	words[LM_DISK_LABEL_BLOCKS_PER_CYLINDER_WORD] = T80_HEADS * T80_BLOCKS_PER_TRACK;
	words[LM_DISK_LABEL_PARTITION_COUNT_WORD] = 0;
	words[LM_DISK_LABEL_WORDS_PER_PARTITION_WORD] = 7;
	for (size_t w = 0; w < LM_DISK_BLOCK_WORDS; w++)
		for (size_t b = 0; b < 4; b++)
			block[w * 4 + b] = (uint8_t)(words[w] >> (8 * b));
	/* The label is block 0; the rest of the pack reads as zeros. */
	ok = pwrite(fd, block, sizeof block, 0) == (ssize_t)sizeof block &&
	     ftruncate(fd, (off_t)T80_BLOCKS * LM_DISK_BLOCK_BYTES) == 0;
	ok = close(fd) == 0 && ok;
	if (!ok)
		unlink(path);
	return ok;
}

/*
 * The overlay the machine attaches holds a write to every block of the
 * disk (design 10.2), not a fixed few thousand: a boot that writes more
 * distinct blocks than that never finds the overlay full.
 */
LM_TEST(micro_machine_overlay_holds_a_write_to_every_block)
{
	char path[1024], error[256];
	uint8_t bytes[LM_DISK_BLOCK_BYTES] = {0};
	lm_micro_machine_t *vm;
	uint32_t written = 0;

	if (!make_disk(path, sizeof path)) {
		LM_CHECK(false);
		return;
	}
	vm = lm_micro_machine_power_on(PROM, path, NULL, error, sizeof error);
	unlink(path);
	LM_CHECK(vm != NULL);
	if (vm == NULL)
		return;
	for (uint32_t b = 0; b < T80_BLOCKS; b++) {
		bytes[0] = (uint8_t)b;
		written += lm_disk_write_block(b, bytes) ? 1u : 0u;
	}
	LM_CHECK(written == T80_BLOCKS);
	LM_CHECK(lm_disk_read_block(T80_BLOCKS - 1u, bytes) &&
	         bytes[0] == (uint8_t)(T80_BLOCKS - 1u));
	lm_micro_machine_free(vm);
}

/*
 * The measurement file: the header, the steps and h18 total records, an
 * h18 record for each counted PROM address, then control-store address,
 * the same for the h13 step counts, the H14 totals, counts by address and
 * write log, then one h19 record for each counted bus address, each group
 * in address order, the first and last slots included and an empty slot
 * left out.
 */
LM_TEST(micro_measure_file_lists_the_counted_bus_addresses_in_order)
{
	static lm_cadr_bus_histogram_t histogram;
	static lm_cadr_address_counts_t by_address;
	static lm_cadr_address_counts_t steps;
	static lm_cadr_h14_t h14;
	static const char head[] = "# lm-measure 4\n"
	                           "steps 7 2036388\n"
	                           "h18 65700\n"
	                           "h18 prom 00000 1\n"
	                           "h18 prom 01000 6\n"
	                           "h18 control 00000 65691\n"
	                           "h18 control 14061 18446744073709551615\n"
	                           "h18 control 37777 2\n"
	                           "h13 prom 00000 2036000\n"
	                           "h13 control 37777 381\n"
	                           "h14 executed 90\n"
	                           "h14 oa-low 5\n"
	                           "h14 oa-high 2\n"
	                           "h14 after-load 4097\n"
	                           "h14 oa-write control 00100 7\n"
	                           "h14 oa prom 00003 1\n"
	                           "h14 oa control 00101 6\n"
	                           "h14 control-write prom 37777 1\n"
	                           "h14 control-write control 00040 2\n"
	                           "h14 dispatch-write prom 0000 1\n"
	                           "h14 dispatch-write control 3777 1\n"
	                           "h14 write 9 dispatch 3777 00012\n"
	                           "h14 write 1234567 control 00040 37777\n"
	                           "h14 write 0 control 00000 00000\n";
	static const char tail[] = "\nh14 write 18446744073709551615 control 00040 00001\n"
	                           "h19 17000000 0 18446744073709551615\n"
	                           "h19 17377774 471 574\n"
	                           "h19 17777777 1 0\n"
	                           "end\n";
	size_t writes = 0;
	char *text = NULL;
	size_t size = 0;
	FILE *out = open_memstream(&text, &size);
	lm_measure_t measure = {
		.from = 7, .to = 2036388, .h18 = 65700, .h18_by_address = &by_address, .steps_by_address = &steps,
	    .h14 = &h14, .histogram = &histogram};

	LM_CHECK(out != NULL);
	if (out == NULL)
		return;
	by_address.prom[01000] = 6;
	by_address.prom[0] = 1;
	by_address.control[LM_CADR_CONTROL_STORE_WORDS - 1u] = 2;
	by_address.control[014061] = UINT64_MAX;
	by_address.control[0] = 65691;
	steps.prom[0] = 2036000;
	steps.control[LM_CADR_CONTROL_STORE_WORDS - 1u] = 381;
	h14.executed = 90;
	h14.oa_low = 5;
	h14.oa_high = 2;
	h14.oa_writes.control[0100] = 7;
	h14.oa_modified.prom[3] = 1;
	h14.oa_modified.control[0101] = 6;
	h14.control_writes.prom[LM_CADR_CONTROL_STORE_WORDS - 1u] = 1;
	h14.control_writes.control[040] = 2;
	h14.dispatch_writes.prom[0] = 1;
	h14.dispatch_writes.control[LM_CADR_DISPATCH_MEMORY_WORDS - 1u] = 1;
	h14.after_load = LM_CADR_H14_LOG_ENTRIES + 1u;
	h14.log[0] = (lm_cadr_h14_write_t){.step = 9, .memory = LM_CADR_H14_DISPATCH_MEMORY, .address = 03777, .pc = 012};
	h14.log[1] = (lm_cadr_h14_write_t){.step = 1234567, .memory = LM_CADR_H14_CONTROL_STORE, .address = 040, .pc = 037777};
	h14.log[LM_CADR_H14_LOG_ENTRIES - 1u] =
	    (lm_cadr_h14_write_t){.step = UINT64_MAX, .memory = LM_CADR_H14_CONTROL_STORE, .address = 040, .pc = 1};
	histogram.slot[LM_CADR_BUS_HISTOGRAM_SLOTS - 1u] = (lm_cadr_bus_count_t){.reads = 1};
	histogram.slot[017377774u - LM_CADR_ADDR_XBUS_IO_FIRST] = (lm_cadr_bus_count_t){.reads = 471, .writes = 574};
	histogram.slot[0] = (lm_cadr_bus_count_t){.writes = UINT64_MAX};
	LM_CHECK(lm_measure_write(out, &measure));
	/* The log holds its first LM_CADR_H14_LOG_ENTRIES writes; the rest are only in `after_load`. */
	LM_CHECK(text != NULL && strncmp(text, head, sizeof head - 1u) == 0);
	LM_CHECK(text != NULL && strstr(text, tail) != NULL && strlen(strstr(text, tail)) == sizeof tail - 1u);
	for (const char *line = text; line != NULL && (line = strstr(line, "\nh14 write ")) != NULL; line++)
		writes++;
	LM_CHECK(writes == LM_CADR_H14_LOG_ENTRIES);
	free(text);
}

/* Counts by address summed over both spaces; 0 when none are attached. */
static uint64_t
by_address_sum(const lm_cadr_address_counts_t *counts)
{
	uint64_t sum = 0;

	for (uint32_t i = 0; counts != NULL && i < LM_CADR_CONTROL_STORE_WORDS; i++)
		sum += counts->prom[i] + counts->control[i];
	return sum;
}

/*
 * lm_micro_machine_measure() starts both counts at the machine's next
 * step. The PROM, run from step 1000 to its halt on this disk (about
 * step 1030000), reaches the bus and counts no H18 step: its map writes
 * and started cycles are not map uses (machine contract 8.11). A second
 * start counts from zero again with a cleared histogram and cleared
 * counts by address. The step counts by address sum to the steps run, and the H14 counts are
 * attached and cleared with them. Before a start there are neither.
 */
LM_TEST(micro_machine_measure_counts_from_its_start)
{
	char path[1024], error[256];
	lm_micro_machine_t *vm;
	lm_cadr_stop_t stop;
	lm_measure_t measure;
	size_t reached = 0, counted = 0;
	uint64_t halted;

	if (!make_disk(path, sizeof path)) {
		LM_CHECK(false);
		return;
	}
	vm = lm_micro_machine_power_on(PROM, path, NULL, error, sizeof error);
	unlink(path);
	LM_CHECK(vm != NULL);
	if (vm == NULL)
		return;
	LM_CHECK(lm_micro_machine_measured(vm).histogram == NULL && lm_micro_machine_measured(vm).h18_by_address == NULL);
	LM_CHECK(lm_micro_machine_run(vm, 1000, false, &stop) == LM_CADR_BUDGET);
	LM_CHECK(lm_micro_machine_measure(vm));
	LM_CHECK(lm_micro_machine_run(vm, 2000000, false, &stop) == LM_CADR_HALT);
	halted = lm_micro_machine_cadr(vm)->counts.steps;
	measure = lm_micro_machine_measured(vm);
	LM_CHECK(measure.from == 1000 && measure.to == halted && measure.h18 == 0 && measure.histogram != NULL);
	for (uint32_t i = 0; measure.histogram != NULL && i < LM_CADR_BUS_HISTOGRAM_SLOTS; i++)
		reached += measure.histogram->slot[i].reads != 0 || measure.histogram->slot[i].writes != 0;
	LM_CHECK(reached > 0);
	LM_CHECK(measure.h18_by_address != NULL && by_address_sum(measure.h18_by_address) == measure.h18);
	LM_CHECK(measure.steps_by_address != NULL &&
	         by_address_sum(measure.steps_by_address) == measure.to - measure.from);
	LM_CHECK(measure.h14 != NULL && lm_micro_machine_measured(vm).h14 == measure.h14);
	LM_CHECK(lm_micro_machine_measure(vm));
	measure = lm_micro_machine_measured(vm);
	for (uint32_t i = 0; measure.histogram != NULL && i < LM_CADR_BUS_HISTOGRAM_SLOTS; i++)
		counted += measure.histogram->slot[i].reads != 0 || measure.histogram->slot[i].writes != 0;
	LM_CHECK(measure.from == halted && measure.to == halted && measure.h18 == 0 && counted == 0);
	LM_CHECK(measure.h18_by_address != NULL && by_address_sum(measure.h18_by_address) == 0);
	LM_CHECK(measure.steps_by_address != NULL && by_address_sum(measure.steps_by_address) == 0);
	LM_CHECK(measure.h14 != NULL && measure.h14->after_load == 0 && measure.h14->executed == 0 && by_address_sum(&measure.h14->oa_modified) == 0 &&
	         by_address_sum(&measure.h14->control_writes) == 0);
	lm_micro_machine_free(vm);
}

/* Writes length bytes to a new temporary file and names it in path; NULL bytes leave no file, only the name. */
static bool
make_file(char *path, size_t size, const void *bytes, size_t length)
{
	const char *dir = getenv("TMPDIR");
	int fd;
	bool ok;

	if (snprintf(path, size, "%s/lm-micro-machine.XXXXXX", dir != NULL && dir[0] != '\0' ? dir : "/tmp") >=
	        (int)size ||
	    (fd = mkstemp(path)) < 0)
		return false;
	ok = bytes == NULL || write(fd, bytes, length) == (ssize_t)length;
	ok = close(fd) == 0 && ok;
	if (!ok || bytes == NULL)
		unlink(path);
	return ok;
}

static bool
make_text(char *path, size_t size, const char *text)
{
	return make_file(path, size, text, strlen(text));
}

/* An empty release pack (lm/pack.h): the header, no files. */
static const uint8_t empty_pack[LM_PACK_HEADER_BYTES] = {'L', 'M', 'P', 'K', LM_PACK_VERSION};

/*
 * The machine's state image as a run that delivered 3 inputs by icount 10
 * would save it, at path in a new file. The small disk's label names the
 * partitions the image's identity needs.
 */
static bool
save_counted_image(const char *disk, char *image, size_t size)
{
	char error[256];
	lm_micro_machine_t *vm;
	lm_state_core_t *core;
	bool ok = false;

	if (!make_file(image, size, NULL, 0))
		return false;
	vm = lm_micro_machine_power_on(PROM, disk, NULL, error, sizeof error);
	if (vm != NULL && (core = lm_micro_machine_core(vm, error, sizeof error)) != NULL) {
		core->cpu->counts.events_delivered = 3;
		core->cpu->counts.icount = 10;
		ok = lm_micro_machine_save_state(vm, image, error, sizeof error);
	}
	lm_micro_machine_free(vm);
	return ok;
}

/* A machine powered on and loaded from image; NULL with the failure checked. */
static lm_micro_machine_t *
loaded(const char *disk, const char *image)
{
	char error[256];
	lm_micro_machine_t *vm = lm_micro_machine_power_on(PROM, disk, NULL, error, sizeof error);

	LM_CHECK(vm != NULL && lm_micro_machine_load_state(vm, image, error, sizeof error));
	return vm;
}

/*
 * A log replayed into a loaded image (docs/chaosnet-peer.md 3.1): the load
 * puts the log's position at the image's count, 3 with icount 10; a log
 * shorter than that, or whose event before the position is not yet due,
 * does not fit and the load is refused. lm dev cut refuses it the same way.
 */
LM_TEST(micro_machine_refuses_a_log_that_does_not_fit_the_loaded_image)
{
	static const struct {
		const char *log;
		bool fits;
		const char *message;
	} cases[] = {
	    {"0 key 0101\n5 key 0102\n", false, "it holds 2 events, the image delivered 3"},
	    {"0 key 0101\n5 key 0102\n11 key 0103\n", false, "event 2 (from 0) is due at 11, after the image's icount 10"},
	    {"", false, "it holds 0 events, the image delivered 3"},
	    {"0 key 0101\n5 key 0102\n10 key 0103\n20 key 0104\n", true, ""},
	};
	char disk[1024], image[1024], log[1024], error[256];
	lm_micro_machine_t *vm;

	if (!lm_test_small_disk(disk, sizeof disk) || !save_counted_image(disk, image, sizeof image)) {
		LM_CHECK(false);
		return;
	}
	for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
		const lm_cli_option_t options[] = {
		    {LM_CUT_OPT_STEPS, "1"}, {LM_CUT_OPT_EVENTS, log}, {LM_CUT_OPT_LOAD_STATE, image}};
		char *operands[] = {PROM, disk};
		const lm_cli_args_t cut = {.options = options, .noptions = 3, .operands = operands, .noperands = 2};

		error[0] = '\0';
		LM_CHECK(make_text(log, sizeof log, cases[i].log));
		vm = lm_micro_machine_power_on(PROM, disk, NULL, error, sizeof error);
		LM_CHECK(vm != NULL && lm_micro_machine_replay(vm, log, error, sizeof error));
		LM_CHECK(vm != NULL && lm_micro_machine_load_state(vm, image, error, sizeof error) == cases[i].fits);
		LM_CHECK(strstr(error, cases[i].message) != NULL);
		LM_CHECK(vm != NULL && lm_micro_machine_cadr(vm)->log_position == 3);
		lm_micro_machine_free(vm);
		if (!cases[i].fits)
			LM_CHECK(lm_cut_main(&cut) == 2);
		unlink(log);
	}
	unlink(image);
	unlink(disk);
}

/*
 * A checkpoint resumed with a fresh peer and a continuation script
 * (docs/chaosnet-peer.md 3.1): the script is read from its start, so the
 * position is 0 while the count goes on from the image's; one with an
 * event due before the image's icount, or holding a packet, is refused
 * and leaves no log.
 */
LM_TEST(micro_machine_reads_a_continuation_script_from_its_start)
{
	char disk[1024], image[1024], pack[1024], log[1024], error[256];
	lm_micro_machine_t *vm;

	if (!lm_test_small_disk(disk, sizeof disk) || !save_counted_image(disk, image, sizeof image) ||
	    !make_file(pack, sizeof pack, empty_pack, sizeof empty_pack)) {
		LM_CHECK(false);
		return;
	}
	vm = loaded(disk, image);
	LM_CHECK(vm != NULL && lm_micro_machine_attach_peer(vm, &(lm_micro_peer_options_t){.pack = pack, .has_start_time = true}, error, sizeof error) == LM_MICRO_PEER_ATTACHED);
	LM_CHECK(make_text(log, sizeof log, "9 key 0101\n12 key 0102\n"));
	LM_CHECK(vm != NULL && !lm_micro_machine_continue(vm, log, error, sizeof error));
	LM_CHECK(strstr(error, "event 0 (from 0) is due at 9, before the state image's icount 10") != NULL);
	unlink(log);
	LM_CHECK(make_text(log, sizeof log, "20 chaos 2400 0 3050 0 3060 0 0 0 3050 3060 0\n"));
	LM_CHECK(vm != NULL && !lm_micro_machine_continue(vm, log, error, sizeof error));
	LM_CHECK(strstr(error, "the event log holds packets") != NULL);
	unlink(log);
	LM_CHECK(make_text(log, sizeof log, "10 key 0101\n20 key 0102\n"));
	LM_CHECK(vm != NULL && lm_micro_machine_continue(vm, log, error, sizeof error));
	LM_CHECK(vm != NULL && lm_micro_machine_cadr(vm)->log_position == 0 &&
	         lm_micro_machine_cadr(vm)->counts.events_delivered == 3);
	unlink(log);
	lm_micro_machine_free(vm);

	/* Without the peer the log is the saving run's, not a script. */
	vm = loaded(disk, image);
	LM_CHECK(make_text(log, sizeof log, "10 key 0101\n"));
	LM_CHECK(vm != NULL && !lm_micro_machine_continue(vm, log, error, sizeof error));
	lm_micro_machine_free(vm);

	/* The two orders the rule has no meaning for: a peer after a replay, a load after the peer. */
	vm = lm_micro_machine_power_on(PROM, disk, NULL, error, sizeof error);
	LM_CHECK(vm != NULL && lm_micro_machine_replay(vm, log, error, sizeof error));
	LM_CHECK(vm != NULL && lm_micro_machine_attach_peer(vm, &(lm_micro_peer_options_t){.pack = pack, .has_start_time = true}, error, sizeof error) == LM_MICRO_PEER_REFUSED);
	lm_micro_machine_free(vm);
	vm = lm_micro_machine_power_on(PROM, disk, NULL, error, sizeof error);
	LM_CHECK(vm != NULL && lm_micro_machine_attach_peer(vm, &(lm_micro_peer_options_t){.pack = pack, .has_start_time = true}, error, sizeof error) == LM_MICRO_PEER_ATTACHED);
	LM_CHECK(vm != NULL && !lm_micro_machine_load_state(vm, image, error, sizeof error));
	LM_CHECK(strstr(error, "loaded before the peer is attached") != NULL);
	unlink(log);
	lm_micro_machine_free(vm);

	/* Uploads and downloads need a start time under deterministic time, uploads one from 1970 (6.3, 6.4). */
	{
		const char *const uploads[] = {pack};
		static const struct {
			bool has_start_time, upload, download, attaches;
			uint64_t start_time;
			const char *why;
		} cases[] = {
			{false, true, false, false, 0, "need a start time"},
			{false, false, true, false, 0, "need a start time"},
			{true, true, false, false, 100, "from 1970"},
			{true, true, true, true, UINT64_C(4005244800), NULL},
		};

		for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
			lm_micro_peer_options_t o = {.pack = pack, .has_start_time = cases[i].has_start_time,
			                             .start_time = cases[i].start_time,
			                             .uploads = uploads, .nuploads = cases[i].upload ? 1u : 0u,
			                             .download_dir = cases[i].download ? "/tmp" : NULL};

			vm = lm_micro_machine_power_on(PROM, disk, NULL, error, sizeof error);
			LM_CHECK(vm != NULL && (lm_micro_machine_attach_peer(vm, &o, error, sizeof error) == LM_MICRO_PEER_ATTACHED) == cases[i].attaches);
			LM_CHECK(cases[i].why == NULL || strstr(error, cases[i].why) != NULL);
			lm_micro_machine_free(vm);
		}
	}
	unlink(pack);
	unlink(image);
	unlink(disk);
}

/*
 * A checkpoint resumed with a fresh peer and no log, in either time: the
 * peer attaches to the loaded machine, whose count and position are the
 * image's.
 */
LM_TEST(micro_machine_attaches_a_fresh_peer_to_a_loaded_image)
{
	char disk[1024], image[1024], pack[1024], error[256];

	if (!lm_test_small_disk(disk, sizeof disk) || !save_counted_image(disk, image, sizeof image) ||
	    !make_file(pack, sizeof pack, empty_pack, sizeof empty_pack)) {
		LM_CHECK(false);
		return;
	}
	for (int interactive = 0; interactive < 2; interactive++) {
		lm_micro_machine_t *vm = loaded(disk, image);

		LM_CHECK(vm != NULL && (!interactive || lm_micro_machine_set_interactive(vm)));
		LM_CHECK(vm != NULL && lm_micro_machine_attach_peer(vm, &(lm_micro_peer_options_t){.pack = pack, .has_start_time = !interactive}, error, sizeof error) == LM_MICRO_PEER_ATTACHED);
		LM_CHECK(vm != NULL && lm_micro_machine_cadr(vm)->log_position == 3 &&
		         lm_micro_machine_cadr(vm)->counts.events_delivered == 3);
		lm_micro_machine_free(vm);
	}
	unlink(pack);
	unlink(image);
	unlink(disk);
}

/* The interface's address of a machine powered on from disk with site; 0 when it is refused. */
static uint32_t
interface_address(const char *disk, const lm_site_t *site)
{
	char error[256];
	lm_micro_machine_t *vm = lm_micro_machine_power_on(PROM, disk, site, error, sizeof error);
	lm_state_core_t *core = vm != NULL ? lm_micro_machine_core(vm, error, sizeof error) : NULL;
	uint32_t address = core != NULL ? core->chaos->state.host_address : 0;

	lm_micro_machine_free(vm);
	return address;
}

/*
 * Power-on (docs/worlds.md 3.3): the interface takes the address of the
 * site whose host name is the disk label's pack name, read from the image
 * with its trailing NULs dropped; MIT's for a 32-byte name no site has;
 * and the given site's in place of the label's.
 */
LM_TEST(micro_machine_power_on_takes_the_address_of_the_disks_pack_name)
{
	char ams[1024], lower[1024], unknown[1024];

	if (!lm_test_small_disk_named(ams, sizeof ams, "AMS-LISPM-1", 11) ||
	    !lm_test_small_disk_named(lower, sizeof lower, "ams-lispm-1", 11) ||
	    !lm_test_small_disk_named(unknown, sizeof unknown, "XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX", 32)) {
		LM_CHECK(false);
		return;
	}
	LM_CHECK(interface_address(ams, NULL) == 04401u);
	LM_CHECK(interface_address(lower, NULL) == 04401u);
	LM_CHECK(interface_address(unknown, NULL) == 03050u);
	LM_CHECK(interface_address(ams, lm_site_find_name("MIT")) == 03050u);
	LM_CHECK(interface_address(unknown, lm_site_find_name("AMS")) == 04401u);
	unlink(ams);
	unlink(lower);
	unlink(unknown);
}

/*
 * A state image carries the interface's address (worlds.md 3.3): one saved
 * at 4401 loads as 4401 into a machine powered on at 3050, and the peer
 * then takes AMS's addresses. One saved at 4402, which no site's host has,
 * loads, and the peer is refused with the address.
 */
LM_TEST(micro_machine_state_image_keeps_the_interfaces_address_and_its_site)
{
	char disk[1024], image[1024], pack[1024], error[256];
	const lm_site_t *ams = lm_site_find_name("AMS");
	lm_micro_machine_t *vm;
	lm_state_core_t *core;

	if (!lm_test_small_disk(disk, sizeof disk) || !make_file(image, sizeof image, NULL, 0) ||
	    !make_file(pack, sizeof pack, empty_pack, sizeof empty_pack)) {
		LM_CHECK(false);
		return;
	}
	for (int pass = 0; pass < 2; pass++) {
		vm = lm_micro_machine_power_on(PROM, disk, ams, error, sizeof error);
		core = vm != NULL ? lm_micro_machine_core(vm, error, sizeof error) : NULL;
		LM_CHECK(core != NULL && core->chaos->state.host_address == 04401u);
		if (core != NULL && pass == 1)
			core->chaos->state.host_address = 04402u;
		unlink(image);
		LM_CHECK(vm != NULL && lm_micro_machine_save_state(vm, image, error, sizeof error));
		lm_micro_machine_free(vm);

		vm = lm_micro_machine_power_on(PROM, disk, NULL, error, sizeof error);
		core = vm != NULL ? lm_micro_machine_core(vm, error, sizeof error) : NULL;
		LM_CHECK(core != NULL && core->chaos->state.host_address == 03050u);
		LM_CHECK(vm != NULL && lm_micro_machine_load_state(vm, image, error, sizeof error));
		LM_CHECK(core != NULL && core->chaos->state.host_address == (pass == 0 ? 04401u : 04402u));
		if (pass == 0) {
			LM_CHECK(vm != NULL && lm_micro_machine_attach_peer(
			                           vm, &(lm_micro_peer_options_t){.pack = pack, .has_start_time = true},
			                           error, sizeof error) == LM_MICRO_PEER_ATTACHED);
		} else {
			LM_CHECK(vm != NULL && lm_micro_machine_attach_peer(
			                           vm, &(lm_micro_peer_options_t){.pack = pack, .has_start_time = true},
			                           error, sizeof error) == LM_MICRO_PEER_ISOLATED);
			LM_CHECK(strstr(error, "no site has the interface's address 4402") != NULL);
		}
		lm_micro_machine_free(vm);
	}
	unlink(image);
	unlink(pack);
	unlink(disk);
}
