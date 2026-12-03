/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * `lm label IMAGE`: prints a disk image's geometry, label fields and
 * partition table, and the header of each band partition. The file I/O is
 * in image.c; the parsing and validation are the core's (lm/disk.h).
 */

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "image.h"
#include "label.h"
#include "lm/disk.h"

/*
 * Band partitions are those named LODn. The disk table does not say which
 * partitions hold bands; this is the release disk's naming
 * (profiles/100/evidence/E11.md) and only chooses what is printed.
 */
#define BAND_PREFIX "LOD"

static bool
is_band(const lm_disk_label_t *label, const lm_disk_partition_t *p)
{
	const uint8_t *name = lm_disk_string(label, p->name);
	size_t n = strlen(BAND_PREFIX);

	return p->name.length >= n && memcmp(name, BAND_PREFIX, n) == 0;
}

static void
print_label(const lm_disk_label_t *label)
{
	printf("geometry: %s, %" PRIu32 " cylinders, %" PRIu32 " heads, %"
	    PRIu32 " blocks per track, %" PRIu32 " blocks per cylinder, %" PRIu32
	    " blocks\n", label->pack_type, label->cylinders, label->heads,
	    label->blocks_per_track, label->blocks_per_cylinder, label->blocks);
	printf("version: %" PRIu32 "\n", label->version);
	fputs("current microload: ", stdout);
	lm_image_print_string(label, label->current_microload);
	fputs("\ncurrent band: ", stdout);
	lm_image_print_string(label, label->current_band);
	fputs("\ndrive name: ", stdout);
	lm_image_print_string(label, label->drive_name);
	fputs("\npack name: ", stdout);
	lm_image_print_string(label, label->pack_name);
	fputs("\ncomment: ", stdout);
	lm_image_print_string(label, label->comment);
	printf("\npartitions: %" PRIu32 ", %" PRIu32 " words each\n",
	    label->partition_count, label->words_per_partition);

	for (uint32_t i = 0; i < label->partition_count; i++) {
		const lm_disk_partition_t *p = &label->partitions[i];

		fputs("partition ", stdout);
		lm_image_print_string(label, p->name);
		printf(" start %" PRIu32 ", size %" PRIu32 ", comment ", p->start,
		    p->size);
		lm_image_print_string(label, p->comment);
		if (p->overlaps != LM_DISK_NO_OVERLAP) {
			fputs(" overlaps ", stdout);
			lm_image_print_string(label, label->partitions[p->overlaps].name);
		}
		putchar('\n');
	}
}

static const char *
format_name(uint32_t format)
{
	switch (format) {
	case LM_BAND_FORMAT_COMPRESSED:
		return " (compressed)";
	case LM_BAND_FORMAT_INCREMENTAL:
		return " (incremental)";
	case 0:
		return "";
	default:
		return " (unknown)";
	}
}

/* Prints each band's header; returns the number that failed to read. */
static uint32_t
print_bands(const lm_disk_t *disk, const lm_disk_label_t *label)
{
	uint32_t failed = 0;

	for (uint32_t i = 0; i < label->partition_count; i++) {
		const lm_disk_partition_t *p = &label->partitions[i];
		lm_band_header_t h;
		lm_disk_error_t error;

		if (!is_band(label, p))
			continue;
		fputs("band ", stdout);
		lm_image_print_string(label, p->name);
		if ((error = lm_band_read_header(disk, label, i, &h)) !=
		    LM_DISK_OK) {
			printf(" error: %s\n", lm_disk_strerror(error));
			failed++;
			continue;
		}
		printf(" format %" PRIu32 "%s, valid size %" PRIu32 "%s,"
		    " highest virtual page %" PRIu32 ", microcode %" PRIu32 "\n",
		    h.format, format_name(h.format), h.valid_size,
		    h.valid_size_set ? "" : " (unset)", h.highest_virtual_page,
		    h.microcode_version);
	}
	return failed;
}

int
lm_label_main(const char *path)
{
	static lm_disk_label_t label;
	lm_disk_t disk;
	int fd = -1;
	int status = 1;

	if (lm_image_open("lm label", path, &disk, &fd) != 0 ||
	    lm_image_read_label("lm label", path, &disk, &label) != 0)
		goto out;
	print_label(&label);
	status = print_bands(&disk, &label) == 0 ? 0 : 1;
out:
	if (fd >= 0)
		close(fd);
	return status;
}
