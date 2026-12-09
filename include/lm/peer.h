/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The Chaosnet peer (docs/chaosnet-peer.md): the host MIT-OZ on the
 * machine's virtual Chaosnet. It answers the guest's TIME request and,
 * through the FILE contact, serves files read-only. This header is the
 * host's interface (section 7); the NCP that the FILE layer builds on is
 * src/peer/ncp.h.
 *
 * Data flow. The host's transmit service copies each packet the guest
 * sends into the peer with lm_peer_receive(), which checks it (section
 * 3.3) and queues it. At a macroinstruction boundary the run loop calls
 * lm_peer_step(), which consumes the queue, and then, while the interface
 * can take a packet, offers what lm_peer_next() returns and reports a
 * taken packet with lm_peer_taken(). The peer never reads a clock: the
 * virtual time comes with each packet and the time of day from the
 * host's callback.
 *
 * Bounds. Every store is fixed in this structure, at the limits of
 * section 10: 16 inbound packets, 8 stateless replies, 16 connections of
 * 128 outbound packets each. The peer allocates nothing; the caller
 * provides the structure (about 1 MiB) and the peer never grows it.
 */

#ifndef LM_PEER_H
#define LM_PEER_H

#include <stdbool.h>
#include <stdint.h>

#include "lm/sink.h"
#include "lm/site.h"
#include "lm/store.h"

/* Seconds from 1900-01-01 to 1970-01-01, both GMT: the TIME epoch against the host's. */
#define LM_PEER_SECONDS_1900_TO_1970 UINT64_C(2208988800)

/* The limits of section 10. */
#define LM_PEER_INBOUND 16u     /* packets the guest sent, not yet consumed */
#define LM_PEER_STATELESS 8u    /* ANS, refusing CLS and LOS replies */
#define LM_PEER_CONNECTIONS 16u /* connection slots 1 to 16 */
#define LM_PEER_RING 128u       /* outbound packets per connection (section 3.6) */

/* A packet's sizes in 16-bit words (section 3.3). */
#define LM_PEER_HEADER_WORDS 8u
#define LM_PEER_MAX_BYTES 488u
#define LM_PEER_BODY_WORDS (LM_PEER_HEADER_WORDS + LM_PEER_MAX_BYTES / 2u) /* 252 */
#define LM_PEER_TRAILER_WORDS 3u /* hardware destination, source, check word */
#define LM_PEER_PACKET_WORDS (LM_PEER_BODY_WORDS + LM_PEER_TRAILER_WORDS) /* 255 */

/* How the peer answers TIME (section 4). */
typedef enum lm_peer_time_mode {
	LM_PEER_TIME_INTERACTIVE,  /* the host's time of day, from time_of_day */
	LM_PEER_TIME_DETERMINISTIC /* start_time plus virtual seconds, or no answer */
} lm_peer_time_mode_t;

/*
 * The download limits the peer counts (section 10): one file's bytes; the
 * bytes of the output files open at once; and the session's files and
 * bytes, counted at OPEN WRITE and as data arrives. Each is at least 1
 * and at most section 10's value, which LM_PEER_DOWNLOAD_LIMITS gives.
 * Hosts lower only file_bytes (lm boot --download-limit); the other three
 * are lowered by the unit and fuzz tests, to reach each limit cheaply.
 */
typedef struct lm_peer_download_limits {
	uint32_t file_bytes;
	uint64_t open_bytes;
	uint32_t session_files;
	uint64_t session_bytes;
} lm_peer_download_limits_t;

#define LM_PEER_DOWNLOAD_FILE_MAX (UINT32_C(16) << 20)
#define LM_PEER_DOWNLOAD_LIMITS                                                                     \
	((lm_peer_download_limits_t){.file_bytes = LM_PEER_DOWNLOAD_FILE_MAX,                       \
	                             .open_bytes = UINT64_C(32) << 20,                              \
	                             .session_files = 256u,                                         \
	                             .session_bytes = UINT64_C(256) << 20})

