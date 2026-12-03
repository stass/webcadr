/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * What the interpreter's run loop (interp.c) shares with the handler files
 * (op_*.c): the instruction being run, the stop helpers, the PDL bound and
 * the data-type facts more than one operation tests. Section numbers are
 * docs/instruction-contract.md's. Not part of the library's interface.
 */

#ifndef LM_INTERP_INTERNAL_H
#define LM_INTERP_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "lm/decode.h"
#include "lm/interp.h"
#include "lm/mem.h"
#include "lm/word.h"

/*
 * The running function's code bounds, read by lm_fef_open when it became
 * the running one: its address and the PCs its code runs from and to.
 */
typedef struct code {
	bool     open;
	uint32_t addr;
	uint32_t start_pc;
	uint32_t limit_pc;
} code_t;

/*
 * The instruction being run. Its first halfword is decoded as if the
 * second were 0: the run loop never reads a second halfword, and a handler
 * that uses one (a long branch, 11.3) fetches it itself. So for every
 * two-halfword form op.ext, and the fields the decoder derives from it
 * (an extended address's reg and offset, a long branch's displacement and
 * target), are 0 until a handler reads the second halfword; a handler
 * that does not read it takes its fields from op.raw (4.9). A stop
 * reported before that read carries the same zeros.
 */
typedef struct insn {
	lm_op_t       op;
	uint32_t      pc;   /* the PC of its first halfword */
	const char   *row;  /* its handler's catalog row */
	const code_t *code; /* the running function's code */
} insn_t;

/*
 * Stops the run: fills vm->state.stop with the report, naming `in`, and
 * returns false. mem_stop does the same for a funnel status, with the
 * funnel's report attached.
 */
bool stop_at(lm_t *vm, const insn_t *in, lm_run_t reason, const char *what,
    const char *trap, uint32_t address);
bool mem_stop(lm_t *vm, const insn_t *in, lm_mem_status_t status,
    const char *what);

/*
 * The PDL word `index` words from `base` into *va; it must lie from
 * pdl_origin to sp (section 1), else the run stops.
 */
bool pdl_address(lm_t *vm, const insn_t *in, lm_vaddr_t base, int64_t index,
    lm_vaddr_t *va);

/*
 * A guest trap: the state is left as the contract defines it at the trap,
 * and, the error handler not existing yet (S3), the run stops
 * LM_STOP_UNIMPLEMENTED naming the error-table entry. `address` is the
 * report's: the trap's argument where it has one, else 0.
 */
bool trap(lm_t *vm, const insn_t *in, const char *name, uint32_t address);

/* base + disp as a 25-bit pointer into *va; a wider sum stops (section 1). */
bool form_address(lm_t *vm, const insn_t *in, uint32_t base, uint32_t disp,
    lm_vaddr_t *va);
/* Raw read of the PDL word pdl_address names. */
bool pdl_read(lm_t *vm, const insn_t *in, lm_vaddr_t base, int64_t index,
    lm_q_t *out);
/* The push of 6.3: a raw write at sp + 1, bounded by pdl_limit. */
bool push(lm_t *vm, const insn_t *in, lm_q_t word);
/* A raw pop: the whole word at sp, within section 1's bound; sp - 1. */
bool pop(lm_t *vm, const insn_t *in, lm_q_t *out);

/*
 * A typed read of va by `kind`: the word into *q and its location into
 * *where (which may be NULL). On a transport trap it runs step 1 of 4.1's
 * protocol: the trapping word's pointer and data type pushed, t :=
 * t_at_trap, the trap.
 */
bool read_typed(lm_t *vm, const insn_t *in, lm_vaddr_t va,
    lm_access_kind_t kind, lm_q_t t_at_trap, lm_q_t *q, lm_vaddr_t *where);

/* The address mode the microcode runs (4.9 for an extended address). */
lm_amode_t run_mode(const lm_op_t *op);
/* The FEF, LOCAL and ARG addresses (4.1, 4.3, 4.4). */
bool fef_address(lm_t *vm, const insn_t *in, lm_vaddr_t *va);
bool local_address(lm_t *vm, const insn_t *in, lm_vaddr_t *va);
bool arg_address(lm_t *vm, const insn_t *in, lm_vaddr_t *va);

/* The operand fetch (section 4), the store (5) and the delivery (6). */
bool fetch_operand(lm_t *vm, const insn_t *in);
bool store_operand(lm_t *vm, const insn_t *in);
bool deliver(lm_t *vm, const insn_t *in);

/* The typed pointer: bits 0-29, the CDR code zero (section 1). */
static inline lm_q_t
typed_pointer(lm_q_t q)
{
	return q & (LM_Q_DATA_TYPE_MASK | LM_Q_POINTER_MASK);
}

/*
 * The microcode's atom dispatch (SKIP-IF-ATOM, section 7) on a data type:
 * DTP-LIST is not an atom, the types of ATOM_TYPES are, and every other
 * type, the unused codes included, halts the microcode (ILLOP).
 */
