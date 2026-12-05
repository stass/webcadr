/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The peer's NCP (docs/chaosnet-peer.md section 3) with hand-built guest
 * packets: header checks, opening, numbering and acknowledgement, the
 * window, STS and SNS, EOF, CLS, LOS and the limits of section 10.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../../src/peer/ncp.h"
#include "lm/peer.h"
#include "lm_test.h"
#include "peer_guest.h"

static const char file_contact[] = "FILE 1";
static const char time_contact[] = "TIME";
static const uint8_t command[] = "T0001  LOGIN X Y";
/* No transaction id: the FILE layer consumes it without a reply (section 5.1). */
static const uint8_t no_reply[] = "XXXX";

/* Sends packet and steps the peer. */
static void
deliver(lm_peer_t *peer, const guest_packet_t *packet)
{
	LM_CHECK(guest_send(peer, packet, 0) == LM_PEER_QUEUED);
	lm_peer_step(peer);
}

/* A data byte string's 16-bit word i (little end first). */
static uint16_t
word_of(const peer_out_t *out, uint32_t i)
{
	return (uint16_t)(out->data[2u * i] | out->data[2u * i + 1u] << 8);
}

static lm_peer_conn_t *
conn_of(lm_peer_t *peer, uint16_t index)
{
	return &peer->conns[(index & 0177u) - 1u];
}

/* The open connection to guest index gi, or NULL. */
static const lm_peer_conn_t *
conn_find_guest(const lm_peer_t *peer, uint16_t gi)
{
	for (unsigned i = 0; i < LM_PEER_CONNECTIONS; i++)
		if (peer->conns[i].state == LM_PEER_CONN_OPEN && peer->conns[i].guest_index == gi)
			return &peer->conns[i];
	return NULL;
}

/*
 * Opens a data connection for the control connection ci and answers its
 * RFC with the guest's OPN from guest index gi, numbered number, with
 * window 15. Returns the data connection's index; the STS is taken.
 */
static uint16_t
open_data(lm_peer_t *peer, uint16_t ci, uint16_t gi, uint16_t number)
{
	static const uint8_t name[] = "O1234";
	uint8_t window[4] = {0, 0, 15, 0};
	lm_peer_conn_t *data = lm_peer_open_data(peer, conn_of(peer, ci), name, 5);
	peer_out_t rfc, sts;
	guest_packet_t opn = {.opcode = 02, .src_index = gi, .number = number, .ack = 0,
	                      .data = window, .nbytes = 4};

	LM_CHECK(data != NULL);
	if (data == NULL)
		return 0;
	LM_CHECK(guest_take(peer, &rfc));
	opn.dst_index = rfc.src_index;
	deliver(peer, &opn);
	LM_CHECK(guest_take(peer, &sts));
	LM_CHECK(sts.opcode == 07);
	return rfc.src_index;
}

LM_TEST(peer_header_accepts_a_well_formed_packet)
{
	lm_peer_t *peer = peer_deterministic(true, 0);
	uint32_t words[LM_PEER_PACKET_WORDS];
	guest_packet_t p = {.opcode = 01, .src_index = 1, .data = time_contact, .nbytes = 4};
	uint32_t count = guest_build(words, &p);

	LM_CHECK(count == 8u + 2u + 3u);
	LM_CHECK(lm_peer_receive(peer, words, count, 0) == LM_PEER_QUEUED);
}

LM_TEST(peer_header_rejects_every_malformed_form)
{
	static uint8_t big[LM_PEER_MAX_BYTES + 2u];
	lm_peer_t *peer = peer_deterministic(true, 0);
	uint32_t words[LM_PEER_PACKET_WORDS + 8u];
	guest_packet_t p = {.opcode = 01, .src_index = 1, .data = time_contact, .nbytes = 4};
	guest_packet_t odd = {.opcode = 01, .src_index = 1, .data = time_contact, .nbytes = 3};
	guest_packet_t full = {.opcode = 0200, .src_index = 1, .data = big, .nbytes = 488};
	guest_packet_t over = {.opcode = 0200, .src_index = 1, .data = big, .nbytes = 489};
	peer_out_t out;
	uint32_t count;

	count = guest_build(words, &p);
	LM_CHECK(lm_peer_receive(peer, words, count - 1u, 0) == LM_PEER_REJECTED);
	words[count] = 0;
	LM_CHECK(lm_peer_receive(peer, words, count + 1u, 0) == LM_PEER_REJECTED);
	LM_CHECK(lm_peer_receive(peer, words, 0, 0) == LM_PEER_REJECTED);
	LM_CHECK(lm_peer_receive(peer, words, 10, 0) == LM_PEER_REJECTED);
	LM_CHECK(lm_peer_receive(peer, NULL, count, 0) == LM_PEER_REJECTED);
	words[0] |= 1u; /* nonzero low byte of word 0 */
	LM_CHECK(lm_peer_receive(peer, words, count, 0) == LM_PEER_REJECTED);
	count = guest_build(words, &p);
	words[count - 3u] = 03070u; /* hardware destination not the peer */
	LM_CHECK(lm_peer_receive(peer, words, count, 0) == LM_PEER_REJECTED);
	count = guest_build(words, &p);
	words[2] = 03070u; /* header destination not the peer */
	LM_CHECK(lm_peer_receive(peer, words, count, 0) == LM_PEER_REJECTED);
	count = guest_build(words, &p);
	words[4] = 03051u; /* header source not the guest */
	LM_CHECK(lm_peer_receive(peer, words, count, 0) == LM_PEER_REJECTED);
	count = guest_build(words, &p);
	words[5] = 0200000u; /* a word wider than 16 bits */
	LM_CHECK(lm_peer_receive(peer, words, count, 0) == LM_PEER_REJECTED);
	count = guest_build(words, &p);
	words[count - 1u] = 0x10000u; /* even in the ignored check word */
	LM_CHECK(lm_peer_receive(peer, words, count, 0) == LM_PEER_REJECTED);
	count = guest_build(words, &p);
	words[1] = 5; /* byte count disagrees with the word count */
	LM_CHECK(lm_peer_receive(peer, words, count, 0) == LM_PEER_REJECTED);
	count = guest_build(words, &over);
	LM_CHECK(count == 8u + 245u + 3u);
	LM_CHECK(lm_peer_receive(peer, words, count, 0) == LM_PEER_REJECTED);
	lm_peer_step(peer);
	LM_CHECK(!guest_take(peer, &out));

	/* The forwarding count is ignored, an odd count rounds up, 488 bytes is the most. */
	count = guest_build(words, &p);
	words[1] |= 0170000u;
	LM_CHECK(lm_peer_receive(peer, words, count, 0) == LM_PEER_QUEUED);
	LM_CHECK(guest_send(peer, &odd, 0) == LM_PEER_QUEUED);
	count = guest_build(words, &full);
	LM_CHECK(count == LM_PEER_PACKET_WORDS);
	LM_CHECK(lm_peer_receive(peer, words, count, 0) == LM_PEER_QUEUED);
}

