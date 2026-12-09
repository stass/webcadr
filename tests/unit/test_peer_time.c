/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The peer's configuration and its TIME service (docs/chaosnet-peer.md
 * sections 3.5, 4 and 7): the ANS bytes for a given time in each mode,
 * and no ANS without a start time.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/peer.h"
#include "lm_test.h"
#include "peer_guest.h"

/* 2026-12-04 00:00:00 GMT in seconds since 1900. */
#define START UINT64_C(4005331200)

static unsigned clock_calls;

static uint64_t
host_clock(void *context)
{
	LM_CHECK(context == &clock_calls);
	clock_calls++;
	return (UINT64_C(1) << 32) + UINT64_C(0x12345678);
}

static const char time_contact[] = "TIME";

static lm_peer_receive_t
send_time_rfc(lm_peer_t *peer, uint16_t gi, uint64_t vtime)
{
	guest_packet_t rfc = {.opcode = 01, .src_index = gi, .ack = 077, .data = time_contact,
	                      .nbytes = 4};

	return guest_send(peer, &rfc, vtime);
}

/* The ANS's 32-bit answer, low half first (section 3.5). */
static uint32_t
answer(const peer_out_t *ans)
{
	return (uint32_t)ans->data[0] | (uint32_t)ans->data[1] << 8 | (uint32_t)ans->data[2] << 16 |
	       (uint32_t)ans->data[3] << 24;
}

LM_TEST(peer_init_refuses_bad_configurations)
{
	lm_peer_config_t good = peer_mit_config();
	lm_peer_config_t c;

	good.time_mode = LM_PEER_TIME_DETERMINISTIC;
	LM_CHECK(lm_peer_init(&test_peer, &good));
	/* The addresses and zone are a site's, as lm_peer_site_config() gives them, or refused. */
	c = good;
	c.zone = 0;
	LM_CHECK(!lm_peer_init(&test_peer, &c));
	c = good;
	c.address = 04403u;
	LM_CHECK(!lm_peer_init(&test_peer, &c));
	c = good;
	c.guest_address = 04401u;
	LM_CHECK(!lm_peer_init(&test_peer, &c));
	LM_CHECK(lm_peer_site_config(&c, 04401u) != NULL && lm_peer_init(&test_peer, &c));
	c = good;
	c.address = 0;
	LM_CHECK(!lm_peer_init(&test_peer, &c));
	c = good;
	c.guest_address = 0;
	LM_CHECK(!lm_peer_init(&test_peer, &c));
	c = good;
	c.address = 0200000;
	LM_CHECK(!lm_peer_init(&test_peer, &c));
	c = good;
	c.guest_address = OZ_ADDRESS;
	LM_CHECK(!lm_peer_init(&test_peer, &c));
	c = good;
	c.time_of_day = host_clock;
	LM_CHECK(!lm_peer_init(&test_peer, &c));
	c = good;
	c.time_mode = LM_PEER_TIME_INTERACTIVE;
	LM_CHECK(!lm_peer_init(&test_peer, &c));
	c.time_of_day = host_clock;
	LM_CHECK(lm_peer_init(&test_peer, &c));
	c.has_start_time = true;
	LM_CHECK(!lm_peer_init(&test_peer, &c));
	c = good;
	c.time_mode = (lm_peer_time_mode_t)7;
	LM_CHECK(!lm_peer_init(&test_peer, &c));
	LM_CHECK(!lm_peer_init(&test_peer, NULL));
	LM_CHECK(!lm_peer_init(NULL, &good));
}

LM_TEST(peer_time_interactive_answers_the_host_clock_low_half_first)
{
	lm_peer_config_t c = peer_mit_config();
	peer_out_t ans;

	c.time_mode = LM_PEER_TIME_INTERACTIVE;
	c.time_of_day = host_clock;
	c.context = &clock_calls;
	LM_CHECK(lm_peer_init(&test_peer, &c));
	clock_calls = 0;
	LM_CHECK(send_time_rfc(&test_peer, 0101, 123456789) == LM_PEER_QUEUED);
	LM_CHECK(clock_calls == 0);
	lm_peer_step(&test_peer);
	LM_CHECK(clock_calls == 1);
	LM_CHECK(guest_take(&test_peer, &ans));
	LM_CHECK(ans.opcode == 05);
	LM_CHECK(ans.nbytes == 4);
	LM_CHECK(ans.dst_index == 0101);
	LM_CHECK(ans.words[8] == 0x5678u && ans.words[9] == 0x1234u);
	LM_CHECK(answer(&ans) == 0x12345678u);
	LM_CHECK(!guest_take(&test_peer, &ans));
}

