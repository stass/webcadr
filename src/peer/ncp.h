/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The peer's NCP as the FILE layer sees it (docs/chaosnet-peer.md
 * sections 3 and 5): the opcodes, a checked packet's header, the services
 * the NCP offers for sending on a connection, and the FILE layer's entry
 * points, which the NCP calls.
 */

#ifndef LM_PEER_NCP_H
#define LM_PEER_NCP_H

#include <stdbool.h>
#include <stdint.h>

#include "lm/peer.h"

/* Opcodes, octal (section 3.4). */
#define LM_PEER_OP_RFC 01u
#define LM_PEER_OP_OPN 02u
#define LM_PEER_OP_CLS 03u
#define LM_PEER_OP_FWD 04u
#define LM_PEER_OP_ANS 05u
#define LM_PEER_OP_SNS 06u
#define LM_PEER_OP_STS 07u
#define LM_PEER_OP_RUT 010u
#define LM_PEER_OP_LOS 011u
#define LM_PEER_OP_LSN 012u
#define LM_PEER_OP_MNT 013u
#define LM_PEER_OP_EOF 014u
#define LM_PEER_OP_UNC 015u
#define LM_PEER_OP_BRD 016u
#define LM_PEER_OP_DAT 0200u   /* character data, commands and replies */
#define LM_PEER_OP_MARK 0201u  /* synchronous mark */
#define LM_PEER_OP_BINARY 0300u

/* The peer's own receive window, the file protocol's control window (section 3.6). */
#define LM_PEER_WINDOW 5u

/*
 * A guest packet that passed lm_peer_receive()'s checks: its header
 * fields and its data, n bytes packed two to a word, the first in bits
 * 7-0. data points into the inbound queue and is valid during the call
 * that receives it.
 */
typedef struct lm_peer_header {
	uint32_t opcode;
	uint32_t nbytes;
	uint16_t dst_address, dst_index;
	uint16_t src_address, src_index;
	uint16_t number, ack;
	const uint16_t *data;
	uint64_t vtime; /* when the guest sent it, in microseconds */
} lm_peer_header_t;

/* Byte i of a packet's data; i must be below its byte count. */
static inline uint8_t
lm_peer_data_byte(const uint16_t *data, uint32_t i)
{
	return (uint8_t)(data[i / 2u] >> (8u * (i % 2u)));
}

/* Free outbound slots on conn: a packet can be sent only while this is nonzero. */
static inline uint32_t
lm_peer_ring_free(const lm_peer_conn_t *conn)
{
	return LM_PEER_RING - conn->count;
}

/*
 * Sends a controlled packet of opcode and n data bytes on conn (OPEN or
 * RFC_SENT): it is numbered, kept in the ring until acknowledged and
 * delivered as the guest's window allows. False, with nothing sent, when
 * the ring is full or n is over 488.
 */
bool lm_peer_send(lm_peer_t *peer, lm_peer_conn_t *conn, uint32_t opcode, const uint8_t *data,
                  uint32_t n);

/*
 * Opens a data connection owned by the control connection control: an
 * RFC numbered 0 to the guest's contact (n bytes, at most 488), with the
 * peer's window in its acknowledgement field (section 3.5). When every
 * slot is in use it evicts the least recently active other control
 * connection (section 3.7). NULL when there is none to evict, or n is out
 * of range.
 */
lm_peer_conn_t *lm_peer_open_data(lm_peer_t *peer, lm_peer_conn_t *control, const uint8_t *contact,
                                  uint32_t n);

/*
 * Sends a LOS with reason (n bytes, at most 488) from conn to the guest,
 * when conn is open, on the stateless ring, then releases conn as
 * lm_peer_release() does. A LOS the full ring drops is sent again for the
 * guest's next packet to the released index (section 3.7).
 */
void lm_peer_lose(lm_peer_t *peer, lm_peer_conn_t *conn, const uint8_t *reason, uint32_t n);

/* Releases conn and, for a control connection, the data connections it owns, sending nothing. */
void lm_peer_release(lm_peer_t *peer, lm_peer_conn_t *conn);

/*
 * The peer's time of day for a packet sent at vtime, in seconds since
 * 1900-01-01 GMT: the host's clock under interactive time, else the start
 * time plus the virtual seconds elapsed (section 4). A deterministic peer
 * without a start time has none: false.
 */
bool lm_peer_time_of_day(const lm_peer_t *peer, uint64_t vtime, uint64_t *seconds);

/* The FILE layer (file.c). */

/*
 * Whether consuming packet, the next in order on the control connection
 * control, finds a slot for everything it can produce (section 3.6).
 */
bool lm_peer_file_room(const lm_peer_t *peer, const lm_peer_conn_t *control,
                       const lm_peer_header_t *packet);

/* Consumes one command, a DAT packet in order on control (section 5.1). */
void lm_peer_file_command(lm_peer_t *peer, lm_peer_conn_t *control, const lm_peer_header_t *packet);

/*
 * Consumes one controlled packet, the next in order on the data
 * connection conn, for its output file (section 5.6). It may lose conn.
 */
void lm_peer_file_data(lm_peer_t *peer, lm_peer_conn_t *conn, const lm_peer_header_t *packet);

/*
 * conn is being freed (by the guest's CLS or LOS, or with its control
 * connection): the FILE layer drops whatever it holds on it. Nothing may
 * be sent on conn.
 */
void lm_peer_file_closed(lm_peer_t *peer, lm_peer_conn_t *conn);

/*
 * Called at the end of each lm_peer_step(), after the guest's
 * acknowledgements and windows have been applied: the FILE layer
 * generates what the open windows now allow (section 3.6).
 */
void lm_peer_file_pump(lm_peer_t *peer);

#endif
