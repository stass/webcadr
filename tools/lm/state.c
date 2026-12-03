/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * `lm state IMAGE` validates a state image and prints a summary;
 * `lm state --rewrite IN OUT` reads IN and writes its content to OUT with
 * the core's writer, which reproduces a valid image byte for byte. The
 * file I/O is here; the parsing, validation and encoding are the core's
 * (lm/state_image.h).
 */

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "lm/state_image.h"
#include "state.h"

/* A file read whole into memory. */
typedef struct file_bytes {
	uint8_t *bytes;
	size_t size;
} file_bytes_t;

/*
 * Reads the regular file at path, refusing one larger than any valid
 * image. Prints the problem and returns false on failure.
 */
static bool
read_file(const char *path, file_bytes_t *out)
{
	struct stat st;
	size_t got = 0;
	/* O_NONBLOCK: opening a FIFO must not wait for a writer. */
	int fd = open(path, O_RDONLY | O_NONBLOCK);

	if (fd < 0 || fstat(fd, &st) != 0) {
		fprintf(stderr, "lm: %s: %s\n", path, strerror(errno));
		if (fd >= 0)
			close(fd);
		return false;
	}
	if (!S_ISREG(st.st_mode) || st.st_size < 0 ||
	    (uint64_t)st.st_size > LM_STATE_IMAGE_MAX_BYTES) {
		fprintf(stderr, "lm: %s: not a regular file of at most %" PRIu64
		    " bytes\n", path, (uint64_t)LM_STATE_IMAGE_MAX_BYTES);
		close(fd);
		return false;
	}
	out->size = (size_t)st.st_size;
	out->bytes = malloc(out->size > 0 ? out->size : 1);
	while (out->bytes != NULL && got < out->size) {
		ssize_t n = read(fd, out->bytes + got, out->size - got);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		got += (size_t)n;
	}
	close(fd);
	if (out->bytes == NULL || got != out->size) {
		fprintf(stderr, "lm: %s: read failed\n", path);
		free(out->bytes);
		return false;
	}
	return true;
}

static void
print_hex(const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++)
		printf("%02x", p[i]);
}

/* A NUL-padded name the reader has checked to be printable ASCII. */
static void
print_name(const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n && p[i] != 0; i++)
		putchar(p[i]);
}

static void
print_partition(const char *what, const lm_state_partition_t *part)
{
	printf("%s ", what);
	print_name(part->name, LM_STATE_NAME_BYTES);
	printf(" first %" PRIu32 " blocks %" PRIu32 " sha256 ", part->first,
	    part->blocks);
	print_hex(part->sha256, LM_SHA256_BYTES);
	putchar('\n');
}

static void
print_summary(const lm_state_image_t *img, size_t size)
{
	const lm_state_ident_t *id = &img->ident;
	const lm_state_mach_t *m = &img->mach;

	printf("size %zu\n", size);
	printf("profile ");
	print_name(id->profile, LM_STATE_PROFILE_BYTES);
	printf("\nmicrocode-version %011" PRIo32, id->microcode_version);
	if (lm_q_is_fixnum(id->microcode_version))
		printf(" (fixnum %" PRId32 ")",
		    lm_q_fixnum_value(id->microcode_version));
	printf("\ndisk blocks %" PRIu32 " sha256 ", id->disk_blocks);
	print_hex(id->disk_sha256, LM_SHA256_BYTES);
	putchar('\n');
	print_partition("band", &id->band);
	print_partition("microload", &id->microload);
	printf("instructions %" PRIu64 "\n", m->instructions);
	printf("pc %" PRIo32 " (word %" PRIo32 ", halfword %" PRIu32 ")\n",
	    m->pc, m->pc >> 2, (m->pc >> 1) & 1u);
	printf("fef %" PRIo32 "\nap %" PRIo32 "\nsp %" PRIo32 "\n", m->fef,
	    m->ap, m->sp);
	printf("sb %" PRIo32 "\nsg %" PRIo32 "\n", m->sb, m->sg);
	printf("pdl base %" PRIo32 " live %" PRIu32 " head %" PRIo32
	    " pointer %" PRIo32 "\n", m->pdl_base, m->pdl_live, m->pdl_head,
	    m->pdl_pointer);
	printf("lc %" PRIo32 "\n", m->lc);
	printf("interrupt-control %" PRIo32 "\nbus-interrupt-status %" PRIo32
	    "\n", m->interrupt_control, m->bus_interrupt_status);
	printf("flags %" PRIu32 "%s\n", m->flags,
	    (m->flags & LM_STATE_FLAG_DETERMINISTIC) != 0 ?
	    " (deterministic)" : "");
	printf("next-tick %" PRIu64 "\ntimer %" PRIu64 "\nevents %" PRIu64 "\n",
	    m->next_tick, m->timer, m->events);
	printf("frames recorded %" PRIu32 " of %" PRIu32 "\n",
	    img->frames_recorded, img->configured_frames);
	printf("disk blocks recorded %" PRIu32 " generation %" PRIu64
	    " overlay ", img->blocks_recorded, img->write_generation);
	print_hex(img->overlay, LM_STATE_OVERLAY_BYTES);
	putchar('\n');
}

/* The records of an image, copied out of the reader's sink calls. */
typedef struct records {
	uint32_t *frame_numbers;
	lm_q_t *words;          /* LM_STATE_FRAME_WORDS per frame */
	uint32_t frames;        /* frames received */
	uint32_t *block_numbers;
	uint8_t *bytes;         /* LM_STATE_BLOCK_BYTES per block */
	uint32_t blocks;        /* blocks received */
	bool out_of_memory;     /* begin could not allocate */
} records_t;

