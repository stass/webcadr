/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * libFuzzer target for the Chaosnet peer's NCP (docs/chaosnet-peer.md
 * sections 3, 4 and 11). The first byte picks the time mode; the rest is
 * a sequence of operations: a guest packet (well formed, or with one
 * field corrupted), a step, deliveries, a resend, and the FILE layer's
 * calls (a data connection, a packet sent on a connection). After every
 * operation the target checks the peer's bounds, and it checks every
 * packet the peer offers against section 3.3. Any violation traps.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../../src/peer/ncp.h"
#include "lm/peer.h"

#define GUEST 03050u
#define OZ 03060u

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

typedef struct input {
	const uint8_t *data;
	size_t size, at;
} input_t;

static uint8_t
byte(input_t *in)
{
	return in->at < in->size ? in->data[in->at++] : 0;
}

static uint16_t
half(input_t *in)
{
	uint16_t lo = byte(in);

	return (uint16_t)(lo | byte(in) << 8);
}

static uint64_t clock_value;

static uint64_t
host_clock(void *context)
{
	(void)context;
	return clock_value;
}

static void
check(bool ok)
{
	if (!ok)
		__builtin_trap();
}

/* The peer's bounds and the invariants every operation keeps. */
static void
check_bounds(const lm_peer_t *p)
{
	check(p->inbound_count <= LM_PEER_INBOUND && p->inbound_head < LM_PEER_INBOUND);
	check(p->stateless_count <= LM_PEER_STATELESS && p->stateless_head < LM_PEER_STATELESS);
	for (uint32_t s = 0; s < LM_PEER_CONNECTIONS; s++) {
		const lm_peer_conn_t *c = &p->conns[s];

		check(p->reuses[s] <= 0777u);
		if (c->state == LM_PEER_CONN_FREE)
			continue;
		check(c->state == LM_PEER_CONN_OPEN || c->state == LM_PEER_CONN_RFC_SENT);
		check((c->index & 0177u) == s + 1u);
		check(c->count <= LM_PEER_RING && c->head < LM_PEER_RING);
		check(c->sent <= c->count);
		check(c->window <= LM_PEER_RING);
		check(c->again_end == 0 ? c->again_next == 0
		                        : c->again_next < c->again_end && c->again_end <= c->sent);
		for (uint32_t i = 0; i < c->count; i++) {
			const lm_peer_packet_t *pkt = &c->ring[(c->head + i) % LM_PEER_RING];

			check(pkt->count >= LM_PEER_HEADER_WORDS && pkt->count <= LM_PEER_BODY_WORDS);
			/* The ring's numbers are consecutive. */
			check(pkt->words[6] == (uint16_t)(c->next_number - c->count + i));
		}
		if (c->kind == LM_PEER_CONN_DATA) {
			const lm_peer_conn_t *o;

			check(c->owner >= 1u && c->owner <= LM_PEER_CONNECTIONS);
			o = &p->conns[c->owner - 1u];
			check(o->state == LM_PEER_CONN_OPEN && o->kind == LM_PEER_CONN_CONTROL);
		} else {
			check(c->kind == LM_PEER_CONN_CONTROL && c->state == LM_PEER_CONN_OPEN);
		}
	}
}

/* The check word, computed independently of the peer. */
static uint32_t
expected_check(const uint32_t *w, uint32_t last)
{
	uint64_t sum = 0;

	for (uint32_t i = 0; i <= last; i++)
		sum += ((w[i] & 0xffu) << 8) | (w[i] >> 8);
	while (sum >> 16)
		sum = (sum & 0xffffu) + (sum >> 16);
	return (uint32_t)(~sum & 0xffffu);
}

/* An offered packet is well formed (section 3.3). */
static void
check_offered(const uint32_t *w, uint32_t count)
{
	uint32_t n, body;

	check(count >= 11u && count <= LM_PEER_PACKET_WORDS);
	for (uint32_t i = 0; i < count; i++)
		check(w[i] <= 0xffffu);
	check((w[0] & 0xffu) == 0);
	n = w[1];
	check(n <= LM_PEER_MAX_BYTES);
	body = 8u + (n + 1u) / 2u;
	check(count == body + 3u);
	check(w[2] == GUEST && w[4] == OZ);
	check(w[body] == GUEST && w[body + 1u] == OZ);
	check(w[body + 2u] == expected_check(w, body + 1u));
}

/*
 * A packet only a connection sends (STS, EOF, data) comes from a live
 * connection's index, goes to its guest index and acknowledges its R; the
 * stateless replies never carry these opcodes.
 */
static void
check_connection_fields(const lm_peer_t *p, const uint32_t *w)
{
	uint32_t op = w[0] >> 8;
	const lm_peer_conn_t *c;

	if (op != LM_PEER_OP_STS && op != LM_PEER_OP_EOF && op < LM_PEER_OP_DAT)
		return;
	check((w[5] & 0177u) >= 1u && (w[5] & 0177u) <= LM_PEER_CONNECTIONS);
	c = &p->conns[(w[5] & 0177u) - 1u];
	check(c->state == LM_PEER_CONN_OPEN && c->index == w[5]);
	check(w[3] == c->guest_index && w[7] == c->received);
}

