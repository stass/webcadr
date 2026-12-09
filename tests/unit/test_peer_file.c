/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The peer's FILE subset (docs/chaosnet-peer.md sections 5, 6.1 and 10)
 * with hand-built guest packets over a small in-memory store: LOGIN,
 * DATA-CONNECTION and UNDATA-CONNECTION, OPEN's probe and reads with
 * their reply fields, character translation, binary packing, chunking
 * within the window, CLOSE and its mark, the error replies, the name
 * rules and the limits; reads that pend (section 5.4), over a store
 * the test answers for and over a lazy pack the test supplies; and
 * DIRECTORY and COMPLETE (section 5.8) over a table the test changes.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../../src/peer/ncp.h"
#include "lm/pack.h"
#include "lm/peer.h"
#include "lm/sha256.h"
#include "lm/sink.h"
#include "lm/store.h"
#include "lm/upload.h"
#include "lm_test.h"
#include "peer_guest.h"

/*
 * The in-memory store: a NULL bytes pointer makes every read fail; a
 * nonzero fail_at makes a read that reaches past it fail. qfasl is the
 * table's flag, which OPEN takes without reading. reads counts the reads.
 */
typedef struct mem_entry {
	const char *name;
	uint64_t mtime;
	const uint8_t *bytes;
	uint32_t length;
	uint32_t fail_at;
	bool qfasl;
} mem_entry_t;

#define BIG_LENGTH 70000u
static uint8_t big[BIG_LENGTH];
static uint32_t reads;

static const uint8_t fs_lisp[] = "(a)\n\tb\010\014\015\177\032";
static const uint8_t fsdefs[] = {0150, 0306, 0260, 0163, 0001, 0002};

/* 536457600 is 1987-01-01 00:00 GMT, 12/31/86 19:00 at UTC-5. */
static const mem_entry_t entries[] = {
	{"tree/file/bad.lisp", 0, NULL, 10, 0, false},
	{"tree/file/big.text", 0, big, BIG_LENGTH, 0, false},
	{"tree/file/cut.text", 0, big, 1000, 600, false},
	{"tree/file/empty.bad", 0, NULL, 0, 0, false},
	{"tree/file/fs.lisp", 536457600u, fs_lisp, sizeof(fs_lisp) - 1u, 0, false},
	{"tree/file/fsdefs.qfasl", 0, fsdefs, sizeof(fsdefs), 0, true},
	{"tree/file/odd.qfasl", 0, fsdefs, sizeof(fsdefs) - 1u, 0, true},
	{"tree/file/unread.qfasl", 0, NULL, 4, 0, true},
	{"tree/sys.translations", 0, fs_lisp, 0, 0, false},
};
#define ENTRIES (uint32_t)(sizeof(entries) / sizeof(entries[0]))

static lm_store_entry_t
mem_entry(const lm_store_t *store, uint32_t index)
{
	(void)store;
	if (index >= ENTRIES)
		return (lm_store_entry_t){.name = "", .name_len = 0};
	return (lm_store_entry_t){.name = entries[index].name,
	                          .name_len = (uint32_t)strlen(entries[index].name),
	                          .length = entries[index].length,
	                          .mtime = entries[index].mtime,
	                          .qfasl = entries[index].qfasl};
}

static lm_store_read_t
mem_read(const lm_store_t *store, uint32_t index, uint32_t offset, uint32_t count, uint8_t *dst)
{
	const mem_entry_t *e;

	(void)store;
	reads++;
	if (index >= ENTRIES)
		return LM_STORE_FAILED;
	e = &entries[index];
	if (e->bytes == NULL || offset > e->length || count > e->length - offset ||
	    (e->fail_at != 0 && offset + count > e->fail_at))
		return LM_STORE_FAILED;
	memcpy(dst, e->bytes + offset, count);
	return LM_STORE_BYTES;
}

static const lm_store_t mem_store = {.count = ENTRIES, .entry = mem_entry, .read = mem_read};

/*
 * A store whose one file, slow.text, is not here until the test delivers
 * it (section 5.4): each read answers slow_answer, and counts itself.
 */
#define SLOW_LENGTH 600u
static lm_store_read_t slow_answer;
static uint32_t slow_reads;

static lm_store_entry_t
slow_entry(const lm_store_t *store, uint32_t index)
{
	(void)store;
	if (index != 0)
		return (lm_store_entry_t){.name = "", .name_len = 0};
	return (lm_store_entry_t){.name = "tree/file/slow.text", .name_len = 19, .length = SLOW_LENGTH};
}

static lm_store_read_t
slow_read(const lm_store_t *store, uint32_t index, uint32_t offset, uint32_t count, uint8_t *dst)
{
	(void)store;
	slow_reads++;
	if (index != 0 || offset > SLOW_LENGTH || count > SLOW_LENGTH - offset)
		return LM_STORE_FAILED;
	if (slow_answer == LM_STORE_BYTES)
		memcpy(dst, big + offset, count);
	return slow_answer;
}

static const lm_store_t slow_store = {.count = 1, .can_pend = true, .entry = slow_entry, .read = slow_read};

/* A guest with one FILE control connection and at most one data connection. */
typedef struct session {
	lm_peer_t *peer;
	uint16_t gi, ci;      /* the control connection's guest and peer indexes */
	uint16_t number;      /* the guest's last command number */
	uint16_t dgi, di;     /* the data connection's guest and peer indexes */
} session_t;

/* A session with the FILE connection open on peer, store at the root, or none when store is NULL. */
static session_t
session_on(lm_peer_t *peer, const lm_store_t *store)
{
	session_t s = {.gi = 0201, .peer = peer};

	if (store != NULL)
		LM_CHECK(lm_peer_mount(s.peer, LM_PEER_MOUNT_ROOT, store));
	s.ci = guest_open_file(s.peer, s.gi);
	for (uint32_t i = 0; i < BIG_LENGTH; i++)
		big[i] = (uint8_t)('a' + i % 26u);
	reads = 0;
	slow_reads = 0;
	return s;
}

static session_t
session_open(void)
{
	return session_on(peer_deterministic(false, 0), &mem_store);
}

/*
 * Sends text as the next command on the control connection, acknowledging
 * every packet the peer has numbered on it, and steps the peer.
 */
static void
command(session_t *s, const char *text)
{
	const lm_peer_conn_t *control = &s->peer->conns[(s->ci & 0177u) - 1u];
	guest_packet_t dat = {.opcode = 0200, .dst_index = s->ci, .src_index = s->gi,
	                      .number = ++s->number, .ack = (uint16_t)(control->next_number - 1u),
	                      .data = text, .nbytes = (uint32_t)strlen(text)};

	LM_CHECK(guest_send(s->peer, &dat, 0) == LM_PEER_QUEUED);
	lm_peer_step(s->peer);
}

/* Takes the next offered packet that is not an STS; false when none waits. */
static bool
take(session_t *s, peer_out_t *out)
{
	while (guest_take(s->peer, out))
		if (out->opcode != 07)
			return true;
	return false;
}

static bool
data_is(const peer_out_t *out, const char *text)
{
	size_t n = strlen(text);

	return out->nbytes == n && memcmp(out->data, text, n) == 0;
}

/* Whether the next packet is a reply on the control connection reading text. */
static bool
reply_is(session_t *s, const char *text)
{
	peer_out_t out;

	return take(s, &out) && out.opcode == 0200 && out.src_index == s->ci && data_is(&out, text);
}

/* Whether the next packet is a reply on the control connection starting with prefix. */
static bool
reply_starts(session_t *s, const char *prefix)
{
	peer_out_t out;
	size_t n = strlen(prefix);

	return take(s, &out) && out.opcode == 0200 && out.src_index == s->ci && out.nbytes >= n &&
	       memcmp(out.data, prefix, n) == 0;
}

/* Sends a guest packet on the data connection. */
static void
on_data(session_t *s, uint32_t opcode, uint16_t number, uint16_t ack, uint16_t window)
{
	uint8_t w[4] = {0, 0, (uint8_t)window, 0};
	guest_packet_t p = {.opcode = opcode, .dst_index = s->di, .src_index = s->dgi,
	                    .number = number, .ack = ack, .data = w, .nbytes = 4};

	LM_CHECK(guest_send(s->peer, &p, 0) == LM_PEER_QUEUED);
	lm_peer_step(s->peer);
}

/*
 * DATA-CONNECTION I0001 O0001: the peer's RFC to contact O0001 and the
 * reply, then the guest's OPN with window, whose STS is taken.
 */
static void
data_connection(session_t *s, uint16_t window)
{
	peer_out_t a, b;
	const peer_out_t *rfc, *reply;

	command(s, "T0002  DATA-CONNECTION I0001 O0001");
	LM_CHECK(take(s, &a) && take(s, &b));
	rfc = a.opcode == 01 ? &a : &b;
	reply = a.opcode == 01 ? &b : &a;
	LM_CHECK(rfc->opcode == 01 && data_is(rfc, "O0001") && rfc->dst_index == 0);
	LM_CHECK(reply->opcode == 0200 && data_is(reply, "T0002  DATA-CONNECTION"));
	s->di = rfc->src_index;
	s->dgi = 0301;
	on_data(s, 02, 100, 0, window);
	LM_CHECK(s->peer->conns[(s->di & 0177u) - 1u].state == LM_PEER_CONN_OPEN);
	LM_CHECK(!take(s, &a));
}

static lm_peer_conn_t *
data_conn(session_t *s)
{
	return &s->peer->conns[(s->di & 0177u) - 1u];
}

LM_TEST(peer_file_login_replies_with_user_home_name_and_group)
{
	session_t s = session_open();

	command(&s, "T0001  LOGIN LISPM LISPM ");
	LM_CHECK(reply_is(&s, "T0001  LOGIN LISPM /user/\215LISPM\215 "));
}

LM_TEST(peer_file_login_with_a_bad_user_token_gets_unk)
{
	session_t s = session_open();

	command(&s, "T0001  LOGIN ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456 X ");
	LM_CHECK(reply_starts(&s, "T0001  ERROR UNK F "));
	command(&s, "T0002  LOGIN A\200B X ");
	LM_CHECK(reply_starts(&s, "T0002  ERROR UNK F "));
	command(&s, "T0003  LOGIN  X ");
	LM_CHECK(reply_starts(&s, "T0003  ERROR UNK F "));
}

LM_TEST(peer_file_data_connection_opens_an_rfc_to_the_o_handle)
{
	session_t s = session_open();

	data_connection(&s, 5);
	LM_CHECK(data_conn(&s)->kind == LM_PEER_CONN_DATA);
	LM_CHECK(data_conn(&s)->owner == (s.ci & 0177u));
}

LM_TEST(peer_file_undata_connection_releases_the_data_connection)
{
	session_t s = session_open();

	data_connection(&s, 5);
	command(&s, "T0003 I0001 UNDATA-CONNECTION");
	LM_CHECK(reply_is(&s, "T0003 I0001 UNDATA-CONNECTION"));
	LM_CHECK(data_conn(&s)->state == LM_PEER_CONN_FREE);
	/* The handle is gone with it. */
	command(&s, "T0004 I0001 UNDATA-CONNECTION");
	LM_CHECK(reply_starts(&s, "T0004 I0001 ERROR UKC F "));
}

LM_TEST(peer_file_probe_finds_a_file_and_gives_the_reply_fields)
{
	session_t s = session_open();

	command(&s, "T0001  OPEN PROBE CHARACTER\215/TREE/FILE/FS.LISP\215");
	LM_CHECK(reply_is(&s, "T0001  OPEN 12/31/86 19:00:00 11 NIL T LISPM\215/tree/file/fs.lisp\215"));
}

LM_TEST(peer_file_probe_of_a_missing_file_gets_fnf)
{
	session_t s = session_open();

	command(&s, "T0001  OPEN PROBE CHARACTER\215/tree/file/fs.qfasl\215");
	LM_CHECK(reply_starts(&s, "T0001  ERROR FNF F "));
}

LM_TEST(peer_file_qfasl_and_characters_flags_and_the_date_at_utc_minus_5)
{
	session_t s = session_open();

	command(&s, "T0001  OPEN PROBE DEFAULT\215/tree/file/fsdefs.qfasl\215");
	LM_CHECK(reply_is(&s,
	                  "T0001  OPEN 12/31/69 19:00:00 3 T NIL LISPM\215/tree/file/fsdefs.qfasl\215"));
	command(&s, "T0002  OPEN PROBE CHARACTER\215/tree/file/fsdefs.qfasl\215");
	LM_CHECK(reply_is(&s,
	                  "T0002  OPEN 12/31/69 19:00:00 6 T NIL LISPM\215/tree/file/fsdefs.qfasl\215"));
	command(&s, "T0003  OPEN PROBE DEFAULT\215/tree/sys.translations\215");
	LM_CHECK(reply_is(&s, "T0003  OPEN 12/31/69 19:00:00 0 NIL T LISPM\215/tree/sys.translations\215"));
	/* The QFASL flag is the table's: OPEN reads nothing. */
	command(&s, "T0004  OPEN PROBE DEFAULT\215/tree/file/unread.qfasl\215");
	LM_CHECK(reply_is(&s,
	                  "T0004  OPEN 12/31/69 19:00:00 2 T NIL LISPM\215/tree/file/unread.qfasl\215"));
	LM_CHECK(reads == 0);
}

/*
 * One modification time, 1987-01-01 00:00 GMT, written six hours apart by
 * a peer configured from 3050, at MIT's zone 5, and from 4401, at AMS's
 * zone -1 (section 5.3; docs/worlds.md 3.3).
 */
LM_TEST(peer_file_dates_are_written_at_the_configured_zone)
{
	lm_peer_config_t config = {.time_mode = LM_PEER_TIME_DETERMINISTIC};
	session_t s;

	LM_CHECK(lm_peer_site_config(&config, 03050u) != NULL && lm_peer_init(&test_peer, &config));
	s = session_on(&test_peer, &mem_store);
	command(&s, "T0001  OPEN PROBE CHARACTER\215/tree/file/fs.lisp\215");
	LM_CHECK(reply_is(&s, "T0001  OPEN 12/31/86 19:00:00 11 NIL T LISPM\215/tree/file/fs.lisp\215"));

	LM_CHECK(lm_peer_site_config(&config, 04401u) != NULL && config.zone == -1);
	LM_CHECK(lm_peer_init(&test_peer, &config));
	s = session_on(&test_peer, &mem_store);
	command(&s, "T0001  OPEN PROBE CHARACTER\215/tree/file/fs.lisp\215");
	LM_CHECK(reply_is(&s, "T0001  OPEN 01/01/87 01:00:00 11 NIL T LISPM\215/tree/file/fs.lisp\215"));
}

LM_TEST(peer_file_read_character_translates_by_the_table)
{
	session_t s = session_open();
	peer_out_t out;

	data_connection(&s, 5);
	command(&s, "T0003 I0001 OPEN READ CHARACTER\215/tree/file/fs.lisp\215");
	LM_CHECK(reply_is(&s, "T0003 I0001 OPEN 12/31/86 19:00:00 11 NIL T LISPM\215/tree/file/fs.lisp\215"));
	LM_CHECK(take(&s, &out) && out.opcode == 0200 && out.src_index == s.di && out.number == 1);
	LM_CHECK(data_is(&out, "(a)\215\211b\210\214\015\177\032"));
	LM_CHECK(take(&s, &out) && out.opcode == 014 && out.nbytes == 0 && out.number == 2);
	LM_CHECK(!take(&s, &out));
}

