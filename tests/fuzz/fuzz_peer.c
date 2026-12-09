/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * libFuzzer target for the Chaosnet peer's NCP (docs/chaosnet-peer.md
 * sections 3, 4 and 11). The first byte picks the time mode; the rest is
 * a sequence of operations: a guest packet (well formed, or with one
 * field corrupted), a step, deliveries, a resend, and the FILE layer's
 * calls (a data connection, a packet sent on a connection), FILE commands
 * (section 5) on a control connection over a small in-memory pack, among
 * them OPEN WRITE, CLOSE and DELETE on /download/ files, DIRECTORY and
 * COMPLETE over names at three depths, data on a data
 * connection, and the guest's OPN, STS, SNS, EOF and CLS on a live
 * connection. An in-memory sink holds what the guest writes and checks
 * the peer's file lengths and limits against it. After every
 * operation the target checks the peer's bounds and FILE state, and it
 * checks every packet the peer offers against section 3.3. Any violation
 * traps.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "../../src/peer/ncp.h"
#include "lm/pack.h"
#include "lm/sha256.h"
#include "lm/peer.h"
#include "lm/sink.h"
#include "lm/store.h"
#include "lm/upload.h"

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

/* The pack the FILE commands read: whole paths in the store's order, each file's bytes. */
typedef struct pack_file {
	const char *name;
	const char *data;
	uint32_t length;
} pack_file_t;

#define BIG_LENGTH 1500u
static char big[BIG_LENGTH];

static const pack_file_t pack_files[] = {
	{"sys/x.lisp", "(z)\n", 4},
	{"tree/a/b.lisp", "(x)\n\t\010\014\015\177\032", 10},
	{"tree/a/c.qfasl", "\150\306\260\163\001\002", 6},
	{"tree/a/d/f.lisp", "(y)\n", 4},
	{"tree/BIG", big, BIG_LENGTH},
	{"tree/e", "", 0},
};
#define PACK_FILES (sizeof(pack_files) / sizeof(pack_files[0]))

static uint8_t pack_bytes[4096];
static lm_pack_t pack;

static void
put32(uint8_t *at, uint32_t v)
{
	for (uint32_t i = 0; i < 4u; i++)
		at[i] = (uint8_t)(v >> (8u * i));
}

/* Lays out pack_files as tools/build-pack does (section 6.2) and opens it, once. */
static void
open_pack(void)
{
	uint32_t names = 0, data = 0, name_at = 0, data_at = 0, bad;
	uint8_t *name_area, *digests, *data_area;

	if (pack.store.count != 0)
		return;
	for (uint32_t i = 0; i < BIG_LENGTH; i++)
		big[i] = (char)('a' + i % 26u);
	for (uint32_t i = 0; i < PACK_FILES; i++) {
		for (uint32_t j = 0; pack_files[i].name[j] != '\0'; j++)
			names++;
		data += pack_files[i].length;
	}
	__builtin_memcpy(pack_bytes, "LMPK", 4);
	put32(pack_bytes + 4, 3);
	put32(pack_bytes + 8, PACK_FILES);
	put32(pack_bytes + 12, names);
	put32(pack_bytes + 16, data);
	name_area = pack_bytes + 20u + 32u * PACK_FILES;
	digests = name_area + names;
	data_area = digests + 32u * PACK_FILES;
	for (uint32_t i = 0; i < PACK_FILES; i++) {
		uint8_t *e = pack_bytes + 20u + 32u * i;
		const uint8_t *d = (const uint8_t *)pack_files[i].data;
		uint32_t nl = 0;

		while (pack_files[i].name[nl] != '\0')
			nl++;
		put32(e, name_at);
		put32(e + 4, nl);
		put32(e + 8, 536457600u);
		put32(e + 16, data_at);
		put32(e + 20, pack_files[i].length);
		put32(e + 24, pack_files[i].length >= 4u && d[0] == 0150 && d[1] == 0306 && d[2] == 0260 &&
		                  d[3] == 0163);
		__builtin_memcpy(name_area + name_at, pack_files[i].name, nl);
		lm_sha256(d, pack_files[i].length, digests + 32u * i);
		__builtin_memcpy(data_area + data_at, d, pack_files[i].length);
		name_at += nl;
		data_at += pack_files[i].length;
	}
	check(lm_pack_open(pack_bytes, (size_t)(data_area + data - pack_bytes), &pack, &bad) == LM_PACK_OK);
}

