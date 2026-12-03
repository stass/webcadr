/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * `lm boot DISK [--state OUT] [--compare REF]` (docs/lockstep.md 5.5).
 *
 * The disk image is untrusted: it is opened as the other disk commands
 * open one (image.h: a regular file of whole blocks, no larger than the
 * largest pack) and lm_boot validates everything it takes from it. The
 * disk layer's memory is sized from the label, which lm_disk_read_label
 * bounds by the largest pack: a slot per block, and an overlay for the
 * boot's writes, block 1 and the band's pages in PAGE, at most one per
 * block of the current band. The reference image is untrusted too: the
 * state image reader validates it whole, within LM_STATE_IMAGE_MAX_BYTES,
 * before the comparison reads it. Paths come from the command line only.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "boot.h"
#include "checkpoint.h"
#include "image.h"
#include "lm/boot.h"
#include "lm/devices.h"
#include "lm/save.h"
#include "lm/state_image.h"
#include "lockstep_main.h"
#include "state.h"
#include "state_records.h"

/* 1 is an engine result: the boot stopped, or differs from REF. */
enum { STATUS_OK = 0, STATUS_ENGINE = 1, STATUS_REFUSED = 2 };

/* The IDNT payload follows the header and IDNT's section header. */
#define IDNT_OFFSET (LM_STATE_IMAGE_HEADER_BYTES + LM_STATE_SECTION_HEADER_BYTES)

typedef struct boot_args {
	const char *disk;
	const char *state;   /* where the state image goes, or NULL */
	const char *compare; /* the reference state image, or NULL */
} boot_args_t;

static bool
parse_args(int argc, char **argv, boot_args_t *a)
{
	*a = (boot_args_t){0};
	for (int i = 0; i < argc; i++) {
		if (strcmp(argv[i], "--state") == 0 && i + 1 < argc &&
		    a->state == NULL)
			a->state = argv[++i];
		else if (strcmp(argv[i], "--compare") == 0 && i + 1 < argc &&
		    a->compare == NULL)
			a->compare = argv[++i];
		else if (strncmp(argv[i], "--", 2) != 0 && a->disk == NULL)
			a->disk = argv[i];
		else
			return false;
	}
	return a->disk != NULL;
}

/* The blocks of the label's current band; 0 when no partition has its
 * name, which lm_boot refuses with a report. */
static uint32_t
band_blocks(const lm_disk_label_t *l)
{
	const uint8_t *want = lm_disk_string(l, l->current_band);

	for (uint32_t i = 0; i < l->partition_count; i++) {
		lm_disk_string_t name = l->partitions[i].name;

		if (name.length == l->current_band.length &&
		    memcmp(lm_disk_string(l, name), want, name.length) == 0)
			return l->partitions[i].size;
	}
	return 0;
}

/*
 * The booted machine as a state image (lm/save.h): its bytes, which the
 * caller frees, and their size in *size; *image describes them. Prints
 * the problem and returns NULL on failure.
 */
static uint8_t *
save_state(const lm_t *vm, const lm_disk_t *base,
    const lm_boot_info_t *info, const char *disk_path,
    lm_state_image_t *image, size_t *size)
{
	lm_state_ident_t ident;
	lm_state_error_t e;
	uint64_t total;
	uint8_t *out;

	if (!lm_save_ident(vm, base, info, &ident)) {
		fprintf(stderr, "lm: %s: the band or microload lies past the "
		    "end of the image, or a block cannot be read\n", disk_path);
		return NULL;
	}
	if (!lm_save_describe(vm, &ident, image)) {
		fputs("lm: the machine's memory has an absent frame\n", stderr);
		return NULL;
	}
	total = lm_state_image_size(image);
	if (total > LM_STATE_IMAGE_MAX_BYTES || total > SIZE_MAX ||
	    (out = malloc((size_t)total)) == NULL) {
		fprintf(stderr, "lm: no memory for a %" PRIu64 "-byte state "
		    "image\n", total);
		return NULL;
	}
	e = lm_save_write(image, out, (size_t)total, size);
	if (e != LM_STATE_OK) {
		fprintf(stderr, "lm: the state image cannot be written: %s\n",
		    lm_state_strerror(e));
		free(out);
		return NULL;
	}
	return out;
}

/* Writes the saved machine to path; prints the problem and returns false
 * on failure. */
static bool
write_state(const lm_state_image_t *image, const uint8_t *bytes,
    size_t size, const char *path)
{
	if (!lm_state_write_file(path, bytes, size))
		return false;
	printf("state %zu bytes, %" PRIu32 " frames, %" PRIu32
	    " disk blocks, write generation %" PRIu64 "\n", size,
	    image->frames_recorded, image->blocks_recorded,
	    image->write_generation);
	return true;
}

/* Reads a state image whole, with its records; prints the problem and
 * returns false when refused. */
static bool
read_state(const char *what, const uint8_t *bytes, size_t size,
    lm_state_image_t *image, lm_state_records_t *records)
{
	lm_state_sink_t sink = lm_state_records_sink(records);
	lm_state_error_t e = lm_state_image_read(bytes, size, image, &sink);

	if (e != LM_STATE_OK)
		fprintf(stderr, "lm: %s: %s\n", what, records->out_of_memory ?
		    "out of memory" : lm_state_strerror(e));
	return e == LM_STATE_OK;
}

/*
 * Compares the booted machine with the reference image *f, read from
 * ref_path, under docs/boot-contract.md section 8 and prints the verdict;
 * returns the exit status. The comparison is lm compare's checkpoint comparison
 * (checkpoint.h), with the machine as the engine and its own saved image
 * `bytes` as the entry image the engine would hold beside lm_t. So the
 * MACH fields but the flags, the compared A-memory words and memory come
 * from the machine; the MACH flags, the other A-memory words, the page
 * hash table's place and the disk section from the saved image, which
 * lm_save wrote from the same machine.
 */
