/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The download sink (docs/chaosnet-peer.md sections 6.4 and 7): where the
 * files the guest writes under /download/ go. The host implements it; the
 * peer never touches the host's file system.
 *
 * The peer calls the four callbacks only inside lm_peer_step(), never for
 * a name that broke section 5.6's rules, and never appends past the
 * download file limit. Every file begin() returned ends in exactly one of
 * finish() or discard(), unless the host frees the peer first; the sink
 * then drops the files it still holds itself. The sink enforces only what the host alone sees
 * (in the browser, the files it holds for the user); the peer enforces
 * the limits that depend on the guest (section 10).
 */

#ifndef LM_SINK_H
#define LM_SINK_H

#include <stdbool.h>
#include <stdint.h>

/* How the guest writes a file (section 5.6); the bytes arrive translated either way. */
typedef enum lm_sink_mode {
	LM_SINK_CHARACTER, /* CHARACTER or DEFAULT: Lisp Machine characters back to bytes */
	LM_SINK_BINARY     /* 16-bit elements, each low byte first */
} lm_sink_mode_t;

typedef struct lm_sink lm_sink_t;

struct lm_sink {
	void *context;
	/*
	 * A new file named name (name_len bytes, one component under the name
	 * rules, not starting with '.'): the sink's handle for it, or NULL to
	 * refuse it, which the guest sees as NMR.
	 */
	void *(*begin)(const lm_sink_t *sink, const char *name, uint32_t name_len, lm_sink_mode_t mode);
	/* Takes count more bytes of file, copied; false refuses them and fails the write (LOS). */
	bool (*append)(const lm_sink_t *sink, void *file, const uint8_t *bytes, uint32_t count);
	/* The file is complete, at time (seconds since 1900-01-01 GMT, the peer's time of day): the host has it. */
	void (*finish)(const lm_sink_t *sink, void *file, uint64_t time);
	/* The file is dropped. */
	void (*discard)(const lm_sink_t *sink, void *file);
};

#endif