/* The upload store, mounted at /upload/: one text file, the pack's big one. */
static lm_upload_t uploads;

/*
 * The download sink, in memory: a slot for each file begun and not yet
 * finished or discarded, holding the bytes appended to it; each must
 * match what the peer holds. A small file limit lets the fuzzer reach it.
 */
#define FILE_LIMIT 600u

typedef struct sink_file {
	bool used;
	lm_sink_mode_t mode;
	uint32_t length;
	uint8_t bytes[FILE_LIMIT];
} sink_file_t;

/* Each output file is a data connection's, so no more can be open at once than there are connections. */
static sink_file_t sink_files[LM_PEER_CONNECTIONS];
static uint32_t sink_open;
static uint64_t sink_bytes;
static bool sink_refuses; /* set from the input, so NMR at begin and LOS at append are reached */

static void *
sink_begin(const lm_sink_t *sink, const char *name, uint32_t name_len, lm_sink_mode_t mode)
{
	(void)sink;
	check(lm_store_name_valid(name, name_len) && name[0] != '.' && mode <= LM_SINK_BINARY);
	for (uint32_t i = 0; i < name_len; i++)
		check(name[i] != '/');
	if (sink_refuses)
		return NULL;
	for (uint32_t s = 0; s < LM_PEER_CONNECTIONS; s++) {
		if (!sink_files[s].used) {
			sink_files[s].used = true;
			sink_files[s].mode = mode;
			sink_files[s].length = 0;
			sink_open++;
			return &sink_files[s];
		}
	}
	check(false);
	return NULL;
}

/* file is one of the sink's slots, in use. */
static sink_file_t *
sink_slot(void *file)
{
	sink_file_t *f = file;

	check(f >= sink_files && f < sink_files + LM_PEER_CONNECTIONS && f->used);
	return f;
}

static bool
sink_append(const lm_sink_t *sink, void *file, const uint8_t *bytes, uint32_t count)
{
	sink_file_t *f = sink_slot(file);

	(void)sink;
	/* Binary data comes as whole 16-bit elements; the peer never appends past the file limit. */
	check(count >= 1u && count <= LM_PEER_MAX_BYTES && count <= FILE_LIMIT - f->length);
	check(f->mode != LM_SINK_BINARY || count % 2u == 0);
	if (sink_refuses)
		return false;
	memcpy(f->bytes + f->length, bytes, count);
	f->length += count;
	sink_bytes += count;
	return true;
}

static void
sink_end(const lm_sink_t *sink, void *file)
{
	sink_file_t *f = sink_slot(file);

	(void)sink;
	f->used = false;
	sink_open--;
}

static void
sink_finish(const lm_sink_t *sink, void *file, uint64_t time)
{
	(void)time;
	sink_end(sink, file);
}

static const lm_sink_t fuzz_sink = {.begin = sink_begin, .append = sink_append, .finish = sink_finish,
                                    .discard = sink_end};

