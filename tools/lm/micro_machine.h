/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_MICRO_MACHINE_H
#define LM_TOOL_MICRO_MACHINE_H

/*
 * The machine `lm micro-record`, `lm trace` and `lm boot` run: T0 powered
 * on with the boot PROM (lm_cadr_prom_read(), lm_cadr_power_on()), its
 * memory side (lm/cadr_memory.h) with the reference's 2048K words, and the
 * run loop. The memory side answers the bus interface itself;
 * the disk controller (lm/cadr_disk.h) is attached over the disk image,
 * read-only, through the disk layer (lm/disk_overlay.h) with an in-memory
 * write overlay. The I/O board (lm/cadr_iob.h), under deterministic time
 * with no audio, the TV (lm/cadr_tv.h) and the Chaosnet interface
 * (lm/cadr_chaos.h), with the reference's host address and no network, so
 * it receives only its own loopback and self-addressed packets and a
 * replayed log's packets, are
 * attached after it. The run loop delivers deterministic time and ticks
 * to them; under interactive time lm_micro_machine_advance_time() does.
 * The inputs are a replayed event log's keyboard words, mouse events and
 * packets (lm_micro_machine_replay), which the run loop delivers at their
 * boundaries under deterministic time, and the Chaosnet peer when one is
 * attached (lm_micro_machine_attach_peer).
 * The disk layer is one per process, so one machine runs at a time.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "lm/cadr.h"
#include "lm/cadr_tv.h"
#include "lm/site.h"
#include "lm/state_core.h"
#include "measure.h"

typedef struct lm_micro_machine lm_micro_machine_t;

/*
 * Powers the machine on with the PROM and the disk attached. The Chaosnet
 * interface takes site's address, or with site NULL the address of the
 * site the disk's pack name selects (lm_cadr_chaos_init). NULL with error
 * set when the PROM image or the disk image is refused.
 */
lm_micro_machine_t *lm_micro_machine_power_on(const char *prom_path, const char *disk_path, const lm_site_t *site,
                                              char *error, size_t size);
void lm_micro_machine_free(lm_micro_machine_t *vm);

/*
 * One step through the run loop. Returns stop->status: LM_CADR_BUDGET
 * when the step completed and the machine runs on.
 */
lm_cadr_status_t lm_micro_machine_step(lm_micro_machine_t *vm, lm_cadr_stop_t *stop);

/*
 * Reads the event log at path (lm/events.h: at most 64 MB, checked whole)
 * and makes its keyboard words, mouse events and packets the machine's logged input
 * (lm_event_log_run_events), which the run loop delivers from the machine's
 * first boundary on. False with error set, nothing changed, when the
 * file or the log is refused, or when the machine already has a log, has
 * taken a step or runs interactive time (which delivers no log; do not
 * switch to it after this call). The log continues at the machine's log
 * position, which a later load sets to its image's count, so it must
 * hold every input the saving run delivered: this call and every load
 * refuse a log that does not fit the position (lm_cadr_log_fits;
 * docs/chaosnet-peer.md 3.1).
 */
bool lm_micro_machine_replay(lm_micro_machine_t *vm, const char *path, char *error, size_t size);

/* What lm_micro_machine_attach_peer() attaches. */
typedef struct lm_micro_peer_options {
	const char *pack;          /* the release pack's path, served at the root; NULL for none */
	bool has_start_time;       /* deterministic only */
	uint64_t start_time;       /* seconds since 1900-01-01 GMT */
	const char *const *uploads; /* nuploads paths, served at /upload/ */
	uint32_t nuploads;
	const char *download_dir;  /* NULL: downloads disabled */
	uint32_t download_limit;   /* one download's bytes; 0 for section 10's 16 MiB */
} lm_micro_peer_options_t;