LM_TEST(peer_file_read_binary_sends_elements_low_byte_first)
{
	session_t s = session_open();
	peer_out_t out;

	data_connection(&s, 5);
	command(&s, "T0003 I0001 OPEN READ BINARY BYTE-SIZE 16\215/tree/file/fsdefs.qfasl\215");
	LM_CHECK(reply_is(&s,
	                  "T0003 I0001 OPEN 12/31/69 19:00:00 3 T NIL LISPM\215/tree/file/fsdefs.qfasl\215"));
	LM_CHECK(take(&s, &out) && out.opcode == 0300 && out.nbytes == 6);
	LM_CHECK((out.data[0] | out.data[1] << 8) == 0143150);
	LM_CHECK((out.data[2] | out.data[3] << 8) == 071660);
	LM_CHECK((out.data[4] | out.data[5] << 8) == 01001);
	LM_CHECK(take(&s, &out) && out.opcode == 014);
}

/* The guest would drop an odd last byte, so a binary read of an
 * odd-length file is refused (section 5.4); a probe still answers. */
LM_TEST(peer_file_binary_read_of_an_odd_length_file_gets_ibs)
{
	session_t s = session_open();
	peer_out_t out;

	data_connection(&s, 5);
	command(&s, "T0003 I0001 OPEN READ DEFAULT\215/tree/file/odd.qfasl\215");
	LM_CHECK(reply_starts(&s, "T0003 I0001 ERROR IBS F "));
	command(&s, "T0004 I0001 OPEN READ BINARY\215/tree/file/fs.lisp\215");
	LM_CHECK(reply_starts(&s, "T0004 I0001 ERROR IBS F "));
	LM_CHECK(data_conn(&s)->file.stream == LM_PEER_STREAM_NONE);
	command(&s, "T0005  OPEN PROBE DEFAULT\215/tree/file/odd.qfasl\215");
	LM_CHECK(reply_starts(&s, "T0005  OPEN 12/31/69 19:00:00 2 T NIL LISPM\215"));
	/* Character mode streams every byte. */
	command(&s, "T0006 I0001 OPEN READ CHARACTER\215/tree/file/odd.qfasl\215");
	LM_CHECK(reply_starts(&s, "T0006 I0001 OPEN 12/31/69 19:00:00 5 T NIL LISPM\215"));
	LM_CHECK(take(&s, &out) && out.opcode == 0200 && out.nbytes == 5);
	LM_CHECK(reads == 1);
}

LM_TEST(peer_file_read_default_streams_by_the_qfasl_check)
{
	session_t s = session_open();
	peer_out_t out;

	data_connection(&s, 5);
	command(&s, "T0003 I0001 OPEN READ DEFAULT\215/tree/file/fsdefs.qfasl\215");
	LM_CHECK(reply_starts(&s, "T0003 I0001 OPEN 12/31/69 19:00:00 3 T NIL LISPM\215"));
	LM_CHECK(take(&s, &out) && out.opcode == 0300 && out.nbytes == 6);
	LM_CHECK(take(&s, &out) && out.opcode == 014);
	command(&s, "T0004 I0001 CLOSE");
	LM_CHECK(reply_is(&s, "T0004 I0001 CLOSE"));
	LM_CHECK(take(&s, &out) && out.opcode == 0201);
	command(&s, "T0005 I0001 OPEN READ DEFAULT\215/tree/file/fs.lisp\215");
	LM_CHECK(reply_starts(&s, "T0005 I0001 OPEN 12/31/86 19:00:00 11 NIL T LISPM\215"));
	LM_CHECK(take(&s, &out) && out.opcode == 0200 && out.src_index == s.di && out.nbytes == 11);
	LM_CHECK(out.data[3] == 0215);
}

LM_TEST(peer_file_read_sends_488_byte_chunks_within_the_window)
{
	session_t s = session_open();
	peer_out_t out;

	data_connection(&s, 2);
	command(&s, "T0003 I0001 OPEN READ CHARACTER\215/tree/file/big.text\215");
	LM_CHECK(reply_starts(&s, "T0003 I0001 OPEN "));
	LM_CHECK(take(&s, &out) && out.number == 1 && out.nbytes == 488 && out.data[0] == 'a');
	LM_CHECK(take(&s, &out) && out.number == 2 && out.nbytes == 488 &&
	         out.data[0] == (uint8_t)('a' + 488u % 26u));
	LM_CHECK(!take(&s, &out));
	/* The guest acknowledges the first: one more is generated. */
	on_data(&s, 07, 100, 1, 2);
	LM_CHECK(take(&s, &out) && out.number == 3 && out.nbytes == 488);
	LM_CHECK(!take(&s, &out));
}

LM_TEST(peer_file_close_before_eof_stops_the_data_and_sends_the_mark)
{
	session_t s = session_open();
	peer_out_t out;
	uint32_t n = 0;

	data_connection(&s, 128);
	command(&s, "T0003 I0001 OPEN READ CHARACTER\215/tree/file/big.text\215");
	LM_CHECK(reply_starts(&s, "T0003 I0001 OPEN "));
	while (take(&s, &out) && out.opcode == 0200)
		n++;
	/* One ring slot stays free for the mark. */
	LM_CHECK(n == LM_PEER_RING - 1u);
	LM_CHECK(lm_peer_ring_free(data_conn(&s)) == 1u);
	command(&s, "T0004 I0001 CLOSE");
	LM_CHECK(reply_is(&s, "T0004 I0001 CLOSE"));
	LM_CHECK(take(&s, &out) && out.opcode == 0201 && out.nbytes == 0 && out.src_index == s.di);
	/* Acknowledging everything generates no more data. */
	on_data(&s, 07, 100, LM_PEER_RING, 128);
	LM_CHECK(!take(&s, &out));
	LM_CHECK(data_conn(&s)->file.stream == LM_PEER_STREAM_NONE);
}

LM_TEST(peer_file_close_after_eof_sends_the_mark)
{
	session_t s = session_open();
	peer_out_t out;

	data_connection(&s, 5);
	command(&s, "T0003 I0001 OPEN READ CHARACTER\215/tree/sys.translations\215");
	LM_CHECK(reply_starts(&s, "T0003 I0001 OPEN "));
	LM_CHECK(take(&s, &out) && out.opcode == 014 && out.number == 1);
	command(&s, "T0004 I0001 CLOSE");
	LM_CHECK(reply_is(&s, "T0004 I0001 CLOSE"));
	LM_CHECK(take(&s, &out) && out.opcode == 0201 && out.number == 2);
	LM_CHECK(!take(&s, &out));
}

LM_TEST(peer_file_close_without_a_slot_for_its_mark_is_dropped_unacknowledged)
{
	session_t s = session_open();
	peer_out_t out;
	static const uint8_t x[] = "x";

	data_connection(&s, 5);
	command(&s, "T0003 I0001 OPEN READ CHARACTER\215/tree/sys.translations\215");
	(void)guest_drain(s.peer, NULL, 0);
	while (lm_peer_send(s.peer, data_conn(&s), LM_PEER_OP_DAT, x, 1))
		;
	(void)guest_drain(s.peer, NULL, 0);
	command(&s, "T0004 I0001 CLOSE");
	LM_CHECK(s.peer->conns[(s.ci & 0177u) - 1u].received == 2);
	LM_CHECK(!guest_take(s.peer, &out));
}

LM_TEST(peer_file_failed_read_loses_the_data_connection)
{
	session_t s = session_open();
	peer_out_t out;

	data_connection(&s, 5);
	command(&s, "T0003 I0001 OPEN READ CHARACTER\215/tree/file/bad.lisp\215");
	LM_CHECK(reply_starts(&s, "T0003 I0001 OPEN "));
	LM_CHECK(take(&s, &out) && out.opcode == 011 && out.src_index == s.di &&
	         out.dst_index == s.dgi);
	LM_CHECK(data_conn(&s)->state == LM_PEER_CONN_FREE);
	LM_CHECK(!take(&s, &out));
}

LM_TEST(peer_file_second_open_on_a_data_connection_gets_ner)
{
	session_t s = session_open();

	data_connection(&s, 1);
	command(&s, "T0003 I0001 OPEN READ CHARACTER\215/tree/file/big.text\215");
	LM_CHECK(reply_starts(&s, "T0003 I0001 OPEN "));
	command(&s, "T0004 I0001 OPEN READ CHARACTER\215/tree/file/fs.lisp\215");
	(void)guest_drain(s.peer, NULL, 0);
	command(&s, "T0005 I0001 OPEN READ CHARACTER\215/tree/file/fs.lisp\215");
	LM_CHECK(reply_starts(&s, "T0005 I0001 ERROR NER F "));
}

LM_TEST(peer_file_data_connection_without_a_free_slot_gets_ner)
{
	session_t s = session_open();
	static const uint8_t name[] = "O9";

	for (uint32_t i = 1; i < LM_PEER_CONNECTIONS; i++)
		LM_CHECK(lm_peer_open_data(s.peer, &s.peer->conns[(s.ci & 0177u) - 1u], name, 2) != NULL);
	(void)guest_drain(s.peer, NULL, 0);
	command(&s, "T0002  DATA-CONNECTION I0001 O0001");
	LM_CHECK(reply_starts(&s, "T0002  ERROR NER F "));
}

/* A command and the start of the reply it gets. */
typedef struct exchange {
	const char *command, *reply;
} exchange_t;

LM_TEST(peer_file_error_replies_ukc_acc_and_ibs)
{
	static const exchange_t cases[] = {
		{"T0001  DIRECTORY\215/tree/file/\215", "T0001  ERROR UKC F "},
		{"T0002  DELETE\215/tree/file/fs.lisp\215", "T0002  ERROR ACC F "},
		{"T0003  RENAME\215/tree/a\215/tree/b\215", "T0003  ERROR ACC F "},
		{"T0004  OPEN WRITE CHARACTER\215/tree/x\215", "T0004  ERROR ACC F "},
		{"T0005  OPEN PROBE-DIRECTORY CHARACTER\215/tree/x\215", "T0005  ERROR ACC F "},
		{"T0006  OPEN PROBE BINARY BYTE-SIZE 8\215/tree/file/fs.lisp\215", "T0006  ERROR IBS F "},
		{"T0007  OPEN PROBE CHARACTER BYTE-SIZE 16\215/tree/file/fs.lisp\215", "T0007  ERROR IBS F "},
		{"T0008  OPEN PROBE BINARY BYTE-SIZE 016\215/tree/file/fs.lisp\215", "T0008  ERROR IBS F "},
		{"T0009  OPEN PROBE CHARACTER BYTE-SIZE\215/tree/file/fs.lisp\215", "T0009  ERROR IBS F "},
		{"T0010  OPEN PROBE CHARACTER FROBNICATE\215/tree/file/fs.lisp\215", "T0010  ERROR UKC F "},
		{"T0011  OPEN PROBE TEXT\215/tree/file/fs.lisp\215", "T0011  ERROR UKC F "},
		{"T0012  OPEN SIDEWAYS CHARACTER\215/tree/file/fs.lisp\215", "T0012  ERROR UKC F "},
		{"T0013 I0001 OPEN READ CHARACTER\215/tree/file/fs.lisp\215", "T0013 I0001 ERROR UKC F "},
		{"T0014 I0001 CLOSE", "T0014 I0001 ERROR UKC F "},
		{"T0015 X0001 LOGIN A B ", "T0015  ERROR UKC F "},
		{"T0016 I00001 LOGIN A B ", "T0016  ERROR UKC F "},
		{"T0017  DATA-CONNECTION O0001 I0001", "T0017  ERROR UKC F "},
		{"T0018  OPEN PROBE CHARACTER IF-DOES-NOT-EXIST ERROR ESTIMATED-LENGTH 1234567890 "
		 "INHIBIT-LINKS PRESERVE-DATES\215/tree/file/fs.lisp\215",
		 "T0018  OPEN 12/31/86 19:00:00 11 NIL T LISPM\215"},
		{"T0019  OPEN PROBE CHARACTER ESTIMATED-LENGTH 12345678901\215/tree/file/fs.lisp\215",
		 "T0019  ERROR UKC F "},
		{"T0020  OPEN PROBE BINARY\215/tree/file/fsdefs.qfasl\215",
		 "T0020  OPEN 12/31/69 19:00:00 3 T NIL LISPM\215"},
	};
	session_t s = session_open();

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		command(&s, cases[i].command);
		LM_CHECK(reply_starts(&s, cases[i].reply));
	}
}

LM_TEST(peer_file_command_without_a_well_formed_transaction_id_is_dropped)
{
	session_t s = session_open();
	peer_out_t out;

	command(&s, "X0001  LOGIN A B ");
	command(&s, "T00001  LOGIN A B ");
	command(&s, "T  LOGIN A B ");
	command(&s, "");
	LM_CHECK(!take(&s, &out));
	LM_CHECK(s.peer->conns[(s.ci & 0177u) - 1u].received == 4);
}

LM_TEST(peer_file_names_follow_the_store_rules)
{
	static const exchange_t cases[] = {
		{"T0001  OPEN PROBE CHARACTER\215/tree/file//fs.lisp\215", "T0001  OPEN "},
		{"T0002  OPEN PROBE CHARACTER\215/tree//file///fs.lisp\215", "T0002  OPEN "},
		{"T0003  OPEN PROBE CHARACTER\215/tree/file/../file/fs.lisp\215", "T0003  ERROR FNF F "},
		{"T0004  OPEN PROBE CHARACTER\215/tree/file/./fs.lisp\215", "T0004  ERROR FNF F "},
		{"T0005  OPEN PROBE CHARACTER\215/tree/file/fs.lisp/\215", "T0005  ERROR FNF F "},
		{"T0006  OPEN PROBE CHARACTER\215/tree/file/fs\001.lisp\215", "T0006  ERROR FNF F "},
		{"T0007  OPEN PROBE CHARACTER\215/tree/a/b/c/d/e/f/g/h/i\215", "T0007  ERROR FNF F "},
		{"T0008  OPEN PROBE CHARACTER\215/user/file/fs.lisp\215", "T0008  ERROR FNF F "},
		{"T0009  OPEN PROBE CHARACTER\215/other/file/fs.lisp\215", "T0009  ERROR FNF F "},
		{"T0010  OPEN PROBE CHARACTER\215tree/file/fs.lisp\215", "T0010  ERROR FNF F "},
		{"T0011  OPEN PROBE CHARACTER\215/tree\215", "T0011  ERROR FNF F "},
		{"T0012  OPEN PROBE CHARACTER\215\215", "T0012  ERROR FNF F "},
		{"T0013  OPEN PROBE CHARACTER", "T0013  ERROR FNF F "},
	};
	session_t s = session_open();
	char longname[300] = "T0014  OPEN PROBE CHARACTER\215/tree/";
	size_t at = strlen(longname);

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		command(&s, cases[i].command);
		LM_CHECK(reply_starts(&s, cases[i].reply));
	}
	/* A whole path of 256 bytes, tree/ and 251 more. */
	memset(longname + at, 'a', 251);
	longname[at + 251] = '\0';
	command(&s, longname);
	LM_CHECK(reply_starts(&s, "T0014  ERROR FNF F "));
}

LM_TEST(peer_file_closing_the_control_connection_drops_the_open_file)
{
	session_t s = session_open();
	guest_packet_t cls = {.opcode = 03, .dst_index = s.ci, .src_index = s.gi};

	data_connection(&s, 1);
	command(&s, "T0003 I0001 OPEN READ CHARACTER\215/tree/file/big.text\215");
	LM_CHECK(data_conn(&s)->file.stream == LM_PEER_STREAM_DATA);
	LM_CHECK(guest_send(s.peer, &cls, 0) == LM_PEER_QUEUED);
	lm_peer_step(s.peer);
	LM_CHECK(data_conn(&s)->state == LM_PEER_CONN_FREE);
	LM_CHECK(data_conn(&s)->file.stream == LM_PEER_STREAM_NONE);
	LM_CHECK(data_conn(&s)->file.store == NULL);
}

