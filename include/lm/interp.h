/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The machine a state image loads into and saves from (lm/load.h,
 * lm/save.h): its state, its A-memory and the facts read from it, and the
 * replayed event types of docs/lockstep.md 2.
 */

#ifndef LM_INTERP_H
#define LM_INTERP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/mem.h"
#include "lm/state.h"

/*
 * A replayed event (docs/lockstep.md 2): the boundary count it is due at
 * and what it is. A key event carries its key code for the keyboard
 * (docs/device-contract.md 3.2); a chaos event the receive buffer's 16-bit
 * words, 1 to LM_EVENT_CHAOS_MAX_WORDS of them, for the Chaosnet
 * interface (13.6), held by the source; a mouse event its counts and
 * switches for the I/O board (7.3); any other event, which no device
 * takes, carries in `what` a static sentence saying so.
 */
#define LM_EVENT_CHAOS_MAX_WORDS 255u  /* decimal */

typedef enum lm_event_kind {
	LM_EVENT_KEY,
	LM_EVENT_CHAOS,
	LM_EVENT_MOUSE,
	LM_EVENT_OTHER
} lm_event_kind_t;

typedef struct lm_event {
	uint64_t count;
	lm_event_kind_t kind;
	uint32_t code;          /* LM_EVENT_KEY: the key code */
	const uint16_t *words;  /* LM_EVENT_CHAOS: the words, valid until the
	                           source's next call */
	uint32_t nwords;        /* LM_EVENT_CHAOS: how many */
	int32_t dx, dy;         /* LM_EVENT_MOUSE: the counts, -2048 to 2047
	                           (decimal) */
	uint32_t switches;      /* LM_EVENT_MOUSE: the switches, 0 to 7 */
	const char *what;       /* LM_EVENT_OTHER: why it cannot be delivered */
} lm_event_t;

/*
 * An event source: a reader of a replayed event log. next fills *event
 * with the log's event number `index` (from 0) and returns true, or
 * returns false when the log has no such event. The run asks for event
 * events_delivered, the first not yet delivered, at each boundary; next
 * changes nothing the machine can see.
 */
typedef struct lm_events {
	bool (*next)(void *ctx, uint64_t index, lm_event_t *event);
	void *ctx;
} lm_events_t;

/* The A-memory's words, the A-memory window's size (lm/address_layout.h). */
#define LM_A_MEMORY_WORDS 1024u

/*
 * The CADR's micro-stack depth, 32 decimal (stack-group contract 4 step
 * 6): no saved micro-stack block, and no list of pending continuations,
 * is longer.
 */
#define LM_MICRO_STACK_DEPTH 32u

/*
 * A machine: its state and the facts the interpreter needs that are not
 * machine state. The memory is the funnel's, one per process (lm/mem.h).
 *
 * pdl_origin and pdl_limit bound the current stack group's regular PDL:
 * the lowest word on it, and the first address past the words a push may
 * write (the microcode's A-QLPDLO and A-QLPDLH, which it derives from the
 * stack group on entry; docs/state-contract.md 1.2, and section 3 for the
 * exclusive limit). Whoever makes a stack group current sets them. A read
 * or store of a PDL word must address a word from pdl_origin to sp; a
 * push at or past pdl_limit stops (state contract D6 at tag macro-interpreter).
 *
 * special_pdl_origin, special_pdl_limit and special_pdl_end bound its
 * special PDL (docs/microcode-notes/instruction-contract.md 15.2).
 * special_pdl_origin (A-QLBNDO) is the lowest word on it, so an empty special
 * PDL has sb = special_pdl_origin - 1; an unbind that would read below it
 * stops. special_pdl_limit (A-QLBNDH) is the soft limit a bind checks sb
 * against; its derivation is provisional (15.12 U1). special_pdl_end
 * (A-QLBNDRH) is the end of the special PDL's array: the soft limit never
 * exceeds it, and sb stays below it even when a trap has let sb pass the soft
 * limit. Both high limits are the first address past the words they allow
 * (state contract 3 at tag macro-interpreter). Whoever makes a stack group
 * current sets all three.
 *
 * constants_origin is the origin of CONSTANTS-AREA (A-V-CONSTANTS-AREA),
 * and localp_known says that the local block pointer the microcode keeps
 * (A-LOCALP) equals the one derived from the frame (state contract D7 at tag
 * macro-interpreter). nil is the typed pointer of NIL (A-V-NIL), which the
 * conditional branches test t against, and true_value that of T (A-V-TRUE). All
 * of them come from the boot contract (S3.1), or from a state image's A-memory
 * through lm_load (lm/load.h); until a caller sets constants_known,
 * localp_known, nil_known or true_known, a register-4 operand, a LOCAL address,
 * a NIL test or an operation that may produce NIL or T stops
 * LM_STOP_UNIMPLEMENTED. The interpreter also sets localp_known itself when a
 * frame is entered (14.4) or returns (14.8).
 *
 * a_memory is the machine's A-memory, indexed by A-memory address, the
 * M-memory words 0-37 at their own indexes (docs/state-contract.md 1).
 * It holds the window set (lm_state_window_a of lm/state_layout.h), and the
 * rest of the compared set (lm_state_compared_a), the device-model words, held
 * as loaded; A 215-217 are window words a comparison leaves out (X2). Every
 * other index is zero: the machine keeps that state elsewhere (lm_state_t, the
 * facts below, the funnel's page table) or not at all. lm_load fills it from a
 * state image's AMEM.
 *
 * band names the band the world came from, for reports; it may be NULL.
 * events is the run's event source, NULL for a run with no log.
 */
typedef struct lm {
	lm_state_t  state;
	lm_vaddr_t  pdl_origin;
	lm_vaddr_t  pdl_limit;
	lm_vaddr_t  special_pdl_origin;
	lm_vaddr_t  special_pdl_limit;
	lm_vaddr_t  special_pdl_end;
	bool        constants_known;
	lm_vaddr_t  constants_origin;
	bool        localp_known;
	bool        nil_known;
	lm_q_t      nil;
	bool        true_known;
	lm_q_t      true_value;
	const char *band;
	const lm_events_t *events;
	/*
	 * Inside one instruction only; lm_run clears them. tokens[0 ..
	 * ntokens - 1] are the pending microcode continuations, outermost
	 * first (stack-group contract 7.4), empty at every boundary.
	 * `activating` is set while the one activation loop runs
	 * (lm_t0_activate); `activation` is the leave of the activation
	 * a step inside it has asked for, 0 for none.
	 */
	uint16_t    tokens[LM_MICRO_STACK_DEPTH];
	unsigned    ntokens;
	bool        activating;
	unsigned    activation;
	lm_q_t      a_memory[LM_A_MEMORY_WORDS];
} lm_t;

#endif
