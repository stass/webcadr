/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * `lm peer --chudp` (docs/chaosnet-peer.md section 9): the Chaosnet peer
 * behind a CHUDP socket on 127.0.0.1, for usim's udp backend.
 *
 * Data flow, one round (lm_chudp_front_round): each datagram waiting on
 * the socket, up to the peer's inbound queue, is checked by the framing
 * (lm_chudp_decode) and handed to lm_peer_receive, which applies the
 * packet's own checks; lm_peer_step consumes them; then every packet the
 * peer has to send is framed and sent, and reported taken only once the
 * socket accepted it. A refused datagram is counted and otherwise
 * ignored, as a network drops it; the guest retransmits.
 */

#ifndef LM_TOOLS_PEER_CHUDP_H
#define LM_TOOLS_PEER_CHUDP_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "../../src/host/chudp_socket.h"
#include "lm/chudp.h"
#include "lm/peer.h"

/* What the front end did with datagrams, since it started. */
typedef struct lm_chudp_counts {
	uint64_t queued;                       /* datagrams the peer queued */
	uint64_t refused[LM_CHUDP_STATUSES];   /* by the framing, by reason (refused[LM_CHUDP_OK] stays 0) */
	uint64_t foreign;                      /* from an address other than the connected one */
	uint64_t rejected;                     /* by the peer's packet checks (LM_PEER_REJECTED) */
	uint64_t full;                         /* the peer's inbound queue was full (LM_PEER_FULL) */
	uint64_t sent;                         /* packets the socket accepted */
	uint64_t unsent;                       /* sends the socket refused; the packet waits for the next round */
} lm_chudp_counts_t;

typedef struct lm_chudp_front {
	lm_peer_t *peer;
	lm_chudp_socket_t *socket;
	FILE *trace; /* NULL: no packet trace */
	lm_chudp_counts_t counts;
} lm_chudp_front_t;

/*
 * One round at virtual time vtime (microseconds since the front end
 * started): receive, step, send, as above. Never waits. False when the
 * socket failed or the peer offered a packet the framing refuses, which
 * the peer never does; a message is then on stderr.
 */
bool lm_chudp_front_round(lm_chudp_front_t *front, uint64_t vtime);

/* `lm peer ARGS`: argv[0] is the first argument after "peer". */
int lm_peer_main(int argc, char **argv);

#endif