static bool
records_begin(void *ctx, const lm_state_image_t *img)
{
	records_t *r = ctx;
	size_t nf = img->frames_recorded, nb = img->blocks_recorded;

	/* +1: a count of zero still allocates. */
	r->frame_numbers = calloc(nf + 1, sizeof *r->frame_numbers);
	r->words = calloc(nf * LM_STATE_FRAME_WORDS + 1, sizeof *r->words);
	r->block_numbers = calloc(nb + 1, sizeof *r->block_numbers);
	r->bytes = calloc(nb * LM_STATE_BLOCK_BYTES + 1, 1);
	r->out_of_memory = r->frame_numbers == NULL || r->words == NULL ||
	    r->block_numbers == NULL || r->bytes == NULL;
	return !r->out_of_memory;
}

static bool
records_frame(void *ctx, uint32_t frame,
    const lm_q_t words[LM_STATE_FRAME_WORDS])
{
	records_t *r = ctx;

	r->frame_numbers[r->frames] = frame;
	memcpy(r->words + (size_t)r->frames * LM_STATE_FRAME_WORDS, words,
	    LM_STATE_FRAME_WORDS * sizeof *words);
	r->frames++;
	return true;
}

static bool
records_block(void *ctx, uint32_t block,
    const uint8_t bytes[LM_STATE_BLOCK_BYTES])
{
	records_t *r = ctx;

	r->block_numbers[r->blocks] = block;
	memcpy(r->bytes + (size_t)r->blocks * LM_STATE_BLOCK_BYTES, bytes,
	    LM_STATE_BLOCK_BYTES);
	r->blocks++;
	return true;
}

static bool
records_source_frame(void *ctx, uint32_t index, uint32_t *frame,
    lm_q_t words[LM_STATE_FRAME_WORDS])
{
	const records_t *r = ctx;

	if (index >= r->frames)
		return false;
	*frame = r->frame_numbers[index];
	memcpy(words, r->words + (size_t)index * LM_STATE_FRAME_WORDS,
	    LM_STATE_FRAME_WORDS * sizeof *words);
	return true;
}

static bool
records_source_block(void *ctx, uint32_t index, uint32_t *block,
    uint8_t bytes[LM_STATE_BLOCK_BYTES])
{
	const records_t *r = ctx;

	if (index >= r->blocks)
		return false;
	*block = r->block_numbers[index];
	memcpy(bytes, r->bytes + (size_t)index * LM_STATE_BLOCK_BYTES,
	    LM_STATE_BLOCK_BYTES);
	return true;
}

static void
records_free(records_t *r)
{
	free(r->frame_numbers);
	free(r->words);
	free(r->block_numbers);
	free(r->bytes);
}

/*
 * Writes `size` bytes to path, readable by its owner only: an image's
 * memory holds whatever was typed. The bytes go to a new temporary file
 * beside path (mkstemp creates it 0600), which replaces path only when
 * complete, so a failed write leaves path as it was.
 */
static bool
write_file(const char *path, const uint8_t *bytes, size_t size)
{
	static const char suffix[] = ".XXXXXX";
	size_t done = 0;
	char *tmp = malloc(strlen(path) + sizeof suffix);
	int fd;

	if (tmp == NULL) {
		fprintf(stderr, "lm: %s: out of memory\n", path);
		return false;
	}
	strcpy(tmp, path);
	strcat(tmp, suffix);
	if ((fd = mkstemp(tmp)) < 0) {
		fprintf(stderr, "lm: %s: %s\n", tmp, strerror(errno));
		free(tmp);
		return false;
	}
	while (done < size) {
		ssize_t n = write(fd, bytes + done, size - done);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		done += (size_t)n;
	}
	if (done != size || fsync(fd) != 0 || close(fd) != 0 ||
	    rename(tmp, path) != 0) {
		fprintf(stderr, "lm: %s: write failed\n", path);
		unlink(tmp);
		free(tmp);
		return false;
	}
	free(tmp);
	return true;
}

int
lm_state_main(const char *path)
{
	file_bytes_t in;
	lm_state_image_t img;
	lm_state_error_t e;

	if (!read_file(path, &in))
		return 1;
	e = lm_state_image_read(in.bytes, in.size, &img, NULL);
	if (e == LM_STATE_OK)
		print_summary(&img, in.size);
	else
		fprintf(stderr, "lm: %s: %s\n", path, lm_state_strerror(e));
	free(in.bytes);
	return e == LM_STATE_OK ? 0 : 1;
}

int
lm_state_rewrite_main(const char *in_path, const char *out_path)
{
	file_bytes_t in;
	lm_state_image_t img;
	records_t r = {0};
	lm_state_sink_t sink = {records_begin, records_frame, records_block, &r};
	lm_state_source_t source = {records_source_frame, records_source_block,
	    &r};
	uint8_t *out = NULL;
	size_t size = 0;
	lm_state_error_t e;
	bool ok = false;

	if (!read_file(in_path, &in))
		return 1;
	e = lm_state_image_read(in.bytes, in.size, &img, &sink);
	if (e != LM_STATE_OK) {
		fprintf(stderr, "lm: %s: %s\n", in_path, r.out_of_memory ?
		    "out of memory" : lm_state_strerror(e));
		goto done;
	}
	/* A valid image's content is exactly as large as the image. */
	if ((out = malloc(in.size)) == NULL) {
		fprintf(stderr, "lm: %s: out of memory\n", in_path);
		goto done;
	}
	e = lm_state_image_write(&img, &source, out, in.size, &size);
	if (e != LM_STATE_OK) {
		fprintf(stderr, "lm: %s: %s\n", in_path, lm_state_strerror(e));
		goto done;
	}
	ok = write_file(out_path, out, size);
done:
	free(out);
	records_free(&r);
	free(in.bytes);
	return ok ? 0 : 1;
}
