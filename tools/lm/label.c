/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * `lm label IMAGE`: prints a disk image's geometry, label fields and
 * partition table, and the header of each band partition. The file I/O is
 * here; the parsing and validation are the core's (lm/disk.h).
 */

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "label.h"
#include "lm/disk.h"

/* The largest image: the largest pack type, which is the most a label can
 * describe. */
#define MAX_IMAGE_BYTES ((off_t)LM_DISK_MAX_BLOCKS * LM_DISK_BLOCK_BYTES)

/*
 * Band partitions are those named LODn. The disk table does not say which
 * partitions hold bands; this is the release disk's naming
 * (profiles/100/evidence/E11.md) and only chooses what is printed.
 */
#define BAND_PREFIX "LOD"

static int
read_image(void *ctx, uint32_t block, uint32_t count, void *dst)
{
	int fd = *(const int *)ctx;
	size_t want = (size_t)count * LM_DISK_BLOCK_BYTES;
	off_t at = (off_t)block * LM_DISK_BLOCK_BYTES;
	uint8_t *p = dst;

	while (want > 0) {
		ssize_t n = pread(fd, p, want, at);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return -1;
		p += n;
		want -= (size_t)n;
		at += n;
	}
	return 0;
}

/* Prints a label string in double quotes, escaping all but printable
 * ASCII. */
static void
print_string(const lm_disk_label_t *label, lm_disk_string_t s)
{
	const uint8_t *chars = lm_disk_string(label, s);

	putchar('"');
	for (uint32_t i = 0; i < s.length; i++) {
		uint8_t c = chars[i];

		if (c == '"' || c == '\\')
			printf("\\%c", c);
		else if (c >= 0x20 && c < 0x7f)
			putchar(c);
		else
			printf("\\%03o", c);
	}
	putchar('"');
}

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
	print_string(label, label->current_microload);
	fputs("\ncurrent band: ", stdout);
	print_string(label, label->current_band);
	fputs("\ndrive name: ", stdout);
	print_string(label, label->drive_name);
	fputs("\npack name: ", stdout);
	print_string(label, label->pack_name);
	fputs("\ncomment: ", stdout);
	print_string(label, label->comment);
	printf("\npartitions: %" PRIu32 ", %" PRIu32 " words each\n",
	    label->partition_count, label->words_per_partition);

	for (uint32_t i = 0; i < label->partition_count; i++) {
		const lm_disk_partition_t *p = &label->partitions[i];

		fputs("partition ", stdout);
		print_string(label, p->name);
		printf(" start %" PRIu32 ", size %" PRIu32 ", comment ", p->start,
		    p->size);
		print_string(label, p->comment);
		if (p->overlaps != LM_DISK_NO_OVERLAP) {
			fputs(" overlaps ", stdout);
			print_string(label, label->partitions[p->overlaps].name);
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
		print_string(label, p->name);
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

/* Opens `path` as a disk of whole blocks no larger than the largest pack. */
static int
open_image(const char *path, lm_disk_t *disk, int *fd)
{
	struct stat st;

	/* Non-blocking, so opening a FIFO or device does not wait before it
	 * is refused below. */
	if ((*fd = open(path, O_RDONLY | O_NONBLOCK | O_NOCTTY)) < 0 ||
	    fstat(*fd, &st) != 0) {
		fprintf(stderr, "lm label: %s: %s\n", path, strerror(errno));
		return -1;
	}
	if (!S_ISREG(st.st_mode)) {
		fprintf(stderr, "lm label: %s: not a regular file\n", path);
		return -1;
	}
	if (st.st_size > MAX_IMAGE_BYTES) {
		fprintf(stderr, "lm label: %s: %jd bytes is larger than the "
		    "largest pack (%jd bytes)\n", path, (intmax_t)st.st_size,
		    (intmax_t)MAX_IMAGE_BYTES);
		return -1;
	}
	if (st.st_size % LM_DISK_BLOCK_BYTES != 0) {
		fprintf(stderr, "lm label: %s: %jd bytes is not a whole number "
		    "of %d-byte blocks\n", path, (intmax_t)st.st_size,
		    LM_DISK_BLOCK_BYTES);
		return -1;
	}
	disk->read = read_image;
	disk->ctx = fd;
	disk->blocks = (uint32_t)(st.st_size / LM_DISK_BLOCK_BYTES);
	printf("image: %jd bytes, %" PRIu32 " blocks\n", (intmax_t)st.st_size,
	    disk->blocks);
	return 0;
}

int
lm_label_main(const char *path)
{
	static lm_disk_label_t label;
	lm_disk_t disk;
	lm_disk_error_t error;
	int fd = -1;
	int status = 1;

	if (open_image(path, &disk, &fd) != 0)
		goto out;
	if ((error = lm_disk_read_label(&disk, &label)) != LM_DISK_OK) {
		fprintf(stderr, "lm label: %s: %s", path, lm_disk_strerror(error));
		if (error == LM_DISK_EPARTITION_RANGE)
			fprintf(stderr, " (partition %" PRIu32 ")",
			    label.bad_partition);
		fputc('\n', stderr);
		goto out;
	}
	print_label(&label);
	status = print_bands(&disk, &label) == 0 ? 0 : 1;
out:
	if (fd >= 0)
		close(fd);
	return status;
}
