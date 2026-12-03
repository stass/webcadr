/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * `lm band IMAGE NAME [PAGES]`: decodes band partition NAME of a disk image
 * with the core's band decoder (lm/band.h) and prints a summary: the
 * layout, the header, the region tables, the used pages per region space
 * type, the blocks consumed and the highest virtual page. It exits 0 only
 * when the band passes every check the decoder makes.
 *
 * With PAGES it also writes the decoded memory to that file, a page file:
 *
 *   2^16 pages of 1,024 bytes (64 MiB), the whole virtual address space.
 *   Virtual page v is at byte 1,024 v, its 256 words four bytes each,
 *   least significant byte first, as on the disk. A page the band does not
 *   carry reads as zero (a hole where the file system supports them). The
 *   file does not record which pages the band carried.
 *
 * The page file is written under a temporary name beside PAGES and renamed
 * to PAGES only when the decode succeeds, so a refused band leaves PAGES
 * as it was. PAGES may not be the disk image.
 */

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "band.h"
#include "image.h"
#include "lm/band.h"

#define PAGE_FILE_PAGES (UINT32_C(1) << LM_BAND_PAGE_FIELD_SIZE)

#define SPACE_NAME(name, value) [value] = name,
static const char *const space_names[LM_BAND_SPACE_TYPE_COUNT] = {
	LM_BAND_SPACE_TYPES(SPACE_NAME)
};
#undef SPACE_NAME

typedef struct page_file {
	int fd;
	int error;            /* errno of a failed write, else 0 */
	char temp[PATH_MAX];  /* the file being written, until renamed */
} page_file_t;

/* Closes and removes an unfinished page file; nothing once renamed. */
static void
discard_page_file(page_file_t *f)
{
	if (f->fd >= 0)
		close(f->fd);
	f->fd = -1;
	if (f->temp[0] != '\0')
		unlink(f->temp);
	f->temp[0] = '\0';
}

static int
write_page(void *ctx, uint32_t page, const uint32_t *words)
{
	page_file_t *f = ctx;
	uint8_t bytes[LM_DISK_BLOCK_BYTES];
	off_t at = (off_t)page * LM_DISK_BLOCK_BYTES;
	size_t done = 0;

	for (uint32_t w = 0; w < LM_DISK_BLOCK_WORDS; w++) {
		for (uint32_t i = 0; i < LM_DISK_BYTES_PER_WORD; i++)
			bytes[w * LM_DISK_BYTES_PER_WORD + i] =
			    (uint8_t)(words[w] >> (8 * i));
	}
	while (done < sizeof(bytes)) {
		ssize_t n = pwrite(f->fd, bytes + done, sizeof(bytes) - done,
		    at + (off_t)done);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0) {
			f->error = n < 0 ? errno : EIO;
			return -1;
		}
		done += (size_t)n;
	}
	return 0;
}

/* Counts pages without storing them: the sink when no page file is
 * written. */
static int
skip_page(void *ctx, uint32_t page, const uint32_t *words)
{
	(void)ctx;
	(void)page;
	(void)words;
	return 0;
}

static int
find_partition(const lm_disk_label_t *label, const char *name,
    uint32_t *index)
{
	for (uint32_t i = 0; i < label->partition_count; i++) {
		if (lm_disk_string_equals(label, label->partitions[i].name,
		    name)) {
			*index = i;
			return 0;
		}
	}
	return -1;
}

static void
print_summary(const lm_disk_label_t *label, uint32_t index,
    const lm_band_info_t *info)
{
	const lm_band_header_t *h = &info->header;

	fputs("band ", stdout);
	lm_image_print_string(label, label->partitions[index].name);
	printf(": %s\n", info->layout == LM_BAND_REGIONWISE ? "regionwise" :
	    "page image");
	printf("header: format %" PRIu32 ", valid size %" PRIu32
	    ", highest virtual page %" PRIu32 ", microcode %" PRIu32 "\n",
	    h->format, h->valid_size, h->highest_virtual_page,
	    h->microcode_version);
	printf("region tables: REGION-ORIGIN at %" PRIu32 " (octal %" PRIo32
	    "), virtual pages %" PRIu32 "-%" PRIu32 "\n", info->origin_table,
	    info->origin_table, info->table_first_page,
	    info->table_end_page - 1);
	printf("regions: %" PRIu32 ", %" PRIu32 " live\n", info->regions,
	    info->live_regions);
	for (uint32_t t = 0; t < LM_BAND_SPACE_TYPE_COUNT; t++) {
		if (info->pages_by_space_type[t] == 0)
			continue;
		if (space_names[t] != NULL)
			printf("pages %s: ", space_names[t]);
		else
			printf("pages space type %" PRIu32 ": ", t);
		printf("%" PRIu32 "\n", info->pages_by_space_type[t]);
	}
	printf("blocks: %" PRIu32 " of %" PRIu32 "\n", info->blocks,
	    label->partitions[index].size);
	printf("highest virtual page: %" PRIu32 "\n",
	    info->highest_virtual_page);
	puts("checks: passed");
}

