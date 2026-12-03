/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * `lm boot DISK [--state OUT]` (docs/lockstep.md 5.5).
 *
 * The disk image is untrusted: it is opened as the other disk commands
 * open one (image.h: a regular file of whole blocks, no larger than the
 * largest pack) and lm_boot validates everything it takes from it. The
 * disk layer's memory is sized from the label, which lm_disk_read_label
 * bounds by the largest pack: a slot per block, and an overlay for the
 * boot's writes, block 1 and the band's pages in PAGE, at most one per
 * block of the current band. Paths come from the command line only.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "boot.h"
#include "image.h"
#include "lm/boot.h"
#include "lm/devices.h"
#include "lm/save.h"
#include "lm/state_image.h"
#include "lockstep_main.h"
#include "state.h"

enum { STATUS_OK = 0, STATUS_STOPPED = 1, STATUS_REFUSED = 2 };

typedef struct boot_args {
	const char *disk;
	const char *state;   /* where the state image goes, or NULL */
} boot_args_t;

static bool
parse_args(int argc, char **argv, boot_args_t *a)
{
	*a = (boot_args_t){0};
	for (int i = 0; i < argc; i++) {
		if (strcmp(argv[i], "--state") == 0 && i + 1 < argc &&
		    a->state == NULL)
			a->state = argv[++i];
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
 * Writes the booted machine to path as a state image (lm/save.h). Prints
 * the problem and returns false on failure.
 */
static bool
write_state(const lm_t *vm, const lm_disk_t *base,
    const lm_boot_info_t *info, const char *disk_path, const char *path)
{
	static lm_state_image_t image;
	lm_state_ident_t ident;
	lm_state_error_t e;
	uint64_t total;
	uint8_t *out;
	size_t size;
	bool ok;

	if (!lm_save_ident(vm, base, info, &ident)) {
		fprintf(stderr, "lm: %s: the band or microload lies past the "
		    "end of the image, or a block cannot be read\n", disk_path);
		return false;
	}
	if (!lm_save_describe(vm, &ident, &image)) {
		fputs("lm: the machine's memory has an absent frame\n", stderr);
		return false;
	}
	total = lm_state_image_size(&image);
	if (total > LM_STATE_IMAGE_MAX_BYTES || total > SIZE_MAX ||
	    (out = malloc((size_t)total)) == NULL) {
		fprintf(stderr, "lm: %s: no memory for a %" PRIu64 "-byte "
		    "image\n", path, total);
		return false;
	}
	e = lm_save_write(&image, out, (size_t)total, &size);
	if (e != LM_STATE_OK)
		fprintf(stderr, "lm: %s: the image cannot be written: %s\n",
		    path, lm_state_strerror(e));
	ok = e == LM_STATE_OK && lm_state_write_file(path, out, size);
	if (ok)
		printf("state %zu bytes, %" PRIu32 " frames, %" PRIu32
		    " disk blocks, write generation %" PRIu64 "\n", size,
		    image.frames_recorded, image.blocks_recorded,
		    image.write_generation);
	free(out);
	return ok;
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
	lm_disk_label_t label;
	lm_disk_t disk = {0};
	boot_args_t a;
	uint32_t *slots = NULL;
	uint8_t (*overlay)[LM_DISK_BLOCK_BYTES] = NULL;
	uint32_t blocks = 0, capacity = 1;
	int fd = -1, status = STATUS_REFUSED;

	if (!parse_args(argc, argv, &a)) {
		fputs("usage: lm boot DISK [--state OUT]\n", stderr);
		return STATUS_REFUSED;
	}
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
		status = STATUS_STOPPED;
		goto done;
	}
	print_entry(&vm, &info);
	status = a.state == NULL ||
	    write_state(&vm, &disk, &info, a.disk, a.state) ?
	    STATUS_OK : STATUS_REFUSED;
done:
	lm_disk_detach();
	free(overlay);
	free(slots);
	if (fd >= 0)
		close(fd);
	return status;
}
