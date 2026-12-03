/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The machine state (design.md 5.1, docs/state-contract.md section 6.1)
 * and the stop reasons and report of lm_run (design.md section 6).
 *
 * Every field but `budget` and `stop` is machine state, the state image's
 * MACH (lm/state_image.h lm_state_mach_t) holds it. Addresses are virtual
 * word addresses; a "word" is a guest word with its tag bits.
 */

#ifndef LM_STATE_H
#define LM_STATE_H

#include <stdbool.h>
#include <stdint.h>

#include "lm/decode.h"
#include "lm/mem.h"
#include "lm/word.h"

/*
 * Why lm_run returned: the closed set of design.md section 6. Guest traps
 * are not stops; a guest trap whose error handler is not implemented yet
 * stops LM_STOP_UNIMPLEMENTED, with the trap named in the report when the
 * contract names it (an invalid encoding's is not named).
 */
typedef enum lm_run {
	LM_STOP_BUDGET,        /* the slice finished; resumable */
	LM_STOP_IDLE,          /* the guest is waiting for an event */
	LM_STOP_HALT,          /* the guest halted (the microcode's ILLOP) */
	LM_STOP_UNIMPLEMENTED, /* a legal operation, trap or case the runtime
	                          does not implement yet */
	LM_STOP_FAULT          /* a runtime invariant failed or the image is
	                          malformed; the caller must not resume */
} lm_run_t;

/*
 * The report of the last stop. For LM_STOP_BUDGET only `reason` is set
 * and everything else is zero.
 *
 * `fef` and `pc` name the instruction that stopped (pc of its first
 * halfword), `op` its halfwords and decoded form (op.raw, op.ext, op.form,
 * op.name); `op.len` is 0 when the stop came before a decode. `row` is the
 * operation catalog row of the handler that stopped, NULL when no handler
 * ran. `what` says in a short static sentence what stopped, `trap` names
 * the guest trap the stop stands for (NULL when none), and `address` is
 * the guest address involved, when `what` names one, or the word the stop
 * is about: a trap's argument (BAD-CDR-CODE's VMA) or the object an
 * operation could not take (a typed pointer). When a memory access
 * stopped, `has_mem` is set and `mem` is the funnel's report of it.
 * An arithmetic row (docs/instruction-contract.md 13.9) gives its
 * operand words in `operands`, in argument order, `noperands` of them;
 * where its trap leaves an operand's value in the microcode register M-1
 * (13.5, 13.8), `has_m1` is set and `m1` is that value.
 * When the stop came in step 9 of a microcode entry's call
 * (docs/callee-contract.md 3: the misc run as its function, or the run's
 * own checks, after the entry's frame is entered), `has_u_entry` is set
 * and `u_entry` is the entry's number u, the innermost when such runs
 * nest; `fef` and `pc` are then the calling instruction's.
 * The state is as far as the instruction got: a trap's stop leaves it as
 * at the trap's entry (docs/instruction-contract.md), any other stop as
 * the instruction left it when it stopped.
 */
typedef struct lm_stop {
	lm_run_t        reason;
	const char     *what;
	const char     *trap;
	const char     *band;
	lm_q_t          fef;
	uint32_t        pc;
	lm_op_t         op;
	const char     *row;
	uint32_t        address;
	bool            has_mem;
	lm_mem_report_t mem;
	uint8_t         noperands;
	lm_q_t          operands[3];
	bool            has_m1;
	int32_t         m1;
	bool            has_u_entry;
	uint32_t        u_entry;
} lm_stop_t;

/* The machine state; the field list is docs/state-contract.md 6.1. */
typedef struct lm_state {
	uint64_t   icount;           /* macroinstructions completed */
	uint64_t   vtime;            /* virtual microseconds (design 11.1) */
	uint64_t   next_tick;        /* virtual time of the next 60 Hz tick */
	uint64_t   timer_due;        /* interval timer expiry, 0 if not armed */
	uint64_t   events_delivered; /* replayed events delivered */
	lm_q_t     fef;              /* running function */
	uint32_t   pc;               /* halfword index within fef */
	lm_vaddr_t ap;               /* current frame (M-AP) */
	lm_vaddr_t ipmark;           /* newest open call block (A-IPMARK) */
	lm_vaddr_t sp;               /* top of the regular PDL */
	lm_vaddr_t sb;               /* top of the special PDL (A-QLBNDP) */
	lm_q_t     t;                /* last value, tested by branches (M-T) */
	lm_q_t     trap_ap_level;    /* debug-loop stop level */
	bool       sb_request;       /* sequence break requested */
	uint32_t   scons_cache[5];   /* structure cons cache, A 273-277 */
	uint32_t   lcons_cache[5];   /* list cons cache, A 300-304 */
	uint32_t   findcore_scan;    /* pager: next frame for replacement */
	uint32_t   aging_scan;       /* pager: next frame for aging */
	uint32_t   scav[6];          /* scavenger position, A 262-267 */
	uint32_t   tv_clock_counter; /* ticks to the next clock break */
	uint32_t   bus_status;       /* bus interface status (MACH) */
	lm_q_t     catch_count;      /* last throw's count, A 440 (AMEM) */
	lm_q_t     catch_action;     /* last throw's action, A 441 (AMEM) */
	uint32_t   budget;           /* instructions left in this slice */
	lm_stop_t  stop;             /* why the last run returned */
} lm_state_t;

/* A stop reason's name ("BUDGET" ...), or "?" for a value outside the set. */
const char *lm_run_name(lm_run_t reason);

#endif
