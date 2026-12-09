/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * libFuzzer target for CHUDP framing (src/peer/chudp.c) and the path the
 * `lm peer --chudp` front end gives a datagram: decoder, peer, encoder.
 *
 * Input: datagrams, each a 2-byte big-endian length and that many bytes
 * (the last one cut to what is left), at most 64 of them. Each goes to
 * lm_chudp_decode; an accepted one to lm_peer_receive of a deterministic
 * peer with the release mount empty, then lm_peer_step, and every packet
 * the peer offers is framed with lm_chudp_encode and taken. Beyond the
 * sanitizers, the target traps when the framing breaks its contract: a
 * refusal that reports words, an accepted datagram whose word count does
 * not match its size or that does not frame back to the same bytes (the
 * argument bytes aside), or a peer packet the encoder refuses or that does
 * not decode back to its own words.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "lm/chudp.h"
#include "lm/peer.h"

#define MAX_DATAGRAMS 64u

static lm_peer_t peer;

/* Traps unless datagram decodes to exactly words[0, count). */
static void
check_round_trip(const uint8_t *datagram, size_t size, const uint32_t *words, uint32_t count)
{
	uint32_t back[LM_CHUDP_MAX_WORDS], n;

	if (lm_chudp_decode(datagram, size, back, &n) != LM_CHUDP_OK || n != count ||
	    memcmp(back, words, count * sizeof *words) != 0)
		__builtin_trap();
}

/* Frames and takes every packet the peer offers. */
static void
drain(void)
{
	const uint32_t *words;
	uint32_t count;

	while ((words = lm_peer_next(&peer, &count)) != NULL) {
		uint8_t datagram[LM_CHUDP_MAX_BYTES];
		size_t size = lm_chudp_encode(words, count, datagram);

		if (size != LM_CHUDP_HEADER_BYTES + 2u * (size_t)count)
			__builtin_trap();
		check_round_trip(datagram, size, words, count);
		if (!lm_peer_taken(&peer))
			__builtin_trap();
	}
}

static void
one_datagram(const uint8_t *datagram, size_t size, uint64_t vtime)
{
	uint32_t words[LM_CHUDP_MAX_WORDS], count = 12345;
	uint8_t again[LM_CHUDP_MAX_BYTES];

	if (lm_chudp_decode(datagram, size, words, &count) != LM_CHUDP_OK) {
		if (count != 0)
			__builtin_trap();
		return;
	}
	if (count < LM_CHUDP_MIN_WORDS || count > LM_CHUDP_MAX_WORDS ||
	    size != LM_CHUDP_HEADER_BYTES + 2u * (size_t)count)
		__builtin_trap();
	if (lm_chudp_encode(words, count, again) != size || memcmp(again, datagram, 2) != 0 ||
	    memcmp(again + LM_CHUDP_HEADER_BYTES, datagram + LM_CHUDP_HEADER_BYTES, size - LM_CHUDP_HEADER_BYTES) != 0)
		__builtin_trap();
	lm_peer_receive(&peer, words, count, vtime);
	lm_peer_step(&peer);
	drain();
}

int LLVMFuzzerTestOneInput(const uint8_t *input, size_t size);

int
LLVMFuzzerTestOneInput(const uint8_t *input, size_t size)
{
	lm_peer_config_t config = {.time_mode = LM_PEER_TIME_DETERMINISTIC,
	                           .has_start_time = true,
	                           .start_time = UINT64_C(3900000000)};

	/* MIT-LISPM-1, the guest the framing's packets come from. */
	if (lm_peer_site_config(&config, 03050u) == NULL || !lm_peer_init(&peer, &config))
		__builtin_trap();
	for (uint32_t k = 0; k < MAX_DATAGRAMS && size >= 2; k++) {
		size_t n = (size_t)input[0] << 8 | input[1];

		input += 2;
		size -= 2;
		if (n > size)
			n = size;
		one_datagram(input, n, UINT64_C(1000000) * k);
		input += n;
		size -= n;
	}
	return 0;
}
