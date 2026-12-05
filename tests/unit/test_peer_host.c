/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The native host's uploads and download sink (docs/chaosnet-peer.md
 * sections 6.3, 6.4 and 11, native host tests), in a scratch directory:
 * an upload is a regular file within the limit, read once and never past
 * the limit plus one byte; a download is written under a staging name of
 * its own, mode 0600, and published under the guest's name only when
 * complete, never through a link or over an existing file; a failed or
 * abandoned write leaves no name behind and touches no other.
 */

#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../../tools/lm/peer_host.h"
#include "lm/store.h"
#include "lm_test.h"

/* A fresh scratch directory under the system's temporary directory; dir holds its path. */
static void
scratch(char dir[64])
{
	snprintf(dir, 64, "/tmp/lm-peer-host-XXXXXX");
	LM_CHECK(mkdtemp(dir) != NULL);
}

static void
path_in(char out[128], const char *dir, const char *name)
{
	snprintf(out, 128, "%s/%s", dir, name);
}

static void
write_file(const char *path, const char *text)
{
	FILE *f = fopen(path, "wb");

	LM_CHECK(f != NULL && fputs(text, f) >= 0 && fclose(f) == 0);
}

static bool
file_is(const char *path, const char *text)
{
	char buf[64] = {0};
	FILE *f = fopen(path, "rb");
	size_t n;

	if (f == NULL)
		return false;
	n = fread(buf, 1, sizeof(buf) - 1u, f);
	fclose(f);
	return n == strlen(text) && memcmp(buf, text, n) == 0;
}

/* The directory's entries other than . and ..; *dot those of them whose name starts with '.'. */
static int
entries(const char *dir_path, int *dot)
{
	DIR *d = opendir(dir_path);
	struct dirent *e;
	int n = 0;

	LM_CHECK(d != NULL);
	*dot = 0;
	while ((e = readdir(d)) != NULL) {
		if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
			continue;
		n++;
		*dot += e->d_name[0] == '.';
	}
	closedir(d);
	return n;
}

/* The lines of report holding needle. */
static int
reported(FILE *report, const char *needle)
{
	char line[256];
	int n = 0;

	rewind(report);
	while (fgets(line, sizeof line, report) != NULL)
		n += strstr(line, needle) != NULL;
	return n;
}

/* Writes text as the download name through the sink, as the peer would at a complete CLOSE. */
static void
download(lm_download_dir_t *dir, const char *name, const char *text)
{
	void *file = dir->sink.begin(&dir->sink, name, (uint32_t)strlen(name), LM_SINK_CHARACTER);

	LM_CHECK(file != NULL);
	LM_CHECK(dir->sink.append(&dir->sink, file, (const uint8_t *)text, (uint32_t)strlen(text)));
	dir->sink.finish(&dir->sink, file, 0);
}

LM_TEST(peer_host_download_is_created_exclusively_with_mode_0600)
{
	char dir_path[64], path[128], other[128];
	lm_download_dir_t dir;
	char error[256];
	struct stat st;
	FILE *report = tmpfile();

	scratch(dir_path);
	LM_CHECK(lm_download_dir_open(&dir, dir_path, report, error, sizeof error));
	download(&dir, "notes.text", "a\tb\f");
	path_in(path, dir_path, "notes.text");
	LM_CHECK(file_is(path, "a\tb\f"));
	LM_CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600);
	/* An existing name is reported and left alone. */
	download(&dir, "notes.text", "other");
	LM_CHECK(file_is(path, "a\tb\f"));
	/* A link at the name is not followed: its target keeps its bytes. */
	path_in(other, dir_path, "target");
	write_file(other, "kept");
	path_in(path, dir_path, "link");
	LM_CHECK(symlink(other, path) == 0);
	download(&dir, "link", "through");
	LM_CHECK(file_is(other, "kept"));
	/* A discarded file and an open one at close leave nothing. */
	dir.sink.discard(&dir.sink, dir.sink.begin(&dir.sink, "dropped", 7, LM_SINK_BINARY));
	LM_CHECK(dir.sink.begin(&dir.sink, "open", 4, LM_SINK_BINARY) != NULL);
	lm_download_dir_close(&dir);
	path_in(path, dir_path, "dropped");
	LM_CHECK(access(path, F_OK) != 0);
	path_in(path, dir_path, "open");
	LM_CHECK(access(path, F_OK) != 0);
	LM_CHECK(reported(report, " saved, ") == 1 && reported(report, " not saved: ") == 2);
	fclose(report);
	LM_CHECK(lm_download_dir_open(&dir, path, stderr, error, sizeof error) == false);
}