/* The FILE state a connection may hold (lm_peer_file_t). */
static void
check_file(const lm_peer_conn_t *c)
{
	const lm_peer_file_t *f = &c->file;

	check(f->handle_len <= LM_PEER_HANDLE_MAX && f->out_handle_len <= LM_PEER_HANDLE_MAX);
	if (c->state == LM_PEER_CONN_FREE || c->kind == LM_PEER_CONN_CONTROL) {
		check(f->handle_len == 0 && f->stream == LM_PEER_STREAM_NONE && f->store == NULL);
		return;
	}
	/* Case 6 opens data connections without a DATA-CONNECTION, and so without a handle. */
	check(f->handle_len == 0 || (f->handle_len >= 2u && f->handle[0] == 'I'));
	if (f->stream == LM_PEER_STREAM_NONE)
		return;
	/* A listing holds its pattern and a position in the tables, and no store (section 5.8). */
	if (f->stream == LM_PEER_STREAM_LISTING || (f->stream == LM_PEER_STREAM_EOF && f->store == NULL)) {
		check(f->listing.pattern_len > 0 && f->listing.pattern_len <= LM_PEER_PATTERN_MAX &&
		      f->listing.pattern[0] == '/' && f->listing.mount <= LM_PEER_MOUNTS + 1u &&
		      f->listing.sent < LM_PEER_MAX_BYTES);
		return;
	}
	check(f->stream == LM_PEER_STREAM_DATA || f->stream == LM_PEER_STREAM_EOF);
	check((f->store == &pack.store || f->store == &uploads.store) && f->entry < f->store->count);
	check(f->offset <= f->end && f->end <= f->store->entry(f->store, f->entry).length);
	check(!f->binary || f->end % 2u == 0);
	check(f->stream == LM_PEER_STREAM_DATA || f->offset == f->end);
}

