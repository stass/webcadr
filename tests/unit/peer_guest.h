/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * A hand-built guest for the peer's unit tests: it builds the packets the
 * guest's transmit service delivers and reads back what the peer offers,
 * checking that every offered packet is well formed (docs/chaosnet-peer.md
 * section 3.3).
 */

#ifndef LM_TEST_PEER_GUEST_H
#define LM_TEST_PEER_GUEST_H

#include <stdbool.h>
#include <stdint.h>

#include "lm/peer.h"

/* MIT-LISPM-1, the guest, and MIT-OZ, the peer (section 3.2). */
#define GUEST_ADDRESS 03050u
#define OZ_ADDRESS 03060u

/* A packet the peer offered, decoded. */
typedef struct peer_out {
	uint32_t opcode, nbytes;
	uint16_t dst_address, dst_index, src_address, src_index, number, ack;
	uint8_t data[LM_PEER_MAX_BYTES];
	uint32_t count;
	uint32_t words[LM_PEER_PACKET_WORDS];
} peer_out_t;

/* A guest packet as the transmit service delivers it. */
typedef struct guest_packet {
	uint32_t opcode;
	uint16_t dst_index, src_index, number, ack;
	const void *data;
	uint32_t nbytes;
} guest_packet_t;

/* The peer every test uses (static: it is about 1 MiB). */
extern lm_peer_t test_peer;

/* The configuration lm_peer_site_config() fills from GUEST_ADDRESS: MIT-OZ at zone 5. */
lm_peer_config_t peer_mit_config(void);

/* A deterministic peer with start time start, or none when has_start is false. */
lm_peer_t *peer_deterministic(bool has_start, uint64_t start);

/* An interactive peer whose time of day is always 0. */
lm_peer_t *peer_interactive(void);

/* Builds packet's words, from test_peer's guest to test_peer, with the trailer; returns the count. */
uint32_t guest_build(uint32_t *words, const guest_packet_t *packet);

/* Builds and queues packet at vtime. */
lm_peer_receive_t guest_send(lm_peer_t *peer, const guest_packet_t *packet, uint64_t vtime);

/* Takes the next offered packet, checking its layout; false when none waits. */
bool guest_take(lm_peer_t *peer, peer_out_t *out);

/* Takes every offered packet into outs (at most max); returns how many were offered. */
uint32_t guest_drain(lm_peer_t *peer, peer_out_t *outs, uint32_t max);

/*
 * Opens a FILE control connection from guest index gi: the RFC, the
 * peer's OPN and the guest's STS that acknowledges it with window 5.
 * Returns the peer's index.
 */
uint16_t guest_open_file(lm_peer_t *peer, uint16_t gi);

#endif