/*
 * A download past the process's file size limit is refused before it is
 * written: no SIGXFSZ ends the run, the sink leaves the signal's
 * disposition alone, and the directory is left as it was.
 */
LM_TEST(peer_host_download_past_the_file_size_limit_is_refused_without_a_signal)
{
	char dir_path[64], error[256];
	lm_download_dir_t dir;
	struct rlimit old, small = {.rlim_cur = 2};
	void (*was)(int) = signal(SIGXFSZ, SIG_DFL);
	FILE *report = tmpfile();
	int dot;

	scratch(dir_path);
	LM_CHECK(lm_download_dir_open(&dir, dir_path, report, error, sizeof error));
	LM_CHECK(signal(SIGXFSZ, SIG_DFL) == SIG_DFL);
	LM_CHECK(getrlimit(RLIMIT_FSIZE, &old) == 0);
	small.rlim_max = old.rlim_max;
	LM_CHECK(setrlimit(RLIMIT_FSIZE, &small) == 0);
	download(&dir, "big", "more than two bytes");
	LM_CHECK(setrlimit(RLIMIT_FSIZE, &old) == 0);
	signal(SIGXFSZ, was);
	LM_CHECK(entries(dir_path, &dot) == 0);
	LM_CHECK(reported(report, "download big not saved: ") == 1);
	lm_download_dir_close(&dir);
	fclose(report);
}

/*
 * The guest's name appears only when the file is complete, and only if
 * nothing holds it then: a file made under the name while the guest was
 * writing is never replaced, and the refused download leaves nothing
 * behind. A successful one leaves exactly its name.
 */
LM_TEST(peer_host_download_never_replaces_a_file_made_while_it_was_written)
{
	char dir_path[64], path[128], error[256];
	lm_download_dir_t dir;
	FILE *report = tmpfile();
	void *file;
	int dot;

	scratch(dir_path);
	LM_CHECK(lm_download_dir_open(&dir, dir_path, report, error, sizeof error));
	file = dir.sink.begin(&dir.sink, "late", 4, LM_SINK_CHARACTER);
	LM_CHECK(file != NULL && dir.sink.append(&dir.sink, file, (const uint8_t *)"guest", 5));
	LM_CHECK(entries(dir_path, &dot) == 0);
	path_in(path, dir_path, "late");
	write_file(path, "host");
	dir.sink.finish(&dir.sink, file, 0);
	LM_CHECK(file_is(path, "host"));
	LM_CHECK(entries(dir_path, &dot) == 1 && dot == 0);
	LM_CHECK(reported(report, "download late not saved: a file of that name exists") == 1);
	download(&dir, "early", "guest");
	path_in(path, dir_path, "early");
	LM_CHECK(file_is(path, "guest"));
	LM_CHECK(entries(dir_path, &dot) == 2 && dot == 0);
	lm_download_dir_close(&dir);
	fclose(report);
}

/*
 * A file already at the next staging name belongs to someone else: the
 * download is not saved and that file is left as it was. Staging names
 * start with '.', which no guest name can (section 5.6).
 */
LM_TEST(peer_host_download_leaves_a_file_at_its_staging_name_alone)
{
	char dir_path[64], path[128], name[64], error[256];
	lm_download_dir_t dir;
	FILE *report = tmpfile();
	int dot;

	scratch(dir_path);
	snprintf(name, sizeof name, LM_DOWNLOAD_STAGING_PREFIX "%ld-1", (long)getpid());
	path_in(path, dir_path, name);
	write_file(path, "stale");
	LM_CHECK(lm_download_dir_open(&dir, dir_path, report, error, sizeof error));
	download(&dir, "first", "guest");
	LM_CHECK(file_is(path, "stale"));
	LM_CHECK(entries(dir_path, &dot) == 1 && dot == 1);
	LM_CHECK(reported(report, "download first not saved: ") == 1);
	/* The next file takes the next staging name. */
	download(&dir, "second", "guest");
	path_in(path, dir_path, "second");
	LM_CHECK(file_is(path, "guest"));
	LM_CHECK(entries(dir_path, &dot) == 2 && dot == 1);
	lm_download_dir_close(&dir);
	fclose(report);
}