LM_TEST(peer_file_rfc_gives_an_opn_with_window_and_acknowledgement)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	guest_packet_t rfc = {.opcode = 01, .src_index = 0123, .number = 0, .ack = 0777,
	                      .data = file_contact, .nbytes = 6};
	peer_out_t opn;

	deliver(peer, &rfc);
	LM_CHECK(guest_take(peer, &opn));
	LM_CHECK(opn.opcode == 02);
	LM_CHECK(opn.dst_index == 0123);
	LM_CHECK((opn.src_index & 0177u) >= 1u && (opn.src_index & 0177u) <= 16u);
	LM_CHECK(opn.number == 1 && opn.ack == 0);
	LM_CHECK(opn.nbytes == 4);
	LM_CHECK(word_of(&opn, 0) == 0 && word_of(&opn, 1) == 5);
	LM_CHECK(!guest_take(peer, &opn));
}

LM_TEST(peer_unknown_contact_gives_cls)
{
	static const char uptime[] = "UPTIME";
	static const char file2[] = "FILE 2";
	lm_peer_t *peer = peer_deterministic(true, 0);
	guest_packet_t a = {.opcode = 01, .src_index = 7, .data = uptime, .nbytes = 6};
	guest_packet_t b = {.opcode = 01, .src_index = 8, .data = file2, .nbytes = 6};
	guest_packet_t c = {.opcode = 01, .src_index = 9, .data = NULL, .nbytes = 0};
	peer_out_t outs[3];

	LM_CHECK(guest_send(peer, &a, 0) == LM_PEER_QUEUED);
	LM_CHECK(guest_send(peer, &b, 0) == LM_PEER_QUEUED);
	LM_CHECK(guest_send(peer, &c, 0) == LM_PEER_QUEUED);
	lm_peer_step(peer);
	LM_CHECK(guest_drain(peer, outs, 3) == 3);
	for (unsigned i = 0; i < 3; i++) {
		LM_CHECK(outs[i].opcode == 03);
		LM_CHECK(outs[i].dst_index == 7u + i);
		LM_CHECK(outs[i].nbytes > 0);
	}
	for (unsigned s = 0; s < LM_PEER_CONNECTIONS; s++)
		LM_CHECK(peer->conns[s].state == LM_PEER_CONN_FREE);
}

LM_TEST(peer_repeated_file_rfc_gives_the_same_opn_without_a_second_connection)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	guest_packet_t rfc = {.opcode = 01, .src_index = 0123, .data = file_contact, .nbytes = 6};
	peer_out_t first, again;
	unsigned used = 0;

	deliver(peer, &rfc);
	LM_CHECK(guest_take(peer, &first));
	deliver(peer, &rfc);
	LM_CHECK(guest_take(peer, &again));
	LM_CHECK(again.opcode == 02 && again.src_index == first.src_index);
	LM_CHECK(again.number == first.number && again.ack == first.ack);
	LM_CHECK(word_of(&again, 0) == word_of(&first, 0) && word_of(&again, 1) == 5);
	for (unsigned s = 0; s < LM_PEER_CONNECTIONS; s++)
		used += peer->conns[s].state != LM_PEER_CONN_FREE;
	LM_CHECK(used == 1);
}

