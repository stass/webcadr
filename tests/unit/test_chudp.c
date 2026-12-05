/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * CHUDP framing (include/lm/chudp.h) and the `lm peer --chudp` front end
 * (tools/lm/peer_chudp.h; docs/chaosnet-peer.md sections 9 and 10): the
 * encoder and decoder on valid and malformed datagrams, and the peer
 * answering datagrams sent through a pair of loopback sockets.
 */

#include <stdint.h>
#include <string.h>
#include <time.h>

#include "../../src/host/chudp_socket.h"
#include "../../tools/lm/peer_chudp.h"
#include "lm/chudp.h"
#include "lm/peer.h"
#include "lm_test.h"
#include "peer_guest.h"

/* A TIME RFC from guest index 0101, as the transmit service delivers it. */
static uint32_t
time_rfc(uint32_t words[LM_CHUDP_MAX_WORDS])
{
	guest_packet_t rfc = {.opcode = 01, .src_index = 0101, .ack = 077, .data = "TIME", .nbytes = 4};

	return guest_build(words, &rfc);
}

/* A valid datagram of the given packet word count, words 0, 1, 2, ... */
static size_t
datagram_of(uint8_t out[LM_CHUDP_MAX_BYTES], uint32_t count)
{
	uint32_t words[LM_CHUDP_MAX_WORDS];

	for (uint32_t i = 0; i < count; i++)
		words[i] = 0x0100u * i + 0xffu - i;
	return lm_chudp_encode(words, count, out);
}

LM_TEST(chudp_encode_writes_header_then_words_most_significant_byte_first)
{
	uint32_t words[LM_CHUDP_MAX_WORDS];
	uint8_t d[LM_CHUDP_MAX_BYTES];
	uint32_t count = time_rfc(words);
	size_t size = lm_chudp_encode(words, count, d);

	LM_CHECK(count == 13);
	LM_CHECK(size == LM_CHUDP_HEADER_BYTES + 2u * count);
	LM_CHECK(d[0] == 1 && d[1] == 1 && d[2] == 0 && d[3] == 0);
	LM_CHECK(d[4] == 01 && d[5] == 0); /* RFC in bits 15-8 */
	LM_CHECK(d[6] == 0 && d[7] == 4);  /* four data bytes */
	/* The hardware destination, the third word from the end: 3060. */
	LM_CHECK(d[size - 6] == 06 && d[size - 5] == 060);
}

LM_TEST(chudp_decode_inverts_encode_at_every_legal_length)
{
	for (uint32_t n = LM_CHUDP_MIN_WORDS; n <= LM_CHUDP_MAX_WORDS; n++) {
		uint8_t d[LM_CHUDP_MAX_BYTES];
		uint32_t back[LM_CHUDP_MAX_WORDS], count = 99;
		size_t size = datagram_of(d, n);

		LM_CHECK(size == LM_CHUDP_HEADER_BYTES + 2u * n);
		LM_CHECK(lm_chudp_decode(d, size, back, &count) == LM_CHUDP_OK);
		LM_CHECK(count == n);
		for (uint32_t i = 0; i < n; i++)
			LM_CHECK(back[i] == 0x0100u * i + 0xffu - i);
	}
}

LM_TEST(chudp_decode_ignores_the_argument_bytes)
{
	uint8_t d[LM_CHUDP_MAX_BYTES];
	uint32_t back[LM_CHUDP_MAX_WORDS], count;
	size_t size = datagram_of(d, LM_CHUDP_MIN_WORDS);

	d[2] = 0377;
	d[3] = 0123;
	LM_CHECK(lm_chudp_decode(d, size, back, &count) == LM_CHUDP_OK && count == LM_CHUDP_MIN_WORDS);
}