/*
 * Offers up to k packets, taking each but those the input says the
 * interface was busy for; every one when take_all is set.
 */
static void
deliver(lm_peer_t *p, input_t *in, uint32_t k, bool take_all)
{
	for (uint32_t i = 0; i < k; i++) {
		uint32_t count = 1;
		const uint32_t *w = lm_peer_next(p, &count);

		if (w == NULL) {
			check(count == 0);
			check(!lm_peer_taken(p));
			return;
		}
		check_offered(w, count);
		check_connection_fields(p, w);
		if (take_all || byte(in) % 8u != 0)
			check(lm_peer_taken(p));
	}
}

/* A guest packet from the input; one field corrupted when the input asks. */
static void
guest_packet(lm_peer_t *p, input_t *in, uint64_t vtime)
{
	static const uint8_t opcodes[] = {01, 02, 03, 06, 07, 011, 014, 0200, 0201, 0300, 05, 0};
	static const char *const contacts[] = {"TIME", "FILE 1", "FILE 2", "UPTIME", "TIME x"};
	uint32_t words[LM_PEER_PACKET_WORDS + 2u];
	uint8_t pick = byte(in);
	uint32_t opcode = pick & 0200u ? byte(in) : opcodes[pick % sizeof(opcodes)];
	uint32_t n = half(in) % (LM_PEER_MAX_BYTES + 1u);
	uint32_t body, count;
	uint8_t corrupt = byte(in);

	words[0] = opcode << 8;
	words[2] = OZ;
	words[3] = half(in);
	words[4] = GUEST;
	words[5] = half(in);
	words[6] = half(in);
	words[7] = half(in);
	if (opcode == 01 && (pick & 0100u) == 0) {
		const char *c = contacts[(pick >> 3) % 5u];

		for (n = 0; c[n] != '\0'; n++)
			;
	}
	body = 8u + (n + 1u) / 2u;
	words[1] = n;
	for (uint32_t i = 8; i < body; i++)
		words[i] = half(in);
	if (opcode == 01 && (pick & 0100u) == 0) {
		const char *c = contacts[(pick >> 3) % 5u];

		for (uint32_t i = 0; i < n; i++) {
			uint32_t sh = 8u * (i % 2u);

			words[8u + i / 2u] = (words[8u + i / 2u] & ~(0xffu << sh)) |
			                     (uint32_t)(uint8_t)c[i] << sh;
		}
	}
	words[body] = OZ;
	words[body + 1u] = GUEST;
	words[body + 2u] = half(in);
	count = body + 3u;
	switch (corrupt % 16u) {
	case 1:
		words[byte(in) % count] = 0x10000u | half(in);
		break;
	case 2:
		count += (byte(in) & 1u) ? 1u : (uint32_t)-1;
		words[count - 1u] = OZ;
		break;
	case 3:
		words[byte(in) % count] = half(in);
		break;
	default:
		break;
	}
	(void)lm_peer_receive(p, words, count, vtime);
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static lm_peer_t peer;
	input_t in = {.data = data, .size = size, .at = 0};
	uint8_t mode = byte(&in);
	lm_peer_config_t config = {
		.address = OZ,
		.guest_address = GUEST,
		.time_mode = mode & 1u ? LM_PEER_TIME_INTERACTIVE : LM_PEER_TIME_DETERMINISTIC,
		.has_start_time = (mode & 3u) == 2u,
		.start_time = UINT64_C(3973881600),
		.time_of_day = mode & 1u ? host_clock : NULL,
	};
	uint64_t vtime = 0;
	static uint8_t payload[LM_PEER_MAX_BYTES + 1u];

	check(lm_peer_init(&peer, &config));
	while (in.at < in.size) {
		uint8_t op = byte(&in);
		lm_peer_conn_t *c = &peer.conns[(op >> 4) % LM_PEER_CONNECTIONS];

		vtime += half(&in);
		clock_value = vtime * 977u;
		switch (op % 8u) {
		case 0:
		case 1:
		case 2:
			guest_packet(&peer, &in, vtime);
			break;
		case 3:
			lm_peer_step(&peer);
			break;
		case 4:
			deliver(&peer, &in, byte(&in), false);
			break;
		case 5:
			lm_peer_resend(&peer);
			break;
		case 6:
			if (c->state == LM_PEER_CONN_OPEN && c->kind == LM_PEER_CONN_CONTROL)
				(void)lm_peer_open_data(&peer, c, payload, 1u + byte(&in) % 8u);
			break;
		case 7:
			if (c->state != LM_PEER_CONN_FREE) {
				uint32_t before = c->count;
				bool sent = lm_peer_send(&peer, c, LM_PEER_OP_DAT, payload,
				                         half(&in) % (LM_PEER_MAX_BYTES + 2u));

				check(sent ? c->count == before + 1u : c->count == before);
			}
			break;
		}
		check_bounds(&peer);
	}
	lm_peer_step(&peer);
	/* Bounded: each take empties a pending STS, a stateless reply or one ring position. */
	deliver(&peer, &in, 4096u, true);
	check_bounds(&peer);
	return 0;
}