/* The peer's bounds and the invariants every operation keeps. */
static void
check_bounds(const lm_peer_t *p)
{
	uint32_t writing = 0;
	uint64_t open_bytes = 0;

	check(p->inbound_count <= LM_PEER_INBOUND && p->inbound_head < LM_PEER_INBOUND);
	/* Every file the sink holds is a connection's output file, and the open total is theirs. */
	for (uint32_t s = 0; s < LM_PEER_CONNECTIONS; s++) {
		const lm_peer_file_t *f = &p->conns[s].file;

		check(f->length <= p->config.limits.file_bytes || p->config.sink == NULL);
		if (f->sink_file != NULL) {
			check(f->output == LM_PEER_OUTPUT_DATA || f->output == LM_PEER_OUTPUT_COMPLETE);
			check(sink_slot(f->sink_file)->length == f->length);
			writing++;
			open_bytes += f->length;
		}
	}
	check(writing == sink_open && open_bytes == p->open_bytes);
	check(p->session_bytes == sink_bytes);
	check(p->stateless_count <= LM_PEER_STATELESS && p->stateless_head < LM_PEER_STATELESS);
	for (uint32_t s = 0; s < LM_PEER_CONNECTIONS; s++) {
		const lm_peer_conn_t *c = &p->conns[s];

		check(p->reuses[s] <= 0777u);
		check_file(c);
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

/* FILE commands the guest's load path sends, and some the peer refuses. */
static const char *const commands[] = {
	"T1  LOGIN USER PASSWORD ",
	"T2  DATA-CONNECTION I1 O1",
	"T3  DATA-CONNECTION I2 O2",
	"T4 I1 OPEN READ CHARACTER\215/tree/a/b.lisp\215",
	"T5 I1 OPEN READ BINARY BYTE-SIZE 16\215/tree/a/c.qfasl\215",
	"T6 I2 OPEN READ DEFAULT\215/TREE/big\215",
	"T7  OPEN PROBE CHARACTER\215/tree//a/b.lisp\215",
	"T8 I1 CLOSE",
	"T9 I2 CLOSE",
	"T10 I1 UNDATA-CONNECTION",
	"T11  DELETE\215/tree/e\215",
	"T12  OPEN PROBE BINARY BYTE-SIZE 7\215/tree/e\215",
	"T13  OPEN WRITE CHARACTER\215/tree/x\215",
	"T14 I2 OPEN READ CHARACTER IF-DOES-NOT-EXIST ERROR\215/user/e\215",
	"T15 I1 OPEN READ DEFAULT ESTIMATED-LENGTH 99\215/tree/a/../e\215",
	/* Writes to the sink (section 5.6), on the data connections' output handles. */
	"T16 O1 OPEN WRITE CHARACTER\215/download/notes.text\215",
	"T17 O2 OPEN WRITE BINARY BYTE-SIZE 16\215/download/c.qfasl\215",
	"T18 O1 OPEN WRITE DEFAULT IF-EXISTS SUPERSEDE\215/DOWNLOAD//Notes.Text\215",
	"T19 O2 OPEN WRITE CHARACTER ESTIMATED-LENGTH 700\215/download/big\215",
	"T20 O1 CLOSE",
	"T21 O2 CLOSE",
	"T22 O1 DELETE",
	"T23 O2 DELETE",
	"T24 O1 CHANGE-PROPERTIES\215\215",
	/* Listings and completion (section 5.8) over names at three depths. */
	"T25 I1 DIRECTORY\215/tree/*\215",
	"T26 I2 DIRECTORY DELETED FAST\215/TREE/a/*.lisp\215",
	"T27 I1 DIRECTORY DIRECTORIES-ONLY\215/*\215",
	"T28 I2 DIRECTORY SORTED\215//tree/*/*\215",
	"T29 I1 DIRECTORY\215/download/*\215",
	"T30  COMPLETE\215/tree/a/b.lisp\215c\215",
	"T31  COMPLETE WRITE NEW-OK\215/tree/x\215/tree/a/\215",
	"T32  COMPLETE\215/tree/a/x\215d\215",
};

/* Sends a guest packet of opcode and n data bytes on c, numbered and acknowledging as the input says. */
static void
on_connection(lm_peer_t *p, const lm_peer_conn_t *c, uint32_t opcode, const uint8_t *data,
              uint32_t n, uint16_t number, uint16_t ack, uint16_t src_index, uint64_t vtime)
{
	uint32_t words[LM_PEER_PACKET_WORDS];
	uint32_t body = 8u + (n + 1u) / 2u;

	words[0] = opcode << 8;
	words[1] = n;
	words[2] = OZ;
	words[3] = c->index;
	words[4] = GUEST;
	words[5] = src_index;
	words[6] = number;
	words[7] = ack;
	for (uint32_t i = 8; i < body; i++)
		words[i] = 0;
	for (uint32_t i = 0; i < n; i++)
		words[8u + i / 2u] |= (uint32_t)data[i] << (8u * (i % 2u));
	words[body] = OZ;
	words[body + 1u] = GUEST;
	words[body + 2u] = 0;
	(void)lm_peer_receive(p, words, body + 3u, vtime);
}

/* The next FILE command on the control connection c, one byte changed when the input asks. */
static void
file_command(lm_peer_t *p, const lm_peer_conn_t *c, input_t *in, uint64_t vtime)
{
	const char *text = commands[byte(in) % (sizeof(commands) / sizeof(commands[0]))];
	uint8_t bytes[LM_PEER_MAX_BYTES];
	uint32_t n = 0;
	uint8_t change = byte(in);

	if (c->state != LM_PEER_CONN_OPEN || c->kind != LM_PEER_CONN_CONTROL)
		return;
	for (; text[n] != '\0'; n++)
		bytes[n] = (uint8_t)text[n];
	if (change % 4u == 0)
		bytes[byte(in) % n] = byte(in);
	on_connection(p, c, LM_PEER_OP_DAT, bytes, n, (uint16_t)(c->received + 1u),
	              (uint16_t)(c->next_number - 1u - byte(in) % 4u), c->guest_index, vtime);
}

/* The guest's OPN answering a data connection's RFC, or an STS, SNS, EOF or CLS on c. */
static void
guest_control(lm_peer_t *p, const lm_peer_conn_t *c, input_t *in, uint64_t vtime)
{
	uint8_t pick = byte(in);
	uint8_t window[4] = {0, 0, (uint8_t)(byte(in) % 140u), 0};
	uint16_t ack = (uint16_t)(c->next_number - 1u - byte(in) % 4u);

	if (c->state == LM_PEER_CONN_RFC_SENT) {
		on_connection(p, c, LM_PEER_OP_OPN, window, 4, half(in), 0, (uint16_t)(half(in) | 1u),
		              vtime);
		return;
	}
	if (c->state != LM_PEER_CONN_OPEN)
		return;
	switch (pick % 8u) {
	case 0:
		on_connection(p, c, LM_PEER_OP_SNS, NULL, 0, 0, ack, c->guest_index, vtime);
		break;
	case 1:
		on_connection(p, c, LM_PEER_OP_EOF, NULL, 0, (uint16_t)(c->received + 1u), ack,
		              c->guest_index, vtime);
		break;
	case 2:
		on_connection(p, c, LM_PEER_OP_CLS, NULL, 0, 0, ack, c->guest_index, vtime);
		break;
	default:
		on_connection(p, c, LM_PEER_OP_STS, window, 4, 0, ack, c->guest_index, vtime);
		break;
	}
}

/*
 * The guest's next packet in sequence on one of the open data
 * connections, picked from the input among those alone so the fuzzer
 * finds the one holding a file: character data (DAT) or binary (0300) of
 * up to 128 bytes from the input, so both match and mismatch the open
 * file's mode, or EOF. With the commands' OPEN WRITE, CLOSE and DELETE
 * and the guest's CLS, this writes, completes and abandons downloads.
 */
static void
guest_data(lm_peer_t *p, input_t *in, uint64_t vtime)
{
	static const uint32_t opcodes[] = {LM_PEER_OP_DAT, LM_PEER_OP_BINARY, LM_PEER_OP_EOF, LM_PEER_OP_DAT};
	uint8_t pick = byte(in);
	uint32_t n = pick % 4u == 2u ? 0 : 1u + byte(in) % 128u;
	uint32_t open = 0, which;
	uint8_t bytes[128];
	const lm_peer_conn_t *c = NULL;

	for (uint32_t s = 0; s < LM_PEER_CONNECTIONS; s++)
		open += p->conns[s].state == LM_PEER_CONN_OPEN && p->conns[s].kind == LM_PEER_CONN_DATA;
	if (open == 0)
		return;
	which = (pick >> 2) % open;
	for (uint32_t s = 0; c == NULL; s++) {
		const lm_peer_conn_t *d = &p->conns[s];

		if (d->state == LM_PEER_CONN_OPEN && d->kind == LM_PEER_CONN_DATA && which-- == 0)
			c = d;
	}
	for (uint32_t i = 0; i < n; i++)
		bytes[i] = byte(in);
	on_connection(p, c, opcodes[pick % 4u], bytes, n, (uint16_t)(c->received + 1u),
	              (uint16_t)(c->next_number - 1u), c->guest_index, vtime);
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
		.time_mode = mode & 1u ? LM_PEER_TIME_INTERACTIVE : LM_PEER_TIME_DETERMINISTIC,
		.has_start_time = (mode & 3u) == 2u,
		.start_time = UINT64_C(3973881600),
		.time_of_day = mode & 1u ? host_clock : NULL,
		/* A deterministic peer without a start time cannot date a download. */
		.sink = (mode & 3u) != 0 ? &fuzz_sink : NULL,
		.limits = {.file_bytes = FILE_LIMIT, .open_bytes = 1000u, .session_files = 8u, .session_bytes = 4000u},
	};
	uint64_t vtime = 0;
	static uint8_t payload[LM_PEER_MAX_BYTES + 1u];

	check(lm_peer_site_config(&config, GUEST) != NULL && config.address == OZ);
	check(lm_peer_init(&peer, &config));
	open_pack();
	check(lm_peer_mount(&peer, LM_PEER_MOUNT_ROOT, &pack.store));
	memset(sink_files, 0, sizeof sink_files);
	sink_open = 0;
	sink_bytes = 0;
	sink_refuses = false;
	lm_upload_open(&uploads);
	check(lm_upload_add(&uploads, "Notes.Text", 10, (const uint8_t *)big, BIG_LENGTH, 0) == LM_UPLOAD_OK);
	check(lm_peer_mount(&peer, LM_PEER_MOUNT_UPLOAD, &uploads.store));
	while (in.at < in.size) {
		uint8_t op = byte(&in);
		lm_peer_conn_t *c = &peer.conns[(op >> 4) % LM_PEER_CONNECTIONS];

		vtime += half(&in);
		sink_refuses = (op & 0x0fu) == 0x0fu;
		clock_value = vtime * 977u;
		switch (op % 11u) {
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
		case 8:
			file_command(&peer, c, &in, vtime);
			break;
		case 9:
			guest_control(&peer, c, &in, vtime);
			break;
		case 10:
			guest_data(&peer, &in, vtime);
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
