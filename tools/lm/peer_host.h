/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * What the lm commands that host the Chaosnet peer share (lm boot's
 * attached peer and `lm peer --chudp`; docs/chaosnet-peer.md sections 3.1
 * and 9): the addresses, the host's time of day, loading the release
 * pack and the packet trace.
 */

#ifndef LM_TOOL_PEER_HOST_H
#define LM_TOOL_PEER_HOST_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "lm/pack.h"

/* The peer's address, MIT-OZ's (docs/chaosnet-peer.md 3.2). */
#define LM_PEER_OZ_ADDRESS 03060u

/* The reference's Chaosnet address, MIT-LISPM-1 (docs/reference.md, usim configuration). */
#define LM_PEER_LISPM_ADDRESS 03050u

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

#endif
