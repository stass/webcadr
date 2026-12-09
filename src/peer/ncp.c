/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The peer's NCP (docs/chaosnet-peer.md section 3) and its TIME service
 * (section 4); lm/peer.h is the host's interface, ncp.h the FILE layer's.
 *
 * Data flow. lm_peer_receive() checks a guest packet and copies it into
 * the inbound queue. lm_peer_step() hands each queued packet to handle():
 * an RFC goes to contact(), which answers TIME, opens a FILE control
 * connection or refuses; any other packet goes to the connection its
 * destination index names, or gets a LOS; on a FILE data connection a
 * data packet goes on to the FILE layer (lm_peer_file_data), which writes
 * it to the file being downloaded. Everything the peer sends waits
 * in one of three places: the stateless ring (ANS, refusing CLS, LOS); a
 * connection's pending STS or repeated OPN, composed at delivery; or a
 * connection's outbound ring, with its retransmission range.
 * lm_peer_next() offers the one with the oldest stamp.
 *
 * Bounds, by construction:
 * - the inbound queue and the stateless ring refuse a packet when full;
 * - a connection's ring takes a packet only while it has a free slot
 *   (lm_peer_send), and a command is consumed only when the FILE layer
 *   finds slots for everything it produces (lm_peer_file_room), so the
 *   ring never overflows whatever the guest sends;
 * - a connection delivers only the first `window` packets of its ring,
 *   window at most LM_PEER_RING;
 * - every guest packet was checked against section 3.3 before it was
 *   queued, so a header field and the data, read only below the packet's
 *   byte count, lie inside the stored words.
 *
 * Packet numbers are 16 bits and compared modulo 2^16 (section 3.6): the
 * distance (uint16_t)(b - a) is "b follows a" when it is 1 to 077777.
 */

#include "ncp.h"

#include <stddef.h>

#include "lm/chaos_check.h"
#include "lm/site.h"

#define LOW_16 UINT32_C(0177777)
#define SLOT_BITS 0177u   /* an index's slot, bits 6-0 (section 3.5) */
#define REUSE_MASK 0777u  /* an index's reuse count, 9 bits */
#define HALF_RANGE 0100000u

/* A control connection numbers its OPN 1 (section 3.5). */
#define CONTROL_FIRST_NUMBER 1u

/* The guest's packets are sent at virtual times in microseconds. */
#define MICROSECONDS 1000000u

/* The smallest packet: the header and the three trailer words. */
#define MIN_WORDS (LM_PEER_HEADER_WORDS + LM_PEER_TRAILER_WORDS)

static const uint8_t NO_SERVER[] = "No server for this contact name";
static const uint8_t NO_CONNECTION[] = "No free connection";
static const uint8_t UNKNOWN_INDEX[] = "Unknown connection index";

#define TEXT(s) (s), (uint32_t)(sizeof(s) - 1u)

/* Whether ack covers packet number: number is at or before ack modulo 2^16. */
static bool
covers(uint16_t ack, uint16_t number)
{
	return (uint16_t)(ack - number) < HALF_RANGE;
}

/* The 1-based slot of conn. */
static uint32_t
slot_of(const lm_peer_t *peer, const lm_peer_conn_t *conn)
{
	return (uint32_t)(conn - peer->conns) + 1u;
}

/* The window the guest states in data word 1 of an OPN or STS, clamped to the ring (section 3.6). */
static uint32_t
stated_window(const lm_peer_header_t *h, uint32_t current)
{
	uint32_t w;

	if (h->nbytes < 4u)
		return current;
	w = h->data[1];
	return w > LM_PEER_RING ? LM_PEER_RING : w;
}

/*
 * Writes a packet: its header, then n data bytes (at most 488) two to a
 * word, the first in bits 7-0. The caller stamps it.
 */
static void
build(lm_peer_t *peer, lm_peer_packet_t *pkt, uint32_t opcode, uint16_t dst_index,
      uint16_t src_index, uint16_t number, uint16_t ack, const uint8_t *data, uint32_t n)
{
	uint32_t body = LM_PEER_HEADER_WORDS + (n + 1u) / 2u;

	pkt->words[0] = (uint16_t)(opcode << 8);
	pkt->words[1] = (uint16_t)n;
	pkt->words[2] = (uint16_t)peer->config.guest_address;
	pkt->words[3] = dst_index;
	pkt->words[4] = (uint16_t)peer->config.address;
	pkt->words[5] = src_index;
	pkt->words[6] = number;
	pkt->words[7] = ack;
	for (uint32_t i = LM_PEER_HEADER_WORDS; i < body; i++)
		pkt->words[i] = 0;
	for (uint32_t i = 0; i < n; i++)
		pkt->words[LM_PEER_HEADER_WORDS + i / 2u] |= (uint16_t)(data[i] << (8u * (i % 2u)));
	pkt->count = body;
}

