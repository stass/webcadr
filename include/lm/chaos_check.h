/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The Chaosnet interface's check word (device contract 9.4), shared by
 * the interface's transmit (src/cadr/chaos.c) and the peer, which adds it
 * to every packet it offers (src/peer/ncp.c): the ones' complement of the
 * end-around-carry sum of words 0 to last, each a 16-bit value with its
 * bytes swapped. At most 10000 (octal) words of 16 bits sum below 2^28,
 * so the sum cannot overflow before it is folded.
 */

#ifndef LM_CHAOS_CHECK_H
#define LM_CHAOS_CHECK_H

#include <stdint.h>

static inline uint32_t
lm_chaos_check_word(const uint32_t *words, uint32_t last)
{
	uint32_t sum = 0;

	for (uint32_t i = 0; i <= last; i++)
		sum += ((words[i] & 0377u) << 8) | (words[i] >> 8);
	while (sum > 0177777u)
		sum = (sum & 0177777u) + (sum >> 16);
	return ~sum & 0177777u;
}

#endif