/*
 * A peer's configuration. Addresses are Chaosnet addresses, subnet in
 * bits 15-8 and host in bits 7-0: the peer's own (3060 for MIT-OZ) and
 * the guest's (the interface's host_address). zone is whole hours west of
 * GMT; the peer writes file dates at it, without daylight saving (section
 * 5.3). lm_peer_site_config() fills the three from the interface's
 * address, and lm_peer_init() refuses any three a site does not give.
 * Times of day are seconds
 * since 1900-01-01 00:00 GMT; the answer keeps their low 32 bits.
 * time_of_day is called once for each TIME request an interactive peer
 * handles and once for each reply that gives the time of day (an OPEN
 * WRITE's and an output CLOSE's), never by a deterministic one.
 *
 * sink receives the files the guest writes under /download/ (section
 * 6.4); NULL disables downloads, and every write gets ACC. With a sink a
 * deterministic peer needs a start time, since the replies' dates come
 * from it, and limits within section 10's (LM_PEER_DOWNLOAD_LIMITS).
 */
typedef struct lm_peer_config {
	uint32_t address;
	uint32_t guest_address;
	int32_t zone;
	lm_peer_time_mode_t time_mode;
	bool has_start_time;   /* deterministic only */
	uint64_t start_time;   /* the time of day at virtual time 0 */
	uint64_t (*time_of_day)(void *context); /* interactive only */
	void *context;
	const lm_sink_t *sink;            /* NULL: downloads disabled */
	lm_peer_download_limits_t limits; /* with a sink */
} lm_peer_config_t;

/* A packet the peer holds to send: header and data words, 16 bits each. */
typedef struct lm_peer_packet {
	uint64_t stamp; /* the order in which packets became deliverable */
	uint32_t count; /* header and data words, 8 to LM_PEER_BODY_WORDS */
	uint16_t words[LM_PEER_BODY_WORDS];
} lm_peer_packet_t;

/* A connection's state (section 3.5). */
typedef enum lm_peer_conn_state {
	LM_PEER_CONN_FREE,
	LM_PEER_CONN_RFC_SENT, /* the peer's RFC is outstanding: no guest index yet */
	LM_PEER_CONN_OPEN
} lm_peer_conn_state_t;

/* What a connection carries (section 5). */
typedef enum lm_peer_conn_kind {
	LM_PEER_CONN_CONTROL, /* the guest's FILE connection */
	LM_PEER_CONN_DATA     /* a data connection the peer opened for a control connection */
} lm_peer_conn_kind_t;

/*
 * Where a store is attached (section 6.1): the pack at the root, or the
 * upload store at its mount. The other mount, /download/, holds no store: it is the sink's (lm_peer_config_t), and no file there
 * is ever found.
 */
typedef enum lm_peer_mount {
	LM_PEER_MOUNT_ROOT,   /* the root: the release pack, whose names are whole paths */
	LM_PEER_MOUNT_UPLOAD, /* /upload/: the upload store (lm/upload.h) */
	LM_PEER_MOUNTS
} lm_peer_mount_t;

/* A FILE handle's largest size: I or O and 1-4 digits (section 5.1). */
#define LM_PEER_HANDLE_MAX 5u

/* What a data connection streams (sections 5.4 and 5.8). */
typedef enum lm_peer_stream {
	LM_PEER_STREAM_NONE,    /* no file open */
	LM_PEER_STREAM_DATA,    /* an OPEN READ's file, generated as the window allows */
	LM_PEER_STREAM_LISTING, /* a DIRECTORY's listing, generated as the window allows */
	LM_PEER_STREAM_EOF      /* every packet and the EOF queued; waiting for CLOSE. A listing's has no store */
} lm_peer_stream_t;

/* A DIRECTORY pattern's most bytes after collapsing runs of '/' (section 10). */
#define LM_PEER_PATTERN_MAX 265u

/*
 * An open listing (section 5.8): its pattern and its position in the
 * tables, nothing else. The position is the walk's place (0 the pack at the root, 1
 * /upload/, 2 /download/, 3 past the last), the entry's index in that
 * mount's table and how many bytes of the record there have been sent;
 * the header's two Returns come before the first position. The record
 * itself is formatted again from the tables when it is needed, which
 * gives the same bytes, since an entry never changes (section 6.1).
 */
typedef struct lm_peer_listing {
	uint8_t pattern[LM_PEER_PATTERN_MAX]; /* collapsed, with its leading '/' */
	uint32_t pattern_len;
	bool directories_only;
	bool header_sent;
	uint32_t mount;
	uint32_t entry;
	uint32_t sent;
} lm_peer_listing_t;

/* What a data connection's output file is (section 5.6). */
typedef enum lm_peer_output {
	LM_PEER_OUTPUT_NONE,     /* no file open for writing */
	LM_PEER_OUTPUT_DATA,     /* open: data packets go to the sink */
	LM_PEER_OUTPUT_COMPLETE, /* the guest's EOF arrived: CLOSE hands the file over */
	LM_PEER_OUTPUT_DELETED   /* DELETE discarded it: CLOSE hands nothing over */
} lm_peer_output_t;