LM_TEST(peer_data_connection_rfc_opn_and_acknowledging_sts)
{
	static const uint8_t name[] = "O1234";
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0201);
	lm_peer_conn_t *data = lm_peer_open_data(peer, conn_of(peer, ci), name, 5);
	uint8_t window[4] = {0, 0, 15, 0};
	guest_packet_t opn = {.opcode = 02, .src_index = 0202, .number = 1, .ack = 0, .data = window,
	                      .nbytes = 4};
	peer_out_t rfc, sts;

	LM_CHECK(data != NULL && data->kind == LM_PEER_CONN_DATA);
	LM_CHECK(guest_take(peer, &rfc));
	LM_CHECK(rfc.opcode == 01 && rfc.number == 0 && rfc.ack == 5);
	LM_CHECK(rfc.dst_index == 0 && rfc.src_index != ci);
	LM_CHECK(rfc.nbytes == 5 && rfc.data[0] == 'O' && rfc.data[4] == '4');
	LM_CHECK(!guest_take(peer, &sts));
	opn.dst_index = rfc.src_index;
	deliver(peer, &opn);
	LM_CHECK(guest_take(peer, &sts));
	LM_CHECK(sts.opcode == 07 && sts.dst_index == 0202 && sts.src_index == rfc.src_index);
	LM_CHECK(sts.ack == 1 && sts.nbytes == 4);
	LM_CHECK(word_of(&sts, 0) == 1 && word_of(&sts, 1) == 5);
	LM_CHECK(data->state == LM_PEER_CONN_OPEN && data->window == 15);
	LM_CHECK(data->count == 0); /* the OPN's acknowledgement covered the RFC */
	LM_CHECK(!guest_take(peer, &sts));

	/* A retransmitted OPN is a duplicate: an STS, nothing else changes. */
	deliver(peer, &opn);
	LM_CHECK(guest_take(peer, &sts));
	LM_CHECK(sts.opcode == 07 && sts.ack == 1);
	LM_CHECK(!guest_take(peer, &sts));
}

LM_TEST(peer_numbering_in_order_duplicate_and_beyond)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0301);
	uint16_t di = open_data(peer, ci, 0302, 1);
	guest_packet_t dat = {.opcode = 0200, .dst_index = di, .src_index = 0302, .number = 2,
	                      .data = no_reply, .nbytes = 4};
	peer_out_t out;

	deliver(peer, &dat); /* in order: consumed and acknowledged */
	LM_CHECK(guest_take(peer, &out));
	LM_CHECK(out.opcode == 07 && out.ack == 2 && word_of(&out, 0) == 2);
	LM_CHECK(!guest_take(peer, &out));
	deliver(peer, &dat); /* duplicate: an STS for R */
	LM_CHECK(guest_take(peer, &out));
	LM_CHECK(out.opcode == 07 && out.ack == 2);
	dat.number = 1; /* older duplicate */
	deliver(peer, &dat);
	LM_CHECK(guest_take(peer, &out));
	LM_CHECK(out.opcode == 07 && out.ack == 2);
	dat.number = 4; /* beyond R + 1: dropped silently */
	deliver(peer, &dat);
	LM_CHECK(!guest_take(peer, &out));
	LM_CHECK(conn_of(peer, di)->received == 2);
	dat.number = 3;
	deliver(peer, &dat);
	LM_CHECK(guest_take(peer, &out));
	LM_CHECK(out.ack == 3);
}

LM_TEST(peer_numbering_wraps_at_16_bits)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0311);
	uint16_t di = open_data(peer, ci, 0312, 0xffffu);
	guest_packet_t dat = {.opcode = 0300, .dst_index = di, .src_index = 0312, .number = 0,
	                      .data = no_reply, .nbytes = 2};
	peer_out_t out;

	LM_CHECK(conn_of(peer, di)->received == 0xffffu);
	deliver(peer, &dat);
	LM_CHECK(guest_take(peer, &out));
	LM_CHECK(out.ack == 0 && conn_of(peer, di)->received == 0);
	dat.number = 0xffffu; /* behind 0 modulo 2^16: a duplicate */
	deliver(peer, &dat);
	LM_CHECK(guest_take(peer, &out));
	LM_CHECK(out.opcode == 07 && out.ack == 0);
	dat.number = 0x7fffu; /* the farthest ahead: dropped */
	deliver(peer, &dat);
	LM_CHECK(!guest_take(peer, &out));
	LM_CHECK(conn_of(peer, di)->received == 0);
}

LM_TEST(peer_sending_wraps_numbers_and_acknowledgement_covers_modulo_2_16)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0321);
	lm_peer_conn_t *c = conn_of(peer, ci);
	guest_packet_t sts = {.opcode = 07, .dst_index = ci, .src_index = 0321};
	peer_out_t out;

	c->next_number = 0xffffu;
	LM_CHECK(lm_peer_send(peer, c, LM_PEER_OP_DAT, command, 2));
	LM_CHECK(lm_peer_send(peer, c, LM_PEER_OP_DAT, command, 2));
	LM_CHECK(guest_take(peer, &out) && out.number == 0xffffu);
	LM_CHECK(guest_take(peer, &out) && out.number == 0);
	sts.ack = 0xffffu;
	deliver(peer, &sts);
	LM_CHECK(c->count == 1);
	sts.ack = 0;
	deliver(peer, &sts);
	LM_CHECK(c->count == 0);
}