/*
 * Attaches the Chaosnet peer (docs/chaosnet-peer.md 3.1) as the server
 * of the site whose host has the interface's address (lm_peer_site_config),
 * serving the release pack at o->pack, read whole into memory
 * and checked (lm_pack_open), at the root, or no pack when o->pack is
 * NULL. Its TIME answer follows the
 * machine's time: under interactive time the host's clock, read at each
 * request; under deterministic time o->start_time plus the virtual
 * seconds since power-on when o->has_start_time, and no answer otherwise.
 * Each upload is read whole now (lm_peer_read_upload) into the upload
 * store at /upload/, named by its last path component and dated the start
 * time, or the host's clock under interactive time (6.3). With
 * o->download_dir the native download sink writes the guest's downloads
 * there (6.4). Under deterministic time uploads and downloads need the
 * start time, uploads one from 1970 on, and the pack's index digest and
 * each upload's name and digest go to standard error: they are the run's
 * inputs. The interface's transmit service then copies each packet the
 * guest sends to the peer, and the run loop gives the peer its turn at
 * each boundary. Attach after lm_micro_machine_set_interactive and any
 * load, and before any log: with the peer the log is a continuation
 * script (lm_micro_machine_continue), which may hold no packets, since
 * the peer is the run's only packet source (3.1).
 *
 * LM_MICRO_PEER_ISOLATED, error naming the address, when no site has the
 * interface's address (a state image saved with other settings): the
 * machine runs on without a peer (docs/worlds.md 4). LM_MICRO_PEER_REFUSED
 * with error set when the machine has a peer or a log already, a start
 * time is given under interactive time or missing where needed, or the
 * pack, an upload or the directory is refused. Either way nothing is
 * attached.
 */
typedef enum lm_micro_peer_attach {
	LM_MICRO_PEER_ATTACHED,
	LM_MICRO_PEER_ISOLATED,
	LM_MICRO_PEER_REFUSED,
} lm_micro_peer_attach_t;

lm_micro_peer_attach_t lm_micro_machine_attach_peer(lm_micro_machine_t *vm, const lm_micro_peer_options_t *o,
                                                    char *error, size_t size);
/*
 * Reads the event log at path, as lm_micro_machine_replay does, as a
 * continuation script for a machine with the peer attached
 * (docs/chaosnet-peer.md 3.1): new input read from its start, whatever
 * the log's position was (lm_cadr_log_continue), from power-on or after
 * a load. False with error set, nothing changed, when the machine has a
 * log already, has no peer or runs interactive time, or when the file or
 * the log is refused, holds packets or has an event due before the
 * machine's icount.
 */
bool lm_micro_machine_continue(lm_micro_machine_t *vm, const char *path, char *error, size_t size);
/*
 * Writes each input the run loop delivers from now on, logged or the
 * peer's, to out as an event log line at its delivery count, after the
 * log's header (lm/events.h), so the log replays the run without the
 * peer. Only from power-on and under deterministic time: false, nothing
 * changed, after a step or under interactive time. out stays the
 * caller's; its errors are the caller's to check.
 */
bool lm_micro_machine_record(lm_micro_machine_t *vm, FILE *out);
/* False once the record outgrew an event log (LM_EVENTS_MAX_BYTES): it would not replay, and writing stopped. */
bool lm_micro_machine_record_fits(const lm_micro_machine_t *vm);
/*
 * Writes a line to trace for each packet the guest sends to the peer and
 * each packet the peer delivers: the opcode, the indexes, the packet
 * number and the data's printable bytes. For diagnosing a session.
 */
void lm_micro_machine_trace_peer(lm_micro_machine_t *vm, FILE *trace);
/*
 * The run loop for budget units with the machine's devices and its logged
 * input (lm_cadr_run); with stop_at_boundary it stops BOUNDARY.
 */
lm_cadr_status_t lm_micro_machine_run(lm_micro_machine_t *vm, uint64_t budget, bool stop_at_boundary,
                                      lm_cadr_stop_t *stop);

/* The run to a boundary, folding each boundary's record (lm_cadr_run_to), likewise. */
lm_cadr_status_t lm_micro_machine_run_to(lm_micro_machine_t *vm, uint64_t boundary, uint64_t *left,
                                         lm_cadr_record_digest_t *digest, lm_cadr_stop_t *stop);

/*
 * Interactive time (engine 9.2) in place of the reference's deterministic
 * time: set_interactive switches the machine over, before its first
 * step or after a load, and refuses (false) once the machine has a
 * replayed log, a peer or a record, which follow its time; advance_time is lm_cadr_advance_time() with the machine's I/O
 * board and TV, false under deterministic time.
 */
bool lm_micro_machine_set_interactive(lm_micro_machine_t *vm);
bool lm_micro_machine_advance_time(lm_micro_machine_t *vm, uint64_t vtime);

