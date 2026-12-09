/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* `lm peer --chudp` (peer_chudp.h; docs/chaosnet-peer.md section 9). */

#include "peer_chudp.h"
#include "cli.h"

#include <inttypes.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "file.h"
#include "peer_host.h"
#include "lm/site.h"
#include "lm/site_table.h"

/* The ports usim's udp backend uses by default: bridgeport, the peer's, and bridgeport_local, usim's own. */
#define DEFAULT_BRIDGEPORT 42042u
#define DEFAULT_BRIDGEPORT_LOCAL 42043u

/* How often the front end asks the peer to deliver its oldest unacknowledged packets again: the guest's interval. */
#define RESEND_US UINT64_C(500000)

/* The longest --seconds: a run-time limit, not a schedule. */
#define SECONDS_MAX UINT64_C(1000000000)

/* A datagram whose framing was checked: hands it to the peer and counts the outcome. */
static void
receive_datagram(lm_chudp_front_t *front, const uint8_t *datagram, size_t size, uint64_t vtime)
{
	uint32_t words[LM_CHUDP_MAX_WORDS], count;
	lm_chudp_status_t status = lm_chudp_decode(datagram, size, words, &count);
	lm_peer_receive_t result;

	if (status != LM_CHUDP_OK) {
		front->counts.refused[status]++;
		if (front->trace != NULL)
			fprintf(front->trace, "peer refused a datagram of %zu bytes: %s\n", size, lm_chudp_strstatus(status));
		return;
	}
	result = lm_peer_receive(front->peer, words, count, vtime);
	if (front->trace != NULL) {
		lm_peer_trace_packet(front->trace, "<-", words, count);
		if (result != LM_PEER_QUEUED)
			fputs(result == LM_PEER_FULL ? "peer dropped: queue full\n" : "peer dropped: not for the peer\n",
			      front->trace);
	}
	switch (result) {
	case LM_PEER_QUEUED:
		front->counts.queued++;
		break;
	case LM_PEER_FULL:
		front->counts.full++;
		break;
	case LM_PEER_REJECTED:
		front->counts.rejected++;
		break;
	}
}

/*
 * Sends every packet the peer has to send, each reported taken only once
 * the socket accepted it; the first refused send leaves the rest for the
 * next round.
 */
static bool
send_waiting(lm_chudp_front_t *front)
{
	const uint32_t *words;
	uint32_t count;
	uint8_t datagram[LM_CHUDP_MAX_BYTES];

	while ((words = lm_peer_next(front->peer, &count)) != NULL) {
		size_t size = lm_chudp_encode(words, count, datagram);

		if (size == 0) {
			fprintf(stderr, "lm peer: the peer offered a packet of %" PRIu32 " words, which CHUDP cannot carry\n",
			        count);
			return false;
		}
		if (!lm_chudp_socket_send(front->socket, datagram, size)) {
			front->counts.unsent++;
			return true;
		}
		if (front->trace != NULL)
			lm_peer_trace_packet(front->trace, "->", words, count);
		if (!lm_peer_taken(front->peer)) {
			fputs("lm peer: the peer refused to mark its packet taken\n", stderr);
			return false;
		}
		front->counts.sent++;
	}
	return true;
}

bool
lm_chudp_front_round(lm_chudp_front_t *front, uint64_t vtime)
{
	/* One past the longest datagram, so a longer one is seen as too long rather than cut to fit. */
	uint8_t datagram[LM_CHUDP_MAX_BYTES + 1];

	/* At most one inbound queue's worth of datagrams a round; the rest wait in the socket. */
	for (uint32_t i = 0; i < LM_PEER_INBOUND; i++) {
		size_t got;
		lm_chudp_receive_t r = lm_chudp_socket_receive(front->socket, datagram, sizeof datagram, &got);

		if (r == LM_CHUDP_RECEIVE_NONE)
			break;
		if (r == LM_CHUDP_RECEIVE_ERROR) {
			fputs("lm peer: the socket failed\n", stderr);
			return false;
		}
		if (r == LM_CHUDP_RECEIVE_FOREIGN) {
			front->counts.foreign++;
			if (front->trace != NULL)
				fputs("peer refused a datagram from another address\n", front->trace);
			continue;
		}
		receive_datagram(front, datagram, got, vtime);
	}
	lm_peer_step(front->peer);
	return send_waiting(front);
}

