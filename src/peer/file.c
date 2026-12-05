/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The FILE subset (docs/chaosnet-peer.md section 5) on the NCP's
 * connections (ncp.h) and the peer's stores (section 6.1).
 *
 * Data flow. lm_peer_file_command() copies one command packet's bytes,
 * parses its transaction id, handle and command name, and dispatches it.
 * Every command gets exactly one reply on its control connection, or none
 * when its transaction id is malformed. A successful OPEN READ puts a file
 * on a data connection (lm_peer_file_t); lm_peer_file_pump() turns it into
 * packets as the guest's window allows, then an EOF; CLOSE stops it with a
 * reply and a synchronous mark.
 *
 * Slots, by construction: a command sends at most one packet on its
 * control connection (the reply) and at most one on the data connection
 * its handle names (CLOSE's mark). The NCP consumes a command only when
 * lm_peer_file_room() finds both slots, and the pump never takes a data
 * connection's last free slot, so a CLOSE does not wait behind the file's
 * data. A DATA-CONNECTION's RFC opens an empty ring.
 *
 * The guest's bytes are read only below the packet's byte count, and
 * every token echoed back has been checked: the transaction id, the
 * handle, the user name. A path reaches a file only through
 * lm_store_find().
 */

#include "ncp.h"

#include "lm/store.h"

#define RETURN 0215u /* the Lisp Machine's line end (section 5.1) */

/* The slot the pump leaves free on a data connection for CLOSE's mark. */
#define MARK_RESERVE 1u

/* A user name is 1-32 characters from 041-176 (section 5.2). */
#define USER_MAX 32u

/*
 * The longest replies, which put() relies on: OPEN's (id, handle, 17-byte
 * date, an 8-digit length, the flags and author, the mount and a name)
 * and LOGIN's.
 */
#define OPEN_REPLY_MAX (5u + 1u + 5u + 1u + 5u + 17u + 1u + 8u + 12u + 1u + 6u + 255u + 1u)
#define LOGIN_REPLY_MAX (5u + 1u + 5u + 1u + 6u + USER_MAX + 7u + 1u + USER_MAX + 2u)
_Static_assert(OPEN_REPLY_MAX <= LM_PEER_MAX_BYTES && LOGIN_REPLY_MAX <= LM_PEER_MAX_BYTES,
               "a reply fits one packet");
_Static_assert(LM_STORE_NAME_MAX == 255u && LM_STORE_ENTRY_SIZE_MAX < 100000000u,
               "OPEN_REPLY_MAX counts a 255-byte name and an 8-digit length");

/* The OPEN reply's dates are at UTC-5 without daylight saving (section 5.3). */
#define ZONE_SECONDS (5 * 3600)
#define DAY_SECONDS 86400

/* The QFASL check: the first two 16-bit elements (section 5.3). */
#define QFASL_WORD_0 0143150u
#define QFASL_WORD_1 0071660u

static const uint8_t READ_FAILED[] = "Store read failed";

/* A mount's name in a guest path, without its closing '/' (section 6.1). */
static const char *const MOUNT_NAMES[LM_PEER_MOUNTS] = {"/tree", "/user"};
#define MOUNT_NAME_LEN 5u

/* Commands that would change a store, which a read-only store refuses with ACC (section 5.6). */
static const char *const CHANGES[] = {
	"DELETE", "RENAME", "CHANGE-PROPERTIES", "CREATE-LINK", "EXPUNGE", "CREATE-DIRECTORY",
};

/* Parsing. */

/* A command's bytes and the parse position. */
typedef struct text {
	uint8_t bytes[LM_PEER_MAX_BYTES];
	uint32_t n, at;
} text_t;

/* Bytes of a text, or of a reply's argument. */
typedef struct span {
	const uint8_t *p;
	uint32_t n;
} span_t;

/* The bytes from the position up to the next space, Return or the end. */
static span_t
field(text_t *t)
{
	uint32_t start = t->at;

	while (t->at < t->n && t->bytes[t->at] != ' ' && t->bytes[t->at] != RETURN)
		t->at++;
	return (span_t){t->bytes + start, t->at - start};
}

/* The bytes from the position up to the next Return or the end. */
static span_t
line(text_t *t)
{
	uint32_t start = t->at;

	while (t->at < t->n && t->bytes[t->at] != RETURN)
		t->at++;
	return (span_t){t->bytes + start, t->at - start};
}

/* Consumes c when it is the next byte. */
static bool
skip(text_t *t, uint8_t c)
{
	if (t->at >= t->n || t->bytes[t->at] != c)
		return false;
	t->at++;
	return true;
}

static bool
is(span_t s, const char *word)
{
	uint32_t i = 0;

	for (; word[i] != '\0'; i++)
		if (i >= s.n || s.p[i] != (uint8_t)word[i])
			return false;
	return i == s.n;
}

/* Whether s is min to max decimal digits. */
static bool
digits(span_t s, uint32_t min, uint32_t max)
{
	if (s.n < min || s.n > max)
		return false;
	for (uint32_t i = 0; i < s.n; i++)
		if (s.p[i] < '0' || s.p[i] > '9')
			return false;
	return true;
}

/* Whether s is the letter and 1-4 digits: a transaction id (T) or a handle (I, O). */
static bool
tagged(span_t s, uint8_t letter)
{
	return s.n >= 1 && s.p[0] == letter && digits((span_t){s.p + 1, s.n - 1u}, 1, 4);
}

static bool
handle_form(span_t s)
{
	return tagged(s, 'I') || tagged(s, 'O');
}

/* A command's header (section 5.1). The handle is empty when it was empty or malformed. */
typedef struct command {
	text_t text;
	span_t tid, handle, name;
} command_t;

typedef enum parse {
	PARSE_DROP,       /* no well-formed transaction id: no reply */
	PARSE_MALFORMED,  /* an error reply echoing the id and any well-formed handle */
	PARSE_OK
} parse_t;

static parse_t
parse(const lm_peer_header_t *packet, command_t *c)
{
	text_t *t = &c->text;

	t->n = packet->nbytes; /* at most 488, checked by lm_peer_receive() */
	t->at = 0;
	for (uint32_t i = 0; i < t->n; i++)
		t->bytes[i] = lm_peer_data_byte(packet->data, i);
	c->tid = field(t);
	c->handle = (span_t){t->bytes, 0};
	if (!tagged(c->tid, 'T'))
		return PARSE_DROP;
	if (!skip(t, ' '))
		return PARSE_MALFORMED;
	c->handle = field(t);
	if (c->handle.n != 0 && !handle_form(c->handle)) {
		c->handle.n = 0;
		return PARSE_MALFORMED;
	}
	if (!skip(t, ' '))
		return PARSE_MALFORMED;
	c->name = field(t);
	return PARSE_OK;
}

static bool
same(const uint8_t *recorded, uint32_t len, span_t s)
{
	for (uint32_t i = 0; i < len; i++)
		if (i >= s.n || recorded[i] != s.p[i])
			return false;
	return len == s.n;
}

/*
 * The data connection of control that handle names by either handle of
 * its pair (section 5.2), as an index into peer->conns, or -1.
 */
static int32_t
data_index(const lm_peer_t *peer, const lm_peer_conn_t *control, span_t handle)
{
	uint32_t owner = (uint32_t)(control - peer->conns) + 1u;

	if (handle.n == 0)
		return -1;
	for (uint32_t s = 0; s < LM_PEER_CONNECTIONS; s++) {
		const lm_peer_conn_t *d = &peer->conns[s];

		if (d->state != LM_PEER_CONN_FREE && d->kind == LM_PEER_CONN_DATA && d->owner == owner &&
		    (same(d->file.handle, d->file.handle_len, handle) ||
		     same(d->file.out_handle, d->file.out_handle_len, handle)))
			return (int32_t)s;
	}
	return -1;
}

static lm_peer_conn_t *
data_of(lm_peer_t *peer, const lm_peer_conn_t *control, span_t handle)
{
	int32_t s = data_index(peer, control, handle);

	return s < 0 ? NULL : &peer->conns[s];
}

/* Replies. */

/* A reply being built. The longest, OPEN's, is under 340 bytes. */
typedef struct out {
	uint8_t bytes[LM_PEER_MAX_BYTES];
	uint32_t n;
} out_t;

/* Appends n bytes; a reply never reaches the packet's size, and bytes past it are not stored. */
static void
put(out_t *o, const uint8_t *p, uint32_t n)
{
	for (uint32_t i = 0; i < n && o->n < LM_PEER_MAX_BYTES; i++)
		o->bytes[o->n++] = p[i];
}

static void
put_byte(out_t *o, uint8_t c)
{
	put(o, &c, 1);
}

static void
put_text(out_t *o, const char *s)
{
	for (; *s != '\0'; s++)
		put_byte(o, (uint8_t)*s);
}

static void
put_span(out_t *o, span_t s)
{
	put(o, s.p, s.n);
}

static void
put_decimal(out_t *o, uint32_t v)
{
	uint8_t d[10];
	uint32_t n = 0;

	do {
		d[n++] = (uint8_t)('0' + v % 10u);
		v /= 10u;
	} while (v != 0);
	while (n > 0)
		put_byte(o, d[--n]);
}

static void
put_two(out_t *o, uint32_t v)
{
	put_byte(o, (uint8_t)('0' + v / 10u % 10u));
	put_byte(o, (uint8_t)('0' + v % 10u));
}

/* The reply's start: the transaction id and the handle, each followed by a space. */
static void
begin(out_t *o, const command_t *c)
{
	o->n = 0;
	put_span(o, c->tid);
	put_byte(o, ' ');
	put_span(o, c->handle);
	put_byte(o, ' ');
}

/* Sends the reply; lm_peer_file_room() reserved its slot. */
static void
send_reply(lm_peer_t *peer, lm_peer_conn_t *control, const out_t *o)
{
	(void)lm_peer_send(peer, control, LM_PEER_OP_DAT, o->bytes, o->n);
}

/* The error reply: ERROR, the code, severity F and a message (section 5.1). */
static void
fail(lm_peer_t *peer, lm_peer_conn_t *control, const command_t *c, const char *code,
     const char *message)
{
	out_t o;

	begin(&o, c);
	put_text(&o, "ERROR ");
	put_text(&o, code);
	put_text(&o, " F ");
	put_text(&o, message);
	send_reply(peer, control, &o);
}

/* A reply of the command's name alone. */
static void
done(lm_peer_t *peer, lm_peer_conn_t *control, const command_t *c, const char *name)
{
	out_t o;

	begin(&o, c);
	put_text(&o, name);
	send_reply(peer, control, &o);
}

/*
 * mm/dd/yy hh:mm:ss, 17 characters, at UTC-5 (section 5.3). The civil
 * date comes from the day count by the usual proleptic Gregorian
 * conversion: days are shifted to start on 0000-03-01 (719468 days before
 * 1970-01-01), split into 400-year eras of 146097 days, and the year of
 * the era found with the leap-day corrections at 1460, 36524 and 146096
 * days; months then run March to February, 153 days to each five.
 */
static void
put_date(out_t *o, uint64_t mtime)
{
	/* A store's times are below 2100 (lm/store.h); the clamp keeps the arithmetic in range. */
	int64_t t = (int64_t)(mtime < LM_STORE_MTIME_LIMIT ? mtime : LM_STORE_MTIME_LIMIT - 1u) -
	            ZONE_SECONDS;
	int64_t days = t >= 0 ? t / DAY_SECONDS : -((-t + DAY_SECONDS - 1) / DAY_SECONDS);
	uint32_t secs = (uint32_t)(t - days * DAY_SECONDS);
	/* The civil date of a day count from 1970-01-01, counted in 400-year eras from 0000-03-01. */
	uint64_t z = (uint64_t)(days + 719468);
	uint64_t era = z / 146097u;
	uint32_t doe = (uint32_t)(z - era * 146097u);
	uint32_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
	uint32_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
	uint32_t mp = (5u * doy + 2u) / 153u;
	uint32_t day = doy - (153u * mp + 2u) / 5u + 1u;
	uint32_t month = mp < 10u ? mp + 3u : mp - 9u;
	uint64_t year = yoe + era * 400u + (month <= 2u ? 1u : 0u);

	put_two(o, month);
	put_byte(o, '/');
	put_two(o, day);
	put_byte(o, '/');
	put_two(o, (uint32_t)(year % 100u));
	put_byte(o, ' ');
	put_two(o, secs / 3600u);
	put_byte(o, ':');
	put_two(o, secs / 60u % 60u);
	put_byte(o, ':');
	put_two(o, secs % 60u);
}

/* Commands. */

/* LOGIN <user> <password> <account>: any user, home /user/ (section 5.2). */
static void
login(lm_peer_t *peer, lm_peer_conn_t *control, command_t *c)
{
	span_t user = {c->text.bytes, 0};
	bool ok;
	out_t o;

	if (skip(&c->text, ' '))
		user = field(&c->text);
	ok = user.n >= 1 && user.n <= USER_MAX;
	for (uint32_t i = 0; ok && i < user.n; i++)
		ok = user.p[i] >= 041 && user.p[i] <= 0176;
	if (!ok) {
		fail(peer, control, c, "UNK", "Invalid user name");
		return;
	}
	begin(&o, c);
	put_text(&o, "LOGIN ");
	put_span(&o, user);
	put_text(&o, " /user/");
	put_byte(&o, RETURN);
	put_span(&o, user);
	put_byte(&o, RETURN);
	put_byte(&o, ' ');
	send_reply(peer, control, &o);
}

/* DATA-CONNECTION I<nnnn> O<nnnn>: an RFC to the guest's contact O<nnnn> (section 5.2). */
static void
data_connection(lm_peer_t *peer, lm_peer_conn_t *control, command_t *c)
{
	span_t in = {c->text.bytes, 0}, out = {c->text.bytes, 0};
	lm_peer_conn_t *d;

	if (skip(&c->text, ' '))
		in = field(&c->text);
	if (skip(&c->text, ' '))
		out = field(&c->text);
	if (!tagged(in, 'I') || !tagged(out, 'O')) {
		fail(peer, control, c, "UKC", "Malformed DATA-CONNECTION");
		return;
	}
	/* A handle names one connection: the newest pair replaces any that reuses one of its handles. */
	for (d = data_of(peer, control, in); d != NULL; d = data_of(peer, control, in))
		lm_peer_release(peer, d);
	for (d = data_of(peer, control, out); d != NULL; d = data_of(peer, control, out))
		lm_peer_release(peer, d);
	d = lm_peer_open_data(peer, control, out.p, out.n);
	if (d == NULL) {
		fail(peer, control, c, "NER", "No free connection");
		return;
	}
	for (uint32_t i = 0; i < in.n; i++)
		d->file.handle[i] = in.p[i];
	d->file.handle_len = in.n;
	for (uint32_t i = 0; i < out.n; i++)
		d->file.out_handle[i] = out.p[i];
	d->file.out_handle_len = out.n;
	done(peer, control, c, "DATA-CONNECTION");
}

/* <tid> I<nnnn> UNDATA-CONNECTION: the data connection is released (section 5.2). */
static void
undata_connection(lm_peer_t *peer, lm_peer_conn_t *control, command_t *c)
{
	lm_peer_conn_t *d = data_of(peer, control, c->handle);

	if (d == NULL) {
		fail(peer, control, c, "UKC", "Unknown handle");
		return;
	}
	lm_peer_release(peer, d);
	done(peer, control, c, "UNDATA-CONNECTION");
}

/* <tid> I<nnnn> CLOSE: the file stops, the reply, then the mark on the data connection (5.4). */
static void
close_file(lm_peer_t *peer, lm_peer_conn_t *control, command_t *c)
{
	lm_peer_conn_t *d = data_of(peer, control, c->handle);

	if (d == NULL || d->file.stream == LM_PEER_STREAM_NONE) {
		fail(peer, control, c, "UKC", "No file open on this handle");
		return;
	}
	d->file.stream = LM_PEER_STREAM_NONE;
	d->file.store = NULL;
	done(peer, control, c, "CLOSE");
	/* lm_peer_file_room() found this slot before the command was consumed. */
	(void)lm_peer_send(peer, d, LM_PEER_OP_MARK, NULL, 0);
}

/* A file the path names: its store, mount and entry index; false when there is none (6.1). */
typedef struct found {
	const lm_store_t *store;
	lm_peer_mount_t mount;
	uint32_t entry;
} found_t;

static bool
resolve(const lm_peer_t *peer, span_t path, found_t *f)
{
	for (uint32_t m = 0; m < LM_PEER_MOUNTS; m++) {
		const lm_store_t *store = peer->mounts[m];
		int32_t index;

		if (store == NULL || path.n <= MOUNT_NAME_LEN || path.p[MOUNT_NAME_LEN] != '/' ||
		    lm_store_name_compare((const char *)path.p, MOUNT_NAME_LEN, MOUNT_NAMES[m],
		                          MOUNT_NAME_LEN) != 0)
			continue;
		/* The name keeps the '/' after the mount; lm_store_find() skips it. */
		index = lm_store_find(store, (const char *)path.p + MOUNT_NAME_LEN,
		                      path.n - MOUNT_NAME_LEN);
		if (index < 0)
			return false;
		*f = (found_t){store, (lm_peer_mount_t)m, (uint32_t)index};
		return true;
	}
	return false;
}

/* What the first bytes of a file say (section 5.3). */
typedef enum kind { KIND_TEXT, KIND_QFASL, KIND_UNREADABLE } kind_t;

/* A file is QFASL when it starts with the check words; a read that fails or comes back short is unreadable. */
static kind_t
kind_of(const found_t *f, uint32_t length)
{
	uint32_t n = length < 4u ? length : 4u;
	uint8_t b[4];

	if (f->store->read(f->store, f->entry, 0, n, b) != (int32_t)n)
		return KIND_UNREADABLE;
	return n == 4u && (uint32_t)(b[0] | b[1] << 8) == QFASL_WORD_0 &&
	               (uint32_t)(b[2] | b[3] << 8) == QFASL_WORD_1
	           ? KIND_QFASL
	           : KIND_TEXT;
}

/* An error reply's code and message (section 5.1); code is NULL for none. */
typedef struct refusal {
	const char *code, *message;
} refusal_t;

static const refusal_t ACCEPTED = {NULL, NULL};
static const refusal_t BAD_BYTE_SIZE = {"IBS", "Invalid byte size"};
static const refusal_t UNKNOWN_OPTION = {"UKC", "Unknown option"};

typedef enum open_mode { MODE_CHARACTER, MODE_BINARY, MODE_DEFAULT } open_mode_t;

/* The options after OPEN's mode (section 5.3), for a mode whose byte size is byte_size. */
static refusal_t
options(text_t *t, uint32_t byte_size)
{
	while (skip(t, ' ')) {
		span_t option = field(t);
		span_t value = {t->bytes, 0};

		if (option.n == 0 || is(option, "INHIBIT-LINKS") || is(option, "PRESERVE-DATES"))
			continue;
		if (skip(t, ' '))
			value = field(t);
		if (is(option, "BYTE-SIZE")) {
			uint32_t size = 0;

			if (!digits(value, 1, 2))
				return BAD_BYTE_SIZE;
			for (uint32_t i = 0; i < value.n; i++)
				size = size * 10u + (uint32_t)(value.p[i] - '0');
			if (size != byte_size)
				return BAD_BYTE_SIZE;
		} else if (is(option, "IF-DOES-NOT-EXIST")) {
			if (value.n == 0)
				return UNKNOWN_OPTION;
		} else if (is(option, "ESTIMATED-LENGTH")) {
			if (!digits(value, 1, 10))
				return UNKNOWN_OPTION;
		} else {
			return UNKNOWN_OPTION;
		}
	}
	return ACCEPTED;
}

/* An OPEN's request line, parsed. */
typedef struct open_request {
	bool probe;
	open_mode_t mode;
} open_request_t;

/*
 * Reads OPEN's direction, mode and options up to the path's line (section
 * 5.3). A change to the store is refused first, whatever follows.
 */
static refusal_t
open_request(text_t *t, open_request_t *r)
{
	span_t direction = {t->bytes, 0}, mode = {t->bytes, 0};

	if (skip(t, ' '))
		direction = field(t);
	if (is(direction, "WRITE") || is(direction, "PROBE-DIRECTORY"))
		return (refusal_t){"ACC", "Read-only file system"};
	r->probe = is(direction, "PROBE");
	if (!r->probe && !is(direction, "READ"))
		return (refusal_t){"UKC", "Unknown direction"};
	if (skip(t, ' '))
		mode = field(t);
	if (is(mode, "CHARACTER"))
		r->mode = MODE_CHARACTER;
	else if (is(mode, "BINARY"))
		r->mode = MODE_BINARY;
	else if (is(mode, "DEFAULT"))
		r->mode = MODE_DEFAULT;
	else
		return (refusal_t){"UKC", "Unknown mode"};
	return options(t, r->mode == MODE_BINARY ? 16u : 8u);
}

/*
 * OPEN <direction> <mode> [options]<Return><path><Return> (section 5.3).
 * A READ installs the file on the handle's data connection for the pump;
 * one whose first bytes cannot be read loses the connection after the
 * reply, as any failed read does (section 5.4).
 */
static void
open_file(lm_peer_t *peer, lm_peer_conn_t *control, command_t *c)
{
	open_request_t r;
	refusal_t refusal = open_request(&c->text, &r);
	lm_peer_conn_t *d = NULL;
	found_t f;
	lm_store_entry_t e;
	kind_t kind;
	bool binary;
	uint32_t length;
	out_t o;

	if (refusal.code != NULL) {
		fail(peer, control, c, refusal.code, refusal.message);
		return;
	}
	if (!r.probe) {
		d = data_of(peer, control, c->handle);
		if (d == NULL) {
			fail(peer, control, c, "UKC", "Unknown handle");
			return;
		}
		if (d->file.stream != LM_PEER_STREAM_NONE) {
			fail(peer, control, c, "NER", "A file is open on this handle");
			return;
		}
	}
	(void)skip(&c->text, RETURN);
	if (!resolve(peer, line(&c->text), &f)) {
		fail(peer, control, c, "FNF", "File not found");
		return;
	}
	e = f.store->entry(f.store, f.entry);
	kind = kind_of(&f, e.length);
	binary = r.mode == MODE_BINARY || (r.mode == MODE_DEFAULT && kind == KIND_QFASL);
	/* Binary streams 16-bit elements; an odd last byte is not sent (section 5.4). */
	length = binary ? e.length / 2u : e.length;

	begin(&o, c);
	put_text(&o, "OPEN ");
	put_date(&o, e.mtime);
	put_byte(&o, ' ');
	put_decimal(&o, length);
	put_text(&o, kind == KIND_QFASL ? " T NIL LISPM" : " NIL T LISPM");
	put_byte(&o, RETURN);
	put_text(&o, MOUNT_NAMES[f.mount]);
	put_byte(&o, '/');
	put(&o, (const uint8_t *)e.name, e.name_len);
	put_byte(&o, RETURN);
	send_reply(peer, control, &o);
	if (d == NULL)
		return;
	if (kind == KIND_UNREADABLE) {
		lm_peer_lose(peer, d, READ_FAILED, (uint32_t)(sizeof(READ_FAILED) - 1u));
		return;
	}
	d->file.stream = LM_PEER_STREAM_DATA;
	d->file.binary = binary;
	d->file.store = f.store;
	d->file.entry = f.entry;
	d->file.offset = 0;
	d->file.end = binary ? length * 2u : length;
}

static bool
changes_a_store(span_t name)
{
	for (uint32_t i = 0; i < sizeof(CHANGES) / sizeof(CHANGES[0]); i++)
		if (is(name, CHANGES[i]))
			return true;
	return false;
}

/* The NCP's entry points (ncp.h). */

bool
lm_peer_file_room(const lm_peer_t *peer, const lm_peer_conn_t *control,
                  const lm_peer_header_t *packet)
{
	command_t c;
	int32_t d;

	if (lm_peer_ring_free(control) < 1u)
		return false;
	if (parse(packet, &c) != PARSE_OK)
		return true;
	/* A command naming a data connection may send on it; the pump keeps a slot there free. */
	d = data_index(peer, control, c.handle);
	return d < 0 || lm_peer_ring_free(&peer->conns[d]) >= 1u;
}

void
lm_peer_file_command(lm_peer_t *peer, lm_peer_conn_t *control, const lm_peer_header_t *packet)
{
	command_t c;

	switch (parse(packet, &c)) {
	case PARSE_DROP:
		return;
	case PARSE_MALFORMED:
		fail(peer, control, &c, "UKC", "Malformed command");
		return;
	case PARSE_OK:
		break;
	}
	/* A handle must name a data connection of this control connection (section 5.1). */
	if (c.handle.n != 0 && data_of(peer, control, c.handle) == NULL) {
		fail(peer, control, &c, "UKC", "Unknown handle");
		return;
	}
	if (is(c.name, "LOGIN"))
		login(peer, control, &c);
	else if (is(c.name, "DATA-CONNECTION"))
		data_connection(peer, control, &c);
	else if (is(c.name, "UNDATA-CONNECTION"))
		undata_connection(peer, control, &c);
	else if (is(c.name, "OPEN"))
		open_file(peer, control, &c);
	else if (is(c.name, "CLOSE"))
		close_file(peer, control, &c);
	else if (changes_a_store(c.name))
		fail(peer, control, &c, "ACC", "Read-only file system");
	else
		fail(peer, control, &c, "UKC", "Unknown command");
}

void
lm_peer_file_closed(lm_peer_t *peer, lm_peer_conn_t *conn)
{
	(void)peer;
	conn->file = (lm_peer_file_t){.stream = LM_PEER_STREAM_NONE};
}

/* A store byte as the guest's character (section 5.5). */
static uint8_t
character(uint8_t b)
{
	switch (b) {
	case 012:
		return RETURN;
	case 011:
		return 0211;
	case 010:
		return 0210;
	case 014:
		return 0214;
	default:
		return b;
	}
}

/*
 * Generates conn's file within the guest's window, leaving the mark's
 * slot free: chunks of at most 488 bytes, then EOF. A read that fails or
 * comes back short loses the connection (section 5.4).
 */
static void
stream(lm_peer_t *peer, lm_peer_conn_t *conn)
{
	lm_peer_file_t *f = &conn->file;
	uint8_t chunk[LM_PEER_MAX_BYTES];

	while (conn->count < conn->window && lm_peer_ring_free(conn) > MARK_RESERVE) {
		uint32_t n = f->end - f->offset;

		if (n == 0) {
			(void)lm_peer_send(peer, conn, LM_PEER_OP_EOF, NULL, 0);
			f->stream = LM_PEER_STREAM_EOF;
			return;
		}
		n = n < LM_PEER_MAX_BYTES ? n : LM_PEER_MAX_BYTES;
		if (f->store->read(f->store, f->entry, f->offset, n, chunk) != (int32_t)n) {
			lm_peer_lose(peer, conn, READ_FAILED, (uint32_t)(sizeof(READ_FAILED) - 1u));
			return;
		}
		if (!f->binary)
			for (uint32_t i = 0; i < n; i++)
				chunk[i] = character(chunk[i]);
		(void)lm_peer_send(peer, conn, f->binary ? LM_PEER_OP_BINARY : LM_PEER_OP_DAT, chunk, n);
		f->offset += n;
	}
}

void
lm_peer_file_pump(lm_peer_t *peer)
{
	for (uint32_t s = 0; s < LM_PEER_CONNECTIONS; s++) {
		lm_peer_conn_t *c = &peer->conns[s];

		if (c->state == LM_PEER_CONN_OPEN && c->kind == LM_PEER_CONN_DATA &&
		    c->file.stream == LM_PEER_STREAM_DATA)
			stream(peer, c);
	}
}