/* The TV's state, which the display reads (lm_cadr_tv_pbm). */
const lm_cadr_tvds_t *lm_micro_machine_tv(const lm_micro_machine_t *vm);

/* The record of the boundary the machine stands at (lm_cadr_take_record). */
lm_cadr_take_t lm_micro_machine_take_record(lm_micro_machine_t *vm, lm_cadr_record_t *r);

/*
 * The machine, what its last completed step executed, and whether the
 * interrupt request is pending, which the bus answers without changing
 * anything (lm/cadr_bus.h).
 */
const lm_cadr_t *lm_micro_machine_cadr(const lm_micro_machine_t *vm);
const lm_cadr_executed_t *lm_micro_machine_executed(const lm_micro_machine_t *vm);
bool lm_micro_machine_interrupt(lm_micro_machine_t *vm);

/*
 * The measurement of lm dev boot --measure (engine 4.5 H18 and H19, H13 and
 * H14).
 * lm_micro_machine_measure() starts it at the machine's next step: it
 * attaches a cleared bus histogram to the memory side, sets the H18
 * count to zero and attaches cleared H18 and step counts by address and
 * cleared H14 counts.
 * None of them is machine state and nothing a step computes depends on
 * them, so a measured run leaves the state an unmeasured one does. A run that
 * loads an image starts it after the load, so its span starts at the
 * image's step count. False when the histogram or the counts cannot be
 * allocated. lm_micro_machine_measured() gives what was counted from that
 * start to the last step taken; its histogram is NULL when none was
 * started, and its counts by address are the ones attached to the
 * machine, NULL when none are.
 */
bool lm_micro_machine_measure(lm_micro_machine_t *vm);
lm_measure_t lm_micro_machine_measured(const lm_micro_machine_t *vm);

/*
 * Saves the machine as a version 3 state image at path, a new private
 * file, or loads one into it (lm/state_core.h). A load's image must be of
 * this machine's memory and of the attached disk image, with the disk's
 * overlay empty (lm_micro_machine_discard_overlay); a partial image is
 * refused, since the tool supplies no control store or dispatch memory.
 * The first save or load hashes the disk image. False, with a message in
 * error, on any failure; a refused image changes nothing, and so does a
 * load into a machine with the peer attached, which is refused. A load whose
 * image the replayed log does not fit (lm_micro_machine_replay) is
 * refused too, after the image is loaded: the host discards the machine.
 */
bool lm_micro_machine_save_state(lm_micro_machine_t *vm, const char *path, char *error, size_t size);
bool lm_micro_machine_load_state(lm_micro_machine_t *vm, const char *path, char *error, size_t size);

/*
 * Why a state image is refused, in plain words, for a message that names
 * the rule after it: the rules that tell a file that is no state image at
 * all (F1 to F4) and the load refusals (section 5) each, the others by
 * the part of the image their letter stands for (docs/state-contract.md 3).
 */
const char *lm_state_rule_words(lm_state_rule_t rule);

/* The load of image[0, image_size), already read; name is its source, for the message. */
bool lm_micro_machine_load_image(lm_micro_machine_t *vm, const uint8_t *image, size_t image_size, const char *name,
                                 char *error, size_t size);

/*
 * Writes the disk as the guest sees it, the image with the overlay's
 * blocks over it, to path, a new private file (lm_create_private). False,
 * with a message in error, when the file cannot be created or written; a
 * partial file stays.
 */
bool lm_micro_machine_save_disk(lm_micro_machine_t *vm, const char *path, char *error, size_t size);
/* (The disk layer is one per process, so vm only names the machine whose disk it is.) */
/* Empties the disk overlay, the guest's writes since power-on dropped, as a fresh machine's. */
void lm_micro_machine_discard_overlay(lm_micro_machine_t *vm);

/*
 * The machine as lm_load_state() and lm_save_state() take it, its identity
 * computed; NULL, with a message in error, when it cannot be.
 */
lm_state_core_t *lm_micro_machine_core(lm_micro_machine_t *vm, char *error, size_t size);

/* The PROM image the machine was powered on with, LM_CADR_PROM_IMAGE_BYTES long. */
const uint8_t *lm_micro_machine_prom(const lm_micro_machine_t *vm);

/* The host's bound on a state image of this machine (rule F2): its largest image. */
uint64_t lm_micro_machine_state_limit(const lm_micro_machine_t *vm);

#endif
