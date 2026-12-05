/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The peer's FILE subset (docs/chaosnet-peer.md sections 5, 6.1 and 10)
 * with hand-built guest packets over a small in-memory store: LOGIN,
 * DATA-CONNECTION and UNDATA-CONNECTION, OPEN's probe and reads with
 * their reply fields, character translation, binary packing, chunking
 * within the window, CLOSE and its mark, the error replies, the name
 * rules and the limits; and reads that pend (section 5.4), over a store
 * the test answers for and over a lazy pack the test supplies.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "../../src/peer/ncp.h"
#include "lm/pack.h"
#include "lm/peer.h"
#include "lm/sha256.h"
#include "lm/store.h"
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
	{"file/bad.lisp", 0, NULL, 10, 0, false},
	{"file/big.text", 0, big, BIG_LENGTH, 0, false},
	{"file/cut.text", 0, big, 1000, 600, false},
	{"file/empty.bad", 0, NULL, 0, 0, false},
	{"file/fs.lisp", 536457600u, fs_lisp, sizeof(fs_lisp) - 1u, 0, false},
	{"file/fsdefs.qfasl", 0, fsdefs, sizeof(fsdefs), 0, true},
	{"file/odd.qfasl", 0, fsdefs, sizeof(fsdefs) - 1u, 0, true},
	{"file/unread.qfasl", 0, NULL, 4, 0, true},
	{"sys.translations", 0, fs_lisp, 0, 0, false},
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
	return (lm_store_entry_t){.name = "file/slow.text", .name_len = 14, .length = SLOW_LENGTH};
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

/* A session with the FILE connection open on peer, store at /tree/. */
static session_t
session_on(lm_peer_t *peer, const lm_store_t *store)
{
	session_t s = {.gi = 0201, .peer = peer};

	LM_CHECK(lm_peer_mount(s.peer, LM_PEER_MOUNT_TREE, store));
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
	/* 256 bytes below the mount. */
	memset(longname + at, 'a', 256);
	longname[at + 256] = '\0';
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

LM_TEST(peer_mount_refuses_a_second_store_and_user_on_a_deterministic_peer)
{
	lm_peer_t *peer = peer_deterministic(false, 0);

	LM_CHECK(!lm_peer_mount(peer, LM_PEER_MOUNT_TREE, NULL));
	LM_CHECK(!lm_peer_mount(peer, LM_PEER_MOUNTS, &mem_store));
	LM_CHECK(!lm_peer_mount(peer, LM_PEER_MOUNT_USER, &mem_store));
	/* A store that can answer pending would make the run depend on the
	 * host's timing (section 7). */
	LM_CHECK(!lm_peer_mount(peer, LM_PEER_MOUNT_TREE, &slow_store));
	LM_CHECK(lm_peer_mount(peer, LM_PEER_MOUNT_TREE, &mem_store));
	LM_CHECK(!lm_peer_mount(peer, LM_PEER_MOUNT_TREE, &mem_store));
	peer = peer_interactive();
	LM_CHECK(lm_peer_mount(peer, LM_PEER_MOUNT_TREE, &slow_store));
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
	LM_CHECK(!lm_peer_mount(s.peer, LM_PEER_MOUNT_TREE, &mem_store));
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

/* A version 2 pack of one 600-byte file, file/lazy.text, and the lazy
 * store over its index. */
#define LAZY_LENGTH 600u
#define LAZY_NAME "file/lazy.text"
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
	put32(lazy_file + 4, 2);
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

/* An interactive session reading file/lazy.text from the lazy pack, the
 * OPEN reply taken and the read pending; *f is the host's fetch. */
static session_t
lazy_session(lm_pack_fetch_t *f)
{
	session_t s;
	peer_out_t out;

	lazy_pack_open();
	s = session_on(peer_interactive(), &lazy_pack.store);
	data_connection(&s, 5);
	command(&s, "T0003 I0001 OPEN READ CHARACTER\215/tree/" LAZY_NAME "\215");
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