LM_TEST(peer_window_limits_sending)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0331);
	lm_peer_conn_t *c = conn_of(peer, ci);
	uint8_t window[4] = {1, 0, 2, 0};
	guest_packet_t sts = {.opcode = 07, .dst_index = ci, .src_index = 0331, .ack = 1,
	                      .data = window, .nbytes = 4};
	peer_out_t out;

	deliver(peer, &sts);
	LM_CHECK(c->window == 2);
	for (unsigned i = 0; i < 4; i++)
		LM_CHECK(lm_peer_send(peer, c, LM_PEER_OP_DAT, command, 4));
	LM_CHECK(guest_take(peer, &out) && out.number == 2);
	LM_CHECK(guest_take(peer, &out) && out.number == 3);
	LM_CHECK(!guest_take(peer, &out));
	sts.ack = 2; /* one acknowledged: one more may go */
	deliver(peer, &sts);
	LM_CHECK(guest_take(peer, &out) && out.number == 4);
	LM_CHECK(!guest_take(peer, &out));
	window[2] = 0350; /* 1000 is clamped to 128 */
	window[3] = 03;
	deliver(peer, &sts);
	LM_CHECK(c->window == LM_PEER_RING);
	LM_CHECK(guest_take(peer, &out) && out.number == 5);
	LM_CHECK(!guest_take(peer, &out));
}

LM_TEST(peer_sns_gets_sts_and_retransmission)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0341);
	lm_peer_conn_t *c = conn_of(peer, ci);
	guest_packet_t sns = {.opcode = 06, .dst_index = ci, .src_index = 0341, .ack = 1};
	peer_out_t outs[4];

	LM_CHECK(lm_peer_send(peer, c, LM_PEER_OP_DAT, command, 4));
	LM_CHECK(lm_peer_send(peer, c, LM_PEER_OP_DAT, command, 4));
	LM_CHECK(guest_drain(peer, outs, 4) == 2);
	deliver(peer, &sns);
	/* The retransmissions keep their places, older than the STS. */
	LM_CHECK(guest_drain(peer, outs, 4) == 3);
	LM_CHECK(outs[0].opcode == 0200 && outs[0].number == 2 && outs[0].ack == 0);
	LM_CHECK(outs[1].opcode == 0200 && outs[1].number == 3);
	LM_CHECK(outs[2].opcode == 07 && outs[2].ack == 0);
	sns.ack = 2; /* an SNS's acknowledgement counts too */
	deliver(peer, &sns);
	LM_CHECK(guest_drain(peer, outs, 4) == 2);
	LM_CHECK(outs[0].number == 3 && outs[1].opcode == 07);
}

LM_TEST(peer_resend_delivers_the_oldest_unacknowledged_packet_again)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0351);
	lm_peer_conn_t *c = conn_of(peer, ci);
	peer_out_t outs[4];

	lm_peer_resend(peer); /* nothing unacknowledged */
	LM_CHECK(guest_drain(peer, outs, 4) == 0);
	LM_CHECK(lm_peer_send(peer, c, LM_PEER_OP_DAT, command, 4));
	LM_CHECK(lm_peer_send(peer, c, LM_PEER_OP_DAT, command, 4));
	LM_CHECK(guest_drain(peer, outs, 4) == 2);
	lm_peer_resend(peer);
	LM_CHECK(guest_drain(peer, outs, 4) == 1);
	LM_CHECK(outs[0].number == 2);
}

LM_TEST(peer_eof_is_acknowledged_like_data)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0361);
	uint16_t di = open_data(peer, ci, 0362, 1);
	guest_packet_t eof = {.opcode = 014, .dst_index = di, .src_index = 0362, .number = 2};
	peer_out_t out;

	deliver(peer, &eof);
	LM_CHECK(guest_take(peer, &out));
	LM_CHECK(out.opcode == 07 && out.ack == 2);
	LM_CHECK(conn_of(peer, di)->state == LM_PEER_CONN_OPEN);
}

LM_TEST(peer_control_command_is_consumed_and_acknowledged)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0371);
	guest_packet_t dat = {.opcode = 0200, .dst_index = ci, .src_index = 0371, .number = 1,
	                      .data = command, .nbytes = 16};
	peer_out_t out;

	deliver(peer, &dat);
	LM_CHECK(guest_take(peer, &out));
	LM_CHECK(out.opcode == 07 && out.ack == 1);
	LM_CHECK(conn_of(peer, ci)->received == 1);
}

LM_TEST(peer_command_without_a_reply_slot_is_dropped_unacknowledged)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0401);
	lm_peer_conn_t *c = conn_of(peer, ci);
	guest_packet_t dat = {.opcode = 0200, .dst_index = ci, .src_index = 0401, .number = 1,
	                      .data = command, .nbytes = 16};
	peer_out_t out;
	unsigned sent = 0;

	while (lm_peer_send(peer, c, LM_PEER_OP_DAT, command, 4))
		sent++;
	LM_CHECK(sent == LM_PEER_RING);
	LM_CHECK(lm_peer_ring_free(c) == 0);
	(void)guest_drain(peer, NULL, 0);
	deliver(peer, &dat);
	LM_CHECK(c->received == 0);
	LM_CHECK(!guest_take(peer, &out));
}