/*
 * A data connection's FILE state (src/peer/file.c): the pair of handles
 * that commands name it by (I<nnnn> and O<nnnn>, section 5.2), the one
 * input file or listing it carries and the one output file. Input bytes
 * offset to end of the store's entry are still to be sent; a listing has
 * no store and keeps its position in listing. The output file is the
 * sink's sink_file, written length bytes so far, named name under
 * /download/. All zero on a free or control connection.
 */
typedef struct lm_peer_file {
	uint8_t handle[LM_PEER_HANDLE_MAX];     /* I<nnnn> */
	uint32_t handle_len;
	uint8_t out_handle[LM_PEER_HANDLE_MAX]; /* O<nnnn> */
	uint32_t out_handle_len;
	lm_peer_stream_t stream;
	bool binary;
	const lm_store_t *store;
	uint32_t entry;
	uint32_t offset, end;
	lm_peer_listing_t listing; /* LISTING, and EOF after one */
	lm_peer_output_t output;
	bool out_binary;
	void *sink_file;  /* DATA and COMPLETE only */
	uint32_t length;  /* bytes received, at most the download file limit */
	uint32_t name_len;
	char name[LM_STORE_NAME_MAX];
} lm_peer_file_t;

/*
 * One connection. The ring holds every controlled packet the peer sent
 * on it and the guest has not acknowledged, oldest at head: the first
 * `sent` of them have reached the guest at least once, the rest wait for
 * the guest's window. A retransmission (SNS, lm_peer_resend) delivers
 * ring positions again_next to again_end - 1 once more, whatever the
 * window; again_end is 0 when none is due. Invariants: sent <= count;
 * again_next < again_end <= sent or both are 0. received is R of section
 * 3.6.
 */
typedef struct lm_peer_conn {
	lm_peer_conn_state_t state;
	lm_peer_conn_kind_t kind;
	uint32_t owner;       /* DATA: the slot of the control connection */
	uint16_t index;       /* the peer's index: reuse count in bits 15-7, slot in 6-0 */
	uint16_t guest_index; /* OPEN: the guest's index */
	uint16_t received;    /* R: the last controlled packet consumed in order */
	uint16_t next_number; /* the number the next controlled packet gets */
	uint16_t rfc_number;  /* CONTROL: the number of the guest's RFC, which OPN echoes */
	uint32_t window;      /* the guest's window, at most LM_PEER_RING */
	uint32_t head;        /* ring index of the oldest packet */
	uint32_t count;       /* packets in the ring */
	uint32_t sent;        /* of those, how many have reached the guest */
	uint32_t again_next;  /* the next ring position to retransmit */
	uint32_t again_end;   /* the end of the retransmission, 0 when none is due */
	uint64_t again_stamp;
	bool sts_pending;     /* an STS is due */
	uint64_t sts_stamp;
	bool opn_pending;     /* CONTROL: the OPN is due again, for a repeated RFC */
	uint64_t opn_stamp;
	uint64_t active;      /* CONTROL: when it or a data connection it owns last heard the guest */
	lm_peer_file_t file;  /* DATA */
	lm_peer_packet_t ring[LM_PEER_RING];
} lm_peer_conn_t;

/* A packet the guest sent, checked, waiting for lm_peer_step(). */
typedef struct lm_peer_inbound {
	uint64_t vtime; /* the virtual time it was sent at, in microseconds */
	uint32_t count;
	uint16_t words[LM_PEER_PACKET_WORDS];
} lm_peer_inbound_t;

/* Which packet lm_peer_next() returned, for lm_peer_taken(). */
typedef enum lm_peer_source {
	LM_PEER_SOURCE_NONE,
	LM_PEER_SOURCE_STATELESS, /* the stateless ring's oldest */
	LM_PEER_SOURCE_STS,       /* a connection's pending STS */
	LM_PEER_SOURCE_OPN,       /* a control connection's OPN, again */
	LM_PEER_SOURCE_AGAIN,     /* a connection's next packet to retransmit */
	LM_PEER_SOURCE_RING       /* a connection's first packet not yet sent */
} lm_peer_source_t;