/*
 * Queues an uncontrolled packet on the stateless ring. Dropped when the
 * ring is full: the guest retransmits what needs an answer, and a lost LOS
 * is sent again for the guest's next packet (section 10).
 */
static void
stateless(lm_peer_t *peer, uint32_t opcode, uint16_t dst_index, uint16_t src_index,
          uint16_t number, uint16_t ack, const uint8_t *data, uint32_t n)
{
	lm_peer_packet_t *pkt;

	if (peer->stateless_count == LM_PEER_STATELESS)
		return;
	pkt = &peer->stateless[(peer->stateless_head + peer->stateless_count) % LM_PEER_STATELESS];
	build(peer, pkt, opcode, dst_index, src_index, number, ack, data, n);
	pkt->stamp = peer->stamp++;
	peer->stateless_count++;
}

/* A stateless reply to the guest packet h from the peer's index src_index. */
static void
reply(lm_peer_t *peer, uint32_t opcode, const lm_peer_header_t *h, uint16_t src_index,
      uint16_t number, uint16_t ack, const uint8_t *data, uint32_t n)
{
	stateless(peer, opcode, h->src_index, src_index, number, ack, data, n);
}

/* Connections. */

/* Takes the lowest free slot for a connection of kind; NULL when all 16 are in use. */
static lm_peer_conn_t *
conn_alloc(lm_peer_t *peer, lm_peer_conn_kind_t kind)
{
	for (uint32_t s = 0; s < LM_PEER_CONNECTIONS; s++) {
		lm_peer_conn_t *c = &peer->conns[s];

		if (c->state != LM_PEER_CONN_FREE)
			continue;
		c->kind = kind;
		c->owner = 0;
		c->index = (uint16_t)(((peer->reuses[s] & REUSE_MASK) << 7) | (s + 1u));
		c->guest_index = 0;
		c->received = 0;
		c->next_number = 0;
		c->rfc_number = 0;
		c->window = 1; /* the guest's window until its OPN or STS states one */
		c->head = 0;
		c->count = 0;
		c->sent = 0;
		c->again_next = 0;
		c->again_end = 0;
		c->sts_pending = false;
		c->opn_pending = false;
		return c;
	}
	return NULL;
}

/* Frees conn's slot and raises the slot's reuse count, so a stale index never matches. */
static void
conn_free(lm_peer_t *peer, lm_peer_conn_t *conn)
{
	uint32_t s = slot_of(peer, conn) - 1u;

	lm_peer_file_closed(peer, conn);
	conn->state = LM_PEER_CONN_FREE;
	conn->count = 0;
	conn->sent = 0;
	conn->again_next = 0;
	conn->again_end = 0;
	conn->sts_pending = false;
	conn->opn_pending = false;
	peer->reuses[s] = (uint16_t)((peer->reuses[s] + 1u) & REUSE_MASK);
}

void
lm_peer_release(lm_peer_t *peer, lm_peer_conn_t *conn)
{
	peer->out_source = LM_PEER_SOURCE_NONE;
	if (conn->state == LM_PEER_CONN_FREE)
		return;
	if (conn->kind == LM_PEER_CONN_CONTROL)
		for (uint32_t s = 0; s < LM_PEER_CONNECTIONS; s++) {
			lm_peer_conn_t *d = &peer->conns[s];

			if (d->state != LM_PEER_CONN_FREE && d->kind == LM_PEER_CONN_DATA &&
			    d->owner == slot_of(peer, conn))
				conn_free(peer, d);
		}
	conn_free(peer, conn);
}

void
lm_peer_lose(lm_peer_t *peer, lm_peer_conn_t *conn, const uint8_t *reason, uint32_t n)
{
	peer->out_source = LM_PEER_SOURCE_NONE;
	if (conn->state == LM_PEER_CONN_OPEN && n <= LM_PEER_MAX_BYTES)
		stateless(peer, LM_PEER_OP_LOS, conn->guest_index, conn->index, 0, conn->received, reason,
		          n);
	lm_peer_release(peer, conn);
}

/* Records that the guest was heard on conn: its control connection becomes the most recently active. */
static void
touch(lm_peer_t *peer, lm_peer_conn_t *conn)
{
	lm_peer_conn_t *control = conn->kind == LM_PEER_CONN_DATA ? &peer->conns[conn->owner - 1u] : conn;

	control->active = peer->activity++;
}

