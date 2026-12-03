/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The T0 interpreter (design.md section 6): the executable specification
 * of the macroinstruction set. lm_run decodes the instruction at the
 * state's fef and pc through the access funnel's code fetch, runs its
 * handler, and repeats until the budget is spent or the machine stops.
 * An instruction with no handler stops LM_STOP_UNIMPLEMENTED with a
 * report; nothing is substituted for it.
 *
 * Operand fetch, stores and destination delivery follow
 * docs/instruction-contract.md. Every guest word read or written goes
 * through the funnel (lm/mem.h); every address the interpreter forms is
 * checked to fit the 25-bit pointer before it is used, and every PDL
 * address against the regular PDL's bounds below.
 */

#ifndef LM_INTERP_H
#define LM_INTERP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/mem.h"
#include "lm/state.h"

/*
 * A replayed event (docs/lockstep.md 4): the boundary count it is due at
 * and what it is. A key event carries its key code for the keyboard
 * (docs/device-contract.md 3.2); a chaos event the receive buffer's 16-bit
 * words, 1 to LM_EVENT_CHAOS_MAX_WORDS of them, for the Chaosnet
 * interface (13.6), held by the source; any other event, which no device
 * takes, carries in `what` a static sentence saying so.
 */
#define LM_EVENT_CHAOS_MAX_WORDS 255u  /* decimal */

typedef enum lm_event_kind {
	LM_EVENT_KEY,
	LM_EVENT_CHAOS,
	LM_EVENT_OTHER
} lm_event_kind_t;

typedef struct lm_event {
	uint64_t count;
	lm_event_kind_t kind;
	uint32_t code;          /* LM_EVENT_KEY: the key code */
	const uint16_t *words;  /* LM_EVENT_CHAOS: the words, valid until the
	                           source's next call */
	uint32_t nwords;        /* LM_EVENT_CHAOS: how many */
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
 * push at or past pdl_limit stops (state contract D6).
 *
 * special_pdl_origin, special_pdl_limit and special_pdl_end bound its
 * special PDL (docs/instruction-contract.md 15.2). special_pdl_origin
 * (A-QLBNDO) is the lowest word on it, so an empty special PDL has sb =
 * special_pdl_origin - 1; an unbind that would read below it stops.
 * special_pdl_limit (A-QLBNDH) is the soft limit a bind checks sb
 * against; its derivation is provisional (15.12 U1). special_pdl_end
 * (A-QLBNDRH) is the end of the special PDL's array: the soft limit never
 * exceeds it, and sb stays below it even when a trap has let sb pass the
 * soft limit. Both high limits are the first address past the words they
 * allow (state contract 3). Whoever makes a stack group current sets all
 * three.
 *
 * constants_origin is the origin of CONSTANTS-AREA (A-V-CONSTANTS-AREA),
 * and localp_known says that the local block pointer the microcode keeps
 * (A-LOCALP) equals the one derived from the frame (state contract D7).
 * nil is the typed pointer of NIL (A-V-NIL), which the conditional
 * branches test t against, and true_value that of T (A-V-TRUE). All of
 * them come from the boot contract (S3.1), or from a state image's
 * A-memory through lm_load (lm/load.h); until a caller sets
 * constants_known, localp_known, nil_known or true_known, a register-4
 * operand, a LOCAL address, a NIL test or an operation that may produce
 * NIL or T stops LM_STOP_UNIMPLEMENTED. The interpreter also sets
 * localp_known itself when a frame is entered (14.4) or returns (14.8).
 *
 * a_memory is the machine's A-memory, indexed by A-memory address, the
 * M-memory words 0-37 at their own indexes (docs/state-contract.md 1).
 * It holds the window set (lm_state_window_a of lm/state_layout.h), whose
 * one home it is and which the A-memory window's device (lm/a_memory.h)
 * reads and writes there, and the rest of the compared set
 * (lm_state_compared_a), the device-model words, held as loaded; A
 * 215-217 are window words a comparison leaves out (X2). Every other
 * index is zero: the machine keeps that state elsewhere (lm_state_t, the
 * facts below, the funnel's page table) or not at all. lm_load fills it
 * from a state image's AMEM.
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

/*
 * Runs at most `budget` instructions and returns why it stopped; the
 * report is vm->state.stop. icount counts completed instructions and
 * budget the ones left. It first checks the PDL bounds and frame pointers
 * (pdl_origin <= ap <= ipmark <= sp < pdl_limit <= LM_PAGED_LIMIT,
 * pdl_origin above 0) and the special PDL's (special_pdl_origin above 0,
 * special_pdl_origin <= special_pdl_limit <= special_pdl_end <=
 * LM_PAGED_LIMIT, special_pdl_origin - 1 <= sb < special_pdl_end) and
 * stops LM_STOP_FAULT when they fail; otherwise a budget of 0 returns
 * LM_STOP_BUDGET at once.
 *
 * Time (docs/lockstep.md 4). With deterministic time (next_tick
 * nonzero), each completed instruction advances vtime by one
 * microsecond. At each boundary, and when a run starts, what is due is
 * delivered (docs/device-contract.md section 4): the 60 Hz tick when vtime
 * reaches next_tick, then the replayed events whose count is at most
 * icount, in order while each is deliverable and at most one key: a key
 * event to the keyboard and a chaos event to the Chaosnet interface
 * (either may make it wait) and any other event stopping
 * LM_STOP_UNIMPLEMENTED there, the instruction counted. An armed interval
 * timer, which no device arms, stops the same way when vtime reaches
 * timer_due. Then, with or without deterministic time, the Chaosnet
 * interrupt service runs once if its request holds (13.4). A requested
 * sequence break then stops
 * the run, as nothing delivers one (plan S3.8). A state at a boundary is
 * after that boundary's deliveries, so a run started there delivers
 * nothing first; it stops again on a tick, timer or event no device takes
 * that is still due, or on a requested sequence break. The devices are those
 * lm_devices_attach() installed (lm/devices.h).
 *
 * The fetch (docs/lockstep.md 3). A boundary follows the fetch of its
 * instruction, as on the CADR: after an instruction and its boundary's
 * deliveries, lm_run reads the word holding the next instruction through
 * the funnel, so a page that word misses is brought in by the pager
 * before lm_run returns there. That read checks no FEF bound; the
 * instruction's own fetch checks them and reads the word again. A read
 * that stops stops the run at that boundary, the instruction before it
 * counted, the report naming its fef and pc (nothing is decoded). The
 * boundary a run starts at, and one whose deliveries stop the run,
 * follow no such read.
 */
lm_run_t lm_run(lm_t *vm, uint32_t budget);

/*
 * The interpreter's handlers, one per operation catalog row, and the
 * encoding each is dispatched on: the row's form, its opcode as the
 * disassembler reads it (lm_insn_opcode) and `sub_or_misc`: for a form
 * selected by sub-opcode the sub-opcode; for MISC the misc number, or,
 * for an old AREFI misc form (misc numbers below 128), the misc number's
 * bits 4-6, always below 128; for AREFI-NEW the register field; and -1
 * when the opcode alone selects it.
 * `function` names the handler, as the catalog's `handler` field does.
 * lm_handler_info returns entry i, or NULL past the last.
 */
typedef struct lm_handler_info {
	const char *row;
	const char *function;
	uint8_t     form;
	uint8_t     opcode;
	int16_t     sub_or_misc;
} lm_handler_info_t;

const lm_handler_info_t *lm_handler_info(size_t i);

#endif