/* --- lm peer --------------------------------------------------------------- */

typedef struct peer_options {
	bool chudp;
	const char *pack;
	bool has_start_time;
	uint64_t start_time;
	uint64_t bridgeport, bridgeport_local;
	uint64_t seconds; /* 0: until a signal */
	bool trace;
	const lm_site_t *site; /* whose addresses and zone the peer takes */
} peer_options_t;

static volatile sig_atomic_t stop_requested;

static void
request_stop(int signal_number)
{
	(void)signal_number;
	stop_requested = 1;
}

/* A port, 1 to 65535. */
static bool
parse_port(const char *text, uint64_t *port)
{
	return lm_parse_count(text, port) && *port >= 1 && *port <= 65535;
}

/* The options that take a value, as given: NULL when absent. */
typedef struct peer_values {
	const char *pack, *start_time, *bridgeport, *bridgeport_local, *seconds, *site;
} peer_values_t;

/* Takes one option into o (a switch) or v (a value), refusing one given before. */
static bool
take_option(peer_options_t *o, peer_values_t *v, const lm_cli_option_t *option)
{
	bool *on = NULL;
	const char **slot = NULL;

	switch ((lm_peer_option_t)option->id) {
	case LM_PEER_OPT_CHUDP: on = &o->chudp; break;
	case LM_PEER_OPT_PEER_TRACE: on = &o->trace; break;
	case LM_PEER_OPT_PEER_PACK: slot = &v->pack; break;
	case LM_PEER_OPT_START_TIME: slot = &v->start_time; break;
	case LM_PEER_OPT_BRIDGEPORT: slot = &v->bridgeport; break;
	case LM_PEER_OPT_BRIDGEPORT_LOCAL: slot = &v->bridgeport_local; break;
	case LM_PEER_OPT_SECONDS: slot = &v->seconds; break;
	case LM_PEER_OPT_SITE: slot = &v->site; break;
	}
	if (on != NULL && !*on) {
		*on = true;
		return true;
	}
	if (slot != NULL && *slot == NULL) {
		*slot = option->value;
		return true;
	}
	return false;
}

/*
 * Collects the flags and the options' values, each at most once, then
 * checks the values: --chudp is required, --peer-pack optional, the two
 * ports differ, as usim requires, and --site, MIT when absent, names a
 * site.
 */
static bool
parse_peer_options(const lm_cli_args_t *args, peer_options_t *o)
{
	peer_values_t v = {0};

	*o = (peer_options_t){.bridgeport = DEFAULT_BRIDGEPORT, .bridgeport_local = DEFAULT_BRIDGEPORT_LOCAL};
	if (args->noperands != 0)
		return false;
	for (size_t i = 0; i < args->noptions; i++)
		if (!take_option(o, &v, &args->options[i]))
			return false;
	o->pack = v.pack;
	o->has_start_time = v.start_time != NULL;
	/* MIT by default (docs/worlds.md 3.7), the fallback site. */
	o->site = v.site != NULL ? lm_site_find_name(v.site) : lm_site_fallback();
	if (o->site == NULL) {
		fprintf(stderr, "lm peer: --site %s: no such site; the sites are %s\n", v.site, LM_SITE_NAMES);
		return false;
	}
	return o->chudp &&
	       (v.start_time == NULL || lm_parse_start_time(v.start_time, &o->start_time)) &&
	       (v.bridgeport == NULL || parse_port(v.bridgeport, &o->bridgeport)) &&
	       (v.bridgeport_local == NULL || parse_port(v.bridgeport_local, &o->bridgeport_local)) &&
	       (v.seconds == NULL ||
	        (lm_parse_count(v.seconds, &o->seconds) && o->seconds >= 1 && o->seconds <= SECONDS_MAX)) &&
	       o->bridgeport != o->bridgeport_local;
}

/* Microseconds on the system's monotonic clock. */
static uint64_t
monotonic_us(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * UINT64_C(1000000) + (uint64_t)t.tv_nsec / 1000u;
}

/*
 * Serves until a signal or the time limit, each checked at least every
 * 0.5 s: waits for a datagram at most until the next resend or the
 * limit, asks the peer to resend when one is due, then runs a round,
 * which also sends what the resend marked. The virtual time is the wall
 * time since the start, so a deterministic peer's TIME answer is the
 * start time plus the seconds it has served.
 */