LM_TEST(peer_cls_closes_the_connection_silently)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0411);
	guest_packet_t cls = {.opcode = 03, .dst_index = ci, .src_index = 0411};
	guest_packet_t sts = {.opcode = 07, .dst_index = ci, .src_index = 0411};
	peer_out_t out;

	deliver(peer, &cls);
	LM_CHECK(!guest_take(peer, &out));
	LM_CHECK(conn_of(peer, ci)->state == LM_PEER_CONN_FREE);
	deliver(peer, &sts); /* the closed index is unknown now */
	LM_CHECK(guest_take(peer, &out));
	LM_CHECK(out.opcode == 011);
	deliver(peer, &cls); /* a CLS for no connection is dropped */
	LM_CHECK(!guest_take(peer, &out));
}

LM_TEST(peer_closing_a_control_connection_releases_its_data_connections)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0421);
	uint16_t di = open_data(peer, ci, 0422, 1);
	guest_packet_t los = {.opcode = 011, .dst_index = ci, .src_index = 0421};
	guest_packet_t sts = {.opcode = 07, .dst_index = di, .src_index = 0422};
	peer_out_t out;

	LM_CHECK(conn_of(peer, di)->state == LM_PEER_CONN_OPEN);
	deliver(peer, &los);
	LM_CHECK(!guest_take(peer, &out));
	LM_CHECK(conn_of(peer, ci)->state == LM_PEER_CONN_FREE);
	LM_CHECK(conn_of(peer, di)->state == LM_PEER_CONN_FREE);
	deliver(peer, &sts);
	LM_CHECK(guest_take(peer, &out) && out.opcode == 011);
}

LM_TEST(peer_cls_on_a_data_connection_keeps_its_control_connection)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0431);
	uint16_t di = open_data(peer, ci, 0432, 1);
	guest_packet_t cls = {.opcode = 03, .dst_index = di, .src_index = 0432};

	deliver(peer, &cls);
	LM_CHECK(conn_of(peer, di)->state == LM_PEER_CONN_FREE);
	LM_CHECK(conn_of(peer, ci)->state == LM_PEER_CONN_OPEN);
}

LM_TEST(peer_guest_refusing_the_peers_rfc_frees_the_connection)
{
	static const uint8_t name[] = "O1";
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0441);
	lm_peer_conn_t *data = lm_peer_open_data(peer, conn_of(peer, ci), name, 2);
	guest_packet_t cls = {.opcode = 03, .src_index = 0};
	peer_out_t rfc;

	LM_CHECK(data != NULL);
	LM_CHECK(guest_take(peer, &rfc));
	cls.dst_index = rfc.src_index;
	deliver(peer, &cls);
	LM_CHECK(data->state == LM_PEER_CONN_FREE);
}

LM_TEST(peer_los_for_an_unknown_index)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0451);
	guest_packet_t probes[] = {
		{.opcode = 07, .dst_index = 0777, .src_index = 0452},   /* STS, no such slot */
		{.opcode = 06, .dst_index = 0, .src_index = 0453},      /* SNS to index 0 */
		{.opcode = 014, .dst_index = ci, .src_index = 0455, .number = 1}, /* wrong guest index */
		{.opcode = 02, .dst_index = 5, .src_index = 0456, .number = 1},   /* OPN */
		{.opcode = 0200, .dst_index = (uint16_t)(ci + 0200u), .src_index = 0451,
		 .number = 1}, /* a stale reuse count, from ci's guest index: last */
	};
	guest_packet_t silent[] = {
		{.opcode = 03, .dst_index = 0777, .src_index = 0452},  /* CLS */
		{.opcode = 011, .dst_index = 0777, .src_index = 0452}, /* LOS */
		{.opcode = 05, .dst_index = 0777, .src_index = 0452},  /* ANS */
	};
	peer_out_t out;

	for (unsigned i = 0; i < sizeof(probes) / sizeof(probes[0]); i++) {
		deliver(peer, &probes[i]);
		LM_CHECK(guest_take(peer, &out));
		LM_CHECK(out.opcode == 011);
		LM_CHECK(out.dst_index == probes[i].src_index);
		LM_CHECK(out.src_index == probes[i].dst_index);
		LM_CHECK(out.nbytes > 0);
		LM_CHECK(!guest_take(peer, &out));
		/* Only a probe from ci's own guest index loses ci. */
		LM_CHECK(conn_of(peer, ci)->state ==
		         (probes[i].src_index == 0451 ? LM_PEER_CONN_FREE : LM_PEER_CONN_OPEN));
	}
	for (unsigned i = 0; i < sizeof(silent) / sizeof(silent[0]); i++) {
		deliver(peer, &silent[i]);
		LM_CHECK(!guest_take(peer, &out));
	}
	LM_CHECK(conn_of(peer, ci)->state == LM_PEER_CONN_FREE);
}