static int
compare_state(const lm_t *vm, const uint8_t *bytes, size_t size,
    const char *ref_path, const lm_file_bytes_t *f)
{
	static lm_state_image_t ours, ref;
	lm_state_records_t our_records = {0}, ref_records = {0};
	lm_checkpoint_result_t res = {0};
	int status = STATUS_REFUSED;

	if (!read_state("the booted machine's state image", bytes, size, &ours,
	    &our_records) ||
	    !read_state(ref_path, f->bytes, f->size, &ref, &ref_records))
		goto done;
	/* The reader checked both framings, so IDNT is where it must be. */
	if (memcmp(f->bytes + IDNT_OFFSET, bytes + IDNT_OFFSET,
	    LM_STATE_IDNT_BYTES) != 0) {
		fprintf(stderr, "lm: %s: its IDNT differs from the boot's\n",
		    ref_path);
		goto done;
	}
	if (ref.mach.icount != ours.mach.icount) {
		fprintf(stderr, "lm: %s: it stands at boundary %" PRIu64
		    ", the boot at %" PRIu64 "\n", ref_path, ref.mach.icount + 1u,
		    ours.mach.icount + 1u);
		goto done;
	}
	lm_checkpoint_compare(vm, &ours, &our_records, &ref, &ref_records,
	    &res);
	if (res.refused != NULL) {
		fprintf(stderr, "lm: %s: %s\n", ref_path, res.refused);
		goto done;
	}
	if (res.differences == 0) {
		printf("compare %s: agrees\n", ref_path);
		status = STATUS_OK;
	} else {
		printf("compare %s: differs in %" PRIu64 " locations; the "
		    "first %" PRIu32 ":\n", ref_path, res.differences,
		    res.shown_count);
		for (uint32_t i = 0; i < res.shown_count; i++)
			lm_checkpoint_print_diff(stdout, &res.shown[i]);
		status = STATUS_ENGINE;
	}
	lm_checkpoint_print_absorbed(stdout, &res);
done:
	lm_state_records_free(&our_records);
	lm_state_records_free(&ref_records);
	return status;
}

/* The entry: the boundary the machine stands at and its instruction. */
static void
print_entry(const lm_t *vm, const lm_boot_info_t *info)
{
	const lm_disk_label_t *l = &info->label;

	fputs("band ", stdout);
	lm_image_print_string(l, l->partitions[info->band].name);
	fputs(", microload ", stdout);
	lm_image_print_string(l, l->partitions[info->microload].name);
	printf("\nboundary %" PRIu64 "\n", vm->state.icount + 1u);
	printf("fef %011" PRIo32 " pc %" PRIo32 "\n", vm->state.fef,
	    vm->state.pc);
}

int
lm_boot_main(int argc, char **argv)
{
	static lm_t vm;
	static lm_boot_info_t info;
	static lm_state_image_t image;
	lm_disk_label_t label;
	lm_disk_t disk = {0};
	boot_args_t a;
	uint32_t *slots = NULL;
	uint8_t (*overlay)[LM_DISK_BLOCK_BYTES] = NULL;
	uint8_t *saved = NULL;
	lm_file_bytes_t ref = {0};
	uint32_t blocks = 0, capacity = 1;
	size_t size = 0;
	int fd = -1, status = STATUS_REFUSED;

	if (!parse_args(argc, argv, &a)) {
		fputs("usage: lm boot DISK [--state OUT] [--compare REF]\n",
		    stderr);
		return STATUS_REFUSED;
	}
	/*
	 * REF is read whole before anything is written, so --state naming the
	 * same file cannot replace the reference it is compared with.
	 */
	if (a.compare != NULL &&
	    !lm_state_read_file(a.compare, LM_STATE_IMAGE_MAX_BYTES, &ref))
		return STATUS_REFUSED;
	if (lm_image_open("lm", a.disk, &disk, &fd) != 0)
		goto done;
	/* An unreadable label is lm_boot's to report. */
	if (lm_disk_read_label(&disk, &label) == LM_DISK_OK) {
		blocks = label.blocks;
		capacity += band_blocks(&label);
	}
	slots = calloc(blocks != 0 ? blocks : 1, sizeof *slots);
	overlay = calloc(capacity, sizeof *overlay);
	if (slots == NULL || overlay == NULL) {
		fprintf(stderr, "lm: %s: no memory for the disk layer\n", a.disk);
		goto done;
	}
	if (!lm_boot(&vm, &(lm_boot_config_t){
	    .base = &disk, .slots = slots, .slot_count = blocks,
	    .overlay = overlay, .capacity = capacity,
	    .frames = LM_BOOT_FRAMES, .deterministic = true }, &info)) {
		puts("boot stopped");
		lm_print_stop(stdout, &vm);
		status = STATUS_ENGINE;
		goto done;
	}
	print_entry(&vm, &info);
	if (a.state == NULL && a.compare == NULL) {
		status = STATUS_OK;
		goto done;
	}
	saved = save_state(&vm, &disk, &info, a.disk, &image, &size);
	if (saved == NULL ||
	    (a.state != NULL && !write_state(&image, saved, size, a.state)))
		goto done;
	status = a.compare == NULL ? STATUS_OK :
	    compare_state(&vm, saved, size, a.compare, &ref);
done:
	free(ref.bytes);
	free(saved);
	lm_disk_detach();
	free(overlay);
	free(slots);
	if (fd >= 0)
		close(fd);
	return status;
}