static bool
serve(lm_chudp_front_t *front, uint64_t seconds)
{
	uint64_t start = monotonic_us(), limit = seconds * UINT64_C(1000000), next_resend = RESEND_US;

	for (;;) {
		uint64_t now = monotonic_us() - start;
		uint64_t until = limit != 0 && limit < next_resend ? limit : next_resend;

		if (stop_requested || (limit != 0 && now >= limit))
			return true;
		if (now < until)
			lm_chudp_socket_wait(front->socket, (int)((until - now + 999u) / 1000u));
		now = monotonic_us() - start;
		if (now >= next_resend) {
			lm_peer_resend(front->peer);
			next_resend = now + RESEND_US;
		}
		if (!lm_chudp_front_round(front, now))
			return false;
	}
}

static void
report_counts(const lm_chudp_counts_t *c)
{
	uint64_t refused = 0;

	for (unsigned s = 0; s < LM_CHUDP_STATUSES; s++)
		refused += c->refused[s];
	fprintf(stderr,
	        "lm peer: %" PRIu64 " packets queued, %" PRIu64 " sent; dropped: %" PRIu64 " malformed datagrams, %" PRIu64
	        " from another address, %" PRIu64 " not for the peer, %" PRIu64 " at a full queue; %" PRIu64
	        " sends refused\n",
	        c->queued, c->sent, refused, c->foreign, c->rejected, c->full, c->unsent);
}

int
lm_peer_main(const lm_cli_args_t *args)
{
	peer_options_t o;
	static lm_pack_t store; /* about 20 KiB; its store points at it */
	lm_peer_t *peer = NULL;
	lm_chudp_socket_t socket = {.fd = -1};
	lm_chudp_front_t front = {.socket = &socket};
	uint8_t *pack = NULL;
	lm_peer_config_t config = {0};
	struct sigaction on_stop;
	char error[512];
	bool served;

	if (!parse_peer_options(args, &o))
		return LM_EXIT_USAGE;
	/* No interface: the site's host address stands for one (docs/worlds.md 3.3), so a site has it. */
	(void)lm_peer_site_config(&config, lm_site_host_address(o.site));
	if (o.has_start_time) {
		config.time_mode = LM_PEER_TIME_DETERMINISTIC;
		config.has_start_time = true;
		config.start_time = o.start_time;
	} else {
		config.time_mode = LM_PEER_TIME_INTERACTIVE;
		config.time_of_day = lm_peer_host_time_of_day;
	}
	if (o.pack != NULL && (pack = lm_peer_load_pack(o.pack, &store, error, sizeof error)) == NULL) {
		fprintf(stderr, "lm peer: %s\n", error);
		return 1;
	}
	if ((peer = calloc(1, sizeof *peer)) == NULL || !lm_peer_init(peer, &config) ||
	    (pack != NULL && !lm_peer_mount(peer, LM_PEER_MOUNT_ROOT, &store.store))) {
		fprintf(stderr, "lm peer: %s\n", peer == NULL ? "out of memory" : "the peer refuses its configuration");
		free(peer);
		free(pack);
		return 1;
	}
	if (!lm_chudp_socket_open(&socket, (uint16_t)o.bridgeport, error, sizeof error) ||
	    !lm_chudp_socket_connect(&socket, (uint16_t)o.bridgeport_local, error, sizeof error)) {
		fprintf(stderr, "lm peer: %s\n", error);
		lm_chudp_socket_close(&socket);
		free(peer);
		free(pack);
		return 1;
	}

	memset(&on_stop, 0, sizeof on_stop);
	on_stop.sa_handler = request_stop;
	sigemptyset(&on_stop.sa_mask);
	/* No SA_RESTART: a signal ends the wait at once. */
	sigaction(SIGINT, &on_stop, NULL);
	sigaction(SIGTERM, &on_stop, NULL);

	front.peer = peer;
	front.trace = o.trace ? stderr : NULL;
	fprintf(stderr, "lm peer: serving %s at 127.0.0.1:%u for usim at 127.0.0.1:%u\n", o.pack != NULL ? o.pack : "no pack",
	        (unsigned)socket.port, (unsigned)socket.remote_port);
	served = serve(&front, o.seconds);
	report_counts(&front.counts);

	lm_chudp_socket_close(&socket);
	free(peer);
	free(pack);
	return served ? 0 : 1;
}