/*
 * Frees the least recently active control connection other than keep,
 * with the data connections it owns, for a connection that finds every
 * slot in use (section 3.7). The guest has forgotten it, or learns of the
 * loss from the LOS its next packet to it meets. Nothing is freed when
 * keep is the only control connection.
 */
static void
evict(lm_peer_t *peer, const lm_peer_conn_t *keep)
{
	lm_peer_conn_t *oldest = NULL;

	for (uint32_t s = 0; s < LM_PEER_CONNECTIONS; s++) {
		lm_peer_conn_t *c = &peer->conns[s];

		if (c != keep && c->state != LM_PEER_CONN_FREE && c->kind == LM_PEER_CONN_CONTROL &&
		    (oldest == NULL || c->active < oldest->active))
			oldest = c;
	}
	if (oldest != NULL)
		lm_peer_release(peer, oldest);
}

/* A slot for a connection of kind, evicting for it when every slot is in use (section 3.7). */
static lm_peer_conn_t *
conn_take(lm_peer_t *peer, lm_peer_conn_kind_t kind, const lm_peer_conn_t *keep)
{
	lm_peer_conn_t *c = conn_alloc(peer, kind);

	if (c != NULL)
		return c;
	evict(peer, keep);
	return conn_alloc(peer, kind);
}

bool
lm_peer_send(lm_peer_t *peer, lm_peer_conn_t *conn, uint32_t opcode, const uint8_t *data,
             uint32_t n)
{
	lm_peer_packet_t *pkt;

	peer->out_source = LM_PEER_SOURCE_NONE;
	if (conn->state == LM_PEER_CONN_FREE || n > LM_PEER_MAX_BYTES || lm_peer_ring_free(conn) == 0)
		return false;
	pkt = &conn->ring[(conn->head + conn->count) % LM_PEER_RING];
	/* The destination index and acknowledgement are written at delivery (compose_ring). */
	build(peer, pkt, opcode, 0, conn->index, conn->next_number, 0, data, n);
	pkt->stamp = peer->stamp++;
	conn->next_number = (uint16_t)(conn->next_number + 1u);
	conn->count++;
	return true;
}

lm_peer_conn_t *
lm_peer_open_data(lm_peer_t *peer, lm_peer_conn_t *control, const uint8_t *contact, uint32_t n)
{
	lm_peer_conn_t *c;

	peer->out_source = LM_PEER_SOURCE_NONE;
	if (control->state != LM_PEER_CONN_OPEN || control->kind != LM_PEER_CONN_CONTROL || n == 0 ||
	    n > LM_PEER_MAX_BYTES)
		return NULL;
	c = conn_take(peer, LM_PEER_CONN_DATA, control);
	if (c == NULL)
		return NULL;
	c->state = LM_PEER_CONN_RFC_SENT;
	c->owner = slot_of(peer, control);
	/* Numbered 0 into an empty ring: it cannot fail. */
	(void)lm_peer_send(peer, c, LM_PEER_OP_RFC, contact, n);
	return c;
}

/* The connection h's destination index names, or NULL (section 3.7). */
static lm_peer_conn_t *
conn_find(lm_peer_t *peer, const lm_peer_header_t *h)
{
	uint32_t slot = h->dst_index & SLOT_BITS;
	lm_peer_conn_t *c;

	if (slot < 1u || slot > LM_PEER_CONNECTIONS)
		return NULL;
	c = &peer->conns[slot - 1u];
	if (c->state == LM_PEER_CONN_FREE || c->index != h->dst_index)
		return NULL;
	/* Before its OPN a data connection has no guest index to match. */
	if (c->state == LM_PEER_CONN_OPEN && c->guest_index != h->src_index)
		return NULL;
	return c;
}

/* Marks an STS due on conn; one pending STS stands for any number (section 10). */
static void
sts_due(lm_peer_t *peer, lm_peer_conn_t *conn)
{
	if (conn->sts_pending)
		return;
	conn->sts_pending = true;
	conn->sts_stamp = peer->stamp++;
}

/*
 * Marks ring positions 0 to end - 1, sent already, for delivery again,
 * oldest first. They keep the oldest one's place in the delivery order,
 * ahead of packets queued after it and not sent yet.
 */
static void
retransmit(lm_peer_conn_t *conn, uint32_t end)
{
	if (end == 0)
		return;
	conn->again_next = 0;
	conn->again_end = end;
	conn->again_stamp = conn->ring[conn->head].stamp;
}

