/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * `lm state IMAGE` validates a state image (version 2) and prints a
 * summary; `lm state --rewrite IN OUT` reads IN and writes its content to
 * OUT with the core's writer, which reproduces a valid image byte for byte. The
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
#include "state_records.h"

bool
lm_state_read_file(const char *path, uint64_t max, lm_file_bytes_t *out)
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
	    (uint64_t)st.st_size > max) {
		fprintf(stderr, "lm: %s: not a regular file of at most %" PRIu64
		    " bytes\n", path, max);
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
		*out = (lm_file_bytes_t){NULL, 0};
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
print_words(const char *what, const lm_q_t *words, uint32_t n)
{
	printf("%s", what);
	for (uint32_t i = 0; i < n; i++)
		printf(" %" PRIo32, words[i]);
	putchar('\n');
}

static void
print_flags(uint32_t flags)
{
	bool deterministic = (flags & LM_STATE_FLAG_DETERMINISTIC) != 0;
	bool partial = (flags & LM_STATE_FLAG_PARTIAL) != 0;

	printf("flags %" PRIu32, flags);
	if (deterministic || partial)
		printf(" (%s%s%s)", deterministic ? "deterministic" : "",
		    deterministic && partial ? ", " : "",
		    partial ? "partial" : "");
	putchar('\n');
}

/* DEVS (docs/state-contract.md 6.3): its fields, and the TV memory's
 * nonzero words counted. */
static void
print_devices(const lm_state_image_t *img)
{
	const lm_device_record_t *d = &img->devices;
	uint32_t nonzero = 0;

	if (!img->has_devices) {
		printf("devices none\n");
		return;
	}
	for (uint32_t i = 0; i < LM_TV_MEMORY_WORDS; i++)
		nonzero += d->tv[i] != 0;
	printf("devices tv-control %" PRIo32 " iob-csr %" PRIo32 " mouse %"
	    PRIo32 " %" PRIo32 " clock-latch %" PRIo32 "\n", d->tv_control,
	    d->iob_csr, d->mouse[0], d->mouse[1], d->clock_latch);
	printf("chaos address %" PRIo32 " enables %" PRIo32 " rx-len %" PRIu32
	    " rx-next %" PRIu32 " tx-len %" PRIu32 "\n", d->chaos_address,
	    d->chaos_enables, d->rx_len, d->rx_next, d->tx_len);
	printf("tv-memory nonzero words %" PRIu32 "\n", nonzero);
}

/*
 * Numbers that count (sizes, instructions, microseconds) print in decimal;
 * words, addresses and the halfword index print in octal, as the guest's
 * sources write them.
 */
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
	print_flags(m->flags);
	printf("icount %" PRIu64 "\nvtime %" PRIu64 "\nnext-tick %" PRIu64
	    "\ntimer-due %" PRIu64 "\nevents-delivered %" PRIu64 "\n",
	    m->icount, m->vtime, m->next_tick, m->timer_due,
	    m->events_delivered);
	/* The reader bounds pc, so the byte address cannot wrap. */
	printf("fef %" PRIo32 "\npc %" PRIo32 " (byte address %" PRIo32 ")\n",
	    m->fef, m->pc, 4u * lm_q_pointer(m->fef) + 2u * m->pc);
	printf("ap %" PRIo32 "\nipmark %" PRIo32 "\nsp %" PRIo32 "\nsb %" PRIo32
	    "\n", m->ap, m->ipmark, m->sp, m->sb);
	printf("t %" PRIo32 "\ntrap-ap-level %" PRIo32 "\nsb-request %" PRIu32
	    "\n", m->t, m->trap_ap_level,
	    m->processor_flags & LM_STATE_PROCESSOR_SB_REQUEST);
	print_words("scons-cache", m->scons_cache, LM_STATE_CONS_CACHE_WORDS);
	print_words("lcons-cache", m->lcons_cache, LM_STATE_CONS_CACHE_WORDS);
	printf("findcore-scan %" PRIo32 "\naging-scan %" PRIo32 "\n",
	    m->findcore_scan, m->aging_scan);
	print_words("scav", m->scav, LM_STATE_SCAV_WORDS);
	printf("tv-clock-counter %" PRIo32 "\nbus-status %" PRIo32 "\n",
	    m->tv_clock_counter, m->bus_status);
	printf("frames recorded %" PRIu32 " of %" PRIu32 "\n",
	    img->frames_recorded, img->configured_frames);
	printf("disk blocks recorded %" PRIu32 " generation %" PRIu64
	    " overlay ", img->blocks_recorded, img->write_generation);
	print_hex(img->overlay, LM_STATE_OVERLAY_BYTES);
	putchar('\n');
	print_devices(img);
}

bool
lm_state_write_file(const char *path, const uint8_t *bytes, size_t size)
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
		fprintf(stderr, "lm: %s: %s\n", path, strerror(errno));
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
	lm_file_bytes_t in;
	lm_state_image_t img;
	lm_state_error_t e;

	if (!lm_state_read_file(path, LM_STATE_IMAGE_MAX_BYTES, &in))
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
	lm_file_bytes_t in;
	lm_state_image_t img;
	lm_state_records_t r = {0};
	lm_state_sink_t sink = lm_state_records_sink(&r);
	lm_state_source_t source = lm_state_records_source(&r);
	uint8_t *out = NULL;
	size_t size = 0;
	lm_state_error_t e;
	bool ok = false;

	if (!lm_state_read_file(in_path, LM_STATE_IMAGE_MAX_BYTES, &in))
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
	ok = lm_state_write_file(out_path, out, size);
done:
	free(out);
	lm_state_records_free(&r);
	free(in.bytes);
	return ok ? 0 : 1;
}