LM_TEST(chudp_decode_refuses_each_malformed_field)
{
	uint8_t d[LM_CHUDP_MAX_BYTES + 2];
	uint32_t back[LM_CHUDP_MAX_WORDS], count;
	size_t size = datagram_of(d, LM_CHUDP_MIN_WORDS);

	memset(back, 0x5a, sizeof back);
	count = 7;
	LM_CHECK(lm_chudp_decode(d, 0, back, &count) == LM_CHUDP_SHORT && count == 0);
	LM_CHECK(lm_chudp_decode(d, 3, back, &count) == LM_CHUDP_SHORT);
	LM_CHECK(lm_chudp_decode(d, LM_CHUDP_MIN_BYTES - 1, back, &count) == LM_CHUDP_SHORT);
	LM_CHECK(lm_chudp_decode(d, LM_CHUDP_MIN_BYTES + 1, back, &count) == LM_CHUDP_ODD);
	LM_CHECK(lm_chudp_decode(d, LM_CHUDP_MAX_BYTES + 1, back, &count) == LM_CHUDP_LONG);
	LM_CHECK(lm_chudp_decode(d, LM_CHUDP_MAX_BYTES + 2, back, &count) == LM_CHUDP_LONG);
	d[0] = 2;
	LM_CHECK(lm_chudp_decode(d, size, back, &count) == LM_CHUDP_VERSION_UNKNOWN);
	d[0] = 0;
	LM_CHECK(lm_chudp_decode(d, size, back, &count) == LM_CHUDP_VERSION_UNKNOWN);
	d[0] = 1;
	d[1] = 2;
	LM_CHECK(lm_chudp_decode(d, size, back, &count) == LM_CHUDP_FUNCTION_UNKNOWN);
	d[1] = 0;
	LM_CHECK(lm_chudp_decode(d, size, back, &count) == LM_CHUDP_FUNCTION_UNKNOWN);
	/* Nothing was written on any refusal. */
	LM_CHECK(count == 0 && back[0] == 0x5a5a5a5au);
	d[1] = 1;
	LM_CHECK(lm_chudp_decode(d, size, back, &count) == LM_CHUDP_OK);
	LM_CHECK(lm_chudp_decode(NULL, 0, back, &count) == LM_CHUDP_SHORT);
}

LM_TEST(chudp_encode_refuses_bad_counts_and_wide_words)
{
	uint32_t words[LM_CHUDP_MAX_WORDS + 1] = {0};
	uint8_t d[LM_CHUDP_MAX_BYTES];

	memset(d, 0x5a, sizeof d);
	LM_CHECK(lm_chudp_encode(words, 0, d) == 0);
	LM_CHECK(lm_chudp_encode(words, LM_CHUDP_MIN_WORDS - 1, d) == 0);
	LM_CHECK(lm_chudp_encode(words, LM_CHUDP_MAX_WORDS + 1, d) == 0);
	words[LM_CHUDP_MIN_WORDS - 1] = 0x10000u;
	LM_CHECK(lm_chudp_encode(words, LM_CHUDP_MIN_WORDS, d) == 0);
	LM_CHECK(d[0] == 0x5a);
	LM_CHECK(lm_chudp_strstatus(LM_CHUDP_STATUSES) != NULL);
}

/* The peer's socket and a client's, each connected to the other on 127.0.0.1. */
static void
socket_pair(lm_chudp_socket_t *peer_side, lm_chudp_socket_t *client)
{
	char error[160];

	LM_CHECK(lm_chudp_socket_open(peer_side, 0, error, sizeof error));
	LM_CHECK(lm_chudp_socket_open(client, 0, error, sizeof error));
	LM_CHECK(peer_side->port != 0 && client->port != 0 && peer_side->port != client->port);
	LM_CHECK(lm_chudp_socket_connect(peer_side, client->port, error, sizeof error));
	LM_CHECK(lm_chudp_socket_connect(client, peer_side->port, error, sizeof error));
}

/* Frames and sends words from the client. */
static void
client_send(lm_chudp_socket_t *client, const uint32_t *words, uint32_t count)
{
	uint8_t d[LM_CHUDP_MAX_BYTES];
	size_t size = lm_chudp_encode(words, count, d);

	LM_CHECK(size != 0 && lm_chudp_socket_send(client, d, size));
}

/* Waits for the next datagram at the client and decodes it; false when none came within a second. */
static bool
client_take(lm_chudp_socket_t *client, uint32_t words[LM_CHUDP_MAX_WORDS], uint32_t *count)
{
	uint8_t d[LM_CHUDP_MAX_BYTES + 1];
	size_t got;

	if (!lm_chudp_socket_wait(client, 1000) ||
	    lm_chudp_socket_receive(client, d, sizeof d, &got) != LM_CHUDP_RECEIVE_DATAGRAM)
		return false;
	return lm_chudp_decode(d, got, words, count) == LM_CHUDP_OK;
}

