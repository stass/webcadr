/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* Reading a whole input file, bounded, and creating an output file (file.h). */

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

bool
lm_write_private(const char *path, const uint8_t *bytes, size_t size)
{
	const char *slash = strrchr(path, '/');
	const char *name = slash != NULL ? slash + 1 : path;
	/* The directory part: "." for a bare name, "/" for /name. */
	size_t length = slash == NULL ? 1 : slash == path ? 1 : (size_t)(slash - path);
	char dir[4096];
	struct stat created = {0}, now;
	int dirfd, fd = -1;
	bool ok;

	if (*name == '\0' || length >= sizeof dir) {
		fprintf(stderr, "lm: %s: not a file name\n", path);
		return false;
	}
	memcpy(dir, slash == NULL ? "." : path, length);
	dir[length] = '\0';
	if ((dirfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC)) < 0 ||
	    (fd = openat(dirfd, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600)) < 0) {
		fprintf(stderr, "lm: %s: %s\n", path, strerror(errno));
		if (dirfd >= 0)
			close(dirfd);
		return false;
	}
	ok = fstat(fd, &created) == 0 && write_all(fd, bytes, size);
	if (!ok)
		fprintf(stderr, "lm: %s: write failed\n", path);
	ok = close(fd) == 0 && ok;
	/*
	 * Relative to the directory held open, and only while the name is
	 * still the file this call created, so neither a renamed directory
	 * nor a file put in its place is removed.
	 */
	if (!ok && fstatat(dirfd, name, &now, AT_SYMLINK_NOFOLLOW) == 0 && now.st_dev == created.st_dev &&
	    now.st_ino == created.st_ino)
		(void)unlinkat(dirfd, name, 0);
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