/* A run that ends with a download open, without closing the sink, leaves nothing in the directory. */
LM_TEST(peer_host_run_ended_mid_download_leaves_nothing)
{
	char dir_path[64];
	int status, dot;
	pid_t child;

	scratch(dir_path);
	fflush(NULL);
	child = fork();
	LM_CHECK(child >= 0);
	if (child == 0) {
		lm_download_dir_t dir;
		char error[256];
		void *file;

		if (!lm_download_dir_open(&dir, dir_path, stderr, error, sizeof error))
			_exit(1);
		file = dir.sink.begin(&dir.sink, "cut", 3, LM_SINK_BINARY);
		if (file == NULL || !dir.sink.append(&dir.sink, file, (const uint8_t *)"half", 4))
			_exit(1);
		_exit(0);
	}
	LM_CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
	LM_CHECK(entries(dir_path, &dot) == 0);
}

LM_TEST(peer_host_upload_refuses_a_link_fifo_directory_and_a_file_over_the_limit)
{
	char dir_path[64], path[128], target[128], error[256];
	size_t length;
	uint8_t *bytes;
	int fd;

	scratch(dir_path);
	path_in(target, dir_path, "notes.text");
	write_file(target, "text\n");
	bytes = lm_peer_read_upload(target, UINT64_MAX, &length, error, sizeof error);
	LM_CHECK(bytes != NULL && length == 5 && memcmp(bytes, "text\n", 5) == 0);
	free(bytes);
	path_in(path, dir_path, "link");
	LM_CHECK(symlink(target, path) == 0);
	LM_CHECK(lm_peer_read_upload(path, UINT64_MAX, &length, error, sizeof error) == NULL &&
	         strstr(error, "symbolic link") != NULL);
	path_in(path, dir_path, "fifo");
	LM_CHECK(mkfifo(path, 0600) == 0);
	LM_CHECK(lm_peer_read_upload(path, UINT64_MAX, &length, error, sizeof error) == NULL &&
	         strstr(error, "not a regular file") != NULL);
	LM_CHECK(lm_peer_read_upload(dir_path, UINT64_MAX, &length, error, sizeof error) == NULL &&
	         strstr(error, "not a regular file") != NULL);
	path_in(path, dir_path, "big");
	fd = open(path, O_WRONLY | O_CREAT, 0600);
	LM_CHECK(fd >= 0 && ftruncate(fd, (off_t)LM_STORE_ENTRY_SIZE_MAX + 1) == 0 && close(fd) == 0);
	LM_CHECK(lm_peer_read_upload(path, UINT64_MAX, &length, error, sizeof error) == NULL &&
	         strstr(error, "over 16 MiB") != NULL);
	/* The store's room is checked before the file is read. */
	LM_CHECK(lm_peer_read_upload(target, 4, &length, error, sizeof error) == NULL &&
	         strstr(error, "64 MiB in all") != NULL);
}

/* A file that grows past the limit while read: the read stops at the limit plus one byte. */
LM_TEST(peer_host_bounded_read_stops_at_the_limit_plus_one_byte)
{
	char dir_path[64], path[128];
	size_t length;
	uint8_t *bytes;
	int fd;

	scratch(dir_path);
	path_in(path, dir_path, "growing");
	write_file(path, "0123456789abcdef");
	fd = open(path, O_RDONLY);
	LM_CHECK(fd >= 0);
	bytes = lm_peer_read_bounded(fd, 4, 10, &length);
	LM_CHECK(bytes != NULL && length == 11 && memcmp(bytes, "0123456789a", 11) == 0);
	free(bytes);
	close(fd);
}