LM_TEST(chudp_front_answers_time_through_a_loopback_socket_pair)
{
	lm_chudp_socket_t peer_side, client;
	lm_chudp_front_t front = {.peer = peer_deterministic(true, 1000000), .socket = &peer_side};
	uint32_t words[LM_CHUDP_MAX_WORDS], count;

	socket_pair(&peer_side, &client);
	client_send(&client, words, time_rfc(words));
	LM_CHECK(lm_chudp_socket_wait(&peer_side, 1000));
	LM_CHECK(lm_chudp_front_round(&front, UINT64_C(3000000)));
	LM_CHECK(front.counts.queued == 1 && front.counts.sent == 1);

	LM_CHECK(client_take(&client, words, &count));
	LM_CHECK(count == 8u + 2u + 3u);
	LM_CHECK(words[0] == 05u << 8);                    /* ANS */
	LM_CHECK(words[1] == 4u);                          /* four bytes */
	LM_CHECK(words[2] == GUEST_ADDRESS && words[3] == 0101u);
	LM_CHECK(words[4] == OZ_ADDRESS);
	LM_CHECK(words[8] == ((1000000u + 3u) & 0xffffu)); /* start time plus three virtual seconds */
	LM_CHECK(words[9] == (1000000u + 3u) >> 16);
	LM_CHECK(words[10] == GUEST_ADDRESS && words[11] == OZ_ADDRESS);

	/* Nothing else waits on either side. */
	LM_CHECK(lm_chudp_front_round(&front, UINT64_C(3000001)));
	LM_CHECK(front.counts.sent == 1);
	LM_CHECK(!lm_chudp_socket_wait(&client, 0));
	lm_chudp_socket_close(&peer_side);
	lm_chudp_socket_close(&client);
	LM_CHECK(peer_side.fd == -1);
}

/* Datagrams the front end has read, whatever became of them. */
static uint64_t
handled(const lm_chudp_front_t *front)
{
	const lm_chudp_counts_t *c = &front->counts;
	uint64_t n = c->queued + c->foreign + c->rejected + c->full;

	for (unsigned s = 0; s < LM_CHUDP_STATUSES; s++)
		n += c->refused[s];
	return n;
}

/*
 * Runs rounds until the front end has read n datagrams, for at most a
 * second: loopback delivery need not be complete when a wait returns.
 * Checks that no round reads more than the inbound queue holds.
 */
static void
rounds_until(lm_chudp_front_t *front, uint64_t n)
{
	for (int tries = 0; tries < 100 && handled(front) < n; tries++) {
		uint64_t before = handled(front);

		lm_chudp_socket_wait(front->socket, 10);
		LM_CHECK(lm_chudp_front_round(front, 0));
		LM_CHECK(handled(front) - before <= LM_PEER_INBOUND);
	}
	LM_CHECK(handled(front) == n);
}

LM_TEST(chudp_front_counts_refused_datagrams_and_answers_none)
{
	lm_chudp_socket_t peer_side, client;
	lm_chudp_front_t front = {.peer = peer_deterministic(true, 1000000), .socket = &peer_side};
	uint32_t words[LM_CHUDP_MAX_WORDS], count = time_rfc(words);
	uint8_t d[LM_CHUDP_MAX_BYTES + 8];
	size_t size = lm_chudp_encode(words, count, d);

	socket_pair(&peer_side, &client);
	/* Short, odd, too long, wrong version, wrong function. */
	LM_CHECK(lm_chudp_socket_send(&client, d, LM_CHUDP_MIN_BYTES - 2));
	LM_CHECK(lm_chudp_socket_send(&client, d, size - 1));
	memset(d + size, 0, sizeof d - size);
	LM_CHECK(lm_chudp_socket_send(&client, d, LM_CHUDP_MAX_BYTES + 2));
	d[0] = 2;
	LM_CHECK(lm_chudp_socket_send(&client, d, size));
	d[0] = 1;
	d[1] = 3;
	LM_CHECK(lm_chudp_socket_send(&client, d, size));
	/* Well framed, but the hardware destination is not the peer's: the peer's own check. */
	words[count - 3] = 03070u;
	client_send(&client, words, count);

	rounds_until(&front, 6);
	LM_CHECK(front.counts.refused[LM_CHUDP_SHORT] == 1);
	LM_CHECK(front.counts.refused[LM_CHUDP_ODD] == 1);
	LM_CHECK(front.counts.refused[LM_CHUDP_LONG] == 1);
	LM_CHECK(front.counts.refused[LM_CHUDP_VERSION_UNKNOWN] == 1);
	LM_CHECK(front.counts.refused[LM_CHUDP_FUNCTION_UNKNOWN] == 1);
	LM_CHECK(front.counts.rejected == 1);
	LM_CHECK(front.counts.queued == 0 && front.counts.sent == 0);
	LM_CHECK(!lm_chudp_socket_wait(&client, 50));
	lm_chudp_socket_close(&peer_side);
	lm_chudp_socket_close(&client);
}