LM_TEST(peer_drops_opcodes_it_does_not_take)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0461);
	lm_peer_conn_t *c = conn_of(peer, ci);
	static const uint32_t dropped[] = {0, 04, 05, 010, 012, 013, 015, 016, 017, 0177};
	peer_out_t out;

	LM_CHECK(lm_peer_send(peer, c, LM_PEER_OP_DAT, command, 4));
	LM_CHECK(guest_take(peer, &out));
	for (unsigned i = 0; i < sizeof(dropped) / sizeof(dropped[0]); i++) {
		guest_packet_t p = {.opcode = dropped[i], .dst_index = ci, .src_index = 0461,
		                    .number = 1, .ack = 2};
		deliver(peer, &p);
		LM_CHECK(!guest_take(peer, &out));
	}
	LM_CHECK(c->count == 1 && c->received == 0); /* no acknowledgement taken from them */
}

LM_TEST(peer_index_reuse_raises_the_count)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t first = guest_open_file(peer, 0471);
	guest_packet_t cls = {.opcode = 03, .dst_index = first, .src_index = 0471};
	uint16_t second;

	deliver(peer, &cls);
	second = guest_open_file(peer, 0472);
	LM_CHECK((second & 0177u) == (first & 0177u));
	LM_CHECK(second != first);
	LM_CHECK(second != 0);
}

LM_TEST(peer_taken_needs_the_immediately_preceding_next)
{
	lm_peer_t *peer = peer_deterministic(true, 0);
	guest_packet_t rfc = {.opcode = 01, .src_index = 1, .data = time_contact, .nbytes = 4};
	uint32_t count;

	LM_CHECK(!lm_peer_taken(peer));
	deliver(peer, &rfc);
	LM_CHECK(lm_peer_next(peer, &count) != NULL);
	lm_peer_step(peer);
	LM_CHECK(!lm_peer_taken(peer));
	LM_CHECK(lm_peer_next(peer, &count) != NULL);
	LM_CHECK(lm_peer_next(peer, &count) != NULL);
	LM_CHECK(lm_peer_taken(peer));
	LM_CHECK(lm_peer_next(peer, &count) == NULL && count == 0);
}

LM_TEST(peer_limit_inbound_queue_of_16)
{
	lm_peer_t *peer = peer_deterministic(true, 0);
	guest_packet_t rfc = {.opcode = 01, .src_index = 1, .data = time_contact, .nbytes = 4};

	for (unsigned i = 0; i < LM_PEER_INBOUND; i++)
		LM_CHECK(guest_send(peer, &rfc, 0) == LM_PEER_QUEUED);
	LM_CHECK(guest_send(peer, &rfc, 0) == LM_PEER_FULL);
	lm_peer_step(peer);
	LM_CHECK(guest_send(peer, &rfc, 0) == LM_PEER_QUEUED);
}

LM_TEST(peer_packets_queued_before_the_guests_opn_reach_its_index)
{
	static const uint8_t name[] = "O7";
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0521);
	lm_peer_conn_t *data = lm_peer_open_data(peer, conn_of(peer, ci), name, 2);
	uint8_t window[4] = {0, 0, 15, 0};
	guest_packet_t opn = {.opcode = 02, .src_index = 0522, .number = 1, .data = window,
	                      .nbytes = 4};
	peer_out_t rfc, outs[4];

	LM_CHECK(data != NULL);
	LM_CHECK(lm_peer_send(peer, data, LM_PEER_OP_BINARY, command, 4));
	LM_CHECK(guest_take(peer, &rfc));
	LM_CHECK(!guest_take(peer, &outs[0])); /* window 1 until the OPN */
	opn.dst_index = rfc.src_index;
	deliver(peer, &opn);
	LM_CHECK(guest_drain(peer, outs, 4) == 2);
	LM_CHECK(outs[0].opcode == 0300 && outs[0].dst_index == 0522 && outs[0].ack == 1);
	LM_CHECK(outs[1].opcode == 07 && outs[1].dst_index == 0522);
}

LM_TEST(peer_rfc_sent_connection_ignores_all_but_opn_cls_and_los)
{
	static const uint8_t name[] = "O8";
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0531);
	lm_peer_conn_t *data = lm_peer_open_data(peer, conn_of(peer, ci), name, 2);
	guest_packet_t p = {.opcode = 07, .src_index = 0532, .number = 1, .ack = 0};
	peer_out_t out;

	LM_CHECK(guest_take(peer, &out));
	p.dst_index = out.src_index;
	deliver(peer, &p); /* STS */
	p.opcode = 06;     /* SNS */
	deliver(peer, &p);
	p.opcode = 0200;   /* data */
	deliver(peer, &p);
	LM_CHECK(!guest_take(peer, &out));
	LM_CHECK(data->state == LM_PEER_CONN_RFC_SENT && data->count == 1);
}

LM_TEST(peer_several_duplicates_in_one_step_give_one_sts)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0541);
	guest_packet_t dup = {.opcode = 0200, .dst_index = ci, .src_index = 0541, .number = 0};
	peer_out_t outs[4];

	for (unsigned i = 0; i < 3; i++)
		LM_CHECK(guest_send(peer, &dup, 0) == LM_PEER_QUEUED);
	lm_peer_step(peer);
	LM_CHECK(guest_drain(peer, outs, 4) == 1);
	LM_CHECK(outs[0].opcode == 07);
}

