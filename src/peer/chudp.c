/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* CHUDP framing (include/lm/chudp.h; docs/chaosnet-peer.md sections 9 and 10). */

#include "lm/chudp.h"

lm_chudp_status_t
lm_chudp_decode(const uint8_t *datagram, size_t size, uint32_t words[LM_CHUDP_MAX_WORDS], uint32_t *count)
{
	uint32_t n;

	*count = 0;
	if (datagram == NULL || size < LM_CHUDP_MIN_BYTES)
		return LM_CHUDP_SHORT;
	if (size > LM_CHUDP_MAX_BYTES)
		return LM_CHUDP_LONG;
	if ((size - LM_CHUDP_HEADER_BYTES) % 2u != 0)
		return LM_CHUDP_ODD;
	if (datagram[0] != LM_CHUDP_VERSION)
		return LM_CHUDP_VERSION_UNKNOWN;
	if (datagram[1] != LM_CHUDP_FUNCTION_PACKET)
		return LM_CHUDP_FUNCTION_UNKNOWN;
	/* At most LM_CHUDP_MAX_WORDS by the length checks. */
	n = (uint32_t)(size - LM_CHUDP_HEADER_BYTES) / 2u;
	for (uint32_t i = 0; i < n; i++) {
		const uint8_t *b = datagram + LM_CHUDP_HEADER_BYTES + 2u * i;

		words[i] = (uint32_t)b[0] << 8 | b[1];
	}
	*count = n;
	return LM_CHUDP_OK;
}

size_t
lm_chudp_encode(const uint32_t *words, uint32_t count, uint8_t out[LM_CHUDP_MAX_BYTES])
{
	if (count < LM_CHUDP_MIN_WORDS || count > LM_CHUDP_MAX_WORDS)
		return 0;
	for (uint32_t i = 0; i < count; i++)
		if (words[i] > 0xffffu)
			return 0;
	out[0] = LM_CHUDP_VERSION;
	out[1] = LM_CHUDP_FUNCTION_PACKET;
	out[2] = 0;
	out[3] = 0;
	for (uint32_t i = 0; i < count; i++) {
		out[LM_CHUDP_HEADER_BYTES + 2u * i] = (uint8_t)(words[i] >> 8);
		out[LM_CHUDP_HEADER_BYTES + 2u * i + 1u] = (uint8_t)words[i];
	}
	return LM_CHUDP_HEADER_BYTES + 2u * (size_t)count;
}

const char *
lm_chudp_strstatus(lm_chudp_status_t status)
{
	switch (status) {
	case LM_CHUDP_OK:
		return "a CHUDP packet";
	case LM_CHUDP_SHORT:
		return "shorter than a CHUDP header, a packet header and a trailer";
	case LM_CHUDP_LONG:
		return "longer than a CHUDP header and 255 words";
	case LM_CHUDP_ODD:
		return "not whole 16-bit words";
	case LM_CHUDP_VERSION_UNKNOWN:
		return "not CHUDP version 1";
	case LM_CHUDP_FUNCTION_UNKNOWN:
		return "not CHUDP function 1 (a packet)";
	case LM_CHUDP_STATUSES:
		break;
	}
	return "an unknown CHUDP status";
}
