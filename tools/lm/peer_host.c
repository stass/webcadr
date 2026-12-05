/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* What the lm commands that host the Chaosnet peer share (peer_host.h). */

#include "peer_host.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "file.h"
#include "lm/pack.h"
#include "lm/sha256.h"
#include "lm/store.h"

uint64_t
lm_peer_host_time_of_day(void *context)
{
	(void)context;
	return (uint64_t)time(NULL) + LM_PEER_SECONDS_1900_TO_1970;
}

uint8_t *
lm_peer_load_pack(const char *path, lm_pack_t *pack, char *error, size_t size)
{
	lm_file_bytes_t file;
	lm_pack_error_t refused;
	uint32_t bad;

	if (!lm_read_file(path, LM_PACK_SIZE_MAX, &file)) {
		snprintf(error, size, "cannot read the pack %s", path);
		return NULL;
	}
	if ((refused = lm_pack_open(file.bytes, file.size, pack, &bad)) != LM_PACK_OK) {
		if (bad == LM_PACK_NO_ENTRY)
			snprintf(error, size, "%s: %s", path, lm_pack_strerror(refused));
		else
			snprintf(error, size, "%s: entry %" PRIu32 ": %s", path, bad, lm_pack_strerror(refused));
		free(file.bytes);
		return NULL;
	}
	return file.bytes;
}

void
lm_peer_trace_packet(FILE *trace, const char *direction, const uint32_t *words, uint32_t count)
{
	uint32_t nbytes;

	if (count < 8u) {
		fprintf(trace, "peer %s short packet of %" PRIu32 " words\n", direction, count);
		return;
	}
	nbytes = words[1] & 07777u;
	fprintf(trace, "peer %s op %03" PRIo32 " %" PRIo32 "->%" PRIo32 " #%" PRIu32 " ack %" PRIu32 " \"",
	        direction, words[0] >> 8, words[5], words[3], words[6], words[7]);
	for (uint32_t i = 0; i < nbytes && 8u + i / 2u < count; i++) {
		uint32_t b = (words[8u + i / 2u] >> (8u * (i % 2u))) & 0377u;

		if (b >= 040u && b < 0177u && b != '"' && b != '\\')
			fputc((int)b, trace);
		else
			fprintf(trace, "\\%03" PRIo32, b);
	}
	fputs("\"\n", trace);
}

void
lm_peer_print_digest(FILE *out, const char *label, const char *name, const void *bytes, size_t size)
{
	uint8_t digest[LM_SHA256_BYTES];

	lm_sha256(bytes, size, digest);
	fprintf(out, "%s %s ", label, name);
	for (size_t i = 0; i < LM_SHA256_BYTES; i++)
		fprintf(out, "%02x", digest[i]);
	fputc('\n', out);
}

/* --- Uploads (docs/chaosnet-peer.md 6.3) ----------------------------------- */

uint8_t *
lm_peer_read_bounded(int fd, size_t expected, size_t limit, size_t *length)
{
	/* What the file held when checked, plus one byte to see it grow; doubled as it does. */
	size_t cap = (expected < limit ? expected : limit) + 1u, n = 0;
	uint8_t *bytes = malloc(cap);

	while (bytes != NULL) {
		ssize_t got;

		if (n == cap) {
			uint8_t *grown;

			if (cap == limit + 1u)
				break;
			cap = cap > (limit + 1u) / 2u ? limit + 1u : cap * 2u;
			if ((grown = realloc(bytes, cap)) == NULL) {
				free(bytes);
				return NULL;
			}
			bytes = grown;
		}
		got = read(fd, bytes + n, cap - n);
		if (got < 0 && errno == EINTR)
			continue;
		if (got < 0) {
			free(bytes);
			return NULL;
		}
		if (got == 0)
			break;
		n += (size_t)got;
	}
	*length = n;
	return bytes;
}

uint8_t *
lm_peer_read_upload(const char *path, uint64_t room, size_t *length, char *error, size_t size)
{
	/* Never blocks on a FIFO or device and never follows a final symbolic link. */
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
	struct stat st;
	uint8_t *bytes = NULL;
	size_t limit = room < LM_STORE_ENTRY_SIZE_MAX ? (size_t)room : LM_STORE_ENTRY_SIZE_MAX;

	if (fd < 0) {
		snprintf(error, size, "%s: %s", path, errno == ELOOP ? "a symbolic link" : strerror(errno));
		return NULL;
	}
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode))
		snprintf(error, size, "%s: not a regular file", path);
	else if ((uint64_t)st.st_size > LM_STORE_ENTRY_SIZE_MAX)
		snprintf(error, size, "%s: over 16 MiB", path);
	else if ((uint64_t)st.st_size > room)
		snprintf(error, size, "%s: the uploads would pass 64 MiB in all", path);
	else if ((bytes = lm_peer_read_bounded(fd, (size_t)st.st_size, limit, length)) == NULL)
		snprintf(error, size, "%s: cannot be read", path);
	else if (*length > limit) {
		snprintf(error, size, "%s: grew past its limit while it was read", path);
		free(bytes);
		bytes = NULL;
	}
	close(fd);
	return bytes;
}