LM_TEST(peer_time_deterministic_answers_start_plus_whole_virtual_seconds)
{
	lm_peer_t *peer = peer_deterministic(true, START);
	peer_out_t ans;

	LM_CHECK(send_time_rfc(peer, 1, 2999999) == LM_PEER_QUEUED);
	LM_CHECK(send_time_rfc(peer, 2, 3000000) == LM_PEER_QUEUED);
	lm_peer_step(peer);
	LM_CHECK(guest_take(peer, &ans));
	LM_CHECK(ans.dst_index == 1 && answer(&ans) == (uint32_t)(START + 2u));
	LM_CHECK(guest_take(peer, &ans));
	LM_CHECK(ans.dst_index == 2 && answer(&ans) == (uint32_t)(START + 3u));
}

LM_TEST(peer_time_answer_wraps_at_32_bits)
{
	lm_peer_t *peer = peer_deterministic(true, UINT64_C(0xffffffff));
	peer_out_t ans;

	LM_CHECK(send_time_rfc(peer, 1, 1000000) == LM_PEER_QUEUED);
	lm_peer_step(peer);
	LM_CHECK(guest_take(peer, &ans));
	LM_CHECK(answer(&ans) == 0);
}

LM_TEST(peer_time_without_start_time_gives_no_answer)
{
	lm_peer_t *peer = peer_deterministic(false, 0);
	peer_out_t out;

	LM_CHECK(send_time_rfc(peer, 1, 5000000) == LM_PEER_QUEUED);
	lm_peer_step(peer);
	LM_CHECK(!guest_take(peer, &out));
}

LM_TEST(peer_time_is_answered_each_time_without_a_connection)
{
	static const char with_args[] = "TIME now";
	lm_peer_t *peer = peer_deterministic(true, START);
	guest_packet_t rfc = {.opcode = 01, .src_index = 3, .data = with_args, .nbytes = 8};
	peer_out_t outs[4];

	LM_CHECK(send_time_rfc(peer, 3, 0) == LM_PEER_QUEUED);
	LM_CHECK(send_time_rfc(peer, 3, 0) == LM_PEER_QUEUED);
	LM_CHECK(guest_send(peer, &rfc, 0) == LM_PEER_QUEUED);
	lm_peer_step(peer);
	LM_CHECK(guest_drain(peer, outs, 4) == 3);
	for (unsigned i = 0; i < 3; i++)
		LM_CHECK(outs[i].opcode == 05 && answer(&outs[i]) == (uint32_t)START);
	for (unsigned s = 0; s < LM_PEER_CONNECTIONS; s++)
		LM_CHECK(peer->conns[s].state == LM_PEER_CONN_FREE);
}

LM_TEST(peer_time_contact_name_must_match_exactly)
{
	static const char lower[] = "time";
	static const char longer[] = "TIMEX";
	lm_peer_t *peer = peer_deterministic(true, START);
	guest_packet_t a = {.opcode = 01, .src_index = 4, .data = lower, .nbytes = 4};
	guest_packet_t b = {.opcode = 01, .src_index = 5, .data = longer, .nbytes = 5};
	peer_out_t outs[2];

	LM_CHECK(guest_send(peer, &a, 0) == LM_PEER_QUEUED);
	LM_CHECK(guest_send(peer, &b, 0) == LM_PEER_QUEUED);
	lm_peer_step(peer);
	LM_CHECK(guest_drain(peer, outs, 2) == 2);
	LM_CHECK(outs[0].opcode == 03 && outs[1].opcode == 03);
}

LM_TEST(peer_init_accepts_its_own_configuration)
{
	lm_peer_t *peer = peer_deterministic(true, START);

	LM_CHECK(lm_peer_init(peer, &peer->config));
	LM_CHECK(peer->config.address == OZ_ADDRESS && peer->config.guest_address == GUEST_ADDRESS);
	LM_CHECK(peer->config.has_start_time && peer->config.start_time == START);
}