LM_TEST(peer_mount_refuses_no_store_a_bad_mount_a_pending_store_and_a_second_one)
{
	lm_peer_t *peer = peer_deterministic(false, 0);

	LM_CHECK(!lm_peer_mount(peer, LM_PEER_MOUNT_ROOT, NULL));
	LM_CHECK(!lm_peer_mount(peer, LM_PEER_MOUNTS, &mem_store));
	LM_CHECK(!lm_peer_mount(peer, LM_PEER_MOUNT_UPLOAD, &slow_store));
	/* A store that can answer pending would make the run depend on the
	 * host's timing (section 7). */
	LM_CHECK(!lm_peer_mount(peer, LM_PEER_MOUNT_ROOT, &slow_store));
	LM_CHECK(lm_peer_mount(peer, LM_PEER_MOUNT_ROOT, &mem_store));
	LM_CHECK(!lm_peer_mount(peer, LM_PEER_MOUNT_ROOT, &mem_store));
	peer = peer_interactive();
	LM_CHECK(lm_peer_mount(peer, LM_PEER_MOUNT_ROOT, &slow_store));
}

LM_TEST(peer_file_login_accepts_a_32_character_user)
{
	session_t s = session_open();

	command(&s, "T0001  LOGIN ABCDEFGHIJKLMNOPQRSTUVWXYZ012345 X ");
	LM_CHECK(reply_is(&s, "T0001  LOGIN ABCDEFGHIJKLMNOPQRSTUVWXYZ012345 /user/\215"
	                      "ABCDEFGHIJKLMNOPQRSTUVWXYZ012345\215 "));
}

LM_TEST(peer_file_unknown_handle_and_a_bare_transaction_id_get_ukc)
{
	session_t s = session_open();

	command(&s, "T0001 I9999 LOGIN A B ");
	LM_CHECK(reply_starts(&s, "T0001 I9999 ERROR UKC F "));
	command(&s, "T0002 O9999 OPEN PROBE CHARACTER\215/tree/file/fs.lisp\215");
	LM_CHECK(reply_starts(&s, "T0002 O9999 ERROR UKC F "));
	command(&s, "T0003");
	LM_CHECK(reply_starts(&s, "T0003  ERROR UKC F "));
	command(&s, "T0004\215");
	LM_CHECK(reply_starts(&s, "T0004  ERROR UKC F "));
}

LM_TEST(peer_file_binary_on_a_text_file_counts_elements)
{
	session_t s = session_open();

	command(&s, "T0001  OPEN PROBE BINARY\215/tree/file/fs.lisp\215");
	LM_CHECK(reply_is(&s, "T0001  OPEN 12/31/86 19:00:00 5 NIL T LISPM\215/tree/file/fs.lisp\215"));
}

LM_TEST(peer_file_write_on_the_o_handle_gets_acc)
{
	session_t s = session_open();

	data_connection(&s, 5);
	command(&s, "T0003 O0001 OPEN WRITE CHARACTER\215/tree/new\215");
	LM_CHECK(reply_starts(&s, "T0003 O0001 ERROR ACC F "));
}

/* An empty file has no bytes to read: EOF follows the reply at once. */
LM_TEST(peer_file_empty_file_streams_eof_without_reading)
{
	session_t s = session_open();
	peer_out_t out;

	data_connection(&s, 5);
	command(&s, "T0003 I0001 OPEN READ CHARACTER\215/tree/file/empty.bad\215");
	LM_CHECK(reply_starts(&s, "T0003 I0001 OPEN "));
	LM_CHECK(take(&s, &out) && out.opcode == 014 && out.src_index == s.di);
	LM_CHECK(reads == 0);
	LM_CHECK(!take(&s, &out));
}

/* An interactive session over the slow store, with a data connection of
 * window 5 reading slow.text, whose reply has been taken. */
static session_t
slow_session(void)
{
	session_t s = session_on(peer_interactive(), &slow_store);

	slow_answer = LM_STORE_PENDING;
	data_connection(&s, 5);
	command(&s, "T0003 I0001 OPEN READ CHARACTER\215/tree/file/slow.text\215");
	LM_CHECK(reply_starts(&s, "T0003 I0001 OPEN "));
	return s;
}

/* Sends the guest's SNS on the data connection; true when the peer
 * answers with an STS and nothing else. */
static bool
probe_answered(session_t *s)
{
	guest_packet_t sns = {.opcode = LM_PEER_OP_SNS, .dst_index = s->di, .src_index = s->dgi,
	                      .number = 100, .ack = 0};
	peer_out_t out;
	bool sts;

	LM_CHECK(guest_send(s->peer, &sns, 0) == LM_PEER_QUEUED);
	lm_peer_step(s->peer);
	sts = guest_take(s->peer, &out) && out.opcode == LM_PEER_OP_STS && out.src_index == s->di;
	return sts && !guest_take(s->peer, &out);
}

/* A pending read holds the file's data back, keeps the connection and
 * its probes answered, and streams the file once the bytes arrive. */
LM_TEST(peer_file_pending_read_streams_once_the_bytes_arrive)
{
	session_t s = slow_session();
	peer_out_t out;
	uint32_t asked;

	LM_CHECK(slow_reads >= 1);
	LM_CHECK(!take(&s, &out));
	asked = slow_reads;
	LM_CHECK(probe_answered(&s));
	/* Each step asks again. */
	LM_CHECK(slow_reads > asked);
	LM_CHECK(data_conn(&s)->state == LM_PEER_CONN_OPEN);
	LM_CHECK(data_conn(&s)->file.stream == LM_PEER_STREAM_DATA);
	LM_CHECK(data_conn(&s)->file.offset == 0);

	slow_answer = LM_STORE_BYTES;
	lm_peer_step(s.peer);
	LM_CHECK(take(&s, &out) && out.opcode == 0200 && out.src_index == s.di && out.nbytes == 488 &&
	         out.number == 1);
	LM_CHECK(memcmp(out.data, big, 488) == 0);
	LM_CHECK(take(&s, &out) && out.opcode == 0200 && out.nbytes == SLOW_LENGTH - 488u);
	LM_CHECK(take(&s, &out) && out.opcode == 014);
	LM_CHECK(!take(&s, &out));
}

/* A read that fails after pending loses the data connection. */
LM_TEST(peer_file_failed_read_after_pending_loses_the_connection)
{
	session_t s = slow_session();
	peer_out_t out;

	LM_CHECK(probe_answered(&s));
	slow_answer = LM_STORE_FAILED;
	lm_peer_step(s.peer);
	LM_CHECK(take(&s, &out) && out.opcode == 011 && out.src_index == s.di && out.dst_index == s.dgi);
	LM_CHECK(data_conn(&s)->state == LM_PEER_CONN_FREE);
	LM_CHECK(!take(&s, &out));
}

/* A CLOSE while the read is pending stops the file and sends the mark. */
LM_TEST(peer_file_close_while_pending_sends_the_mark)
{
	session_t s = slow_session();
	peer_out_t out;

	command(&s, "T0004 I0001 CLOSE");
	LM_CHECK(reply_is(&s, "T0004 I0001 CLOSE"));
	LM_CHECK(take(&s, &out) && out.opcode == 0201 && out.src_index == s.di);
	slow_answer = LM_STORE_BYTES;
	lm_peer_step(s.peer);
	LM_CHECK(!take(&s, &out));
}

LM_TEST(peer_file_short_read_after_a_chunk_loses_the_connection)
{
	session_t s = session_open();
	peer_out_t out;

	data_connection(&s, 1);
	command(&s, "T0003 I0001 OPEN READ CHARACTER\215/tree/file/cut.text\215");
	LM_CHECK(reply_starts(&s, "T0003 I0001 OPEN "));
	LM_CHECK(take(&s, &out) && out.opcode == 0200 && out.src_index == s.di && out.nbytes == 488);
	/* The second chunk comes back short. */
	on_data(&s, 07, 100, 1, 1);
	LM_CHECK(take(&s, &out) && out.opcode == 011 && out.src_index == s.di);
	LM_CHECK(data_conn(&s)->state == LM_PEER_CONN_FREE);
}

LM_TEST(peer_file_undata_connection_while_streaming_then_los)
{
	session_t s = session_open();
	peer_out_t out;

	data_connection(&s, 1);
	command(&s, "T0003 I0001 OPEN READ CHARACTER\215/tree/file/big.text\215");
	(void)guest_drain(s.peer, NULL, 0);
	command(&s, "T0004 I0001 UNDATA-CONNECTION");
	LM_CHECK(reply_is(&s, "T0004 I0001 UNDATA-CONNECTION"));
	LM_CHECK(data_conn(&s)->state == LM_PEER_CONN_FREE);
	on_data(&s, 07, 100, 1, 5);
	LM_CHECK(take(&s, &out) && out.opcode == 011 && out.dst_index == s.dgi);
}

LM_TEST(peer_file_reused_handle_replaces_its_data_connection)
{
	session_t s = session_open();
	uint16_t first;
	uint32_t holders = 0;

	data_connection(&s, 5);
	first = s.di;
	data_connection(&s, 5);
	LM_CHECK(s.di != first);
	for (uint32_t i = 0; i < LM_PEER_CONNECTIONS; i++)
		holders += s.peer->conns[i].state != LM_PEER_CONN_FREE &&
		           s.peer->conns[i].kind == LM_PEER_CONN_DATA;
	LM_CHECK(holders == 1);
}

/* Fills every free slot with control connections from guest indexes 0500 on. */
static void
fill_with_controls(lm_peer_t *peer)
{
	for (uint16_t gi = 0500; gi < 0500 + LM_PEER_CONNECTIONS; gi++) {
		bool full = true;

		for (uint32_t i = 0; i < LM_PEER_CONNECTIONS; i++)
			full = full && peer->conns[i].state != LM_PEER_CONN_FREE;
		if (full)
			return;
		(void)guest_open_file(peer, gi);
	}
}

LM_TEST(peer_file_data_connection_evicts_a_forgotten_control_connection)
{
	session_t s = session_open();
	const lm_peer_conn_t *oldest;

	fill_with_controls(s.peer);
	/* 0500 is the oldest connection other than the session's own. */
	oldest = &s.peer->conns[1];
	LM_CHECK(oldest->guest_index == 0500);
	data_connection(&s, 5);
	LM_CHECK(oldest->state != LM_PEER_CONN_OPEN || oldest->guest_index != 0500);
	LM_CHECK(s.peer->conns[(s.ci & 0177u) - 1u].guest_index == s.gi);
}

LM_TEST(peer_file_data_connection_activity_keeps_its_control_connection)
{
	session_t s = session_open();
	guest_packet_t rfc = {.opcode = 01, .src_index = 0700, .data = "FILE 1", .nbytes = 6};
	peer_out_t out;

	data_connection(&s, 5);
	fill_with_controls(s.peer);
	/* The session's control connection is the oldest, but its data connection is heard from. */
	on_data(&s, 07, 100, 0, 5);
	(void)guest_drain(s.peer, NULL, 0);
	LM_CHECK(guest_send(s.peer, &rfc, 0) == LM_PEER_QUEUED);
	lm_peer_step(s.peer);
	LM_CHECK(take(&s, &out) && out.opcode == 02 && out.dst_index == 0700);
	LM_CHECK(s.peer->conns[(s.ci & 0177u) - 1u].guest_index == s.gi);
	LM_CHECK(data_conn(&s)->state == LM_PEER_CONN_OPEN);
}

LM_TEST(peer_mount_invalidates_an_offered_packet)
{
	session_t s = session_open();
	uint32_t count;

	command(&s, "T0001  LOGIN A B ");
	LM_CHECK(lm_peer_next(s.peer, &count) != NULL);
	LM_CHECK(!lm_peer_mount(s.peer, LM_PEER_MOUNT_ROOT, &mem_store));
	LM_CHECK(!lm_peer_taken(s.peer));
}

/* A store that says it never pends but answers pending: the peer takes
 * that as a failure, so a deterministic run never waits on the host. */
LM_TEST(peer_file_pending_from_a_store_that_cannot_pend_loses)
{
	static const lm_store_t liar = {.count = 1, .entry = slow_entry, .read = slow_read};
	session_t s = session_on(peer_deterministic(false, 0), &liar);
	peer_out_t out;

	slow_answer = LM_STORE_PENDING;
	data_connection(&s, 5);
	command(&s, "T0003 I0001 OPEN READ CHARACTER\215/tree/file/slow.text\215");
	LM_CHECK(reply_starts(&s, "T0003 I0001 OPEN "));
	LM_CHECK(take(&s, &out) && out.opcode == 011 && out.src_index == s.di);
	LM_CHECK(data_conn(&s)->state == LM_PEER_CONN_FREE);
}

/* A version 3 pack of one 600-byte file, tree/file/lazy.text, and the lazy
 * store over its index. */
#define LAZY_LENGTH 600u
#define LAZY_NAME "tree/file/lazy.text"
#define LAZY_INDEX (20u + 64u + sizeof(LAZY_NAME) - 1u)
static uint8_t lazy_file[LAZY_INDEX + LAZY_LENGTH];
static uint8_t lazy_buffer[LAZY_LENGTH];
static lm_pack_t lazy_pack;

static void
put32(uint8_t *p, uint32_t v)
{
	for (uint32_t i = 0; i < 4u; i++)
		p[i] = (uint8_t)(v >> (8u * i));
}

static void
lazy_pack_open(void)
{
	uint32_t bad;

	memset(lazy_file, 0, sizeof(lazy_file));
	memcpy(lazy_file, "LMPK", 4);
	put32(lazy_file + 4, 3);
	put32(lazy_file + 8, 1);
	put32(lazy_file + 12, sizeof(LAZY_NAME) - 1u);
	put32(lazy_file + 16, LAZY_LENGTH);
	put32(lazy_file + 24, sizeof(LAZY_NAME) - 1u);
	put32(lazy_file + 40, LAZY_LENGTH);
	memcpy(lazy_file + 52, LAZY_NAME, sizeof(LAZY_NAME) - 1u);
	for (uint32_t i = 0; i < LAZY_LENGTH; i++)
		lazy_file[LAZY_INDEX + i] = (uint8_t)('a' + i % 26u);
	lm_sha256(lazy_file + LAZY_INDEX, LAZY_LENGTH, lazy_file + 52 + sizeof(LAZY_NAME) - 1u);
	LM_CHECK(lm_pack_open_index(lazy_file, LAZY_INDEX, sizeof(lazy_file), lazy_buffer, sizeof(lazy_buffer),
	                            &lazy_pack, &bad) == LM_PACK_OK);
}

/* An interactive session reading tree/file/lazy.text from the lazy pack, the
 * OPEN reply taken and the read pending; *f is the host's fetch. */
static session_t
lazy_session(lm_pack_fetch_t *f)
{
	session_t s;
	peer_out_t out;

	lazy_pack_open();
	s = session_on(peer_interactive(), &lazy_pack.store);
	data_connection(&s, 5);
	command(&s, "T0003 I0001 OPEN READ CHARACTER\215/" LAZY_NAME "\215");
	LM_CHECK(reply_starts(&s, "T0003 I0001 OPEN "));
	LM_CHECK(!take(&s, &out));
	LM_CHECK(lm_pack_wanted(&lazy_pack, f));
	LM_CHECK(f->first == 0 && f->last == 0 && f->offset == LAZY_INDEX && f->length == LAZY_LENGTH);
	LM_CHECK(probe_answered(&s));
	return s;
}

/* The peer over a real lazy pack: the file streams once the host
 * supplies its verified bytes. */
LM_TEST(peer_file_lazy_pack_streams_once_supplied)
{
	lm_pack_fetch_t f;
	session_t s = lazy_session(&f);
	peer_out_t out;

	LM_CHECK(lm_pack_supply(&lazy_pack, 0, lazy_file + f.offset, f.length));
	lm_peer_step(s.peer);
	LM_CHECK(take(&s, &out) && out.opcode == 0200 && out.nbytes == 488);
	LM_CHECK(memcmp(out.data, lazy_file + LAZY_INDEX, 488) == 0);
	LM_CHECK(take(&s, &out) && out.opcode == 0200 && out.nbytes == LAZY_LENGTH - 488u);
	LM_CHECK(take(&s, &out) && out.opcode == 014);
}

