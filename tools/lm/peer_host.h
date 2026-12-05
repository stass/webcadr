/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * What the lm commands that host the Chaosnet peer share (lm boot's
 * attached peer and `lm peer --chudp`; docs/chaosnet-peer.md sections 3.1
 * and 9): the addresses, the host's time of day, loading the release
 * pack, uploads, the native download sink and the packet trace.
 */

#ifndef LM_TOOL_PEER_HOST_H
#define LM_TOOL_PEER_HOST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "lm/pack.h"
#include "lm/sink.h"

/* The peer's address, MIT-OZ's (docs/chaosnet-peer.md 3.2). */
#define LM_PEER_OZ_ADDRESS 03060u

/* The reference's Chaosnet address, MIT-LISPM-1 (docs/reference.md, usim configuration). */
#define LM_PEER_LISPM_ADDRESS 03050u

/* Seconds from 1900-01-01 to 1970-01-01, both GMT: the TIME epoch against the host's. */
#define LM_PEER_SECONDS_1900_TO_1970 UINT64_C(2208988800)

/* The host's time of day for an interactive peer: the system clock, in seconds since 1900. context is unused. */
uint64_t lm_peer_host_time_of_day(void *context);

/*
 * Reads the pack at path whole into memory and checks it (lm_pack_open),
 * setting *pack to serve those bytes, and returns them; the caller frees
 * them after the store's last use and must not move *pack while it is
 * mounted. NULL, with a message in error, when the file cannot be read or
 * the pack is refused.
 */
uint8_t *lm_peer_load_pack(const char *path, lm_pack_t *pack, char *error, size_t size);

/*
 * Writes one line to trace for a packet's count words: the direction
 * ("<-" from the guest, "->" to it), the opcode, the indexes, the packet
 * and acknowledgement numbers and the data with unprintable bytes in
 * octal escapes.
 */
void lm_peer_trace_packet(FILE *trace, const char *direction, const uint32_t *words, uint32_t count);

/* Writes "LABEL NAME DIGEST" to out, DIGEST the SHA-256 of bytes in hex: a run's inputs (6.2, 6.3). */
void lm_peer_print_digest(FILE *out, const char *label, const char *name, const void *bytes, size_t size);

/*
 * Reads fd to its end, but never more than limit + 1 bytes, into memory
 * the caller frees, setting *length; a length past limit means the file
 * was longer. The buffer starts at expected + 1 bytes (what the file
 * held when checked) and grows only if the file does. NULL on a read
 * error or no memory.
 */
uint8_t *lm_peer_read_bounded(int fd, size_t expected, size_t limit, size_t *length);

/*
 * Reads an upload whole (docs/chaosnet-peer.md 6.3): opened without
 * blocking or following a final symbolic link, checked on the descriptor
 * to be a regular file within the entry size, and read once, stopping at
 * the limit plus one byte. room is what the upload store's total has
 * left (section 10), checked before the read. NULL, with a message in
 * error, for a link, a FIFO, a directory or other non-regular file, a
 * file over the entry size or the room, or one that grew past them while
 * read.
 */
uint8_t *lm_peer_read_upload(const char *path, uint64_t room, size_t *length, char *error, size_t size);

/*
 * Where the native sink writes a file before publishing it: this prefix,
 * the process id and the file's serial in the run, as
 * ".lm-download-PID-SERIAL". No guest name starts with '.' (section 5.6),
 * so the guest can never name one; a name already taken refuses the file.
 */
#define LM_DOWNLOAD_STAGING_PREFIX ".lm-download-"

/*
 * The native download sink (docs/chaosnet-peer.md 6.4): each file is
 * buffered in memory and, when the guest closes it complete, written to a
 * new staging name in the directory (relative to its handle, exclusively,
 * without following a link, mode 0600) and linked under the guest's name,
 * which fails rather than replace anything there; the staging name is
 * then removed, whatever happened. So the guest's name only ever holds a
 * complete file, and the sink removes no name but its own staging names.
 * A file over the process's file size limit (RLIMIT_FSIZE) is refused
 * before it is written, so no SIGXFSZ is raised. Every refusal is
 * reported on report, never to the guest. open lists the files the guest
 * is writing; staged counts the staging names used.
 */
typedef struct lm_download_dir {
	lm_sink_t sink;
	int fd;
	FILE *report;
	uint64_t staged;
	struct download *open;
} lm_download_dir_t;

/* Opens path as the directory; false with a message in error when it cannot be opened as one. */
bool lm_download_dir_open(lm_download_dir_t *dir, const char *path, FILE *report, char *error, size_t size);

/* Drops the files still being written and closes the directory. */
void lm_download_dir_close(lm_download_dir_t *dir);

#endif
