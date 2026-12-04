/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* Reading a whole input file, bounded, creating an output file, and parsing a count (file.h). */

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

#include "file.h"

/* Writes all of bytes to fd; false on any error. */
static bool
write_all(int fd, const uint8_t *bytes, size_t n)
{
	size_t put = 0;

	while (put < n) {
		ssize_t w = write(fd, bytes + put, n - put);

		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return false;
		put += (size_t)w;
	}
	return true;
}

/*
 * Opens the regular file at path for reading, refusing one larger than
 * max bytes, and sets *size; -1, with the problem printed, otherwise.
 * O_NONBLOCK: opening a FIFO must not wait for a writer.
 */
static int
open_regular(const char *path, uint64_t max, size_t *size)
{
	struct stat st;
	int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);

	if (fd < 0 || fstat(fd, &st) != 0) {
		fprintf(stderr, "lm: %s: %s\n", path, strerror(errno));
		if (fd >= 0)
			close(fd);
		return -1;
	}
	if (!S_ISREG(st.st_mode) || st.st_size < 0) {
		fprintf(stderr, "lm: %s: not a regular file\n", path);
		close(fd);
		return -1;
	}
	if ((uint64_t)st.st_size > max || (uint64_t)st.st_size > SIZE_MAX) {
		fprintf(stderr, "lm: %s: larger than %" PRIu64 " bytes\n", path, max);
		close(fd);
		return -1;
	}
	*size = (size_t)st.st_size;
	return fd;
}

/* Reads up to n bytes from fd into bytes; the count read. */
static size_t
read_up_to(int fd, uint8_t *bytes, size_t n)
{
	size_t got = 0;

	while (got < n) {
		ssize_t r = read(fd, bytes + got, n - got);

		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			break;
		got += (size_t)r;
	}
	return got;
}

bool
lm_read_file(const char *path, uint64_t max, lm_file_bytes_t *out)
{
	size_t size;
	int fd = open_regular(path, max, &size);

	*out = (lm_file_bytes_t){NULL, 0};
	if (fd < 0)
		return false;
	out->size = size;
	out->bytes = malloc(out->size > 0 ? out->size : 1);
	if (out->bytes == NULL || read_up_to(fd, out->bytes, out->size) != out->size) {
		fprintf(stderr, "lm: %s: read failed\n", path);
		close(fd);
		free(out->bytes);
		*out = (lm_file_bytes_t){NULL, 0};
		return false;
	}
	close(fd);
	return true;
}

bool
lm_read_prefix(const char *path, uint8_t *bytes, size_t n, size_t *got)
{
	size_t size;
	int fd = open_regular(path, UINT64_MAX, &size);

	if (fd < 0)
		return false;
	*got = read_up_to(fd, bytes, n < size ? n : size);
	close(fd);
	return true;
}

/*
 * Creates a new owner-only file in dirfd named name, ".tmp." and 16
 * random hexadecimal digits, and sets tmp to that name; -1, with errno
 * set, when it cannot.
 */
static int
create_temporary(int dirfd, const char *name, char *tmp, size_t size)
{
	uint8_t random[8];
	int n;

	if (getentropy(random, sizeof random) != 0)
		return -1;
	n = snprintf(tmp, size, "%s.tmp.%02x%02x%02x%02x%02x%02x%02x%02x", name, random[0], random[1], random[2],
	             random[3], random[4], random[5], random[6], random[7]);
	if (n < 0 || (size_t)n >= size) {
		errno = ENAMETOOLONG;
		return -1;
	}
	return openat(dirfd, tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
}

bool
lm_write_private(const char *path, const uint8_t *bytes, size_t size)
{
	const char *slash = strrchr(path, '/');
	const char *name = slash != NULL ? slash + 1 : path;
	/* The directory part: "." for a bare name, "/" for /name. */
	size_t length = slash == NULL ? 1 : slash == path ? 1 : (size_t)(slash - path);
	char dir[4096], tmp[4096];
	int dirfd, fd = -1;
	bool ok;

	if (*name == '\0' || length >= sizeof dir) {
		fprintf(stderr, "lm: %s: not a file name\n", path);
		return false;
	}
	memcpy(dir, slash == NULL ? "." : path, length);
	dir[length] = '\0';
	if ((dirfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC)) < 0 ||
	    (fd = create_temporary(dirfd, name, tmp, sizeof tmp)) < 0) {
		fprintf(stderr, "lm: %s: %s\n", path, strerror(errno));
		if (dirfd >= 0)
			close(dirfd);
		return false;
	}
	/* The bytes reach the disk before the link does, so a crash cannot publish a short file. */
	ok = write_all(fd, bytes, size) && fsync(fd) == 0;
	if (!ok)
		fprintf(stderr, "lm: %s: write failed\n", path);
	if (close(fd) != 0 && ok) {
		fprintf(stderr, "lm: %s: %s\n", path, strerror(errno));
		ok = false;
	}
	/* Publishing by a link, which refuses an existing name, never replaces a file. */
	if (ok && linkat(dirfd, tmp, dirfd, name, 0) != 0) {
		fprintf(stderr, "lm: %s: %s\n", path, strerror(errno));
		ok = false;
	}
	/*
	 * The path is now published or nothing is. Only the temporary name is
	 * removed, relative to the directory held open, so the cleanup cannot
	 * reach the path or a file another process put there.
	 */
	if (unlinkat(dirfd, tmp, 0) != 0)
		fprintf(stderr, "lm: %s/%s: %s\n", dir, tmp, strerror(errno));
	close(dirfd);
	return ok;
}

FILE *
lm_create_private(const char *path)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
	FILE *f;

	if (fd < 0)
		return NULL;
	f = fdopen(fd, "w");
	if (f == NULL)
		close(fd);
	return f;
}

bool
lm_parse_count(const char *text, uint64_t *value)
{
	uint64_t v = 0;

	if (*text == '\0')
		return false;
	for (; *text != '\0'; text++) {
		if (*text < '0' || *text > '9' || v > (UINT64_MAX - (uint64_t)(*text - '0')) / 10u)
			return false;
		v = v * 10u + (uint64_t)(*text - '0');
	}
	*value = v;
	return true;
}