/* Bytes that do not match the digest fail the read: the guest sees LOS,
 * never the wrong bytes; so does a fetch the host reports failed. */
LM_TEST(peer_file_lazy_pack_mismatch_or_failed_fetch_loses)
{
	lm_pack_fetch_t f;
	session_t s = lazy_session(&f);
	peer_out_t out;
	uint8_t wrong[LAZY_LENGTH];

	memcpy(wrong, lazy_file + f.offset, LAZY_LENGTH);
	wrong[100] ^= 1;
	LM_CHECK(lm_pack_supply(&lazy_pack, 0, wrong, LAZY_LENGTH));
	lm_peer_step(s.peer);
	LM_CHECK(take(&s, &out) && out.opcode == 011 && out.src_index == s.di);
	LM_CHECK(data_conn(&s)->state == LM_PEER_CONN_FREE);
	LM_CHECK(!take(&s, &out));

	s = lazy_session(&f);
	LM_CHECK(lm_pack_fetch_failed(&lazy_pack, &f));
	lm_peer_step(s.peer);
	LM_CHECK(take(&s, &out) && out.opcode == 011 && out.src_index == s.di);
	LM_CHECK(data_conn(&s)->state == LM_PEER_CONN_FREE);
}

/* --- Writing to /download/ (section 5.6) and the upload store (6.3) --- */

/* 2026-12-03 00:00:00 GMT in seconds since 1900: 12/02/26 19:00:00 at UTC-5. */
#define WRITE_START UINT64_C(4005244800)
#define WRITE_DATE "12/02/26 19:00:00"

/* The test's sink: what the peer handed it, and whether it refuses. */
typedef struct test_sink {
	uint32_t begins, finishes, discards;
	char name[LM_STORE_NAME_MAX];
	uint32_t name_len;
	lm_sink_mode_t mode;
	uint8_t bytes[2048];
	uint32_t n;
	uint64_t time;
	bool refuse_begin, refuse_append;
} test_sink_t;

static test_sink_t sk;

static void *
sk_begin(const lm_sink_t *sink, const char *name, uint32_t name_len, lm_sink_mode_t mode)
{
	(void)sink;
	if (sk.refuse_begin)
		return NULL;
	sk.begins++;
	memcpy(sk.name, name, name_len);
	sk.name_len = name_len;
	sk.mode = mode;
	sk.n = 0;
	return &sk;
}

static bool
sk_append(const lm_sink_t *sink, void *file, const uint8_t *bytes, uint32_t count)
{
	(void)sink;
	LM_CHECK(file == &sk);
	if (sk.refuse_append || count > sizeof(sk.bytes) - sk.n)
		return false;
	memcpy(sk.bytes + sk.n, bytes, count);
	sk.n += count;
	return true;
}

static void
sk_finish(const lm_sink_t *sink, void *file, uint64_t time)
{
	(void)sink;
	LM_CHECK(file == &sk);
	sk.finishes++;
	sk.time = time;
}

static void
sk_discard(const lm_sink_t *sink, void *file)
{
	(void)sink;
	LM_CHECK(file == &sk);
	sk.discards++;
}

static const lm_sink_t test_sink = {.begin = sk_begin, .append = sk_append, .finish = sk_finish,
                                    .discard = sk_discard};

static lm_peer_config_t
writing_config(lm_peer_download_limits_t limits)
{
	lm_peer_config_t config = peer_mit_config();

	config.time_mode = LM_PEER_TIME_DETERMINISTIC;
	config.has_start_time = true;
	config.start_time = WRITE_START;
	config.sink = &test_sink;
	config.limits = limits;
	return config;
}

/* A session whose peer has the test's sink with limits, its data connection open. */
static session_t
session_writing(lm_peer_download_limits_t limits)
{
	lm_peer_config_t config = writing_config(limits);
	session_t s;

	LM_CHECK(lm_peer_init(&test_peer, &config));
	sk = (test_sink_t){0};
	s = session_on(&test_peer, &mem_store);
	data_connection(&s, 5);
	return s;
}

/* The guest's controlled packet on the data connection, then a step. */
static void
send_data(session_t *s, uint32_t opcode, uint16_t number, const void *bytes, uint32_t n)
{
	guest_packet_t p = {.opcode = opcode, .dst_index = s->di, .src_index = s->dgi,
	                    .number = number, .data = bytes, .nbytes = n};

	LM_CHECK(guest_send(s->peer, &p, 0) == LM_PEER_QUEUED);
	lm_peer_step(s->peer);
}

/* Whether the peer lost the data connection: a LOS from it, and the slot free. */
static bool
lost(session_t *s)
{
	peer_out_t out;
	bool los = false;

	while (guest_take(s->peer, &out))
		los = los || (out.opcode == 011 && out.src_index == s->di);
	return los && data_conn(s)->state == LM_PEER_CONN_FREE;
}

static const char OPEN_NOTES[] = "T0003 O0001 OPEN WRITE CHARACTER\215/download/notes.text\215";
static const char NOTES_REPLY[] = "T0003 O0001 OPEN " WRITE_DATE " 0 NIL T LISPM\215/download/notes.text\215";

LM_TEST(peer_write_accepts_each_form_and_replies_with_the_time_of_day)
{
	static const struct {
		const char *command, *reply;
		lm_sink_mode_t mode;
	} cases[] = {
		{"T0003 O0001 OPEN WRITE CHARACTER\215/download/notes.text\215", NOTES_REPLY, LM_SINK_CHARACTER},
		{"T0003 O0001 OPEN WRITE DEFAULT BYTE-SIZE 8\215/DOWNLOAD//notes.text\215", NOTES_REPLY,
		 LM_SINK_CHARACTER},
		{"T0003 O0001 OPEN WRITE BINARY\215/download/b.qfasl\215",
		 "T0003 O0001 OPEN " WRITE_DATE " 0 NIL NIL LISPM\215/download/b.qfasl\215", LM_SINK_BINARY},
		{"T0003 O0001 OPEN WRITE BINARY BYTE-SIZE 16 IF-EXISTS SUPERSEDE\215/download/b.qfasl\215",
		 "T0003 O0001 OPEN " WRITE_DATE " 0 NIL NIL LISPM\215/download/b.qfasl\215", LM_SINK_BINARY},
		{"T0003 O0001 OPEN WRITE CHARACTER IF-EXISTS NEW-VERSION IF-DOES-NOT-EXIST CREATE "
		 "ESTIMATED-LENGTH 16777216 PRESERVE-DATES INHIBIT-LINKS\215/download/notes.text\215",
		 NOTES_REPLY, LM_SINK_CHARACTER},
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		session_t s = session_writing(LM_PEER_DOWNLOAD_LIMITS);

		command(&s, cases[i].command);
		LM_CHECK(reply_is(&s, cases[i].reply));
		LM_CHECK(sk.begins == 1 && sk.mode == cases[i].mode);
		LM_CHECK(s.peer->session_files == 1);
	}
}

LM_TEST(peer_write_refusals_acc_ukc_ner_ibs_fnf_and_nmr)
{
	static const exchange_t cases[] = {
		{"T0003 O0001 OPEN WRITE CHARACTER\215/download/a/b\215", "T0003 O0001 ERROR ACC F "},
		{"T0003 O0001 OPEN WRITE CHARACTER\215/download/.hidden\215", "T0003 O0001 ERROR ACC F "},
		{"T0003 O0001 OPEN WRITE CHARACTER\215/download/\215", "T0003 O0001 ERROR ACC F "},
		{"T0003 O0001 OPEN WRITE CHARACTER\215/download/a b\215", "T0003 O0001 ERROR ACC F "},
		{"T0003 O0001 OPEN WRITE CHARACTER\215/download/..\215", "T0003 O0001 ERROR ACC F "},
		{"T0003 O0001 OPEN WRITE CHARACTER\215/tree/new\215", "T0003 O0001 ERROR ACC F "},
		{"T0003 O0001 OPEN WRITE CHARACTER\215/upload/new\215", "T0003 O0001 ERROR ACC F "},
		{"T0003 O0001 OPEN WRITE CHARACTER\215/user/lispm.init\215", "T0003 O0001 ERROR ACC F "},
		{"T0003 O0001 OPEN WRITE CHARACTER\215download/x\215", "T0003 O0001 ERROR ACC F "},
		{"T0003 I0001 OPEN WRITE CHARACTER\215/download/x\215", "T0003 I0001 ERROR UKC F "},
		{"T0003  OPEN WRITE CHARACTER\215/download/x\215", "T0003  ERROR UKC F "},
		{"T0003 O0001 OPEN WRITE BINARY BYTE-SIZE 8\215/download/x\215", "T0003 O0001 ERROR IBS F "},
		{"T0003 O0001 OPEN WRITE CHARACTER BYTE-SIZE 16\215/download/x\215", "T0003 O0001 ERROR IBS F "},
		{"T0003 O0001 OPEN WRITE CHARACTER DELETED\215/download/x\215", "T0003 O0001 ERROR UKC F "},
		{"T0003 O0001 OPEN WRITE CHARACTER TEMPORARY\215/download/x\215", "T0003 O0001 ERROR UKC F "},
		{"T0003 O0001 OPEN WRITE CHARACTER RAW\215/download/x\215", "T0003 O0001 ERROR UKC F "},
		{"T0003 O0001 OPEN WRITE CHARACTER SUPER\215/download/x\215", "T0003 O0001 ERROR UKC F "},
		{"T0003 O0001 OPEN WRITE CHARACTER SUBMIT\215/download/x\215", "T0003 O0001 ERROR UKC F "},
		{"T0003 O0001 OPEN WRITE CHARACTER IF-EXISTS FOO\215/download/x\215", "T0003 O0001 ERROR UKC F "},
		{"T0003 O0001 OPEN WRITE CHARACTER IF-DOES-NOT-EXIST NIL\215/download/x\215",
		 "T0003 O0001 ERROR UKC F "},
		{"T0003 O0001 OPEN WRITE CHARACTER IF-DOES-NOT-EXIST ERROR\215/download/x\215",
		 "T0003 O0001 ERROR FNF F "},
		{"T0003 O0001 OPEN WRITE CHARACTER ESTIMATED-LENGTH 16777217\215/download/x\215",
		 "T0003 O0001 ERROR NMR F "},
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		session_t s = session_writing(LM_PEER_DOWNLOAD_LIMITS);

		command(&s, cases[i].command);
		LM_CHECK(reply_starts(&s, cases[i].reply));
		LM_CHECK(sk.begins == 0 && s.peer->session_files == 0);
	}
}

LM_TEST(peer_write_without_downloads_gets_acc_and_ner_for_a_second_write)
{
	session_t s = session_open();

	data_connection(&s, 5);
	command(&s, OPEN_NOTES);
	LM_CHECK(reply_starts(&s, "T0003 O0001 ERROR ACC F "));

	s = session_writing(LM_PEER_DOWNLOAD_LIMITS);
	command(&s, OPEN_NOTES);
	LM_CHECK(reply_is(&s, NOTES_REPLY));
	command(&s, "T0004 O0001 OPEN WRITE CHARACTER\215/download/other\215");
	LM_CHECK(reply_starts(&s, "T0004 O0001 ERROR NER F "));
	sk.refuse_begin = true;
	s = session_writing(LM_PEER_DOWNLOAD_LIMITS);
	sk.refuse_begin = true;
	command(&s, OPEN_NOTES);
	LM_CHECK(reply_starts(&s, "T0003 O0001 ERROR NMR F "));
}

LM_TEST(peer_write_translates_characters_back_and_close_hands_the_file_over)
{
	session_t s = session_writing(LM_PEER_DOWNLOAD_LIMITS);
	static const uint8_t data[] = {'a', 0215, 0211, 'b', 0210, 0214, 015, 0177, 0212};
	peer_out_t out;

	command(&s, OPEN_NOTES);
	LM_CHECK(reply_is(&s, NOTES_REPLY));
	send_data(&s, 0200, 101, data, sizeof(data));
	/* The consumed packet is acknowledged by an STS though the peer sends nothing else. */
	LM_CHECK(guest_take(s.peer, &out) && out.opcode == 07 && out.src_index == s.di && out.ack == 101);
	send_data(&s, 0201, 102, NULL, 0); /* a mark is not data */
	send_data(&s, 014, 103, NULL, 0);
	LM_CHECK(sk.n == 9 && memcmp(sk.bytes, "a\n\tb\b\f\r\177\212", 9) == 0 && sk.finishes == 0);
	command(&s, "T0004 O0001 CLOSE");
	LM_CHECK(reply_is(&s, "T0004 O0001 CLOSE " WRITE_DATE " 9\215/download/notes.text\215"));
	LM_CHECK(sk.finishes == 1 && sk.discards == 0 && sk.time == WRITE_START);
	LM_CHECK(sk.name_len == 10 && memcmp(sk.name, "notes.text", 10) == 0);
	LM_CHECK(s.peer->open_bytes == 0 && s.peer->session_bytes == 9);
	/* The handle is free for the next file. */
	command(&s, "T0005 O0001 OPEN WRITE CHARACTER\215/download/second\215");
	LM_CHECK(reply_starts(&s, "T0005 O0001 OPEN "));
}

LM_TEST(peer_write_binary_elements_go_in_byte_order_and_close_counts_elements)
{
	session_t s = session_writing(LM_PEER_DOWNLOAD_LIMITS);
	static const uint8_t data[] = {0150, 0306, 0260, 0163};

	command(&s, "T0003 O0001 OPEN WRITE BINARY\215/download/b.qfasl\215");
	LM_CHECK(reply_starts(&s, "T0003 O0001 OPEN "));
	send_data(&s, 0300, 101, data, sizeof(data));
	send_data(&s, 014, 102, NULL, 0);
	command(&s, "T0004 O0001 CLOSE");
	LM_CHECK(reply_is(&s, "T0004 O0001 CLOSE " WRITE_DATE " 2\215/download/b.qfasl\215"));
	LM_CHECK(sk.n == 4 && memcmp(sk.bytes, data, 4) == 0 && sk.finishes == 1);
}

/*
 * A write's OPEN and CLOSE replies give the time of day at the configured
 * zone: WRITE_START, 2026-12-03 00:00 GMT, at AMS's zone -1 (from 4401).
 */
LM_TEST(peer_write_replies_give_the_time_of_day_at_the_configured_zone)
{
	lm_peer_config_t config = writing_config(LM_PEER_DOWNLOAD_LIMITS);
	static const uint8_t data[] = {'a'};
	session_t s;

	LM_CHECK(lm_peer_site_config(&config, 04401u) != NULL && config.zone == -1);
	LM_CHECK(lm_peer_init(&test_peer, &config));
	sk = (test_sink_t){0};
	s = session_on(&test_peer, &mem_store);
	data_connection(&s, 5);
	command(&s, OPEN_NOTES);
	LM_CHECK(reply_is(&s, "T0003 O0001 OPEN 12/03/26 01:00:00 0 NIL T LISPM\215/download/notes.text\215"));
	send_data(&s, 0200, 101, data, sizeof(data));
	send_data(&s, 014, 102, NULL, 0);
	command(&s, "T0004 O0001 CLOSE");
	LM_CHECK(reply_is(&s, "T0004 O0001 CLOSE 12/03/26 01:00:00 1\215/download/notes.text\215"));
	LM_CHECK(sk.finishes == 1);
}