/*
 * Drops every packet of conn's ring that ack covers, oldest first
 * (section 3.6). Only packets the guest has been sent can be covered: an
 * acknowledgement of a number the peer has not sent yet is not believed.
 */
static void
acknowledge(lm_peer_conn_t *conn, uint16_t ack)
{
	while (conn->sent > 0 && covers(ack, conn->ring[conn->head].words[6])) {
		conn->head = (conn->head + 1u) % LM_PEER_RING;
		conn->count--;
		conn->sent--;
		/* The retransmission's positions move down with the ring. */
		if (conn->again_end > 0) {
			conn->again_next -= conn->again_next > 0 ? 1u : 0u;
			conn->again_end--;
			if (conn->again_next >= conn->again_end)
				conn->again_next = conn->again_end = 0;
		}
	}
}

/*
 * A LOS for a packet whose destination index is no connection of the
 * peer (section 3.7). The guest moves its connection, the packet's source
 * index, to its lost state; a connection of the peer to that guest index
 * is lost with it, and released with everything it owns.
 */
static void
lose_unknown(lm_peer_t *peer, const lm_peer_header_t *h)
{
	reply(peer, LM_PEER_OP_LOS, h, h->dst_index, 0, h->number, TEXT(UNKNOWN_INDEX));
	for (uint32_t s = 0; s < LM_PEER_CONNECTIONS; s++) {
		lm_peer_conn_t *c = &peer->conns[s];

		if (c->state == LM_PEER_CONN_OPEN && c->guest_index == h->src_index)
			lm_peer_release(peer, c);
	}
}

/* Opening (section 3.5). */

bool
lm_peer_time_of_day(const lm_peer_t *peer, uint64_t vtime, uint64_t *seconds)
{
	const lm_peer_config_t *config = &peer->config;

	if (config->time_mode == LM_PEER_TIME_INTERACTIVE)
		*seconds = config->time_of_day(config->context);
	else if (config->has_start_time)
		*seconds = config->start_time + vtime / MICROSECONDS;
	else
		return false;
	return true;
}

/* TIME: the ANS of section 4, or nothing without a time to give. */
static void
time_request(lm_peer_t *peer, const lm_peer_header_t *h, uint64_t vtime)
{
	uint64_t now;
	uint32_t seconds;
	uint8_t data[4];

	if (!lm_peer_time_of_day(peer, vtime, &now))
		return;
	seconds = (uint32_t)now;
	/* Low half first, each half's low byte first (section 3.3). */
	data[0] = (uint8_t)seconds;
	data[1] = (uint8_t)(seconds >> 8);
	data[2] = (uint8_t)(seconds >> 16);
	data[3] = (uint8_t)(seconds >> 24);
	reply(peer, LM_PEER_OP_ANS, h, 0, 0, h->number, data, sizeof(data));
}

/* An OPN's data: the RFC's packet number, then the peer's window. */
static void
opn_data(uint8_t data[4], uint16_t rfc_number)
{
	data[0] = (uint8_t)rfc_number;
	data[1] = (uint8_t)(rfc_number >> 8);
	data[2] = (uint8_t)LM_PEER_WINDOW;
	data[3] = 0;
}

/*
 * FILE 1: a control connection and its OPN, numbered 1 and acknowledging
 * the RFC. A repeated RFC, from the guest index of a control connection
 * the peer has, gets that connection's OPN again. When no slot is free
 * the least recently active control connection is evicted; every data
 * connection has a control connection, so a full table always holds one.
 */
static void
file_request(lm_peer_t *peer, const lm_peer_header_t *h)
{
	uint8_t data[4];
	lm_peer_conn_t *c;

	for (uint32_t s = 0; s < LM_PEER_CONNECTIONS; s++) {
		c = &peer->conns[s];
		if (c->state == LM_PEER_CONN_OPEN && c->kind == LM_PEER_CONN_CONTROL &&
		    c->guest_index == h->src_index) {
			/* Pending on the connection: composed with R at delivery, gone with it. */
			if (!c->opn_pending) {
				c->opn_pending = true;
				c->opn_stamp = peer->stamp++;
			}
			touch(peer, c);
			return;
		}
	}
	c = conn_take(peer, LM_PEER_CONN_CONTROL, NULL);
	if (c == NULL) {
		reply(peer, LM_PEER_OP_CLS, h, 0, 0, h->number, TEXT(NO_CONNECTION));
		return;
	}
	c->state = LM_PEER_CONN_OPEN;
	c->guest_index = h->src_index;
	c->received = h->number;
	c->rfc_number = h->number;
	c->next_number = CONTROL_FIRST_NUMBER;
	touch(peer, c);
	opn_data(data, h->number);
	(void)lm_peer_send(peer, c, LM_PEER_OP_OPN, data, 4); /* the first packet of an empty ring */
}

