/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#include "peer_guest.h"

#include <stddef.h>
#include <string.h>

#include "lm_test.h"

lm_peer_t test_peer;

lm_peer_config_t
peer_mit_config(void)
{
	lm_peer_config_t config = {0};

	LM_CHECK(lm_peer_site_config(&config, GUEST_ADDRESS) != NULL);
	LM_CHECK(config.address == OZ_ADDRESS && config.guest_address == GUEST_ADDRESS && config.zone == 5);
	return config;
}

lm_peer_t *
peer_deterministic(bool has_start, uint64_t start)
{
	lm_peer_config_t config = peer_mit_config();

	config.time_mode = LM_PEER_TIME_DETERMINISTIC;
	config.has_start_time = has_start;
	config.start_time = start;
	LM_CHECK(lm_peer_init(&test_peer, &config));
	return &test_peer;
}

static uint64_t
fixed_time_of_day(void *context)
{
	(void)context;
	return 0;
}

lm_peer_t *
peer_interactive(void)
{
	lm_peer_config_t config = peer_mit_config();

	config.time_mode = LM_PEER_TIME_INTERACTIVE;
	config.time_of_day = fixed_time_of_day;
	LM_CHECK(lm_peer_init(&test_peer, &config));
	return &test_peer;
}

uint32_t
guest_build(uint32_t *words, const guest_packet_t *packet)
{
	const uint8_t *data = packet->data;
	uint32_t body = 8u + (packet->nbytes + 1u) / 2u;

	words[0] = packet->opcode << 8;
	words[1] = packet->nbytes;
	words[2] = test_peer.config.address;
	words[3] = packet->dst_index;
	words[4] = test_peer.config.guest_address;
	words[5] = packet->src_index;
	words[6] = packet->number;
	words[7] = packet->ack;
	for (uint32_t i = 8; i < body; i++)
		words[i] = 0;
	for (uint32_t i = 0; i < packet->nbytes; i++)
		words[8u + i / 2u] |= (uint32_t)data[i] << (8u * (i % 2u));
	words[body] = test_peer.config.address;               /* hardware destination */
	words[body + 1u] = test_peer.config.guest_address;    /* source, which the interface adds */
	words[body + 2u] = 0;             /* check word, which the peer ignores */
	return body + 3u;
}

lm_peer_receive_t
guest_send(lm_peer_t *peer, const guest_packet_t *packet, uint64_t vtime)
{
	uint32_t words[LM_PEER_PACKET_WORDS + 8u];
	uint32_t count = guest_build(words, packet);

	return lm_peer_receive(peer, words, count, vtime);
}

/* The interface's check word over words 0 to last (device contract 9.4), computed independently. */
static uint32_t
expected_check(const uint32_t *words, uint32_t last)
{
	uint64_t sum = 0;

	for (uint32_t i = 0; i <= last; i++)
		sum += ((words[i] & 0xffu) << 8) | (words[i] >> 8);
	while (sum >> 16)
		sum = (sum & 0xffffu) + (sum >> 16);
	return (uint32_t)(~sum & 0xffffu);
}

bool
guest_take(lm_peer_t *peer, peer_out_t *out)
{
	uint32_t count;
	const uint32_t *words = lm_peer_next(peer, &count);
	uint32_t body;

	memset(out, 0, sizeof(*out));
	if (words == NULL) {
		LM_CHECK(count == 0);
		LM_CHECK(!lm_peer_taken(peer));
		return false;
	}
	LM_CHECK(count >= 11u && count <= LM_PEER_PACKET_WORDS);
	if (count < 11u || count > LM_PEER_PACKET_WORDS)
		return false;
	for (uint32_t i = 0; i < count; i++) {
		LM_CHECK(words[i] <= 0xffffu);
		out->words[i] = words[i];
	}
	out->count = count;
	out->opcode = words[0] >> 8;
	LM_CHECK((words[0] & 0xffu) == 0);
	out->nbytes = words[1] & 07777u;
	LM_CHECK(words[1] >> 12 == 0);
	out->dst_address = (uint16_t)words[2];
	out->dst_index = (uint16_t)words[3];
	out->src_address = (uint16_t)words[4];
	out->src_index = (uint16_t)words[5];
	out->number = (uint16_t)words[6];
	out->ack = (uint16_t)words[7];
	LM_CHECK(out->dst_address == peer->config.guest_address && out->src_address == peer->config.address);
	LM_CHECK(out->nbytes <= LM_PEER_MAX_BYTES);
	body = 8u + (out->nbytes + 1u) / 2u;
	LM_CHECK(count == body + 3u);
	if (count != body + 3u || out->nbytes > LM_PEER_MAX_BYTES)
		return false;
	for (uint32_t i = 0; i < out->nbytes; i++)
		out->data[i] = (uint8_t)(words[8u + i / 2u] >> (8u * (i % 2u)));
	LM_CHECK(words[body] == peer->config.guest_address);
	LM_CHECK(words[body + 1u] == peer->config.address);
	LM_CHECK(words[body + 2u] == expected_check(words, body + 1u));
	LM_CHECK(lm_peer_taken(peer));
	LM_CHECK(!lm_peer_taken(peer));
	return true;
}

uint32_t
guest_drain(lm_peer_t *peer, peer_out_t *outs, uint32_t max)
{
	peer_out_t scratch;
	uint32_t n = 0;

	while (guest_take(peer, n < max ? &outs[n] : &scratch))
		n++;
	return n;
}

uint16_t
guest_open_file(lm_peer_t *peer, uint16_t gi)
{
	static const char contact[] = "FILE 1";
	uint8_t window[4] = {1, 0, 5, 0};
	guest_packet_t rfc = {.opcode = 01, .src_index = gi, .data = contact, .nbytes = 6};
	peer_out_t opn;
	guest_packet_t sts = {.opcode = 07, .src_index = gi, .ack = 1, .data = window, .nbytes = 4};

	LM_CHECK(guest_send(peer, &rfc, 0) == LM_PEER_QUEUED);
	lm_peer_step(peer);
	LM_CHECK(guest_take(peer, &opn));
	LM_CHECK(opn.opcode == 02);
	sts.dst_index = opn.src_index;
	LM_CHECK(guest_send(peer, &sts, 0) == LM_PEER_QUEUED);
	lm_peer_step(peer);
	LM_CHECK(!guest_take(peer, &opn));
	return sts.dst_index;
}