/* Each failure discards the file and loses the data connection; CLOSE then names no handle. */
LM_TEST(peer_write_failures_lose_the_data_connection_and_discard_the_file)
{
	static const uint8_t two[] = {'x', 'y'};
	lm_peer_download_limits_t small = LM_PEER_DOWNLOAD_LIMITS;

	for (int failure = 0; failure < 5; failure++) {
		session_t s;

		small.file_bytes = failure == 3 ? 3u : LM_PEER_DOWNLOAD_FILE_MAX;
		s = session_writing(small);
		command(&s, failure == 1 ? "T0003 O0001 OPEN WRITE BINARY\215/download/b\215" : OPEN_NOTES);
		LM_CHECK(reply_starts(&s, "T0003 O0001 OPEN "));
		switch (failure) {
		case 0: /* a binary packet on a character file */
			send_data(&s, 0300, 101, two, 2);
			break;
		case 1: /* half an element */
			send_data(&s, 0300, 101, two, 1);
			break;
		case 2: /* data after EOF */
			send_data(&s, 014, 101, NULL, 0);
			send_data(&s, 0200, 102, two, 2);
			break;
		case 3: /* past the file limit: 2 bytes fit, the next 2 do not */
			send_data(&s, 0200, 101, two, 2);
			send_data(&s, 0200, 102, two, 2);
			break;
		default: /* the sink refuses */
			sk.refuse_append = true;
			send_data(&s, 0200, 101, two, 2);
			break;
		}
		LM_CHECK(lost(&s));
		LM_CHECK(sk.discards == 1 && sk.finishes == 0 && s.peer->open_bytes == 0);
		command(&s, "T0004 O0001 CLOSE");
		LM_CHECK(reply_starts(&s, "T0004 O0001 ERROR UKC F "));
	}
}

LM_TEST(peer_write_delete_discards_and_close_hands_nothing_over)
{
	session_t s = session_writing(LM_PEER_DOWNLOAD_LIMITS);

	command(&s, OPEN_NOTES);
	LM_CHECK(reply_is(&s, NOTES_REPLY));
	send_data(&s, 0200, 101, "abc", 3);
	command(&s, "T0004 I0001 DELETE");
	LM_CHECK(reply_starts(&s, "T0004 I0001 ERROR ACC F "));
	command(&s, "T0005 O0001 DELETE");
	LM_CHECK(reply_is(&s, "T0005 O0001 DELETE"));
	LM_CHECK(sk.discards == 1 && s.peer->open_bytes == 0);
	command(&s, "T0006 O0001 DELETE");
	LM_CHECK(reply_starts(&s, "T0006 O0001 ERROR ACC F "));
	send_data(&s, 0200, 102, "de", 2); /* ignored: no file is being written */
	command(&s, "T0007 O0001 CLOSE");
	LM_CHECK(reply_is(&s, "T0007 O0001 CLOSE " WRITE_DATE " 3\215/download/notes.text\215"));
	LM_CHECK(sk.finishes == 0 && sk.discards == 1 && sk.n == 3);
}

LM_TEST(peer_write_close_without_eof_discards_the_file)
{
	session_t s = session_writing(LM_PEER_DOWNLOAD_LIMITS);

	command(&s, OPEN_NOTES);
	LM_CHECK(reply_is(&s, NOTES_REPLY));
	send_data(&s, 0200, 101, "ab", 2);
	command(&s, "T0004 O0001 CLOSE");
	LM_CHECK(reply_is(&s, "T0004 O0001 CLOSE " WRITE_DATE " 2\215/download/notes.text\215"));
	LM_CHECK(sk.finishes == 0 && sk.discards == 1);
}

LM_TEST(peer_write_change_properties_on_an_output_handle_gets_ukc)
{
	session_t s = session_writing(LM_PEER_DOWNLOAD_LIMITS);

	command(&s, "T0003  CHANGE-PROPERTIES\215/download/x\215AUTHOR LISPM\215");
	LM_CHECK(reply_starts(&s, "T0003  ERROR ACC F "));
	command(&s, "T0004 O0001 CHANGE-PROPERTIES\215AUTHOR LISPM\215");
	LM_CHECK(reply_starts(&s, "T0004 O0001 ERROR ACC F "));
	command(&s, "T0005 O0001 OPEN WRITE CHARACTER\215/download/x\215");
	LM_CHECK(reply_starts(&s, "T0005 O0001 OPEN "));
	command(&s, "T0006 O0001 CHANGE-PROPERTIES\215AUTHOR LISPM\215");
	LM_CHECK(reply_starts(&s, "T0006 O0001 ERROR UKC F "));
	/* The write goes on. */
	send_data(&s, 0200, 101, "ok", 2);
	send_data(&s, 014, 102, NULL, 0);
	command(&s, "T0007 O0001 CLOSE");
	LM_CHECK(reply_starts(&s, "T0007 O0001 CLOSE ") && sk.finishes == 1);
}

LM_TEST(peer_write_data_on_a_connection_without_an_output_file_is_ignored)
{
	session_t s = session_writing(LM_PEER_DOWNLOAD_LIMITS);
	peer_out_t out;

	send_data(&s, 0200, 101, "ab", 2);
	send_data(&s, 0300, 102, "ab", 2);
	send_data(&s, 014, 103, NULL, 0);
	send_data(&s, 0201, 104, NULL, 0);
	LM_CHECK(guest_take(s.peer, &out) && out.opcode == 07 && out.ack == 104);
	LM_CHECK(!guest_take(s.peer, &out));
	LM_CHECK(data_conn(&s)->state == LM_PEER_CONN_OPEN && sk.begins == 0);
}

LM_TEST(peer_download_is_never_found_by_a_read)
{
	session_t s = session_writing(LM_PEER_DOWNLOAD_LIMITS);

	command(&s, "T0003  OPEN PROBE CHARACTER\215/download/notes.text\215");
	LM_CHECK(reply_starts(&s, "T0003  ERROR FNF F "));
	command(&s, "T0004 I0001 OPEN READ CHARACTER\215/download/notes.text\215");
	LM_CHECK(reply_starts(&s, "T0004 I0001 ERROR FNF F "));
}

/* The open total, the session's files and the session's bytes (section 10). */
LM_TEST(peer_write_limits_give_nmr_at_open_and_los_for_data)
{
	lm_peer_download_limits_t l = LM_PEER_DOWNLOAD_LIMITS;
	session_t s;

	l.open_bytes = 4;
	s = session_writing(l);
	command(&s, OPEN_NOTES);
	LM_CHECK(reply_is(&s, NOTES_REPLY));
	send_data(&s, 0200, 101, "abcd", 4);
	command(&s, "T0004  DATA-CONNECTION I0002 O0002");
	command(&s, "T0005 O0002 OPEN WRITE CHARACTER\215/download/x\215");
	LM_CHECK(lm_peer_next(s.peer, &(uint32_t){0}) != NULL);
	{
		peer_out_t out;
		bool nmr = false;

		while (take(&s, &out))
			nmr = nmr || (out.src_index == s.ci && data_is(&out, "T0005 O0002 ERROR NMR F No room for the download"));
		LM_CHECK(nmr);
	}
	send_data(&s, 0200, 102, "e", 1);
	LM_CHECK(lost(&s));

	l = LM_PEER_DOWNLOAD_LIMITS;
	l.session_files = 1;
	s = session_writing(l);
	command(&s, OPEN_NOTES);
	LM_CHECK(reply_is(&s, NOTES_REPLY));
	command(&s, "T0004 O0001 CLOSE");
	LM_CHECK(reply_starts(&s, "T0004 O0001 CLOSE "));
	command(&s, "T0005 O0001 OPEN WRITE CHARACTER\215/download/x\215");
	LM_CHECK(reply_starts(&s, "T0005 O0001 ERROR NMR F "));

	l = LM_PEER_DOWNLOAD_LIMITS;
	l.session_bytes = 3;
	s = session_writing(l);
	command(&s, OPEN_NOTES);
	LM_CHECK(reply_is(&s, NOTES_REPLY));
	send_data(&s, 0200, 101, "abcd", 4);
	LM_CHECK(lost(&s));
}

LM_TEST(peer_init_refuses_a_sink_it_cannot_serve)
{
	lm_peer_config_t c = writing_config(LM_PEER_DOWNLOAD_LIMITS);
	lm_sink_t partial = test_sink;

	LM_CHECK(lm_peer_init(&test_peer, &c));
	c.has_start_time = false;
	LM_CHECK(!lm_peer_init(&test_peer, &c));
	c = writing_config(LM_PEER_DOWNLOAD_LIMITS);
	c.limits.file_bytes = 0;
	LM_CHECK(!lm_peer_init(&test_peer, &c));
	c = writing_config(LM_PEER_DOWNLOAD_LIMITS);
	c.limits.file_bytes = LM_PEER_DOWNLOAD_FILE_MAX + 1u;
	LM_CHECK(!lm_peer_init(&test_peer, &c));
	c = writing_config(LM_PEER_DOWNLOAD_LIMITS);
	c.limits.session_files = 257;
	LM_CHECK(!lm_peer_init(&test_peer, &c));
	partial.discard = NULL;
	c = writing_config(LM_PEER_DOWNLOAD_LIMITS);
	c.sink = &partial;
	LM_CHECK(!lm_peer_init(&test_peer, &c));
}

/* Closing the control connection drops a file being written, through the sink. */
LM_TEST(peer_write_released_with_its_connection_is_discarded)
{
	session_t s = session_writing(LM_PEER_DOWNLOAD_LIMITS);
	guest_packet_t cls = {.opcode = 03, .dst_index = s.ci, .src_index = s.gi};

	command(&s, OPEN_NOTES);
	LM_CHECK(reply_is(&s, NOTES_REPLY));
	send_data(&s, 0200, 101, "abc", 3);
	LM_CHECK(guest_send(s.peer, &cls, 0) == LM_PEER_QUEUED);
	lm_peer_step(s.peer);
	LM_CHECK(sk.discards == 1 && sk.finishes == 0 && s.peer->open_bytes == 0);
}

/* The upload store. */

static lm_upload_t uploads;
static uint8_t upload_bytes[(16u << 20) + 1u];

LM_TEST(upload_store_refuses_each_rule_of_section_6_3)
{
	static char long_name[256];
	char name[8];

	memset(long_name, 'a', sizeof(long_name));
	lm_upload_open(&uploads);
	LM_CHECK(lm_upload_add(&uploads, "a/b", 3, upload_bytes, 1, 0) == LM_UPLOAD_BAD_NAME);
	LM_CHECK(lm_upload_add(&uploads, ".x", 2, upload_bytes, 1, 0) == LM_UPLOAD_BAD_NAME);
	LM_CHECK(lm_upload_add(&uploads, "", 0, upload_bytes, 1, 0) == LM_UPLOAD_BAD_NAME);
	LM_CHECK(lm_upload_add(&uploads, "a b", 3, upload_bytes, 1, 0) == LM_UPLOAD_BAD_NAME);
	LM_CHECK(lm_upload_add(&uploads, "caf\303\251", 5, upload_bytes, 1, 0) == LM_UPLOAD_BAD_NAME);
	LM_CHECK(lm_upload_add(&uploads, long_name, 256, upload_bytes, 1, 0) == LM_UPLOAD_BAD_NAME);
	LM_CHECK(lm_upload_add(&uploads, long_name, 255, upload_bytes, 1, 0) == LM_UPLOAD_OK);
	LM_CHECK(lm_upload_add(&uploads, "Notes", 5, upload_bytes, 1, 0) == LM_UPLOAD_OK);
	LM_CHECK(lm_upload_add(&uploads, "NOTES", 5, upload_bytes, 1, 0) == LM_UPLOAD_DUPLICATE);
	LM_CHECK(lm_upload_add(&uploads, "big", 3, upload_bytes, (16u << 20) + 1u, 0) == LM_UPLOAD_TOO_LARGE);
	LM_CHECK(lm_upload_add(&uploads, "late", 4, upload_bytes, 1, LM_STORE_MTIME_LIMIT) == LM_UPLOAD_BAD_TIME);
	/* 64 MiB in all: four files of 16 MiB fill it with the two above. */
	for (int i = 0; i < 3; i++) {
		name[0] = 'f';
		name[1] = (char)('0' + i);
		LM_CHECK(lm_upload_add(&uploads, name, 2, upload_bytes, 16u << 20, 0) == LM_UPLOAD_OK);
	}
	LM_CHECK(lm_upload_add(&uploads, "f3", 2, upload_bytes, (16u << 20) - 1u, 0) == LM_UPLOAD_TOTAL);
	LM_CHECK(lm_upload_add(&uploads, "f3", 2, upload_bytes, (16u << 20) - 2u, 0) == LM_UPLOAD_OK);
	LM_CHECK(uploads.store.count == 6 && uploads.total == UINT64_C(64) << 20);
	/* 256 files at most. */
	lm_upload_open(&uploads);
	for (uint32_t i = 0; i < LM_UPLOAD_FILES_MAX; i++) {
		name[0] = (char)('a' + i / 26u / 26u);
		name[1] = (char)('a' + i / 26u % 26u);
		name[2] = (char)('a' + i % 26u);
		LM_CHECK(lm_upload_add(&uploads, name, 3, upload_bytes, 0, 0) == LM_UPLOAD_OK);
	}
	LM_CHECK(lm_upload_add(&uploads, "zzz", 3, upload_bytes, 0, 0) == LM_UPLOAD_TOO_MANY);
}

LM_TEST(upload_store_computes_the_qfasl_flag_and_serves_by_open)
{
	static const uint8_t qfasl[] = {0150, 0306, 0260, 0163, 1, 2};
	session_t s = session_open();

	lm_upload_open(&uploads);
	LM_CHECK(lm_peer_mount(s.peer, LM_PEER_MOUNT_UPLOAD, &uploads.store));
	LM_CHECK(lm_upload_add(&uploads, "a.qfasl", 7, qfasl, sizeof(qfasl), 536457600) == LM_UPLOAD_OK);
	LM_CHECK(lm_upload_add(&uploads, "b.text", 6, qfasl + 1, 4, 536457600) == LM_UPLOAD_OK);
	command(&s, "T0001  OPEN PROBE BINARY\215/upload/A.QFASL\215");
	LM_CHECK(reply_is(&s, "T0001  OPEN 12/31/86 19:00:00 3 T NIL LISPM\215/upload/a.qfasl\215"));
	command(&s, "T0002  OPEN PROBE CHARACTER\215/upload/b.text\215");
	LM_CHECK(reply_is(&s, "T0002  OPEN 12/31/86 19:00:00 4 NIL T LISPM\215/upload/b.text\215"));
	/* An entry added between slices is found by the next OPEN. */
	command(&s, "T0003  OPEN PROBE CHARACTER\215/upload/c\215");
	LM_CHECK(reply_starts(&s, "T0003  ERROR FNF F "));
	LM_CHECK(lm_upload_add(&uploads, "c", 1, qfasl, 1, 536457600) == LM_UPLOAD_OK);
	command(&s, "T0004  OPEN PROBE CHARACTER\215/upload/c\215");
	LM_CHECK(reply_starts(&s, "T0004  OPEN "));
}