LM_TEST(chudp_front_reads_at_most_the_inbound_queue_each_round)
{
	lm_chudp_socket_t peer_side, client;
	lm_chudp_front_t front = {.peer = peer_deterministic(true, 1000000), .socket = &peer_side};
	uint32_t words[LM_CHUDP_MAX_WORDS], count = time_rfc(words);
	struct timespec settle = {.tv_nsec = 100000000};

	socket_pair(&peer_side, &client);
	for (uint32_t i = 0; i < LM_PEER_INBOUND + 1u; i++)
		client_send(&client, words, count);
	/* Let all seventeen arrive, so the first round finds more than it may read. */
	nanosleep(&settle, NULL);
	LM_CHECK(lm_chudp_front_round(&front, 0));
	LM_CHECK(front.counts.queued <= LM_PEER_INBOUND && front.counts.full == 0);
	rounds_until(&front, LM_PEER_INBOUND + 1u);
	LM_CHECK(front.counts.queued == LM_PEER_INBOUND + 1u && front.counts.full == 0);
	lm_chudp_socket_close(&peer_side);
	lm_chudp_socket_close(&client);
}

LM_TEST(chudp_front_keeps_a_packet_the_socket_refused_for_the_next_round)
{
	lm_chudp_socket_t peer_side, client;
	lm_chudp_front_t front = {.peer = peer_deterministic(true, 1000000), .socket = &peer_side};
	guest_packet_t rfc = {.opcode = 01, .src_index = 0101, .ack = 077, .data = "TIME", .nbytes = 4};
	uint32_t words[LM_CHUDP_MAX_WORDS], count;
	char error[160];

	/* Not yet connected, the socket refuses every send. */
	LM_CHECK(lm_chudp_socket_open(&peer_side, 0, error, sizeof error));
	LM_CHECK(lm_chudp_socket_open(&client, 0, error, sizeof error));
	LM_CHECK(guest_send(front.peer, &rfc, 0) == LM_PEER_QUEUED);
	LM_CHECK(lm_chudp_front_round(&front, 0));
	LM_CHECK(front.counts.unsent == 1 && front.counts.sent == 0);

	LM_CHECK(lm_chudp_socket_connect(&peer_side, client.port, error, sizeof error));
	LM_CHECK(lm_chudp_socket_connect(&client, peer_side.port, error, sizeof error));
	LM_CHECK(lm_chudp_front_round(&front, 0));
	LM_CHECK(front.counts.unsent == 1 && front.counts.sent == 1);
	LM_CHECK(client_take(&client, words, &count));
	LM_CHECK(words[0] == 05u << 8);
	lm_chudp_socket_close(&peer_side);
	lm_chudp_socket_close(&client);
}

LM_TEST(chudp_front_refuses_a_datagram_from_another_port)
{
	lm_chudp_socket_t peer_side, client, stranger;
	lm_chudp_front_t front = {.peer = peer_deterministic(true, 1000000), .socket = &peer_side};
	uint32_t words[LM_CHUDP_MAX_WORDS];
	char error[160];

	/* The stranger's datagram is queued before the peer's socket is connected to the client. */
	LM_CHECK(lm_chudp_socket_open(&peer_side, 0, error, sizeof error));
	LM_CHECK(lm_chudp_socket_open(&client, 0, error, sizeof error));
	LM_CHECK(lm_chudp_socket_open(&stranger, 0, error, sizeof error));
	LM_CHECK(lm_chudp_socket_connect(&stranger, peer_side.port, error, sizeof error));
	client_send(&stranger, words, time_rfc(words));
	LM_CHECK(lm_chudp_socket_wait(&peer_side, 1000));
	LM_CHECK(lm_chudp_socket_connect(&peer_side, client.port, error, sizeof error));

	rounds_until(&front, 1);
	LM_CHECK(front.counts.foreign == 1 && front.counts.queued == 0 && front.counts.sent == 0);
	lm_chudp_socket_close(&peer_side);
	lm_chudp_socket_close(&client);
	lm_chudp_socket_close(&stranger);
}

LM_TEST(chudp_socket_open_refuses_a_port_in_use)
{
	lm_chudp_socket_t a, b;
	char error[160];

	LM_CHECK(lm_chudp_socket_open(&a, 0, error, sizeof error));
	LM_CHECK(!lm_chudp_socket_open(&b, a.port, error, sizeof error));
	LM_CHECK(b.fd == -1 && error[0] != '\0');
	lm_chudp_socket_close(&a);
}
