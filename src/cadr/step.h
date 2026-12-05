/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * One step's working values and the operations that act on them
 * (docs/design-ucode-compiler.md 5.2), private to the machine: step.c,
 * the run loop and the native test whose block written in C stands for a
 * module include it. The host and the emitter do not; compiled code
 * reaches the working values through the offsets of lm/t1_abi.h, which
 * step.c asserts in the Wasm build.
 */

#ifndef LM_CADR_STEP_H
#define LM_CADR_STEP_H

#include "lm/cadr.h"
#include "lm/t1_abi.h"

typedef struct lm_cadr_step step_t;

/*
 * An operation's entry (5.2), which compiled code calls. It decodes the
 * word in s->word with lm_cadr_decode and calls the operation's body,
 * which execute() calls too with the fields step() decoded. It takes the step's
 * values the interface table names as its arguments (a parameter the row
 * does not name is passed 0 and not read), leaves what it yields in
 * s->m_value and s->a_value or in s->result on every path, and returns
 * LM_T1_STATUS_CONTINUE, _EXIT or _FAULT through the funnel (5.3).
 */
typedef uint32_t lm_t1_op_t(step_t *s, uint32_t arg1, uint32_t arg2, uint32_t arg3);

struct lm_cadr_step {
	/* The members compiled code reaches, first and in the interface table's order. */
	lm_cadr_t *m;
	lm_t1_op_t *const *ops;   /* lm_t1_ops */
	uint64_t word;            /* the word as OA modified it; every operation decodes it */
	uint32_t pc;              /* `this`: the executing word's address */
	uint32_t m_value;         /* the M and A sources as read (2.2) */
	uint32_t a_value;
	uint32_t result;          /* what JUMP_CONDITION, ALU and BYTE yield */

	/* T0's, which compiled code never reads or writes. */
	lm_cadr_measure_t *measure; /* the previous step's marks until rule 10 */
	const lm_cadr_bus_t *bus;
	lm_cadr_stop_t *stop;
	uint64_t oa;              /* the OA register the executing word was modified by (H14) */
	/* The stream as the step, or the block, began, which its advance reads (10.2). */
	uint32_t lc;
	bool need_fetch;
	bool bytes;               /* interrupt-control bit 29 */
	uint64_t work;            /* the bus's device work as the step, or the block, began (the funnel) */
	lm_cadr_marks_t marks;    /* this step's write marks */
	lm_cadr_executed_t executed; /* published at rule 10 */
	bool map_used;            /* 8.11: the step used the map */
	bool access_stopped;      /* 8.12: an access stopped; report at the end */
	lm_cadr_request_t first_request; /* the first that stopped */
	lm_cadr_access_t first_access;
};

/* The operations in the interface table's order (LM_T1_OP_*). */
extern lm_t1_op_t *const lm_t1_ops[LM_T1_OPERATIONS];

/*
 * The run loop's step (design 3.2): enters the block of the module the
 * fetch source offers when the machine is quiet and units cover a block,
 * otherwise takes T0's step. Retires at least one step unless it stops;
 * returns OK or the stop's status, the stop record set as lm_step()
 * documents it. lm_step() is this function with no units.
 * The steps a block retired are added to measure->compiled_steps.
 */
lm_cadr_status_t lm_cadr_retire(lm_cadr_t *m, lm_cadr_measure_t *measure, const lm_cadr_bus_t *bus,
                                uint64_t units, lm_cadr_stop_t *stop);

#endif /* LM_CADR_STEP_H */