/* Whether the contact name, the data up to the first space, is name with arguments args. */
static bool
contact_is(const lm_peer_header_t *h, const char *name, const char *args)
{
	uint32_t i = 0;

	for (; name[i] != '\0'; i++)
		if (i >= h->nbytes || lm_peer_data_byte(h->data, i) != (uint8_t)name[i])
			return false;
	if (args == NULL)
		return i == h->nbytes || lm_peer_data_byte(h->data, i) == ' ';
	if (i == h->nbytes || lm_peer_data_byte(h->data, i) != ' ')
		return false;
	i++;
	for (uint32_t j = 0; args[j] != '\0'; i++, j++)
		if (i >= h->nbytes || lm_peer_data_byte(h->data, i) != (uint8_t)args[j])
			return false;
	return i == h->nbytes;
}

/* The guest's RFC: dispatched by contact name (section 3.5). */
static void
contact(lm_peer_t *peer, const lm_peer_header_t *h, uint64_t vtime)
{
	if (contact_is(h, "TIME", NULL))
		time_request(peer, h, vtime);
	else if (contact_is(h, "FILE", "1"))
		file_request(peer, h);
	else
		reply(peer, LM_PEER_OP_CLS, h, 0, 0, h->number, TEXT(NO_SERVER));
}

/* Receiving on a connection (section 3.6). */

/* The guest's OPN answering the peer's RFC: the connection opens and an STS acknowledges it. */
static void
accept_opn(lm_peer_t *peer, lm_peer_conn_t *conn, const lm_peer_header_t *h)
{
	conn->state = LM_PEER_CONN_OPEN;
	conn->guest_index = h->src_index;
	conn->received = h->number;
	conn->window = stated_window(h, conn->window);
	acknowledge(conn, h->ack);
	sts_due(peer, conn);
}

/*
 * A controlled packet on an open connection. R + 1 is consumed when
 * everything it produces has a slot; at or before R it is a duplicate and
 * gets an STS; beyond R + 1 it is dropped and the guest retransmits.
 */
static void
controlled(lm_peer_t *peer, lm_peer_conn_t *conn, const lm_peer_header_t *h)
{
	uint16_t ahead = (uint16_t)(h->number - conn->received);
	bool command = conn->kind == LM_PEER_CONN_CONTROL && h->opcode == LM_PEER_OP_DAT;

	if (ahead == 0 || ahead >= HALF_RANGE) {
		sts_due(peer, conn);
		return;
	}
	if (ahead != 1u)
		return;
	if (command && !lm_peer_file_room(peer, conn, h))
		return;
	conn->received = h->number;
	sts_due(peer, conn);
	if (command)
		lm_peer_file_command(peer, conn, h);
	else if (conn->kind == LM_PEER_CONN_DATA)
		lm_peer_file_data(peer, conn, h);
}

/* The opcodes the peer takes on a connection (section 3.4); every other one is dropped. */
static bool
taken_on_connection(uint32_t opcode)
{
	switch (opcode) {
	case LM_PEER_OP_OPN:
	case LM_PEER_OP_CLS:
	case LM_PEER_OP_SNS:
	case LM_PEER_OP_STS:
	case LM_PEER_OP_LOS:
	case LM_PEER_OP_EOF:
		return true;
	default:
		return opcode >= LM_PEER_OP_DAT;
	}
}

