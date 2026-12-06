/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The disk-image file I/O and label-string printing shared by the lm
 * commands that read a disk image. Parsing and validation are the core's
 * (lm/disk.h).
 */

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "image.h"

/* The largest image: the largest pack type, which is the most a label can
 * describe. */
#define MAX_IMAGE_BYTES ((off_t)LM_DISK_MAX_BLOCKS * LM_DISK_BLOCK_BYTES)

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

/* True when the file at fd starts with the gzip magic, as a release download does. */
static bool
looks_gzip(int fd)
{
	uint8_t magic[2];

	return pread(fd, magic, sizeof magic, 0) == (ssize_t)sizeof magic && magic[0] == 0x1f && magic[1] == 0x8b;
}

int
lm_image_open_quiet(const char *tool, const char *path, lm_disk_t *disk, int *fd)
{
	struct stat st;

	/* Non-blocking, so opening a FIFO or device does not wait before it
	 * is refused below. */
	if ((*fd = open(path, O_RDONLY | O_NONBLOCK | O_NOCTTY)) < 0 ||
	    fstat(*fd, &st) != 0) {
		fprintf(stderr, "%s: %s: %s\n", tool, path, strerror(errno));
		return -1;
	}
	if (!S_ISREG(st.st_mode)) {
		fprintf(stderr, "%s: %s: not a regular file\n", tool, path);
		return -1;
	}
	if (looks_gzip(*fd)) {
		fprintf(stderr, "%s: %s: this looks gzip-compressed; gunzip it first\n", tool, path);
		return -1;
	}
	if (st.st_size > MAX_IMAGE_BYTES) {
		fprintf(stderr, "%s: %s: %jd bytes is larger than the "
		    "largest pack (%jd bytes)\n", tool, path,
		    (intmax_t)st.st_size, (intmax_t)MAX_IMAGE_BYTES);
		return -1;
	}
	if (st.st_size % LM_DISK_BLOCK_BYTES != 0) {
		fprintf(stderr, "%s: %s: %jd bytes is not a whole number "
		    "of %d-byte blocks\n", tool, path, (intmax_t)st.st_size,
		    LM_DISK_BLOCK_BYTES);
		return -1;
	}
	disk->read = read_image;
	disk->ctx = fd;
	disk->blocks = (uint32_t)(st.st_size / LM_DISK_BLOCK_BYTES);
	return 0;
}

int
lm_image_open(const char *tool, const char *path, lm_disk_t *disk, int *fd)
{
	if (lm_image_open_quiet(tool, path, disk, fd) != 0)
		return -1;
	printf("image: %" PRIu64 " bytes, %" PRIu32 " blocks\n",
	    (uint64_t)disk->blocks * LM_DISK_BLOCK_BYTES, disk->blocks);
	return 0;
}

int
lm_image_read_label(const char *tool, const char *path,
    const lm_disk_t *disk, lm_disk_label_t *label)
{
	lm_disk_error_t error;

	if ((error = lm_disk_read_label(disk, label)) == LM_DISK_OK)
		return 0;
	fprintf(stderr, "%s: %s: %s", tool, path, lm_disk_strerror(error));
	if (error == LM_DISK_EPARTITION_RANGE)
		fprintf(stderr, " (partition %" PRIu32 ")", label->bad_partition);
	fputc('\n', stderr);
	return -1;
}

/* A label string on f in double quotes, all but printable ASCII escaped. */
static void
print_string(FILE *f, const lm_disk_label_t *label, lm_disk_string_t s)
{
	const uint8_t *chars = lm_disk_string(label, s);

	fputc('"', f);
	for (uint32_t i = 0; i < s.length; i++) {
		uint8_t c = chars[i];

		if (c == '"' || c == '\\')
			fprintf(f, "\\%c", c);
		else if (c >= 0x20 && c < 0x7f)
			fputc(c, f);
		else
			fprintf(f, "\\%03o", c);
	}
	fputc('"', f);
}

int
lm_image_find_partition(const char *tool, const char *path, const lm_disk_label_t *label, const char *name,
                        uint32_t *index)
{
	for (uint32_t i = 0; i < label->partition_count; i++) {
		if (lm_disk_string_equals(label, label->partitions[i].name,
		    name)) {
			*index = i;
			return 0;
		}
	}
	fprintf(stderr, "%s: %s: no partition named %s; the partitions are", tool, path, name);
	for (uint32_t i = 0; i < label->partition_count; i++) {
		fputc(' ', stderr);
		print_string(stderr, label, label->partitions[i].name);
	}
	fputc('\n', stderr);
	return -1;
}

void
lm_image_print_string(const lm_disk_label_t *label, lm_disk_string_t s)
{
	print_string(stdout, label, s);
}