LM_TEST(peer_repeated_file_rfc_after_progress_acknowledges_r)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0551);
	guest_packet_t dat = {.opcode = 0200, .dst_index = ci, .src_index = 0551, .number = 1,
	                      .data = no_reply, .nbytes = 4};
	guest_packet_t rfc = {.opcode = 01, .src_index = 0551, .data = file_contact, .nbytes = 6};
	peer_out_t out;

	deliver(peer, &dat);
	LM_CHECK(guest_take(peer, &out) && out.opcode == 07);
	deliver(peer, &rfc);
	LM_CHECK(guest_take(peer, &out));
	LM_CHECK(out.opcode == 02 && out.src_index == ci && out.number == 1 && out.ack == 1);
	LM_CHECK(word_of(&out, 0) == 0);
}

LM_TEST(peer_limit_stateless_replies_of_8)
{
	lm_peer_t *peer = peer_deterministic(true, 0);
	guest_packet_t rfc = {.opcode = 01, .src_index = 1, .data = time_contact, .nbytes = 4};
	peer_out_t outs[LM_PEER_INBOUND];

	for (unsigned i = 0; i < 10; i++) {
		rfc.src_index = (uint16_t)(i + 1u);
		LM_CHECK(guest_send(peer, &rfc, 0) == LM_PEER_QUEUED);
	}
	lm_peer_step(peer);
	LM_CHECK(guest_drain(peer, outs, LM_PEER_INBOUND) == LM_PEER_STATELESS);
	LM_CHECK(outs[7].dst_index == 8);
}

LM_TEST(peer_limit_connections_of_16_evicts_the_least_recently_active_control_connection)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	guest_packet_t rfc = {.opcode = 01, .data = file_contact, .nbytes = 6};
	guest_packet_t sns = {.opcode = 06, .src_index = 0500};
	peer_out_t out, opn[LM_PEER_CONNECTIONS];
	guest_packet_t cls = {.opcode = 03, .src_index = 0502};
	static const uint8_t name[] = "O1";
	lm_peer_conn_t *d;
	unsigned free_slots = 0;

	for (unsigned i = 0; i < LM_PEER_CONNECTIONS; i++) {
		rfc.src_index = (uint16_t)(0500u + i);
		deliver(peer, &rfc);
		LM_CHECK(guest_take(peer, &opn[i]) && opn[i].opcode == 02);
	}
	/* 0500 is heard from again, so 0501 is the least recently active. */
	sns.dst_index = opn[0].src_index;
	deliver(peer, &sns);
	(void)guest_drain(peer, NULL, 0);
	rfc.src_index = 0600;
	deliver(peer, &rfc);
	LM_CHECK(guest_take(peer, &out) && out.opcode == 02 && out.dst_index == 0600);
	LM_CHECK((out.src_index & 0177u) == (opn[1].src_index & 0177u));
	LM_CHECK(out.src_index != opn[1].src_index);
	LM_CHECK(conn_of(peer, opn[0].src_index)->guest_index == 0500);
	/* A packet to the evicted connection meets an unknown index. */
	sns.dst_index = opn[1].src_index;
	sns.src_index = 0501;
	deliver(peer, &sns);
	LM_CHECK(guest_take(peer, &out) && out.opcode == 011 && out.dst_index == 0501);
	/* 0502 closes; 0503, now the least recently active, takes the free slot for a data connection. */
	cls.dst_index = opn[2].src_index;
	deliver(peer, &cls);
	d = lm_peer_open_data(peer, conn_of(peer, opn[3].src_index), name, 2);
	LM_CHECK(d != NULL);
	(void)guest_drain(peer, NULL, 0);
	/* Evicting 0503 frees its data connection with it: one slot stays free. */
	rfc.src_index = 0601;
	deliver(peer, &rfc);
	LM_CHECK(guest_take(peer, &out) && out.opcode == 02 && out.dst_index == 0601);
	LM_CHECK(conn_find_guest(peer, 0503) == NULL);
	for (unsigned i = 0; i < LM_PEER_CONNECTIONS; i++)
		free_slots += peer->conns[i].state == LM_PEER_CONN_FREE;
	LM_CHECK(free_slots == 1);
}

LM_TEST(peer_limit_outbound_ring_of_128)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0511);
	lm_peer_conn_t *c = conn_of(peer, ci);
	static uint8_t big[LM_PEER_MAX_BYTES + 1u];

	LM_CHECK(!lm_peer_send(peer, c, LM_PEER_OP_DAT, big, LM_PEER_MAX_BYTES + 1u));
	for (unsigned i = 0; i < LM_PEER_RING; i++)
		LM_CHECK(lm_peer_send(peer, c, LM_PEER_OP_DAT, big, LM_PEER_MAX_BYTES));
	LM_CHECK(!lm_peer_send(peer, c, LM_PEER_OP_DAT, big, 1));
	LM_CHECK(c->count == LM_PEER_RING);
}

