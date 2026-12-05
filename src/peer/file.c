/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The FILE layer's entry points (src/peer/ncp.h). The command subset of
 * docs/chaosnet-peer.md section 5 is not implemented (TODO.md): a command
 * is consumed, and so acknowledged, but gets no reply. Its slot rule is
 * the one every command needs, one slot on the control connection for
 * its reply. It holds nothing on a connection and has nothing to stream.
 */

#include "ncp.h"

bool
lm_peer_file_room(const lm_peer_t *peer, const lm_peer_conn_t *control,
                  const lm_peer_header_t *packet)
{
	(void)peer;
	(void)packet;
	return lm_peer_ring_free(control) >= 1u;
}

void
lm_peer_file_command(lm_peer_t *peer, lm_peer_conn_t *control, const lm_peer_header_t *packet)
{
	(void)peer;
	(void)control;
	(void)packet;
}

void
lm_peer_file_closed(lm_peer_t *peer, lm_peer_conn_t *conn)
{
	(void)peer;
	(void)conn;
}

void
lm_peer_file_pump(lm_peer_t *peer)
{
	(void)peer;
}
