/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * CHUDP framing (docs/chaosnet-peer.md sections 9 and 10): a Chaosnet
 * packet carried in one UDP datagram, as usim's udp backend sends and
 * takes it. A datagram is a 4-byte header, then the packet's words, each
 * most significant byte first:
 *
 *   byte 0      version, 1
 *   byte 1      function, 1 (a packet)
 *   bytes 2, 3  arguments: written 0, never read
 *   bytes 4 on  the packet's header and data words, then the hardware
 *               trailer (destination, source, check word)
 *
 * These are pure functions on caller memory: no I/O, no allocation. The
 * decoder checks only the framing; the packet's own checks (section 3.3)
 * are lm_peer_receive()'s.
 */

#ifndef LM_CHUDP_H
#define LM_CHUDP_H

#include <stddef.h>
#include <stdint.h>

#include "lm/peer.h"

#define LM_CHUDP_HEADER_BYTES 4u
#define LM_CHUDP_VERSION 1u
#define LM_CHUDP_FUNCTION_PACKET 1u

/* A carried packet's words: at least a packet header and the trailer, at most the 255 the microcode reads. */
#define LM_CHUDP_MIN_WORDS (LM_PEER_HEADER_WORDS + LM_PEER_TRAILER_WORDS) /* 11 */
#define LM_CHUDP_MAX_WORDS LM_PEER_PACKET_WORDS                            /* 255 */
#define LM_CHUDP_MIN_BYTES (LM_CHUDP_HEADER_BYTES + 2u * LM_CHUDP_MIN_WORDS) /* 26 */
#define LM_CHUDP_MAX_BYTES (LM_CHUDP_HEADER_BYTES + 2u * LM_CHUDP_MAX_WORDS) /* 514 */

/* What lm_chudp_decode() found; every value but LM_CHUDP_OK refuses the datagram. */
typedef enum lm_chudp_status {
	LM_CHUDP_OK,
	LM_CHUDP_SHORT,    /* fewer than LM_CHUDP_MIN_BYTES */
	LM_CHUDP_LONG,     /* more than LM_CHUDP_MAX_BYTES */
	LM_CHUDP_ODD,      /* the packet is not whole 16-bit words */
	LM_CHUDP_VERSION_UNKNOWN,
	LM_CHUDP_FUNCTION_UNKNOWN,
	LM_CHUDP_STATUSES
} lm_chudp_status_t;

/*
 * Decodes the size bytes of datagram into words, one 16-bit word each,
 * and sets *count; on any refusal *count is 0 and words is not written.
 * The checks run in the order of the enumeration.
 */
lm_chudp_status_t lm_chudp_decode(const uint8_t *datagram, size_t size,
                                  uint32_t words[LM_CHUDP_MAX_WORDS], uint32_t *count);

/*
 * Frames count words into out and returns the datagram's size; 0, with
 * out not written, when count is outside LM_CHUDP_MIN_WORDS to
 * LM_CHUDP_MAX_WORDS or a word is wider than 16 bits.
 */
size_t lm_chudp_encode(const uint32_t *words, uint32_t count, uint8_t out[LM_CHUDP_MAX_BYTES]);

/* A short English description of status, for traces and counters. */
const char *lm_chudp_strstatus(lm_chudp_status_t status);

#endif