LM_TEST(peer_acknowledgement_of_an_unsent_packet_is_not_believed)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0561);
	lm_peer_conn_t *c = conn_of(peer, ci);
	uint8_t window[4] = {0, 0, 1, 0};
	guest_packet_t sts = {.opcode = 07, .dst_index = ci, .src_index = 0561, .ack = 1,
	                      .data = window, .nbytes = 4};
	peer_out_t out;

	deliver(peer, &sts);
	for (unsigned i = 0; i < 3; i++)
		LM_CHECK(lm_peer_send(peer, c, LM_PEER_OP_DAT, command, 4));
	LM_CHECK(guest_take(peer, &out) && out.number == 2);
	LM_CHECK(!guest_take(peer, &out));
	sts.ack = 4; /* covers 2, which was sent, and 3 and 4, which were not */
	deliver(peer, &sts);
	LM_CHECK(c->count == 2);
	LM_CHECK(guest_take(peer, &out) && out.number == 3);
}

LM_TEST(peer_sns_retransmits_whatever_the_window)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0571);
	lm_peer_conn_t *c = conn_of(peer, ci);
	uint8_t window[4] = {0, 0, 0, 0};
	guest_packet_t sts = {.opcode = 07, .dst_index = ci, .src_index = 0571, .ack = 1,
	                      .data = window, .nbytes = 4};
	guest_packet_t sns = {.opcode = 06, .dst_index = ci, .src_index = 0571, .ack = 1};
	peer_out_t outs[4];

	LM_CHECK(lm_peer_send(peer, c, LM_PEER_OP_DAT, command, 4));
	LM_CHECK(lm_peer_send(peer, c, LM_PEER_OP_DAT, command, 4));
	LM_CHECK(guest_drain(peer, outs, 4) == 2);
	deliver(peer, &sts); /* window 0: nothing new may go */
	LM_CHECK(lm_peer_send(peer, c, LM_PEER_OP_DAT, command, 4));
	LM_CHECK(guest_drain(peer, outs, 4) == 0);
	deliver(peer, &sns);
	LM_CHECK(guest_drain(peer, outs, 4) == 3);
	LM_CHECK(outs[0].number == 2 && outs[1].number == 3 && outs[2].opcode == 07);
	lm_peer_resend(peer);
	LM_CHECK(guest_drain(peer, outs, 4) == 1 && outs[0].number == 2);
}

LM_TEST(peer_repeated_opn_is_cancelled_when_its_connection_closes)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0601);
	guest_packet_t rfc = {.opcode = 01, .src_index = 0601, .data = file_contact, .nbytes = 6};
	guest_packet_t cls = {.opcode = 03, .dst_index = ci, .src_index = 0601};
	peer_out_t out;

	LM_CHECK(guest_send(peer, &rfc, 0) == LM_PEER_QUEUED);
	LM_CHECK(guest_send(peer, &cls, 0) == LM_PEER_QUEUED);
	lm_peer_step(peer);
	LM_CHECK(!guest_take(peer, &out));
}

LM_TEST(peer_repeated_opn_acknowledges_r_at_delivery)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0611);
	guest_packet_t rfc = {.opcode = 01, .src_index = 0611, .data = file_contact, .nbytes = 6};
	guest_packet_t dat = {.opcode = 0200, .dst_index = ci, .src_index = 0611, .number = 1,
	                      .data = no_reply, .nbytes = 4};
	peer_out_t outs[4];

	LM_CHECK(guest_send(peer, &rfc, 0) == LM_PEER_QUEUED);
	LM_CHECK(guest_send(peer, &dat, 0) == LM_PEER_QUEUED);
	lm_peer_step(peer);
	LM_CHECK(guest_drain(peer, outs, 4) == 2);
	LM_CHECK(outs[0].opcode == 02 && outs[0].ack == 1);
	LM_CHECK(outs[1].opcode == 07 && outs[1].ack == 1);
}

LM_TEST(peer_sns_retransmits_ahead_of_packets_not_sent_yet)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0621);
	lm_peer_conn_t *c = conn_of(peer, ci);
	uint8_t window[4] = {0, 0, 2, 0};
	guest_packet_t sts = {.opcode = 07, .dst_index = ci, .src_index = 0621, .ack = 1,
	                      .data = window, .nbytes = 4};
	guest_packet_t sns = {.opcode = 06, .dst_index = ci, .src_index = 0621, .ack = 2};
	peer_out_t outs[4];

	deliver(peer, &sts);
	for (unsigned i = 0; i < 4; i++)
		LM_CHECK(lm_peer_send(peer, c, LM_PEER_OP_DAT, command, 4));
	LM_CHECK(guest_drain(peer, outs, 4) == 2); /* 2 and 3 */
	deliver(peer, &sns);                         /* acknowledges 2: 4 may go too */
	LM_CHECK(guest_drain(peer, outs, 4) == 3);
	LM_CHECK(outs[0].number == 3 && outs[1].number == 4 && outs[2].opcode == 07);
}

LM_TEST(peer_early_opn_does_not_open_a_connection)
{
	static const uint8_t name[] = "O9";
	lm_peer_t *peer = peer_deterministic(false, 0);
	uint16_t ci = guest_open_file(peer, 0631);
	lm_peer_conn_t *data = lm_peer_open_data(peer, conn_of(peer, ci), name, 2);
	guest_packet_t opn = {.opcode = 02, .src_index = 0632, .number = 1};

	LM_CHECK(data != NULL);
	if (data == NULL)
		return;
	opn.dst_index = data->index; /* before the RFC has been taken */
	deliver(peer, &opn);
	LM_CHECK(data->state == LM_PEER_CONN_RFC_SENT && data->count == 1);
}