/* An entry is never redirected: one that sorts first, added during a read, leaves the read's bytes. */
LM_TEST(upload_store_entry_added_during_a_read_leaves_its_bytes)
{
	static uint8_t later[600];
	static const uint8_t first[600] = {0};
	session_t s = session_open();
	peer_out_t out;
	uint32_t got = 0;

	for (uint32_t i = 0; i < sizeof(later); i++)
		later[i] = (uint8_t)('a' + i % 26u);
	lm_upload_open(&uploads);
	LM_CHECK(lm_peer_mount(s.peer, LM_PEER_MOUNT_UPLOAD, &uploads.store));
	LM_CHECK(lm_upload_add(&uploads, "m", 1, later, sizeof(later), 0) == LM_UPLOAD_OK);
	data_connection(&s, 1);
	command(&s, "T0003 I0001 OPEN READ CHARACTER\215/upload/m\215");
	LM_CHECK(reply_starts(&s, "T0003 I0001 OPEN "));
	LM_CHECK(take(&s, &out) && out.src_index == s.di && out.nbytes == LM_PEER_MAX_BYTES);
	LM_CHECK(memcmp(out.data, later, LM_PEER_MAX_BYTES) == 0);
	got = out.nbytes;
	LM_CHECK(lm_upload_add(&uploads, "a", 1, first, sizeof(first), 0) == LM_UPLOAD_OK);
	/* The window of 1 reopens when the guest acknowledges the first packet. */
	on_data(&s, 07, 0, out.number, 1);
	LM_CHECK(take(&s, &out) && out.src_index == s.di && out.nbytes == sizeof(later) - got);
	LM_CHECK(memcmp(out.data, later + got, out.nbytes) == 0);
	/* The lookup relies on no order: the table now holds "m" before "a". */
	command(&s, "T0004  OPEN PROBE CHARACTER\215/upload/M\215");
	LM_CHECK(reply_starts(&s, "T0004  OPEN "));
}

/* Listing and completion (section 5.8). */

/*
 * The table listings walk, which each test sets and changes: names at
 * three depths in the store's order, a subdirectory whose entries sort
 * among its parent's files (net/chaos/), and near misses for each
 * pattern form. Reads give 'x' bytes and are counted.
 */
typedef struct dir_entry {
	const char *name;
	uint64_t mtime;
	uint32_t length;
	bool qfasl;
} dir_entry_t;

/* T86 is 12/31/86 19:00:00 at UTC-5; T87 a day, an hour, a minute and a second later. */
#define T86 UINT64_C(536457600)
#define T87 (T86 + 86400u + 3661u)
#define D86 "12/31/86 19:00:00"
#define D87 "01/01/87 20:01:01"
#define D69 "12/31/69 19:00:00"

static const dir_entry_t TREE[] = {
	{"tree/a.lisp", T86, 10, false},
	{"tree/doc/readme", T86, 5, false},
	{"tree/file/.lisp", T87, 1, false},
	{"tree/file/afs.lisp", T86, 1, false},
	{"tree/file/fs", T86, 2, false},
	{"tree/file/fs.lisp", T86, 11, false},
	{"tree/file/fs.qfasl", T86, 10244, true},
	{"tree/file/fs.tar.gz", T86, 3, false},
	{"tree/file/fsacc.lisp", T86, 4, false},
	{"tree/file/fsacc.qfasl", T86, 6, true},
	{"tree/file/sub/deep.lisp", T86, 7, false},
	{"tree/net/a.lisp", T86, 1, false},
	{"tree/net/chaos/x.lisp", T87, 1, false},
	{"tree/net/z.lisp", T86, 1, false},
};
#define TREE_ENTRIES (uint32_t)(sizeof(TREE) / sizeof(TREE[0]))

#define DIR_MAX 24u
static dir_entry_t dir_table[DIR_MAX];
static uint32_t dir_reads;

static lm_store_entry_t
dir_entry(const lm_store_t *store, uint32_t index)
{
	if (index >= store->count)
		return (lm_store_entry_t){.name = "", .name_len = 0};
	return (lm_store_entry_t){.name = dir_table[index].name,
	                          .name_len = (uint32_t)strlen(dir_table[index].name),
	                          .length = dir_table[index].length,
	                          .mtime = dir_table[index].mtime,
	                          .qfasl = dir_table[index].qfasl};
}

static lm_store_read_t
dir_read(const lm_store_t *store, uint32_t index, uint32_t offset, uint32_t count, uint8_t *dst)
{
	dir_reads++;
	if (index >= store->count || offset > dir_table[index].length || count > dir_table[index].length - offset)
		return LM_STORE_FAILED;
	memset(dst, 'x', count);
	return LM_STORE_BYTES;
}

static lm_store_t dir_store = {.entry = dir_entry, .read = dir_read};

/* Puts e at index i of the table, moving the later entries up. */
static void
dir_insert(uint32_t i, dir_entry_t e)
{
	LM_CHECK(dir_store.count < DIR_MAX && i <= dir_store.count);
	memmove(dir_table + i + 1, dir_table + i, (dir_store.count - i) * sizeof(dir_table[0]));
	dir_table[i] = e;
	dir_store.count++;
}

/* Takes the entry at index i out of the table. */
static void
dir_remove(uint32_t i)
{
	memmove(dir_table + i, dir_table + i + 1, (dir_store.count - i - 1u) * sizeof(dir_table[0]));
	dir_store.count--;
}

/* A session over TREE, its names under tree/, at the root, with the data connection open. */
static session_t
dir_session(lm_peer_t *peer)
{
	session_t s;

	memcpy(dir_table, TREE, sizeof(TREE));
	dir_store.count = TREE_ENTRIES;
	dir_reads = 0;
	s = session_on(peer, &dir_store);
	data_connection(&s, 128);
	return s;
}

/* The records of a listing, as the stream spells them. */
#define R "\215"
#define HEADER R R
#define FILE8(path, date, length) \
	path R "BYTE-SIZE 8" R "CREATION-DATE " date R "LENGTH-IN-BYTES " length R R
#define FILE16(path, date, length) \
	path R "BYTE-SIZE 16" R "CREATION-DATE " date R "LENGTH-IN-BYTES " length R R
#define DIRECTORY_RECORD(path, date) \
	path R "BYTE-SIZE 8" R "CREATION-DATE " date R "DIRECTORY T" R "LENGTH-IN-BYTES 0" R R

/* The listing of TREE's top level: /tree/ with a wild name. */
#define TREE_LISTING                                                                                    \
	HEADER FILE8("/tree/a.lisp", D86, "10") DIRECTORY_RECORD("/tree/doc", D86)                     \
	    DIRECTORY_RECORD("/tree/file", D87) DIRECTORY_RECORD("/tree/net", D86)

static char listed[8192];

/*
 * Sends "T0003 I0001 " and text, checks the DIRECTORY reply and gathers
 * the listing's data up to its EOF, acknowledging as needed; then CLOSE,
 * its reply and its mark, acknowledged, so the connection is free again.
 */
static const char *
listing_of(session_t *s, const char *text)
{
	char cmd[LM_PEER_MAX_BYTES + 1];
	peer_out_t out;
	uint32_t n = 0;
	uint16_t last = 0;

	snprintf(cmd, sizeof(cmd), "T0003 I0001 %s", text);
	command(s, cmd);
	LM_CHECK(reply_is(s, "T0003 I0001 DIRECTORY"));
	for (;;) {
		if (!take(s, &out)) {
			on_data(s, 07, 100, last, 128);
			if (!take(s, &out)) {
				LM_CHECK(false); /* the listing ends with EOF */
				break;
			}
		}
		LM_CHECK(out.src_index == s->di);
		last = out.number;
		if (out.opcode == 014)
			break;
		LM_CHECK(out.opcode == 0200 && n + out.nbytes < sizeof(listed));
		if (out.opcode != 0200 || n + out.nbytes >= sizeof(listed))
			break;
		memcpy(listed + n, out.data, out.nbytes);
		n += out.nbytes;
	}
	listed[n] = '\0';
	command(s, "T0004 I0001 CLOSE");
	LM_CHECK(reply_is(s, "T0004 I0001 CLOSE"));
	LM_CHECK(take(s, &out) && out.opcode == 0201);
	on_data(s, 07, 100, out.number, 128);
	LM_CHECK(!take(s, &out));
	return listed;
}

/* Whether the listing holds a record whose path is path. */
static bool
lists(const char *listing, const char *path)
{
	char needle[300];

	snprintf(needle, sizeof(needle), R R "%s" R, path);
	return strstr(listing, needle) != NULL;
}

LM_TEST(peer_dir_lists_top_level_files_and_directories_in_table_order)
{
	session_t s = dir_session(peer_deterministic(false, 0));

	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/tree/*\215"), TREE_LISTING) == 0);
	/* With a directory's only entry gone, so is its record. */
	dir_remove(1);
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/tree/*\215"),
	                HEADER FILE8("/tree/a.lisp", D86, "10") DIRECTORY_RECORD("/tree/file", D87)
	                    DIRECTORY_RECORD("/tree/net", D86)) == 0);
	/* With a second entry under it, the stream is the first one's. */
	dir_insert(1, TREE[1]);
	dir_insert(2, (dir_entry_t){"tree/doc/second", T87, 9, true});
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/tree/*\215"), TREE_LISTING) == 0);
	LM_CHECK(dir_reads == 0);
}

/* A deterministic peer configured from interface_address, without a start time. */
static lm_peer_t *
peer_at(uint32_t interface_address)
{
	lm_peer_config_t config = {.time_mode = LM_PEER_TIME_DETERMINISTIC};

	LM_CHECK(lm_peer_site_config(&config, interface_address) != NULL);
	LM_CHECK(lm_peer_init(&test_peer, &config));
	return &test_peer;
}

/* TREE's top level from a peer at AMS's zone -1: T86 and T87 six hours later than at MIT's 5. */
LM_TEST(peer_dir_dates_are_written_at_the_configured_zone)
{
	session_t s = dir_session(peer_at(04401u));

	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/tree/*\215"),
	                HEADER FILE8("/tree/a.lisp", "01/01/87 01:00:00", "10")
	                    DIRECTORY_RECORD("/tree/doc", "01/01/87 01:00:00")
	                        DIRECTORY_RECORD("/tree/file", "01/02/87 02:01:01")
	                            DIRECTORY_RECORD("/tree/net", "01/01/87 01:00:00")) == 0);
}

/*
 * A store's last time, 2099-12-31 23:59:59 GMT, and any later one, is
 * written in the century at every zone: at MIT's 5 hours before it, at
 * AMS's -1 as itself, the local date clamped to its last second.
 */
LM_TEST(peer_dir_dates_stay_in_the_century_at_the_store_time_limit)
{
	static const struct {
		uint32_t interface_address;
		uint64_t mtime;
		const char *date;
	} cases[] = {
		{03050u, LM_STORE_MTIME_LIMIT - 1u, "12/31/99 18:59:59"},
		{04401u, LM_STORE_MTIME_LIMIT - 1u, "12/31/99 23:59:59"},
		{04401u, LM_STORE_MTIME_LIMIT - 3600u, "12/31/99 23:59:59"},
		{04401u, LM_STORE_MTIME_LIMIT - 3601u, "12/31/99 23:59:59"},
		{04401u, LM_STORE_MTIME_LIMIT - 3602u, "12/31/99 23:59:58"},
		{04401u, UINT64_C(1) << 40, "12/31/99 23:59:59"},
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		session_t s = dir_session(peer_at(cases[i].interface_address));
		char record[100];

		dir_table[0].mtime = cases[i].mtime;
		snprintf(record, sizeof record, "/tree/a.lisp" R "BYTE-SIZE 8" R "CREATION-DATE %s", cases[i].date);
		LM_CHECK(lists(listing_of(&s, "DIRECTORY\215/tree/*\215"), record));
	}
}

LM_TEST(peer_dir_file_records_give_byte_size_date_and_length_in_open_units)
{
	session_t s = dir_session(peer_deterministic(false, 0));

	/* fs.* is the name fs with any type: neither fs nor fs.tar.gz (name fs.tar). */
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/tree/file/fs.*\215"),
	                HEADER FILE8("/tree/file/fs.lisp", D86, "11")
	                    FILE16("/tree/file/fs.qfasl", D86, "5122")) == 0);
	dir_table[6].qfasl = false;
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/tree/file/fs.*\215"),
	                HEADER FILE8("/tree/file/fs.lisp", D86, "11")
	                    FILE8("/tree/file/fs.qfasl", D86, "10244")) == 0);
}

LM_TEST(peer_dir_directory_records_carry_their_first_entry_date_once)
{
	session_t s = dir_session(peer_deterministic(false, 0));

	/* file/'s date is file/.lisp's: a later entry's other time changes nothing. */
	dir_table[3].mtime = T87 + 86400u;
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/tree/*\215"), TREE_LISTING) == 0);
	dir_table[2].mtime = T86;
	LM_CHECK(lists(listing_of(&s, "DIRECTORY\215/tree/*\215"), "/tree/file" R "BYTE-SIZE 8" R
	                                                            "CREATION-DATE " D86));
	/* The pack's first component, tree, is dated by its first entry. */
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/*\215"), HEADER DIRECTORY_RECORD("/tree", D86)) == 0);
	/* net/chaos/ sorts among net/'s files and is listed once, also with a second file in it. */
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/tree/net/*\215"),
	                HEADER FILE8("/tree/net/a.lisp", D86, "1") DIRECTORY_RECORD("/tree/net/chaos", D87)
	                    FILE8("/tree/net/z.lisp", D86, "1")) == 0);
	dir_insert(13, (dir_entry_t){"tree/net/chaos/y.lisp", T86, 1, false});
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/tree/net/*\215"),
	                HEADER FILE8("/tree/net/a.lisp", D86, "1") DIRECTORY_RECORD("/tree/net/chaos", D87)
	                    FILE8("/tree/net/z.lisp", D86, "1")) == 0);
}

LM_TEST(peer_dir_each_pattern_form_lists_its_names_and_not_the_near_misses)
{
	session_t s = dir_session(peer_deterministic(false, 0));
	const char *l;

	l = listing_of(&s, "DIRECTORY\215/tree/file/*\215");
	LM_CHECK(lists(l, "/tree/file/.lisp") && lists(l, "/tree/file/fs") && lists(l, "/tree/file/fs.tar.gz") &&
	         lists(l, "/tree/file/sub") && !lists(l, "/tree/file/sub/deep.lisp") && !lists(l, "/tree/a.lisp"));
	l = listing_of(&s, "DIRECTORY\215/tree/file/*.lisp\215");
	LM_CHECK(lists(l, "/tree/file/afs.lisp") && lists(l, "/tree/file/fs.lisp") &&
	         lists(l, "/tree/file/fsacc.lisp") && !lists(l, "/tree/file/.lisp") &&
	         !lists(l, "/tree/file/fs.qfasl"));
	l = listing_of(&s, "DIRECTORY\215/tree/file/fs*\215");
	LM_CHECK(lists(l, "/tree/file/fs") && lists(l, "/tree/file/fs.tar.gz") &&
	         lists(l, "/tree/file/fsacc.qfasl") && !lists(l, "/tree/file/afs.lisp"));
	/* A wild directory component: one level down only. */
	l = listing_of(&s, "DIRECTORY\215/tree/*/*.lisp\215");
	LM_CHECK(lists(l, "/tree/file/fs.lisp") && lists(l, "/tree/net/z.lisp") && !lists(l, "/tree/a.lisp") &&
	         !lists(l, "/tree/file/sub/deep.lisp") && !lists(l, "/tree/net/chaos"));
	/* A literal name, and the same in another case, in the table's spelling. */
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/tree/file/fs.lisp\215"),
	                HEADER FILE8("/tree/file/fs.lisp", D86, "11")) == 0);
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215//TREE//File/FS.Lisp\215"),
	                HEADER FILE8("/tree/file/fs.lisp", D86, "11")) == 0);
	/* *.' asks for the type ', which no name has; *.* lists the names with a type. */
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/tree/file/*.'\215"), HEADER) == 0);
	l = listing_of(&s, "DIRECTORY\215/tree/file/*.*\215");
	LM_CHECK(lists(l, "/tree/file/fs.lisp") && lists(l, "/tree/file/fs.tar.gz") && !lists(l, "/tree/file/fs") &&
	         !lists(l, "/tree/file/.lisp") && !lists(l, "/tree/file/sub"));
}

/* A '*' before a literal run, and several in one name or type, resume from the last '*' met. */
LM_TEST(peer_dir_stars_resume_after_a_partial_match)
{
	session_t s = dir_session(peer_deterministic(false, 0));
	const char *l;

	dir_insert(3, (dir_entry_t){"tree/file/ababac.lisp", T86, 1, false});
	dir_insert(4, (dir_entry_t){"tree/file/ababax.lisp", T86, 1, false});
	l = listing_of(&s, "DIRECTORY\215/tree/file/*abac.lisp\215");
	LM_CHECK(lists(l, "/tree/file/ababac.lisp") && !lists(l, "/tree/file/ababax.lisp"));
	l = listing_of(&s, "DIRECTORY\215/tree/file/a**b*c.*\215");
	LM_CHECK(lists(l, "/tree/file/ababac.lisp") && !lists(l, "/tree/file/ababax.lisp") &&
	         !lists(l, "/tree/file/afs.lisp"));
	l = listing_of(&s, "DIRECTORY\215/tree/file/*s.l*s*\215");
	LM_CHECK(lists(l, "/tree/file/afs.lisp") && lists(l, "/tree/file/fs.lisp") &&
	         !lists(l, "/tree/file/ababac.lisp") && !lists(l, "/tree/file/fs.qfasl"));
}