/* One checked guest packet. */
static void
handle(lm_peer_t *peer, const lm_peer_inbound_t *in)
{
	lm_peer_header_t h = {
		.opcode = in->words[0] >> 8,
		.nbytes = in->words[1] & 07777u,
		.dst_address = in->words[2],
		.dst_index = in->words[3],
		.src_address = in->words[4],
		.src_index = in->words[5],
		.number = in->words[6],
		.ack = in->words[7],
		.data = &in->words[LM_PEER_HEADER_WORDS],
		.vtime = in->vtime,
	};
	lm_peer_conn_t *c;

	if (h.opcode == LM_PEER_OP_RFC) {
		contact(peer, &h, in->vtime);
		return;
	}
	if (!taken_on_connection(h.opcode))
		return;
	c = conn_find(peer, &h);
	if (c == NULL) {
		/* CLS and LOS for no connection are dropped; the rest get a LOS (section 3.7). */
		if (h.opcode != LM_PEER_OP_CLS && h.opcode != LM_PEER_OP_LOS)
			lose_unknown(peer, &h);
		return;
	}
	touch(peer, c);
	if (h.opcode == LM_PEER_OP_CLS || h.opcode == LM_PEER_OP_LOS) {
		lm_peer_release(peer, c);
		return;
	}
	if (c->state == LM_PEER_CONN_RFC_SENT) {
		/* Only an OPN answering an RFC the guest has been sent opens the connection. */
		if (h.opcode == LM_PEER_OP_OPN && c->sent > 0)
			accept_opn(peer, c, &h);
		return;
	}
	acknowledge(c, h.ack);
	switch (h.opcode) {
	case LM_PEER_OP_STS:
		c->window = stated_window(&h, c->window);
		break;
	case LM_PEER_OP_SNS:
		/* Every unacknowledged packet sent again, oldest first, and an STS. */
		retransmit(c, c->sent);
		sts_due(peer, c);
		break;
	case LM_PEER_OP_OPN:
		/* The guest's OPN again: its STS was lost. */
		sts_due(peer, c);
		break;
	default:
		controlled(peer, c, &h);
		break;
	}
}

/* The host's interface (lm/peer.h). */

/*
 * Whether a sink's configuration is usable: every callback, a start time
 * under deterministic time (the replies' dates come from it), and each
 * limit from 1 to section 10's value.
 */
static bool
downloads_valid(const lm_peer_config_t *config)
{
	const lm_sink_t *sink = config->sink;
	lm_peer_download_limits_t max = LM_PEER_DOWNLOAD_LIMITS, l = config->limits;

	return sink->begin != NULL && sink->append != NULL && sink->finish != NULL &&
	       sink->discard != NULL &&
	       (config->time_mode == LM_PEER_TIME_INTERACTIVE || config->has_start_time) &&
	       l.file_bytes >= 1u && l.file_bytes <= max.file_bytes && l.open_bytes >= 1u &&
	       l.open_bytes <= max.open_bytes && l.session_files >= 1u &&
	       l.session_files <= max.session_files && l.session_bytes >= 1u &&
	       l.session_bytes <= max.session_bytes;
}

/*
 * Whether config's addresses and zone are a site's: the guest at its
 * host's address, the peer at its server's, dates at its zone, as
 * lm_peer_site_config() fills them. The table holds only nonzero 16-bit
 * addresses and a server apart from its host (tools/gen-sites).
 */
static bool
site_config(const lm_peer_config_t *config)
{
	const lm_site_t *site = lm_site_find_host_address(config->guest_address);

	return site != NULL && config->address == lm_site_server_address(site) &&
	       config->zone == lm_site_zone(site);
}

bool
lm_peer_init(lm_peer_t *peer, const lm_peer_config_t *config_in)
{
	lm_peer_config_t local;
	const lm_peer_config_t *config = &local;

	if (peer == NULL || config_in == NULL)
		return false;
	/* A copy: config_in may be peer's own configuration, which the clearing below erases. */
	local = *config_in;
	if (!site_config(config))
		return false;
	switch (config->time_mode) {
	case LM_PEER_TIME_INTERACTIVE:
		if (config->time_of_day == NULL || config->has_start_time)
			return false;
		break;
	case LM_PEER_TIME_DETERMINISTIC:
		if (config->time_of_day != NULL)
			return false;
		break;
	default:
		return false;
	}
	if (config->sink != NULL && !downloads_valid(config))
		return false;
	/*
	 * In place: a compound literal of the peer's size would be built on
	 * the stack. The core has no string.h; the builtin becomes memory.fill
	 * in Wasm.
	 */
	__builtin_memset(peer, 0, sizeof(*peer));
	peer->config = local;
	return true;
}

const lm_site_t *
lm_peer_site_config(lm_peer_config_t *config, uint32_t interface_address)
{
	const lm_site_t *site = lm_site_find_host_address(interface_address);

	if (config == NULL || site == NULL)
		return NULL;
	config->address = lm_site_server_address(site);
	config->guest_address = interface_address;
	config->zone = lm_site_zone(site);
	return site;
}