typedef enum { ATOM_NO, ATOM_YES, ATOM_HALTS } atom_class_t;

#define ATOM_TYPES ( \
	(1u << LM_DTP_SYMBOL) | (1u << LM_DTP_FIX) | \
	(1u << LM_DTP_EXTENDED_NUMBER) | (1u << LM_DTP_LOCATIVE) | \
	(1u << LM_DTP_U_ENTRY) | (1u << LM_DTP_FEF_POINTER) | \
	(1u << LM_DTP_ARRAY_POINTER) | (1u << LM_DTP_STACK_GROUP) | \
	(1u << LM_DTP_CLOSURE) | (1u << LM_DTP_SMALL_FLONUM) | \
	(1u << LM_DTP_SELECT_METHOD) | (1u << LM_DTP_INSTANCE) | \
	(1u << LM_DTP_ENTITY) | (1u << LM_DTP_STACK_CLOSURE) | \
	(1u << LM_DTP_CHARACTER))

static inline atom_class_t
atom_class(lm_q_t q)
{
	unsigned type = lm_q_data_type(q);

	if (type == LM_DTP_LIST)
		return ATOM_NO;
	return (ATOM_TYPES >> type) & 1u ? ATOM_YES : ATOM_HALTS;
}

/* The branch handlers (op_branch.c), one per QIBRN catalog row. */
bool op_br(lm_t *vm, const insn_t *in);
bool op_br_nil(lm_t *vm, const insn_t *in);
bool op_br_not_nil(lm_t *vm, const insn_t *in);
bool op_br_nil_pop(lm_t *vm, const insn_t *in);
bool op_br_not_nil_pop(lm_t *vm, const insn_t *in);
bool op_br_atom(lm_t *vm, const insn_t *in);
bool op_br_not_atom(lm_t *vm, const insn_t *in);
bool op_br_ill_7(lm_t *vm, const insn_t *in);

/* The data movement, list and predicate handlers (op_list.c, 12). */
bool op_car(lm_t *vm, const insn_t *in);
bool op_cdr(lm_t *vm, const insn_t *in);
bool op_caar(lm_t *vm, const insn_t *in);
bool op_cadr(lm_t *vm, const insn_t *in);
bool op_cdar(lm_t *vm, const insn_t *in);
bool op_cddr(lm_t *vm, const insn_t *in);
bool op_caddr(lm_t *vm, const insn_t *in);
bool op_cadddr(lm_t *vm, const insn_t *in);
bool op_sete_cdr(lm_t *vm, const insn_t *in);
bool op_sete_cddr(lm_t *vm, const insn_t *in);
bool op_set_nil(lm_t *vm, const insn_t *in);
bool op_set_zero(lm_t *vm, const insn_t *in);
bool op_push_e(lm_t *vm, const insn_t *in);
bool op_push_number(lm_t *vm, const insn_t *in);
bool op_push_cdr_store_car_if_cons(lm_t *vm, const insn_t *in);
bool op_eq(lm_t *vm, const insn_t *in);
bool op_misc_eq(lm_t *vm, const insn_t *in);
bool op_not(lm_t *vm, const insn_t *in);
bool op_atom(lm_t *vm, const insn_t *in);
bool op_memq(lm_t *vm, const insn_t *in);
bool op_poppdl(lm_t *vm, const insn_t *in);
bool op_p_contents_offset(lm_t *vm, const insn_t *in);
bool op_p_data_type(lm_t *vm, const insn_t *in);

/*
 * Fixnum arithmetic, comparison and logic (op_arith.c, section 13), one
 * handler per catalog row.
 */
bool op_nd1_unused(lm_t *vm, const insn_t *in);
bool op_add(lm_t *vm, const insn_t *in);
bool op_sub(lm_t *vm, const insn_t *in);
bool op_mul(lm_t *vm, const insn_t *in);
bool op_div(lm_t *vm, const insn_t *in);
bool op_logand(lm_t *vm, const insn_t *in);
bool op_logxor(lm_t *vm, const insn_t *in);
bool op_logior(lm_t *vm, const insn_t *in);
bool op_eql(lm_t *vm, const insn_t *in);
bool op_greater(lm_t *vm, const insn_t *in);
bool op_less(lm_t *vm, const insn_t *in);
bool op_sete_1plus(lm_t *vm, const insn_t *in);
bool op_sete_1minus(lm_t *vm, const insn_t *in);
bool op_internal_eql(lm_t *vm, const insn_t *in);
bool op_internal_greater(lm_t *vm, const insn_t *in);
bool op_internal_less(lm_t *vm, const insn_t *in);
bool op_1plus(lm_t *vm, const insn_t *in);
bool op_1minus(lm_t *vm, const insn_t *in);
bool op_zerop(lm_t *vm, const insn_t *in);
bool op_plusp(lm_t *vm, const insn_t *in);
bool op_minusp(lm_t *vm, const insn_t *in);
bool op_ldb(lm_t *vm, const insn_t *in);
bool op_dpb(lm_t *vm, const insn_t *in);

#endif