/* --- The native download sink (docs/chaosnet-peer.md 6.4) ------------------ */

/* A file the guest is writing, buffered until its CLOSE; on the sink's list of open files. */
typedef struct download {
	struct download *next, *prev;
	char name[LM_STORE_NAME_MAX + 1u]; /* NUL-terminated: one component, checked by the peer */
	uint8_t *bytes;
	size_t length, capacity;
} download_t;

static void
download_free(lm_download_dir_t *dir, download_t *d)
{
	if (d->prev != NULL)
		d->prev->next = d->next;
	else
		dir->open = d->next;
	if (d->next != NULL)
		d->next->prev = d->prev;
	free(d->bytes);
	free(d);
}

static void *
download_begin(const lm_sink_t *sink, const char *name, uint32_t name_len, lm_sink_mode_t mode)
{
	lm_download_dir_t *dir = sink->context;
	download_t *d;

	(void)mode;
	if (name_len > LM_STORE_NAME_MAX || (d = calloc(1, sizeof *d)) == NULL)
		return NULL;
	memcpy(d->name, name, name_len);
	d->next = dir->open;
	if (dir->open != NULL)
		dir->open->prev = d;
	dir->open = d;
	return d;
}

static bool
download_append(const lm_sink_t *sink, void *file, const uint8_t *bytes, uint32_t count)
{
	download_t *d = file;

	(void)sink;
	if (count > d->capacity - d->length) {
		/* Doubling; the peer never appends past the download file limit. */
		size_t capacity = d->capacity == 0 ? 4096u : d->capacity;
		uint8_t *grown;

		while (capacity - d->length < count)
			capacity *= 2u;
		if ((grown = realloc(d->bytes, capacity)) == NULL)
			return false;
		d->bytes = grown;
		d->capacity = capacity;
	}
	memcpy(d->bytes + d->length, bytes, count);
	d->length += count;
	return true;
}

/* Writes the whole buffer; false on any failure. */
static bool
write_all(int fd, const uint8_t *bytes, size_t n)
{
	while (n > 0) {
		ssize_t put = write(fd, bytes, n);

		if (put < 0 && errno == EINTR)
			continue;
		if (put <= 0)
			return false;
		bytes += put;
		n -= (size_t)put;
	}
	return true;
}

/*
 * Creates the file relative to the directory's handle, exclusively, never
 * through a link, mode 0600, and writes it; a write that fails removes
 * what it created. The guest learns nothing of the outcome.
 */
static void
download_finish(const lm_sink_t *sink, void *file, uint64_t time)
{
	lm_download_dir_t *dir = sink->context;
	download_t *d = file;
	int fd = openat(dir->fd, d->name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	struct stat created, now;

	(void)time;
	if (fd < 0) {
		fprintf(dir->report, "lm: download %s not saved: %s\n", d->name,
		        errno == EEXIST ? "a file of that name exists" : strerror(errno));
	} else {
		bool known = fstat(fd, &created) == 0;
		bool written = write_all(fd, d->bytes, d->length);

		if (close(fd) != 0)
			written = false;
		if (written) {
			fprintf(dir->report, "lm: download %s saved, %zu bytes\n", d->name, d->length);
		} else {
			/* Only the file this call created: another under the name since is left alone. */
			if (known && fstatat(dir->fd, d->name, &now, AT_SYMLINK_NOFOLLOW) == 0 &&
			    now.st_dev == created.st_dev && now.st_ino == created.st_ino)
				(void)unlinkat(dir->fd, d->name, 0);
			fprintf(dir->report, "lm: download %s not saved: the write failed\n", d->name);
		}
	}
	download_free(dir, d);
}

static void
download_discard(const lm_sink_t *sink, void *file)
{
	download_free(sink->context, file);
}

bool
lm_download_dir_open(lm_download_dir_t *dir, const char *path, FILE *report, char *error, size_t size)
{
	*dir = (lm_download_dir_t){.report = report};
	/* A write past the file size limit then fails with EFBIG instead of ending lm. */
	(void)signal(SIGXFSZ, SIG_IGN);
	dir->fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (dir->fd < 0) {
		snprintf(error, size, "%s: not a directory that can be opened: %s", path, strerror(errno));
		return false;
	}
	dir->sink = (lm_sink_t){.context = dir, .begin = download_begin, .append = download_append,
	                        .finish = download_finish, .discard = download_discard};
	return true;
}

void
lm_download_dir_close(lm_download_dir_t *dir)
{
	while (dir->open != NULL)
		download_free(dir, dir->open);
	if (dir->fd >= 0)
		close(dir->fd);
	dir->fd = -1;
}