lm_peer_receive_t
lm_peer_receive(lm_peer_t *peer, const uint32_t *words, uint32_t count, uint64_t vtime)
{
	lm_peer_inbound_t *in;
	uint32_t n, body;

	peer->out_source = LM_PEER_SOURCE_NONE;
	if (words == NULL || count < MIN_WORDS || count > LM_PEER_PACKET_WORDS)
		return LM_PEER_REJECTED;
	for (uint32_t i = 0; i < count; i++)
		if (words[i] > LOW_16)
			return LM_PEER_REJECTED;
	n = words[1] & 07777u;
	body = LM_PEER_HEADER_WORDS + (n + 1u) / 2u;
	if (n > LM_PEER_MAX_BYTES || count != body + LM_PEER_TRAILER_WORDS ||
	    (words[0] & 0377u) != 0 || words[body] != peer->config.address ||
	    words[2] != peer->config.address || words[4] != peer->config.guest_address)
		return LM_PEER_REJECTED;
	if (peer->inbound_count == LM_PEER_INBOUND)
		return LM_PEER_FULL;
	in = &peer->inbound[(peer->inbound_head + peer->inbound_count) % LM_PEER_INBOUND];
	for (uint32_t i = 0; i < count; i++)
		in->words[i] = (uint16_t)words[i];
	in->count = count;
	in->vtime = vtime;
	peer->inbound_count++;
	return LM_PEER_QUEUED;
}

void
lm_peer_step(lm_peer_t *peer)
{
	peer->out_source = LM_PEER_SOURCE_NONE;
	while (peer->inbound_count > 0) {
		const lm_peer_inbound_t *in = &peer->inbound[peer->inbound_head];

		/* Popped first: handle() reads the entry, and nothing queues behind it during the step. */
		peer->inbound_head = (peer->inbound_head + 1u) % LM_PEER_INBOUND;
		peer->inbound_count--;
		handle(peer, in);
	}
	lm_peer_file_pump(peer);
}

void
lm_peer_resend(lm_peer_t *peer)
{
	peer->out_source = LM_PEER_SOURCE_NONE;
	for (uint32_t s = 0; s < LM_PEER_CONNECTIONS; s++) {
		lm_peer_conn_t *c = &peer->conns[s];

		if (c->state != LM_PEER_CONN_FREE && c->again_end == 0)
			retransmit(c, c->sent > 0 ? 1u : 0u);
	}
}

/* Delivery. */

/* Copies pkt into the offered words, acknowledging ack, and adds the trailer (section 3.3). */
static void
compose(lm_peer_t *peer, const lm_peer_packet_t *pkt, uint16_t ack)
{
	uint32_t body = pkt->count;

	for (uint32_t i = 0; i < body; i++)
		peer->out[i] = pkt->words[i];
	peer->out[7] = ack;
	peer->out[body] = peer->config.guest_address; /* hardware destination */
	peer->out[body + 1u] = peer->config.address;  /* source */
	peer->out[body + 2u] = lm_chaos_check_word(peer->out, body + 1u);
	peer->out_count = body + LM_PEER_TRAILER_WORDS;
}

/*
 * A ring packet as delivered: every packet goes to the guest's index and
 * acknowledges R, both as they are at delivery, so a packet queued before
 * the guest's OPN still reaches the connection. The peer's RFC is the
 * exception: it goes to index 0, and its acknowledgement field carries
 * the peer's window (section 3.5).
 */
static void
compose_ring(lm_peer_t *peer, const lm_peer_conn_t *conn, const lm_peer_packet_t *pkt)
{
	bool rfc = (pkt->words[0] >> 8) == LM_PEER_OP_RFC;

	compose(peer, pkt, rfc ? (uint16_t)LM_PEER_WINDOW : conn->received);
	peer->out[3] = rfc ? 0 : conn->guest_index;
	peer->out[peer->out_count - 1u] = lm_chaos_check_word(peer->out, peer->out_count - 2u);
}

/* An STS: the receipt R and the peer's window (section 3.6). */
static void
compose_sts(lm_peer_t *peer, const lm_peer_conn_t *conn)
{
	lm_peer_packet_t sts;
	uint8_t data[4] = {
		(uint8_t)conn->received, (uint8_t)(conn->received >> 8), (uint8_t)LM_PEER_WINDOW, 0,
	};

	/* The guest ignores an STS's number; it carries the last number the peer assigned. */
	build(peer, &sts, LM_PEER_OP_STS, conn->guest_index, conn->index,
	      (uint16_t)(conn->next_number - 1u), conn->received, data, 4);
	compose(peer, &sts, conn->received);
}

/* A control connection's OPN again: number 1, acknowledging R (section 3.5). */
static void
compose_opn(lm_peer_t *peer, const lm_peer_conn_t *conn)
{
	lm_peer_packet_t opn;
	uint8_t data[4];

	opn_data(data, conn->rfc_number);
	build(peer, &opn, LM_PEER_OP_OPN, conn->guest_index, conn->index, CONTROL_FIRST_NUMBER,
	      conn->received, data, 4);
	compose(peer, &opn, conn->received);
}