/*
 * Creates the page file as a new temporary file beside `path`, so nothing
 * at `path` changes until finish_page_file renames it there. Refuses a
 * `path` that is the image itself. Every page reads as zero until written.
 * f->temp names a file only once mkstemp has created it, so
 * discard_page_file never removes a name this process did not create.
 */
static int
open_page_file(const char *path, int image_fd, page_file_t *f)
{
	struct stat image, target;
	char name[sizeof(f->temp)];
	mode_t mask;

	if (fstat(image_fd, &image) != 0) {
		fprintf(stderr, "lm band: %s\n", strerror(errno));
		return -1;
	}
	if (stat(path, &target) == 0 && image.st_dev == target.st_dev &&
	    image.st_ino == target.st_ino) {
		fprintf(stderr, "lm band: %s: is the disk image\n", path);
		return -1;
	}
	if ((size_t)snprintf(name, sizeof(name), "%s.XXXXXX", path) >=
	    sizeof(name)) {
		fprintf(stderr, "lm band: %s: path too long\n", path);
		return -1;
	}
	if ((f->fd = mkstemp(name)) < 0) {
		fprintf(stderr, "lm band: %s: %s\n", path, strerror(errno));
		return -1;
	}
	memcpy(f->temp, name, sizeof(name));
	/* mkstemp creates the file 0600; give it the mode open(2) would. */
	mask = umask(0);
	umask(mask);
	if (fchmod(f->fd, 0644 & ~mask) != 0 || ftruncate(f->fd,
	    (off_t)PAGE_FILE_PAGES * LM_DISK_BLOCK_BYTES) != 0) {
		fprintf(stderr, "lm band: %s: %s\n", f->temp, strerror(errno));
		discard_page_file(f);
		return -1;
	}
	return 0;
}

/*
 * Closes the finished page file and renames it to `path`. The file is not
 * synced first: after a crash `path` may hold a partial file, and an
 * interrupted run leaves its temporary file behind.
 */
static int
finish_page_file(const char *path, page_file_t *f)
{
	int closed = close(f->fd);

	f->fd = -1;
	if (closed != 0 || rename(f->temp, path) != 0) {
		fprintf(stderr, "lm band: %s: %s\n", closed != 0 ? f->temp :
		    path, strerror(errno));
		discard_page_file(f);
		return -1;
	}
	f->temp[0] = '\0';
	return 0;
}

int
lm_band_main(const char *image, const char *name, const char *pages_path)
{
	static lm_disk_label_t label;
	lm_band_info_t info;
	lm_band_sink_t sink = { .page = skip_page, .ctx = NULL };
	page_file_t pages = { .fd = -1, .error = 0, .temp = "" };
	lm_disk_t disk;
	lm_disk_error_t error;
	uint32_t index;
	int fd = -1;
	int status = 1;

	if (lm_image_open("lm band", image, &disk, &fd) != 0 ||
	    lm_image_read_label("lm band", image, &disk, &label) != 0)
		goto out;
	if (find_partition(&label, name, &index) != 0) {
		fprintf(stderr, "lm band: %s: no partition named %s\n", image,
		    name);
		goto out;
	}
	if (pages_path != NULL) {
		if (open_page_file(pages_path, fd, &pages) != 0)
			goto out;
		sink = (lm_band_sink_t){ .page = write_page, .ctx = &pages };
	}

	if ((error = lm_band_decode(&disk, &label, index, sink, &info)) !=
	    LM_DISK_OK) {
		fprintf(stderr, "lm band: %s: %s: %s", image, name,
		    lm_disk_strerror(error));
		if (info.bad_region != LM_BAND_NO_REGION)
			fprintf(stderr, " (region %" PRIu32 ")", info.bad_region);
		if (error == LM_DISK_EBAND_SINK)
			fprintf(stderr, ": %s: %s", pages_path,
			    strerror(pages.error));
		fputc('\n', stderr);
		goto out;
	}
	if (pages_path != NULL && finish_page_file(pages_path, &pages) != 0)
		goto out;
	print_summary(&label, index, &info);
	if (pages_path != NULL)
		printf("page file: %s\n", pages_path);
	status = 0;
out:
	discard_page_file(&pages);
	if (fd >= 0)
		close(fd);
	return status;
}
