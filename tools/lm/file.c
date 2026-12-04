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

bool
lm_read_file(const char *path, uint64_t max, lm_file_bytes_t *out)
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