/* The ring packet conn may deliver next, or NULL: undelivered and inside the guest's window. */
static const lm_peer_packet_t *
ring_next(const lm_peer_conn_t *conn)
{
	if (conn->sent >= conn->count || conn->sent >= conn->window)
		return NULL;
	return &conn->ring[(conn->head + conn->sent) % LM_PEER_RING];
}

/* Keeps the candidate with the older stamp. */
static void
consider(lm_peer_t *peer, uint64_t *best, lm_peer_source_t source, uint32_t conn, uint64_t stamp)
{
	if (peer->out_source != LM_PEER_SOURCE_NONE && stamp >= *best)
		return;
	*best = stamp;
	peer->out_source = source;
	peer->out_conn = conn;
}

const uint32_t *
lm_peer_next(lm_peer_t *peer, uint32_t *count)
{
	uint64_t best = 0;
	const lm_peer_conn_t *c;

	peer->out_source = LM_PEER_SOURCE_NONE;
	if (peer->stateless_count > 0)
		consider(peer, &best, LM_PEER_SOURCE_STATELESS, 0,
		         peer->stateless[peer->stateless_head].stamp);
	for (uint32_t s = 0; s < LM_PEER_CONNECTIONS; s++) {
		const lm_peer_packet_t *pkt;

		c = &peer->conns[s];
		if (c->state == LM_PEER_CONN_FREE)
			continue;
		if (c->sts_pending)
			consider(peer, &best, LM_PEER_SOURCE_STS, s, c->sts_stamp);
		if (c->opn_pending)
			consider(peer, &best, LM_PEER_SOURCE_OPN, s, c->opn_stamp);
		if (c->again_end > 0)
			consider(peer, &best, LM_PEER_SOURCE_AGAIN, s, c->again_stamp);
		pkt = ring_next(c);
		if (pkt != NULL)
			consider(peer, &best, LM_PEER_SOURCE_RING, s, pkt->stamp);
	}
	c = &peer->conns[peer->out_conn];
	switch (peer->out_source) {
	case LM_PEER_SOURCE_NONE:
		*count = 0;
		return NULL;
	case LM_PEER_SOURCE_STATELESS: {
		const lm_peer_packet_t *pkt = &peer->stateless[peer->stateless_head];

		compose(peer, pkt, pkt->words[7]);
		break;
	}
	case LM_PEER_SOURCE_STS:
		compose_sts(peer, c);
		break;
	case LM_PEER_SOURCE_OPN:
		compose_opn(peer, c);
		break;
	case LM_PEER_SOURCE_AGAIN:
		compose_ring(peer, c, &c->ring[(c->head + c->again_next) % LM_PEER_RING]);
		break;
	case LM_PEER_SOURCE_RING:
		compose_ring(peer, c, ring_next(c));
		break;
	}
	*count = peer->out_count;
	return peer->out;
}

bool
lm_peer_taken(lm_peer_t *peer)
{
	lm_peer_conn_t *c = &peer->conns[peer->out_conn];

	switch (peer->out_source) {
	case LM_PEER_SOURCE_NONE:
		return false;
	case LM_PEER_SOURCE_STATELESS:
		peer->stateless_head = (peer->stateless_head + 1u) % LM_PEER_STATELESS;
		peer->stateless_count--;
		break;
	case LM_PEER_SOURCE_STS:
		c->sts_pending = false;
		break;
	case LM_PEER_SOURCE_OPN:
		c->opn_pending = false;
		break;
	case LM_PEER_SOURCE_AGAIN:
		if (++c->again_next == c->again_end)
			c->again_next = c->again_end = 0;
		break;
	case LM_PEER_SOURCE_RING:
		c->sent++;
		break;
	}
	peer->out_source = LM_PEER_SOURCE_NONE;
	return true;
}

bool
lm_peer_mount(lm_peer_t *peer, lm_peer_mount_t mount, const lm_store_t *store)
{
	peer->out_source = LM_PEER_SOURCE_NONE;
	if (store == NULL || (uint32_t)mount >= LM_PEER_MOUNTS || peer->mounts[mount] != NULL)
		return false;
	/* A pending answer depends on the host's timing, which a deterministic run must not see. */
	if (store->can_pend && peer->config.time_mode == LM_PEER_TIME_DETERMINISTIC)
		return false;
	peer->mounts[mount] = store;
	return true;
}