/* The peer. Initialise it with lm_peer_init(); nothing else is valid before. */
typedef struct lm_peer {
	lm_peer_config_t config;
	uint64_t stamp; /* the next stamp */

	lm_peer_inbound_t inbound[LM_PEER_INBOUND];
	uint32_t inbound_head, inbound_count;

	lm_peer_packet_t stateless[LM_PEER_STATELESS];
	uint32_t stateless_head, stateless_count;

	/* Slot s (1 to 16) is conns[s - 1]; reuses[s - 1] counts its reuses. */
	lm_peer_conn_t conns[LM_PEER_CONNECTIONS];
	uint16_t reuses[LM_PEER_CONNECTIONS];
	uint64_t activity; /* the clock lm_peer_conn_t.active reads */

	const lm_store_t *mounts[LM_PEER_MOUNTS];
	/* The download counts of section 10, against config.limits. */
	uint64_t open_bytes;    /* bytes of the output files open now */
	uint32_t session_files; /* OPEN WRITEs accepted */
	uint64_t session_bytes; /* bytes received for every output file */

	/* What lm_peer_next() composed, valid until the next call into the peer. */
	lm_peer_source_t out_source;
	uint32_t out_conn; /* the connection's position in conns, 0 to 15 */
	uint32_t out_count;
	uint32_t out[LM_PEER_PACKET_WORDS];
} lm_peer_t;

/*
 * Initialises peer from config. False, with the peer unusable, when no
 * site has the guest's address as its host's with the peer's address as
 * its server's and the zone as its own (lm_peer_site_config), a
 * deterministic peer has a time_of_day callback, an interactive peer has
 * none or has a start time, or a sink comes with a deterministic peer
 * without a start time, a callback missing, or a limit of 0 or past
 * LM_PEER_DOWNLOAD_LIMITS.
 */
bool lm_peer_init(lm_peer_t *peer, const lm_peer_config_t *config);

/*
 * Fills config's address, guest_address and zone from an interface's
 * address (docs/worlds.md 3.3): the guest's address is interface_address,
 * and the peer's address and zone are those of the site whose host is at
 * interface_address. Returns that site; NULL, config unchanged, when no
 * site is.
 */
const lm_site_t *lm_peer_site_config(lm_peer_config_t *config, uint32_t interface_address);

/*
 * Attaches store at mount; the store must outlive the peer. False, with
 * nothing attached, for a NULL store or an unknown mount, a second store
 * at one mount, or a store that can answer pending on a deterministic
 * peer (section 7).
 */
bool lm_peer_mount(lm_peer_t *peer, lm_peer_mount_t mount, const lm_store_t *store);

/* What happened to a packet the guest sent. */
typedef enum lm_peer_receive {
	LM_PEER_QUEUED,   /* checked and queued for lm_peer_step() */
	LM_PEER_FULL,     /* the inbound queue is full: dropped, as on a network */
	LM_PEER_REJECTED  /* not a packet for the peer (section 3.3): dropped */
} lm_peer_receive_t;

/*
 * Queues one packet the guest transmitted: the transmit service's count
 * words, its header and data then the hardware destination, source and
 * check words, sent at virtual time vtime (microseconds). The words are
 * copied. A packet is accepted only when count is exactly
 * 8 + ceil(n/2) + 3 for its byte count n of at most 488, every word fits
 * in 16 bits, the low byte of word 0 is 0, and the hardware destination
 * and header destination are the peer's address and the header source the
 * guest's. It may run inside a bus access: it only copies.
 */
lm_peer_receive_t lm_peer_receive(lm_peer_t *peer, const uint32_t *words, uint32_t count,
                                  uint64_t vtime);

/* Consumes the inbound queue, in order: everything the guest's packets produce is queued to send. */
void lm_peer_step(lm_peer_t *peer);

/*
 * The oldest packet waiting to be delivered, as the words to offer with
 * lm_cadr_chaos_offer() (header, data and the three trailer words), or
 * NULL with *count 0 when none waits. The words stay valid until the next
 * call into the peer. Calling it again without lm_peer_taken() composes
 * the same packet afresh.
 */
const uint32_t *lm_peer_next(lm_peer_t *peer, uint32_t *count);

/*
 * Records that the interface took the packet the immediately preceding
 * lm_peer_next() returned. False, with nothing changed, when no packet
 * was returned or another call into the peer came between.
 */
bool lm_peer_taken(lm_peer_t *peer);

/* Marks each connection's oldest delivered, unacknowledged packet for delivery again. */
void lm_peer_resend(lm_peer_t *peer);

#endif