LM_TEST(peer_dir_options_change_nothing_but_directories_only)
{
	session_t s = dir_session(peer_deterministic(false, 0));

	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY DELETED\215/tree/file/fs.lisp\215"),
	                HEADER FILE8("/tree/file/fs.lisp", D86, "11")) == 0);
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY DELETED\215/tree/file/nosuch\215"), HEADER) == 0);
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY SORTED NO-EXTRA-INFO FAST DELETED\215/tree/*\215"), TREE_LISTING) ==
	         0);
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY DIRECTORIES-ONLY\215/tree/*\215"),
	                HEADER DIRECTORY_RECORD("/tree/doc", D86) DIRECTORY_RECORD("/tree/file", D87)
	                    DIRECTORY_RECORD("/tree/net", D86)) == 0);
	command(&s, "T0005 I0001 DIRECTORY DELETED LINKS\215/tree/*\215");
	LM_CHECK(reply_starts(&s, "T0005 I0001 ERROR UKC F "));
}

LM_TEST(peer_dir_root_lists_each_attached_mount_once)
{
	session_t s = dir_session(peer_deterministic(false, 0));

	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/*\215"), HEADER DIRECTORY_RECORD("/tree", D86)) == 0);
	command(&s, "T0005 I0001 DIRECTORY\215/download/*\215");
	LM_CHECK(reply_starts(&s, "T0005 I0001 ERROR DNF F "));
	/* With uploads alone. */
	lm_upload_open(&uploads);
	LM_CHECK(lm_peer_mount(s.peer, LM_PEER_MOUNT_UPLOAD, &uploads.store));
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/*\215"),
	                HEADER DIRECTORY_RECORD("/tree", D86) DIRECTORY_RECORD("/upload", D69)) == 0);

	lm_peer_config_t config = writing_config(LM_PEER_DOWNLOAD_LIMITS);
	LM_CHECK(lm_peer_init(&test_peer, &config));
	s = dir_session(&test_peer);
	/* With downloads alone, then with both. */
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/*\215"),
	                HEADER DIRECTORY_RECORD("/tree", D86) DIRECTORY_RECORD("/download", D69)) == 0);
	lm_upload_open(&uploads);
	LM_CHECK(lm_peer_mount(s.peer, LM_PEER_MOUNT_UPLOAD, &uploads.store));
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/*\215"),
	                HEADER DIRECTORY_RECORD("/tree", D86) DIRECTORY_RECORD("/upload", D69)
	                    DIRECTORY_RECORD("/download", D69)) == 0);
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/download/*\215"), HEADER) == 0);
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/upload/*\215"), HEADER) == 0);
}

LM_TEST(peer_dir_refusals_beside_the_nearest_accepted_form)
{
	char deep[LM_PEER_MAX_BYTES], cmd[LM_PEER_MAX_BYTES];
	session_t s = dir_session(peer_deterministic(false, 0));
	peer_out_t out;

	command(&s, "T0005 O0001 DIRECTORY\215/tree/*\215");
	LM_CHECK(reply_starts(&s, "T0005 O0001 ERROR UKC F "));
	command(&s, "T0005  DIRECTORY\215/tree/*\215");
	LM_CHECK(reply_starts(&s, "T0005  ERROR UKC F "));
	command(&s, "T0005 I0001 DIRECTORY\215/tree/*");
	LM_CHECK(reply_starts(&s, "T0005 I0001 ERROR UKC F "));
	/* 265 bytes after collapsing, and 266. */
	memset(deep, 'a', sizeof(deep));
	memcpy(deep, "//tree//", 8);
	snprintf(cmd, sizeof(cmd), "DIRECTORY\215%.*s\215", 267, deep);
	LM_CHECK(strcmp(listing_of(&s, cmd), HEADER) == 0);
	snprintf(cmd, sizeof(cmd), "T0005 I0001 DIRECTORY\215%.*s\215", 268, deep);
	command(&s, cmd);
	LM_CHECK(reply_starts(&s, "T0005 I0001 ERROR IPS F "));
	/* A pack's deepest name, 8 components; a pattern of 9, and of 10. */
	dir_insert(1, (dir_entry_t){"tree/a/b/c/d/e/f/h", T86, 1, false});
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/tree/a/b/c/d/e/f/*\215"),
	                HEADER FILE8("/tree/a/b/c/d/e/f/h", D86, "1")) == 0);
	command(&s, "T0005 I0001 DIRECTORY\215/tree/a/b/c/d/e/f/h/*\215");
	LM_CHECK(reply_starts(&s, "T0005 I0001 ERROR DNF F "));
	command(&s, "T0005 I0001 DIRECTORY\215/tree/a/b/c/d/e/f/g/h/*\215");
	LM_CHECK(reply_starts(&s, "T0005 I0001 ERROR IPS F "));
	/* A space, a byte outside 041-176, and a relative pattern. */
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/tree/ab\215"), HEADER) == 0);
	command(&s, "T0005 I0001 DIRECTORY\215/tree/a b\215");
	LM_CHECK(reply_starts(&s, "T0005 I0001 ERROR IPS F "));
	command(&s, "T0005 I0001 DIRECTORY\215/tree/a\200b\215");
	LM_CHECK(reply_starts(&s, "T0005 I0001 ERROR IPS F "));
	command(&s, "T0005 I0001 DIRECTORY\215tree/*\215");
	LM_CHECK(reply_starts(&s, "T0005 I0001 ERROR IPS F "));
	/* No directory: of n - 1 components, beside one that exists. */
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/tree/nosuch\215"), HEADER) == 0);
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/tree/\215"), HEADER) == 0);
	command(&s, "T0005 I0001 DIRECTORY\215/tree/nosuch/*\215");
	LM_CHECK(reply_starts(&s, "T0005 I0001 ERROR DNF F "));
	command(&s, "T0005 I0001 DIRECTORY\215/tree/../*\215");
	LM_CHECK(reply_starts(&s, "T0005 I0001 ERROR DNF F "));
	command(&s, "T0005 I0001 DIRECTORY\215/user/*\215");
	LM_CHECK(reply_starts(&s, "T0005 I0001 ERROR DNF F "));
	LM_CHECK(!take(&s, &out));

	/* A read direction carrying a file gets NER, and is free after its CLOSE. */
	s = session_open();
	data_connection(&s, 128);
	command(&s, "T0003 I0001 OPEN READ CHARACTER\215/tree/sys.translations\215");
	LM_CHECK(reply_starts(&s, "T0003 I0001 OPEN "));
	LM_CHECK(take(&s, &out) && out.opcode == 014);
	command(&s, "T0004 I0001 DIRECTORY\215/tree/*\215");
	LM_CHECK(reply_starts(&s, "T0004 I0001 ERROR NER F "));
	command(&s, "T0005 I0001 CLOSE");
	LM_CHECK(reply_is(&s, "T0005 I0001 CLOSE"));
	LM_CHECK(take(&s, &out) && out.opcode == 0201);
	command(&s, "T0006 I0001 DIRECTORY\215/tree/*\215");
	LM_CHECK(reply_is(&s, "T0006 I0001 DIRECTORY"));
	while (take(&s, &out) && out.opcode == 0200)
		;
	LM_CHECK(out.opcode == 014);
	/* And one carrying a listing. */
	command(&s, "T0007 I0001 DIRECTORY\215/tree/*\215");
	LM_CHECK(reply_starts(&s, "T0007 I0001 ERROR NER F "));
}

/* Where several refusals apply, the first in section 5.8's order: UKC, NER, IPS, DNF. */
LM_TEST(peer_dir_refusals_come_in_their_order)
{
	session_t s = dir_session(peer_deterministic(false, 0));
	peer_out_t out;

	command(&s, "T0005 I0001 DIRECTORY\215tree/nosuch/*\215");
	LM_CHECK(reply_starts(&s, "T0005 I0001 ERROR IPS F "));
	command(&s, "T0003 I0001 DIRECTORY\215/tree/*\215");
	LM_CHECK(reply_is(&s, "T0003 I0001 DIRECTORY"));
	while (take(&s, &out) && out.opcode == 0200)
		;
	LM_CHECK(out.opcode == 014);
	/* The read direction is in use. */
	command(&s, "T0005 I0001 DIRECTORY\215tree/*\215");
	LM_CHECK(reply_starts(&s, "T0005 I0001 ERROR NER F "));
	command(&s, "T0005 I0001 DIRECTORY BOGUS\215/tree/*\215");
	LM_CHECK(reply_starts(&s, "T0005 I0001 ERROR UKC F "));
	command(&s, "T0005 I0001 DIRECTORY\215/tree/*");
	LM_CHECK(reply_starts(&s, "T0005 I0001 ERROR UKC F "));
}

LM_TEST(peer_complete_refuses_a_default_line_past_the_limits)
{
	char line[LM_PEER_MAX_BYTES], cmd[LM_PEER_MAX_BYTES];
	session_t s = dir_session(peer_deterministic(false, 0));

	memset(line, 'a', sizeof(line));
	snprintf(cmd, sizeof(cmd), "T0002  COMPLETE\215/%.*s\215fs\215", 264, line);
	command(&s, cmd);
	LM_CHECK(reply_is(&s, "T0002  COMPLETE NIL\215fs\215"));
	snprintf(cmd, sizeof(cmd), "T0002  COMPLETE\215/%.*s\215fs\215", 265, line);
	command(&s, cmd);
	LM_CHECK(reply_starts(&s, "T0002  ERROR IPS F "));
	command(&s, "T0002  COMPLETE\215/tree/f\037/x\215fs\215");
	LM_CHECK(reply_starts(&s, "T0002  ERROR IPS F "));
	command(&s, "T0002  COMPLETE\215/tree/f\177/x\215fs\215");
	LM_CHECK(reply_starts(&s, "T0002  ERROR IPS F "));
	command(&s, "T0002  COMPLETE\215/tree/file/x\215fs\177\215");
	LM_CHECK(reply_starts(&s, "T0002  ERROR IPS F "));
	command(&s, "T0002  COMPLETE\215/tree/file/x\215fs~\215");
	LM_CHECK(reply_is(&s, "T0002  COMPLETE NIL\215fs~\215"));
}

LM_TEST(peer_dir_listing_waits_for_the_window_and_splits_a_record)
{
	static char whole[4096];
	session_t s = dir_session(peer_deterministic(false, 0));
	peer_out_t out;
	uint16_t number;
	uint32_t rest;

	snprintf(whole, sizeof(whole), "%s", listing_of(&s, "DIRECTORY\215/tree/file/*\215"));
	rest = (uint32_t)strlen(whole) - LM_PEER_MAX_BYTES;
	LM_CHECK(strlen(whole) > LM_PEER_MAX_BYTES && rest < LM_PEER_MAX_BYTES);
	/* The first packet ends inside a record. */
	LM_CHECK(!(whole[LM_PEER_MAX_BYTES - 2u] == '\215' && whole[LM_PEER_MAX_BYTES - 1u] == '\215'));

	s = dir_session(peer_deterministic(false, 0));
	on_data(&s, 07, 100, 0, 1);
	command(&s, "T0003 I0001 DIRECTORY\215/tree/file/*\215");
	LM_CHECK(reply_is(&s, "T0003 I0001 DIRECTORY"));
	LM_CHECK(take(&s, &out) && out.opcode == 0200 && out.nbytes == LM_PEER_MAX_BYTES &&
	         memcmp(out.data, whole, LM_PEER_MAX_BYTES) == 0);
	number = out.number;
	LM_CHECK(!take(&s, &out));
	on_data(&s, 07, 100, number, 1);
	LM_CHECK(take(&s, &out) && out.opcode == 0200 && out.nbytes == rest &&
	         memcmp(out.data, whole + LM_PEER_MAX_BYTES, rest) == 0);
	number = out.number;
	LM_CHECK(!take(&s, &out));
	on_data(&s, 07, 100, number, 1);
	LM_CHECK(take(&s, &out) && out.opcode == 014);
	number = out.number;
	/* CLOSE after EOF: the reply, the mark once the window has room, and nothing after. */
	command(&s, "T0004 I0001 CLOSE");
	LM_CHECK(reply_is(&s, "T0004 I0001 CLOSE"));
	on_data(&s, 07, 100, number, 1);
	LM_CHECK(take(&s, &out) && out.opcode == 0201 && out.src_index == s.di);
	on_data(&s, 07, 100, out.number, 128);
	LM_CHECK(!take(&s, &out));
	LM_CHECK(dir_reads == 0);
}

LM_TEST(peer_dir_close_before_eof_stops_the_listing_and_frees_the_read_direction)
{
	session_t s = dir_session(peer_deterministic(false, 0));
	peer_out_t out;
	uint16_t number;

	on_data(&s, 07, 100, 0, 1);
	command(&s, "T0003 I0001 DIRECTORY\215/tree/file/*\215");
	LM_CHECK(reply_is(&s, "T0003 I0001 DIRECTORY"));
	LM_CHECK(take(&s, &out) && out.opcode == 0200 && out.nbytes == LM_PEER_MAX_BYTES);
	number = out.number;
	command(&s, "T0004 I0001 OPEN READ CHARACTER\215/tree/a.lisp\215");
	LM_CHECK(reply_starts(&s, "T0004 I0001 ERROR NER F "));
	command(&s, "T0005 I0001 CLOSE");
	LM_CHECK(reply_is(&s, "T0005 I0001 CLOSE"));
	on_data(&s, 07, 100, number, 1);
	LM_CHECK(take(&s, &out) && out.opcode == 0201 && out.src_index == s.di);
	on_data(&s, 07, 100, out.number, 128);
	LM_CHECK(!take(&s, &out));
	LM_CHECK(data_conn(&s)->file.stream == LM_PEER_STREAM_NONE);
	command(&s, "T0006 I0001 OPEN READ CHARACTER\215/tree/a.lisp\215");
	LM_CHECK(reply_is(&s, "T0006 I0001 OPEN " D86 " 10 NIL T LISPM\215/tree/a.lisp\215"));
}

