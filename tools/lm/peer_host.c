/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* What the lm commands that host the Chaosnet peer share (peer_host.h). */

#include "peer_host.h"

#include <inttypes.h>
#include <stdlib.h>
#include <time.h>

#include "file.h"
#include "lm/pack.h"

/* Seconds from 1900-01-01 to 1970-01-01, both GMT: the TIME epoch against the host's. */
#define SECONDS_1900_TO_1970 UINT64_C(2208988800)

uint64_t
lm_peer_host_time_of_day(void *context)
{
	(void)context;
	return (uint64_t)time(NULL) + SECONDS_1900_TO_1970;
}

uint8_t *
lm_peer_load_pack(const char *path, lm_store_t *store, char *error, size_t size)
{
	lm_file_bytes_t file;
	lm_pack_error_t refused;
	uint32_t bad;

	if (!lm_read_file(path, LM_PACK_SIZE_MAX, &file)) {
		snprintf(error, size, "cannot read the pack %s", path);
		return NULL;
	}
	if ((refused = lm_pack_open(file.bytes, file.size, store, &bad)) != LM_PACK_OK) {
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