LM_TEST(peer_dir_upload_added_during_a_listing_is_listed_after_the_records_sent)
{
	static char before[4096];
	static const uint8_t one[1] = {'u'};
	static const char *const names[] = {"u0", "u1", "u2", "u3", "u4", "u5", "u6", "u7"};
	session_t s = dir_session(peer_deterministic(false, 0));
	peer_out_t out;
	uint16_t number;
	uint32_t got = 0;
	char later[4096];

	lm_upload_open(&uploads);
	LM_CHECK(lm_peer_mount(s.peer, LM_PEER_MOUNT_UPLOAD, &uploads.store));
	for (uint32_t i = 0; i < 8u; i++)
		LM_CHECK(lm_upload_add(&uploads, names[i], 2, one, 1, T86) == LM_UPLOAD_OK);
	snprintf(before, sizeof(before), "%s", listing_of(&s, "DIRECTORY\215/upload/*\215"));
	LM_CHECK(strlen(before) > LM_PEER_MAX_BYTES && lists(before, "/upload/u7") && !lists(before, "/upload/a"));

	on_data(&s, 07, 100, 0, 1);
	command(&s, "T0005 I0001 DIRECTORY\215/upload/*\215");
	LM_CHECK(reply_is(&s, "T0005 I0001 DIRECTORY"));
	LM_CHECK(take(&s, &out) && out.opcode == 0200 && memcmp(out.data, before, out.nbytes) == 0);
	memcpy(later, out.data, out.nbytes);
	got = out.nbytes;
	number = out.number;
	/* "a" sorts first but takes the next index: the walk reaches it. */
	LM_CHECK(lm_upload_add(&uploads, "a", 1, one, 1, T86) == LM_UPLOAD_OK);
	for (;;) {
		on_data(&s, 07, 100, number, 1);
		if (!take(&s, &out) || out.opcode != 0200)
			break;
		memcpy(later + got, out.data, out.nbytes);
		got += out.nbytes;
		number = out.number;
	}
	later[got] = '\0';
	LM_CHECK(out.opcode == 014);
	LM_CHECK(strncmp(later, before, strlen(before)) == 0);
	LM_CHECK(strcmp(later + strlen(before), FILE8("/upload/a", D86, "1")) == 0);
}

LM_TEST(peer_dir_listing_over_a_lazy_pack_neither_reads_nor_fetches)
{
	lm_pack_fetch_t f;
	session_t s;
	const char *l;

	lazy_pack_open();
	s = session_on(peer_interactive(), &lazy_pack.store);
	data_connection(&s, 128);
	l = listing_of(&s, "DIRECTORY\215/tree/file/*\215");
	LM_CHECK(lists(l, "/" LAZY_NAME) && strstr(l, "LENGTH-IN-BYTES 600" R) != NULL);
	LM_CHECK(!lm_pack_wanted(&lazy_pack, &f));
	command(&s, "T0005 I0001 OPEN READ CHARACTER\215/" LAZY_NAME "\215");
	LM_CHECK(reply_starts(&s, "T0005 I0001 OPEN "));
	LM_CHECK(lm_pack_wanted(&lazy_pack, &f));
}

/* Sends COMPLETE with the default and the string, and checks the reply's status and new string. */
static bool
completes(session_t *s, const char *dflt, const char *string, const char *status, const char *result)
{
	char cmd[LM_PEER_MAX_BYTES + 1], reply[LM_PEER_MAX_BYTES + 1];

	snprintf(cmd, sizeof(cmd), "T0001  COMPLETE\215%s\215%s\215", dflt, string);
	snprintf(reply, sizeof(reply), "T0001  COMPLETE %s\215%s\215", status, result);
	command(s, cmd);
	return reply_is(s, reply);
}

LM_TEST(peer_complete_gives_old_new_and_nil_and_moves_with_the_store)
{
	session_t s = dir_session(peer_deterministic(false, 0));

	/* Two candidates with a common beginning; one once the other is gone. */
	LM_CHECK(completes(&s, "/tree/file/fs.lisp", "fsac", "NEW", "/tree/file/fsacc."));
	dir_remove(8);
	LM_CHECK(completes(&s, "/tree/file/fs.lisp", "fsac", "OLD", "/tree/file/fsacc.qfasl"));
	/* One file; none once it is gone, and the string comes back as sent. */
	LM_CHECK(completes(&s, "/tree/file/fs.lisp", "fsacc.q", "OLD", "/tree/file/fsacc.qfasl"));
	dir_remove(8);
	LM_CHECK(completes(&s, "/tree/file/fs.lisp", "fsacc.q", "NIL", "fsacc.q"));
	/* None, and one once the store holds it. */
	LM_CHECK(completes(&s, "/tree/file/fs.lisp", "zz", "NIL", "zz"));
	dir_insert(9, (dir_entry_t){"tree/file/zz.lisp", T86, 1, false});
	LM_CHECK(completes(&s, "/tree/file/fs.lisp", "zz", "OLD", "/tree/file/zz.lisp"));
	/* One directory, with its '/'; with a file beside it nothing more is completed. */
	LM_CHECK(completes(&s, "/tree/net/a.lisp", "/tree/fi", "NEW", "/tree/file/"));
	LM_CHECK(completes(&s, "/tree/net/a.lisp", "/tr", "NEW", "/tree/"));
	dir_insert(2, (dir_entry_t){"tree/fig.lisp", T86, 1, false});
	LM_CHECK(completes(&s, "/tree/net/a.lisp", "/tree/fi", "NIL", "/tree/fi"));
}

LM_TEST(peer_complete_joins_a_relative_string_to_the_default_directory)
{
	session_t s = dir_session(peer_deterministic(false, 0));

	LM_CHECK(completes(&s, "/tree/net/a.lisp", "z", "OLD", "/tree/net/z.lisp"));
	LM_CHECK(completes(&s, "/tree/net/a.lisp", "/tree/file/fsacc.q", "OLD", "/tree/file/fsacc.qfasl"));
	/* Case is ignored; the directory keeps the typed spelling, the name the table's. */
	LM_CHECK(completes(&s, "/TREE/FILE/x", "FSACC.Q", "OLD", "/TREE/FILE/fsacc.qfasl"));
	LM_CHECK(completes(&s, "//tree//file//x", "fsacc.q", "OLD", "/tree/file/fsacc.qfasl"));
	/* A name that is itself a file, among longer ones. */
	LM_CHECK(completes(&s, "/tree/file/x", "fs", "OLD", "/tree/file/fs"));
}

LM_TEST(peer_complete_with_a_star_anywhere_completes_nothing)
{
	session_t s = dir_session(peer_deterministic(false, 0));

	LM_CHECK(completes(&s, "/tree/file/x", "fsacc.*", "NIL", "fsacc.*"));
	LM_CHECK(completes(&s, "/tree/file/x", "fsacc", "NEW", "/tree/file/fsacc."));
	LM_CHECK(completes(&s, "/tree/net/a", "/tree/*/fsacc.q", "NIL", "/tree/*/fsacc.q"));
	LM_CHECK(completes(&s, "/tree/net/a", "/tree/file/fsacc.q", "OLD", "/tree/file/fsacc.qfasl"));
	LM_CHECK(completes(&s, "/tree/f*/x", "fsacc.q", "NIL", "fsacc.q"));
	LM_CHECK(completes(&s, "/tree/file/x", "fsacc.q", "OLD", "/tree/file/fsacc.qfasl"));
	/* The string NIL completes as any name does. */
	LM_CHECK(completes(&s, "/tree/file/x", "NIL", "NIL", "NIL"));
	dir_insert(10, (dir_entry_t){"tree/file/nil.lisp", T86, 1, false});
	LM_CHECK(completes(&s, "/tree/file/x", "NIL", "OLD", "/tree/file/nil.lisp"));
}

LM_TEST(peer_complete_refuses_lines_past_the_limits_and_malformed_commands)
{
	char line[LM_PEER_MAX_BYTES + 1], cmd[LM_PEER_MAX_BYTES + 1];
	session_t s = dir_session(peer_deterministic(false, 0));
	size_t n;

	/* 265 bytes and 266; a space and a byte below 040. */
	memset(line, 'a', sizeof(line));
	line[265] = '\0';
	LM_CHECK(completes(&s, "/tree/file/x", line, "NIL", line));
	line[265] = 'a';
	line[266] = '\0';
	snprintf(cmd, sizeof(cmd), "T0002  COMPLETE\215/tree/file/x\215%s\215", line);
	command(&s, cmd);
	LM_CHECK(reply_starts(&s, "T0002  ERROR IPS F "));
	LM_CHECK(completes(&s, "/tree/file/x", "fs acc", "NIL", "fs acc"));
	command(&s, "T0002  COMPLETE\215/tree/file/x\215fs\037acc\215");
	LM_CHECK(reply_starts(&s, "T0002  ERROR IPS F "));
	/* The three options, another token, a handle, a missing line. */
	command(&s, "T0002  COMPLETE NEW-OK WRITE DELETED\215/tree/file/x\215fsacc.q\215");
	LM_CHECK(reply_is(&s, "T0002  COMPLETE OLD\215/tree/file/fsacc.qfasl\215"));
	command(&s, "T0002  COMPLETE OLD\215/tree/file/x\215fsacc.q\215");
	LM_CHECK(reply_starts(&s, "T0002  ERROR UKC F "));
	command(&s, "T0002 I0001 COMPLETE\215/tree/file/x\215fsacc.q\215");
	LM_CHECK(reply_starts(&s, "T0002 I0001 ERROR UKC F "));
	command(&s, "T0002  COMPLETE\215/tree/file/x\215");
	LM_CHECK(reply_starts(&s, "T0002  ERROR UKC F "));
	/* A command the guest cut at 488 bytes in its third line, beside one a byte shorter that fits. */
	memset(line, 'a', sizeof(line));
	n = (size_t)snprintf(cmd, sizeof(cmd), "T0002  COMPLETE\215/tree/file/%.*s\215%.*s\215", 254, line, 206, line);
	LM_CHECK(n == LM_PEER_MAX_BYTES + 1u);
	command(&s, cmd); /* snprintf kept 488 bytes: the final Return is cut */
	LM_CHECK(reply_starts(&s, "T0002  ERROR UKC F "));
	n = (size_t)snprintf(cmd, sizeof(cmd), "T0002  COMPLETE\215/tree/file/%.*s\215%.*s\215", 254, line, 205, line);
	LM_CHECK(n == LM_PEER_MAX_BYTES);
	command(&s, cmd);
	LM_CHECK(reply_starts(&s, "T0002  COMPLETE NIL\215"));
	/* And in its second line, longer than the limit: still UKC, not IPS. */
	n = (size_t)snprintf(cmd, sizeof(cmd), "T0002  COMPLETE\215/%.*s\215x\215", 480, line);
	LM_CHECK(n > LM_PEER_MAX_BYTES);
	command(&s, cmd);
	LM_CHECK(reply_starts(&s, "T0002  ERROR UKC F "));
	n = (size_t)snprintf(cmd, sizeof(cmd), "T0002  COMPLETE\215/tree/%.*s\215x\215", 250, line);
	command(&s, cmd);
	LM_CHECK(reply_is(&s, "T0002  COMPLETE NIL\215x\215"));
	(void)n;
}

/* The pack at the root (docs/worlds.md 3.4, 6): a pack's name is the guest's whole path. */
LM_TEST(peer_pack_at_the_root_finds_the_whole_path)
{
	session_t s = dir_session(peer_deterministic(false, 0));

	command(&s, "T0001  OPEN PROBE CHARACTER\215/tree/file/fs.lisp\215");
	LM_CHECK(reply_is(&s, "T0001  OPEN 12/31/86 19:00:00 11 NIL T LISPM\215/tree/file/fs.lisp\215"));
	command(&s, "T0002  OPEN PROBE CHARACTER\215/TREE//file/fs.lisp\215");
	LM_CHECK(reply_is(&s, "T0002  OPEN 12/31/86 19:00:00 11 NIL T LISPM\215/tree/file/fs.lisp\215"));
	/* A name of 8 components, the most a pack's name has. */
	dir_insert(1, (dir_entry_t){"tree/a/b/c/d/e/f/h", T86, 1, false});
	command(&s, "T0003  OPEN PROBE CHARACTER\215/tree/a/b/c/d/e/f/h\215");
	LM_CHECK(reply_is(&s, "T0003  OPEN 12/31/86 19:00:00 1 NIL T LISPM\215/tree/a/b/c/d/e/f/h\215"));
	/* The same path in a pack that names it under sys/ is not there. */
	for (uint32_t i = 0; i < dir_store.count; i++)
		if (strcmp(dir_table[i].name, "tree/file/fs.lisp") == 0)
			dir_table[i].name = "sys/file/fs.lisp";
	command(&s, "T0004  OPEN PROBE CHARACTER\215/tree/file/fs.lisp\215");
	LM_CHECK(reply_starts(&s, "T0004  ERROR FNF F "));
	command(&s, "T0005  OPEN PROBE CHARACTER\215/sys/file/fs.lisp\215");
	LM_CHECK(reply_starts(&s, "T0005  OPEN "));
	/* A name of 255 bytes, the most, tree/ included. */
	static char longest[256], cmd[300];
	memcpy(longest, "tree/", 5);
	memset(longest + 5, 'b', 250);
	dir_insert(1, (dir_entry_t){longest, T86, 1, false});
	snprintf(cmd, sizeof(cmd), "T0006  OPEN PROBE CHARACTER\215/%s\215", longest);
	command(&s, cmd);
	LM_CHECK(reply_starts(&s, "T0006  OPEN "));
}

/* A peer without a pack: LOGIN, the uploads and the mounts' listing; every other path is FNF. */
LM_TEST(peer_without_a_pack_logs_in_reads_uploads_and_lists_the_mounts)
{
	lm_peer_config_t config = writing_config(LM_PEER_DOWNLOAD_LIMITS);
	session_t s;

	LM_CHECK(lm_peer_init(&test_peer, &config));
	s = session_on(&test_peer, NULL);
	data_connection(&s, 128);
	command(&s, "T0001  LOGIN LISPM LISPM ");
	LM_CHECK(reply_is(&s, "T0001  LOGIN LISPM /user/\215LISPM\215 "));
	command(&s, "T0002  OPEN PROBE CHARACTER\215/tree/file/fs.lisp\215");
	LM_CHECK(reply_starts(&s, "T0002  ERROR FNF F "));
	lm_upload_open(&uploads);
	LM_CHECK(lm_peer_mount(s.peer, LM_PEER_MOUNT_UPLOAD, &uploads.store));
	LM_CHECK(lm_upload_add(&uploads, "a.text", 6, fs_lisp, 3, 536457600) == LM_UPLOAD_OK);
	command(&s, "T0003  OPEN PROBE CHARACTER\215//upload/a.text\215");
	LM_CHECK(reply_is(&s, "T0003  OPEN 12/31/86 19:00:00 3 NIL T LISPM\215/upload/a.text\215"));
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/*\215"),
	                HEADER DIRECTORY_RECORD("/upload", D69) DIRECTORY_RECORD("/download", D69)) == 0);
}

/* The root's listing (chaosnet-peer.md 5.8): each of the pack's first components at its first entry's date, then the mounts. */
LM_TEST(peer_dir_root_lists_the_packs_first_components_then_the_mounts)
{
	static const dir_entry_t worlds[] = {
		{"ams/site/hsttbl.lisp", T87, 1, false},
		{"ams/site/site.lisp", T86, 1, false},
		{"sys/sys/qcom.lisp", T86, 1, false},
		{"sys/zwei/patch/a.lisp", T87, 1, false},
	};
	session_t s = dir_session(peer_deterministic(false, 0));

	memcpy(dir_table, worlds, sizeof(worlds));
	dir_store.count = 4;
	lm_upload_open(&uploads);
	LM_CHECK(lm_peer_mount(s.peer, LM_PEER_MOUNT_UPLOAD, &uploads.store));
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/*\215"),
	                HEADER DIRECTORY_RECORD("/ams", D87) DIRECTORY_RECORD("/sys", D86)
	                    DIRECTORY_RECORD("/upload", D69)) == 0);
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/ams/*\215"), HEADER DIRECTORY_RECORD("/ams/site", D87)) == 0);
	/* Without the ams/ entries there is no ams record. */
	dir_remove(0);
	dir_remove(0);
	LM_CHECK(strcmp(listing_of(&s, "DIRECTORY\215/*\215"),
	                HEADER DIRECTORY_RECORD("/sys", D86) DIRECTORY_RECORD("/upload", D69)) == 0);
	command(&s, "T0005 I0001 DIRECTORY\215/ams/*\215");
	LM_CHECK(reply_starts(&s, "T0005 I0001 ERROR DNF F "));
}
