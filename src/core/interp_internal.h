/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * What the interpreter's run loop (interp.c) shares with the handler files
 * (op_*.c): the instruction being run, the stop helpers, the PDL bound and
 * the data-type facts more than one operation tests. Section numbers are
 * docs/instruction-contract.md's. Not part of the library's interface.
 *
 * Every function declared here with external linkage is named lm_t0_*
 * (handlers lm_t0_op_*), so the core library exports no unprefixed
 * symbol (make check-symbols). interp.c's own static handlers use the
 * same lm_t0_op_* names, so every handler, and the catalog's `handler`
 * field, reads alike. The inline helpers and types are private
 * to the interpreter's files and keep short names.
 */

#ifndef LM_INTERP_INTERNAL_H
#define LM_INTERP_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/decode.h"
#include "lm/fef.h"
#include "lm/interp.h"
#include "lm/mem.h"
#include "lm/word.h"

/*
 * The running function's code bounds, read for the instruction being run
 * (lm_fef_open_code): its address and the PCs its code runs from and to.
 */
typedef struct code {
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
	lm_q_t        fef;  /* the running function when it was fetched */
	uint32_t      pc;   /* the PC of its first halfword, in fef */
	const char   *row;  /* its handler's catalog row */
	const code_t *code; /* the running function's code */
} insn_t;

/*
 * Stops the run: fills vm->state.stop with the report, naming `in`, and
 * returns false. lm_t0_mem_stop does the same for a funnel status, with
 * the funnel's report attached.
 */
bool lm_t0_stop_at(lm_t *vm, const insn_t *in, lm_run_t reason,
    const char *what, const char *trap, uint32_t address);
bool lm_t0_mem_stop(lm_t *vm, const insn_t *in, lm_mem_status_t status,
    const char *what);

/*
 * The PDL word `index` words from `base` into *va; it must lie from
 * pdl_origin to sp (section 1), else the run stops.
 */
bool lm_t0_pdl_address(lm_t *vm, const insn_t *in, lm_vaddr_t base,
    int64_t index, lm_vaddr_t *va);

/*
 * A guest trap: the state is left as the contract defines it at the trap,
 * and, the error handler not existing yet (S3), the run stops
 * LM_STOP_UNIMPLEMENTED naming the error-table entry. `address` is the
 * report's: the trap's argument where it has one, else 0.
 */
bool lm_t0_trap(lm_t *vm, const insn_t *in, const char *name, uint32_t address);

/* base + disp as a 25-bit pointer into *va; a wider sum stops (section 1). */
bool lm_t0_form_address(lm_t *vm, const insn_t *in, uint32_t base,
    uint32_t disp, lm_vaddr_t *va);
/* Raw read of the PDL word lm_t0_pdl_address names. */
bool lm_t0_pdl_read(lm_t *vm, const insn_t *in, lm_vaddr_t base,
    int64_t index, lm_q_t *out);
/* The push of 6.3: a raw write at sp + 1, below pdl_limit. */
bool lm_t0_push(lm_t *vm, const insn_t *in, lm_q_t word);
/* A raw pop: the whole word at sp, within section 1's bound; sp - 1. */
bool lm_t0_pop(lm_t *vm, const insn_t *in, lm_q_t *out);

/*
 * A typed read of va by `kind`: the word into *q and its location into
 * *where (which may be NULL). On a transport trap it runs step 1 of 4.1's
 * protocol: the trapping word's pointer and data type pushed, t :=
 * t_at_trap, the trap.
 */
bool lm_t0_read_typed(lm_t *vm, const insn_t *in, lm_vaddr_t va,
    lm_access_kind_t kind, lm_q_t t_at_trap, lm_q_t *q, lm_vaddr_t *where);

/*
 * A typed read of va by `kind` into *q at a site whose TRANS-TRAP has no
 * continuation (17.4's header reads, 17.6's element reads): the trap
 * stops LM_STOP_UNIMPLEMENTED with `what` and the funnel's report, no
 * trap name (it is not a guest trap) and nothing pushed; the address is
 * va.
 */
bool lm_t0_read_no_restart(lm_t *vm, const insn_t *in, lm_vaddr_t va,
    lm_access_kind_t kind, const char *what, lm_q_t *q);

/* The address mode the microcode runs (4.9 for an extended address). */
lm_amode_t lm_t0_run_mode(const lm_op_t *op);
/* The FEF, LOCAL and ARG addresses (4.1, 4.3, 4.4). */
bool lm_t0_fef_address(lm_t *vm, const insn_t *in, lm_vaddr_t *va);
bool lm_t0_local_address(lm_t *vm, const insn_t *in, lm_vaddr_t *va);
bool lm_t0_arg_address(lm_t *vm, const insn_t *in, lm_vaddr_t *va);
/*
 * Opens the FEF `fn` points to with the FEF decoder (lm_fef_open), reading
 * through the memory funnel; a refusal or a read that stops stops the run.
 */
bool lm_t0_fef_open(lm_t *vm, const insn_t *in, lm_q_t fn, lm_fef_t *fef);
/* Sets the entry state's bit 15 after a LOCAL or ARG slot is located. */
bool lm_t0_mark_slot_located(lm_t *vm, const insn_t *in);

/* Destination codes (sections 6.1 and 14.8): 0-3 in an instruction, 4 in a
 * frame only. */
enum { DEST_IGNORE, DEST_PDL, DEST_RETURN, DEST_LAST, DEST_MICRO };

/* The operand fetch (section 4), the store (5) and the delivery (6). */
bool lm_t0_fetch_operand(lm_t *vm, const insn_t *in);
bool lm_t0_store_operand(lm_t *vm, const insn_t *in);
bool lm_t0_deliver(lm_t *vm, const insn_t *in);

/* The typed pointer: bits 0-29, the CDR code zero (section 1). */
static inline lm_q_t
typed_pointer(lm_q_t q)
{
	return q & (LM_Q_DATA_TYPE_MASK | LM_Q_POINTER_MASK);
}

/*
 * NIL and T come from the boot contract (S3.1); an operation that may
 * produce or test either stops while they are unknown.
 */
static inline bool
nil_t_known(lm_t *vm, const insn_t *in)
{
	if (vm->nil_known && vm->true_known)
		return true;
	return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
	    "NIL and T need the boot contract (A-V-NIL, A-V-TRUE; S3.1)", NULL, 0);
}

/* NIL's typed pointer (12.2), once the boot contract supplies it. */
static inline lm_q_t
nil(const lm_t *vm)
{
	return typed_pointer(vm->nil);
}

static inline bool
is_nil(const lm_t *vm, lm_q_t q)
{
	return typed_pointer(q) == nil(vm);
}

/* T or NIL as a typed pointer (12.2, 13.2), once nil_t_known holds. */
static inline lm_q_t
truth(const lm_t *vm, bool value)
{
	return value ? typed_pointer(vm->true_value) : nil(vm);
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

/*
 * The most links a list walk (MEMQ, 12.11; LENGTH, 16.5) follows: one per
 * word of the 2^24-word virtual address space, so a walk that reaches it
 * is on a circular list.
 */
#define LIST_MAX_LINKS (1u << 24)

/* The data-type codes above DTP-CHARACTER are unused (word.json). */
_Static_assert(LM_DTP_CHARACTER == 28, "the unused data-type codes are 29-31");

/*
 * Whether the microcode's list dispatch (SKIP-IF-LIST, 12.5) halts
 * (ILLOP) on the data type of q: the forwards and the unused codes.
 */
static inline bool
list_dispatch_halts(lm_q_t q)
{
	switch (lm_q_data_type(q)) {
	case LM_DTP_GC_FORWARD:
	case LM_DTP_EXTERNAL_VALUE_CELL_POINTER:
	case LM_DTP_ONE_Q_FORWARD:
	case LM_DTP_HEADER_FORWARD:
	case LM_DTP_BODY_FORWARD:
	case LM_DTP_SELF_REF_POINTER:
		return true;
	default:
		return lm_q_data_type(q) > LM_DTP_CHARACTER;
	}
}

/*
 * AREFI-NEW's row (bits 6-8) and immediate index k (bits 0-5), from the
 * first halfword alone (16.1): the microcode reads no second halfword,
 * whatever length the decoder gives the word, so neither do the handler
 * lookup and the handlers.
 */
static inline unsigned
arefi_row(const lm_op_t *op)
{
	return (op->raw >> 6) & 07u;
}

static inline unsigned
arefi_k(const lm_op_t *op)
{
	return op->raw & 077u;
}

/*
 * A misc number below 128 is an old AREFI misc form (16.13, 18.B1): bits
 * 4-6 select the row (4 is MISC AS-1) and bits 0-3 are the immediate
 * index k. The handler table keys these rows by bits 4-6, a value no misc
 * number of 128 or more can take.
 */
#define MISC_AREFI_BELOW 128u

static inline unsigned
misc_arefi_row(const lm_op_t *op)
{
	return (op->misc >> 4) & 07u;
}

static inline unsigned
misc_arefi_k(const lm_op_t *op)
{
	return op->misc & 017u;
}

/* The branch handlers (op_branch.c), one per QIBRN catalog row. */
bool lm_t0_op_br(lm_t *vm, const insn_t *in);
bool lm_t0_op_br_nil(lm_t *vm, const insn_t *in);
bool lm_t0_op_br_not_nil(lm_t *vm, const insn_t *in);
bool lm_t0_op_br_nil_pop(lm_t *vm, const insn_t *in);
bool lm_t0_op_br_not_nil_pop(lm_t *vm, const insn_t *in);
bool lm_t0_op_br_atom(lm_t *vm, const insn_t *in);
bool lm_t0_op_br_not_atom(lm_t *vm, const insn_t *in);
bool lm_t0_op_br_ill_7(lm_t *vm, const insn_t *in);

/* The data movement, list and predicate handlers (op_list.c, 12). */
bool lm_t0_op_car(lm_t *vm, const insn_t *in);
bool lm_t0_op_cdr(lm_t *vm, const insn_t *in);
bool lm_t0_op_caar(lm_t *vm, const insn_t *in);
bool lm_t0_op_cadr(lm_t *vm, const insn_t *in);
bool lm_t0_op_cdar(lm_t *vm, const insn_t *in);
bool lm_t0_op_cddr(lm_t *vm, const insn_t *in);
bool lm_t0_op_caddr(lm_t *vm, const insn_t *in);
bool lm_t0_op_cadddr(lm_t *vm, const insn_t *in);
bool lm_t0_op_sete_cdr(lm_t *vm, const insn_t *in);
bool lm_t0_op_sete_cddr(lm_t *vm, const insn_t *in);
bool lm_t0_op_set_nil(lm_t *vm, const insn_t *in);
bool lm_t0_op_set_zero(lm_t *vm, const insn_t *in);
bool lm_t0_op_push_e(lm_t *vm, const insn_t *in);
bool lm_t0_op_push_number(lm_t *vm, const insn_t *in);
bool lm_t0_op_push_cdr_store_car_if_cons(lm_t *vm, const insn_t *in);
bool lm_t0_op_eq(lm_t *vm, const insn_t *in);
bool lm_t0_op_misc_eq(lm_t *vm, const insn_t *in);
bool lm_t0_op_not(lm_t *vm, const insn_t *in);
bool lm_t0_op_atom(lm_t *vm, const insn_t *in);
bool lm_t0_op_memq(lm_t *vm, const insn_t *in);
bool lm_t0_op_poppdl(lm_t *vm, const insn_t *in);
/*
 * POPPDL's steps (12.12) with count n, which SHRINK-PDL-SAVE-TOP shares:
 * sp := sp - n, then the open call blocks above the new sp flushed. t is
 * not touched; nothing is delivered.
 */
bool lm_t0_poppdl(lm_t *vm, const insn_t *in, uint32_t n);
/*
 * Close the open call block at ipmark without running it (12.12): ipmark
 * moves down by the block's delta, checked to stay below the old ipmark and
 * at or above ap. POPPDL calls this flushing a block, a throw or return
 * skipping it (nonlocal contract 9.3 step 3).
 */
bool lm_t0_close_open_block(lm_t *vm, const insn_t *in);
bool lm_t0_op_p_contents_offset(lm_t *vm, const insn_t *in);
bool lm_t0_op_p_data_type(lm_t *vm, const insn_t *in);

/* The page-table misc rows (op_page.c, docs/pager-contract.md 12). */
bool lm_t0_op_page_status(lm_t *vm, const insn_t *in);
bool lm_t0_op_change_page_status(lm_t *vm, const insn_t *in);
bool lm_t0_op_compute_page_hash(lm_t *vm, const insn_t *in);
bool lm_t0_op_create_physical_page(lm_t *vm, const insn_t *in);
bool lm_t0_op_delete_physical_page(lm_t *vm, const insn_t *in);
bool lm_t0_op_findcore(lm_t *vm, const insn_t *in);
bool lm_t0_op_page_in(lm_t *vm, const insn_t *in);
bool lm_t0_op_physical_address(lm_t *vm, const insn_t *in);
bool lm_t0_op_page_trace(lm_t *vm, const insn_t *in);

/*
 * The list steps sections 16, 17 and 19 share: the CAR step (12.3) and the
 * CDR step (12.4) on t; the CAR-and-CDR step (12.5), *car := the car of
 * t, t := its cdr; and a misc row of CAR ('a') and CDR ('d') steps, in
 * the order written, on its popped argument (12.7).
 */
bool lm_t0_car_step(lm_t *vm, const insn_t *in);
bool lm_t0_cdr_step(lm_t *vm, const insn_t *in);
bool lm_t0_car_and_cdr_step(lm_t *vm, const insn_t *in, lm_q_t *car);
bool lm_t0_misc_cxr(lm_t *vm, const insn_t *in, const char *steps);

/*
 * Fixnum arithmetic, comparison and logic (op_arith.c, section 13), one
 * handler per catalog row.
 */
bool lm_t0_op_nd1_unused(lm_t *vm, const insn_t *in);
bool lm_t0_op_add(lm_t *vm, const insn_t *in);
bool lm_t0_op_sub(lm_t *vm, const insn_t *in);
bool lm_t0_op_mul(lm_t *vm, const insn_t *in);
bool lm_t0_op_div(lm_t *vm, const insn_t *in);
bool lm_t0_op_logand(lm_t *vm, const insn_t *in);
bool lm_t0_op_logxor(lm_t *vm, const insn_t *in);
bool lm_t0_op_logior(lm_t *vm, const insn_t *in);
bool lm_t0_op_eql(lm_t *vm, const insn_t *in);
bool lm_t0_op_greater(lm_t *vm, const insn_t *in);
bool lm_t0_op_less(lm_t *vm, const insn_t *in);
bool lm_t0_op_sete_1plus(lm_t *vm, const insn_t *in);
bool lm_t0_op_sete_1minus(lm_t *vm, const insn_t *in);
bool lm_t0_op_internal_eql(lm_t *vm, const insn_t *in);
bool lm_t0_op_internal_greater(lm_t *vm, const insn_t *in);
bool lm_t0_op_internal_less(lm_t *vm, const insn_t *in);
bool lm_t0_op_1plus(lm_t *vm, const insn_t *in);
bool lm_t0_op_1minus(lm_t *vm, const insn_t *in);
bool lm_t0_op_zerop(lm_t *vm, const insn_t *in);
bool lm_t0_op_plusp(lm_t *vm, const insn_t *in);
bool lm_t0_op_minusp(lm_t *vm, const insn_t *in);
bool lm_t0_op_ldb(lm_t *vm, const insn_t *in);
bool lm_t0_op_dpb(lm_t *vm, const insn_t *in);
bool lm_t0_op_minus(lm_t *vm, const insn_t *in);
bool lm_t0_op_abs(lm_t *vm, const insn_t *in);
bool lm_t0_op_max(lm_t *vm, const insn_t *in);
bool lm_t0_op_min(lm_t *vm, const insn_t *in);
bool lm_t0_op_rem(lm_t *vm, const insn_t *in);
bool lm_t0_op_m_logand(lm_t *vm, const insn_t *in);
bool lm_t0_op_m_logxor(lm_t *vm, const insn_t *in);
bool lm_t0_op_m_logior(lm_t *vm, const insn_t *in);
bool lm_t0_op_lsh(lm_t *vm, const insn_t *in);
bool lm_t0_op_ash(lm_t *vm, const insn_t *in);
bool lm_t0_op_boole(lm_t *vm, const insn_t *in);
bool lm_t0_op_m_plus(lm_t *vm, const insn_t *in);
bool lm_t0_op_m_dif(lm_t *vm, const insn_t *in);
bool lm_t0_op_m_times(lm_t *vm, const insn_t *in);
bool lm_t0_op_m_quo(lm_t *vm, const insn_t *in);
bool lm_t0_op_xeql(lm_t *vm, const insn_t *in);
bool lm_t0_op_oddp(lm_t *vm, const insn_t *in);
bool lm_t0_op_evenp(lm_t *vm, const insn_t *in);
bool lm_t0_op_haulong(lm_t *vm, const insn_t *in);
bool lm_t0_op_fix(lm_t *vm, const insn_t *in);
bool lm_t0_op_internal_float(lm_t *vm, const insn_t *in);
bool lm_t0_op_small_float(lm_t *vm, const insn_t *in);
bool lm_t0_op_float_exponent(lm_t *vm, const insn_t *in);
bool lm_t0_op_float_fraction(lm_t *vm, const insn_t *in);
bool lm_t0_op_scale_float(lm_t *vm, const insn_t *in);
bool lm_t0_op_ratio_div(lm_t *vm, const insn_t *in);
bool lm_t0_op_ratio_cons(lm_t *vm, const insn_t *in);
bool lm_t0_op_logldb(lm_t *vm, const insn_t *in);
bool lm_t0_op_logdpb(lm_t *vm, const insn_t *in);

/*
 * The misc primitives of section 16 outside the array and arithmetic
 * groups (op_misc.c), one handler per catalog row.
 */
bool lm_t0_op_symbolp(lm_t *vm, const insn_t *in);
bool lm_t0_op_data_type(lm_t *vm, const insn_t *in);
bool lm_t0_op_caaar(lm_t *vm, const insn_t *in);
bool lm_t0_op_caadr(lm_t *vm, const insn_t *in);
bool lm_t0_op_cadar(lm_t *vm, const insn_t *in);
bool lm_t0_op_cdaar(lm_t *vm, const insn_t *in);
bool lm_t0_op_cdadr(lm_t *vm, const insn_t *in);
bool lm_t0_op_cddar(lm_t *vm, const insn_t *in);
bool lm_t0_op_cdddr(lm_t *vm, const insn_t *in);
bool lm_t0_op_length(lm_t *vm, const insn_t *in);
bool lm_t0_op_indicators_value(lm_t *vm, const insn_t *in);

/* The bus rows of section 21.4 (op_bus.c), one handler per catalog row. */
bool lm_t0_op_xbus_read(lm_t *vm, const insn_t *in);
bool lm_t0_op_xbus_write(lm_t *vm, const insn_t *in);
bool lm_t0_op_unibus_read(lm_t *vm, const insn_t *in);
bool lm_t0_op_unibus_write(lm_t *vm, const insn_t *in);

/*
 * LENGTH of an array (16.5 step 5, from GAHDR): `word` is the array
 * pointer LENGTH has pushed back and popped again (t holds its typed
 * pointer). Reads the length into *out, a DTP-FIX word with CDR code 0,
 * and returns true; or returns false after a guest trap (lm_t0_trap, or
 * a transport trap of lm_t0_read_typed: the state as the trap defines it)
 * or a stop (any other report: LENGTH then restores the state at the
 * instruction's start).
 */
bool lm_t0_array_length(lm_t *vm, const insn_t *in, lm_q_t word,
    lm_q_t *out);

/*
 * A string operand of %STRING-EQUAL (17.6): its header, the origin of its
 * data and its active length.
 */
typedef struct string_operand {
	lm_q_t     h;      /* the header word */
	lm_vaddr_t e;      /* where the data begin, after the displaced setup */
	uint32_t   start;  /* the start index, as an indirect walk leaves it */
	lm_q_t     length; /* the active length, a DTP-FIX word, CDR code 0 */
} string_operand_t;

/*
 * lm_t0_string_operand decodes `word` as 17.6 steps 3-4 (or 6) do: GAHDR
 * (trap 10767), the active length, `rank_trap` unless the rank is 1, and
 * the displaced setup of 16.7 with the start index q, which the
 * indirect walk of 18.B4 may move (out->start).
 * lm_t0_string_element reads element q of it by the AR-1 column of 16.8
 * with no index check (17.6 step 8) into *out; a TRANS-TRAP on a Q
 * element and a bad array type stop, having no continuation there.
 * Each completes (true) or traps or stops with the report filled (false);
 * a stop of 16.13 restores sp and t to their values at the call.
 */
bool lm_t0_string_operand(lm_t *vm, const insn_t *in, lm_q_t word,
    uint32_t q, const char *rank_trap, string_operand_t *out);
bool lm_t0_string_element(lm_t *vm, const insn_t *in,
    const string_operand_t *str, uint32_t q, lm_q_t *out);

/*
 * The comparisons of section 17 (op_equal.c), one handler per catalog
 * row.
 */
bool lm_t0_op_equal(lm_t *vm, const insn_t *in);
bool lm_t0_op_equalp(lm_t *vm, const insn_t *in);
bool lm_t0_op_push_cdr_if_car_equal(lm_t *vm, const insn_t *in);
bool lm_t0_op_string_equal(lm_t *vm, const insn_t *in);
bool lm_t0_op_internal_char_equal(lm_t *vm, const insn_t *in);

/*
 * After a stop that is not a guest trap (13.9, 16.13, 19.11): sp and t as
 * at the instruction's start, and `word`, the word at that sp, written
 * back where a push may have overwritten it. The stop's report is kept
 * unless the write itself stops.
 */
void lm_t0_rewind(lm_t *vm, const insn_t *in, lm_vaddr_t sp, lm_q_t t,
    lm_q_t word);

/*
 * The PDL rows of section 19.9 (op_pdl.c), one handler per catalog row.
 */
bool lm_t0_op_assure_pdl_room(lm_t *vm, const insn_t *in);
bool lm_t0_op_make_explicit_stack_list(lm_t *vm, const insn_t *in);
bool lm_t0_op_make_explicit_stack_list_star(lm_t *vm, const insn_t *in);
bool lm_t0_op_spread(lm_t *vm, const insn_t *in);
bool lm_t0_op_shrink_pdl_save_top(lm_t *vm, const insn_t *in);

/*
 * The array group's parts of section 19, which fail as lm_t0_array_length
 * does: ARRAY-LENGTH's GAHDR and index length (19.6), and steps 2 to 4 of
 * NAMED-STRUCTURE-P (19.5) on the array pointer x, the address of the
 * slot naming the structure into *slot with *named true, or *named false
 * when there is none.
 */
bool lm_t0_array_index_length(lm_t *vm, const insn_t *in, lm_q_t word,
    lm_q_t *out);
bool lm_t0_named_structure_slot(lm_t *vm, const insn_t *in, lm_q_t x,
    bool *named, lm_vaddr_t *slot);

/*
 * What GAHDR (16.7) gives a row outside op_array.c: the header, its
 * location L, the data origin E and the index length S, and whether the
 * displaced setup found an indirect array (18.B4).
 */
typedef struct array_header {
	lm_q_t     h;
	lm_vaddr_t l;
	lm_vaddr_t e;
	uint32_t   s;
	bool       indirect;
} array_header_t;

/*
 * lm_t0_gahdr runs GAHDR on the array word a (trap 10767, the
 * TRANSPORT-HEADER read, the halt on a non-header word, which restores sp
 * and t to their values at the call); with `displaced`, a displaced
 * array's E and S come from 16.7's displaced setup, except that an
 * indirect array is not walked: it sets out->indirect and leaves E at its
 * displacement words. Completes (true) or traps or stops with the report
 * filled (false).
 */
bool lm_t0_gahdr(lm_t *vm, const insn_t *in, lm_q_t a, bool displaced,
    array_header_t *out);

/*
 * NAMED-STRUCTURE-P's steps (19.5) on x, already popped (op_store.c): the
 * symbol naming the structure into *name, or NIL; t is not touched. The
 * property list of an array and TYPEP's structure path share it (20.2,
 * 20.7). Completes (true) or traps or stops with the report filled
 * (false).
 */
bool lm_t0_named_structure_name(lm_t *vm, const insn_t *in, lm_q_t x,
    lm_q_t *name);

/*
 * Calls and returns (op_call.c, section 14), the contract's lm_call_open,
 * lm_call_activate and lm_return:
 *
 * lm_t0_call_open pushes a call block for `fn`, its function word whole,
 *   whose value goes to `dest` when the callee returns, and makes it the
 *   open block (14.2);
 * lm_t0_call_activate activates the block at ipmark with the words above
 *   it as its arguments and enters the callee (14.4 to 14.7);
 * lm_t0_return pops the current frame and delivers t to the destination
 *   its call state records, popping further frames for D-RETURN (14.8).
 *
 * Each completes (true) or traps or stops with the report filled (false).
 */
bool lm_t0_call_open(lm_t *vm, const insn_t *in, lm_q_t fn, unsigned dest);
bool lm_t0_call_activate(lm_t *vm, const insn_t *in);
bool lm_t0_return(lm_t *vm, const insn_t *in);

/*
 * Nonlocal exits (op_nonlocal.c, docs/nonlocal-contract.md), the contract's
 * lm_return_open: lm_t0_return_open unwinds the call blocks still open in
 * the frame a return leaves (8.1, 14.8 step 1). True means ap has reached
 * ipmark and the return goes on at 14.8 step 2; false that it trapped or
 * stopped.
 *
 * lm_t0_return_adi, the contract's lm_return_adi, is 14.8 step 6 for a
 * call state with ADI-PRESENT (8.2): t goes to the returning block's
 * multiple-value receiver and the ADI is flushed, leaving sp below it.
 */
bool lm_t0_return_open(lm_t *vm, const insn_t *in);
bool lm_t0_return_adi(lm_t *vm, const insn_t *in);

/* The catch and multiple-value handlers (op_nonlocal.c), one per catalog
 * row; lm_t0_op_catch is the contract's lm_catch_entry. */
bool lm_t0_op_call_mult_value(lm_t *vm, const insn_t *in);
bool lm_t0_op_call0_mult_value(lm_t *vm, const insn_t *in);
bool lm_t0_op_call_mult_value_list(lm_t *vm, const insn_t *in);
bool lm_t0_op_call0_mult_value_list(lm_t *vm, const insn_t *in);
bool lm_t0_op_catch_open(lm_t *vm, const insn_t *in);
bool lm_t0_op_catch_open_mv(lm_t *vm, const insn_t *in);
bool lm_t0_op_catch_open_mv_list(lm_t *vm, const insn_t *in);
bool lm_t0_op_catch(lm_t *vm, const insn_t *in);
bool lm_t0_op_return_2(lm_t *vm, const insn_t *in);
bool lm_t0_op_return_3(lm_t *vm, const insn_t *in);
bool lm_t0_op_return_n(lm_t *vm, const insn_t *in);
bool lm_t0_op_return_next_value(lm_t *vm, const insn_t *in);
bool lm_t0_op_return_list(lm_t *vm, const insn_t *in);
bool lm_t0_op_return_n_keep_control(lm_t *vm, const insn_t *in);
bool lm_t0_op_return_spread_keep_control(lm_t *vm, const insn_t *in);

/*
 * Between the two (op_call.c and op_callee.c): lm_t0_call_leave is 14.4
 * step 3, leaving the caller, with the amendment of callee contract 12.1;
 * lm_t0_callee_dispatch is the dispatch of callee contract 1.1 on the word
 * *fn at frame s with r arguments: it runs the targets of the callees
 * that are not FEFs and the leave where its table says, and ends in one
 * of three ways.
 */
typedef enum callee {
	CALLEE_STOPPED,  /* it trapped or stopped */
	CALLEE_FEF,      /* *fn is a FEF pointer and the caller is left:
	                    14.4 step 4 enters it */
	CALLEE_DONE,     /* nothing is left for 14.4 step 4: a microcode
	                    entry ran and its frame returned (callee
	                    contract 3 step 9), or the target asked the
	                    activation loop for the next activation
	                    (section 9, a misc's D-LAST return) */
} callee_t;

/*
 * The two leaves an activation runs (callee contract 1.1, 12.3): 14.4
 * step 3's (QLLV), and the micro leave (MLLV), which first saves the
 * pending continuations as the left frame's micro-stack block and makes
 * no tail-recursion test. Nonzero, so vm->activation can say "none".
 */
typedef enum leave {
	LEAVE_CALL = 1,
	LEAVE_MICRO,
} leave_t;

bool lm_t0_call_leave(lm_t *vm, const insn_t *in, leave_t leave);
callee_t lm_t0_callee_dispatch(lm_t *vm, const insn_t *in, lm_vaddr_t s,
    uint32_t r, lm_q_t *fn, leave_t leave);

/*
 * lm_t0_activate is lm_t0_call_activate with the given leave. Activation
 * has one loop owner: the outermost call runs the activation and then
 * each one a step inside it asks for (a D-LAST return from a microcode
 * entry's misc, section 9's call of APPLY-LAMBDA), so the host stack does
 * not grow with guest nesting. A call made inside the loop only records
 * the request and returns true, so it must be the last step of every
 * caller between it and the loop (each requester is; interp.c
 * callable_misc states the rule for misc rows).
 */
bool lm_t0_activate(lm_t *vm, const insn_t *in, leave_t leave);

/*
 * The micro-to-macro call (callee contract 12.3; the open in op_call.c
 * beside lm_t0_call_open, the rest in op_ucall.c), for a routine that
 * calls Lisp from inside an instruction:
 *
 * lm_t0_ucall_open opens a call block whose value goes back to the
 *   microcode (D-MICRO): the call state with the deltas of 14.2 and two
 *   FIX 0 words, ipmark one above them, where the routine then pushes the
 *   function word and its nargs arguments;
 * lm_t0_ucall activates that block. tokens[0 .. ntokens - 1] are the
 *   routine's continuations, outermost first, the last its own return
 *   token: a last QMDDR (1530) is dropped and the block's destination
 *   becomes D-RETURN (MMJCALR); the rest join the pending list, which
 *   the micro leave saves as the left frame's micro-stack block. It
 *   returns to the run loop: the callee runs from there, and its D-MICRO
 *   return restores the block and the run loop runs the tokens.
 *
 * lm_t0_micro_save is the save of MLLV: the pending list as a micro-stack
 * block on the special PDL, innermost lowest and flagged, and
 * MICRO-STACK-SAVED set in the exit state at ap - 2; with nothing pending
 * it does nothing. lm_t0_micro_restore is QMMPOP for the frame at ap
 * whose exit state has MICRO-STACK-SAVED: the bit cleared, the block
 * popped and its tokens pushed in front of the pending list.
 * lm_t0_run_tokens runs the pending list from the innermost token, each
 * with t, until it is empty (stack-group contract 7.4).
 *
 * Each completes (true) or traps or stops with the report filled (false).
 */
bool lm_t0_ucall_open(lm_t *vm, const insn_t *in);
bool lm_t0_ucall(lm_t *vm, const insn_t *in, uint32_t nargs,
    const uint16_t *tokens, unsigned ntokens);
bool lm_t0_micro_save(lm_t *vm, const insn_t *in);
bool lm_t0_micro_restore(lm_t *vm, const insn_t *in);
bool lm_t0_run_tokens(lm_t *vm, const insn_t *in);

/*
 * The contract's lm_misc_apply (callee contract 17; interp.c): misc n run
 * as a function on the k words on top of the PDL, which its handler pops
 * as the MISC instruction would, as if it were a MISC instruction with
 * destination dest at the calling instruction's PC: its value is left in
 * t and delivered by dest. The microcode entry (3 step 9) passes D-RETURN,
 * so the delivery is the frame's return (lm_return; instruction contract
 * 17.14); D-IGNORE delivers nothing. Only rows marked callable run (a
 * closed list in interp.c, default not callable); any other number, k
 * other than the row's argument count, and a row with no handler stop
 * LM_STOP_UNIMPLEMENTED with nothing popped.
 *
 * lm_t0_misc_row: whether MISC n, n from 128 to 511, decodes as a legal
 * misc row (callee contract 3 step 6).
 */
#define MISC_APPLY_BELOW 512u
bool lm_t0_misc_row(unsigned n);
bool lm_t0_misc_apply(lm_t *vm, const insn_t *in, unsigned n, uint32_t k,
    unsigned dest);

/* QIND4 MAKE-STACK-CLOSURE (op_callee.c, callee contract 4.2). */
bool lm_t0_op_make_stack_closure(lm_t *vm, const insn_t *in);
/*
 * The list store of instruction contract 19.2 (op_store.c): the typed
 * TRANSPORT-WRITE store of v's typed pointer at va, keeping the CDR code
 * of the word it replaces, with the write test.
 */
bool lm_t0_list_store(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t v);
/* The higher-context rows, MISC 192-194 (op_callee.c, callee contract 4.3). */
bool lm_t0_op_load_from_higher_context(lm_t *vm, const insn_t *in);
bool lm_t0_op_locate_in_higher_context(lm_t *vm, const insn_t *in);
bool lm_t0_op_store_in_higher_context(lm_t *vm, const insn_t *in);

/* The call handlers (op_call.c, 14 and 21.3), one per catalog row. */
bool lm_t0_op_call(lm_t *vm, const insn_t *in);
bool lm_t0_op_call0(lm_t *vm, const insn_t *in);
bool lm_t0_op_open_call_block(lm_t *vm, const insn_t *in);
bool lm_t0_op_activate_open_call_block(lm_t *vm, const insn_t *in);

/*
 * Special binding (op_bind.c, section 15). The call package (S2.7) keeps
 * qbbfl, bit 0 of %MODE-FLAGS (15.3), through lm_t0_qbbfl and
 * lm_t0_set_qbbfl, and binds and unbinds through the three operations of
 * 15.9:
 *
 * lm_t0_bind_entry binds the special argument or local whose S-V slot in
 *   the callee's FEF is at s to v, the word in its argument or local slot;
 * lm_t0_unbind_block undoes the bindings of the current frame's block,
 *   which must be open (qbbfl set);
 * lm_t0_unbind_to undoes bindings while d < sb, halting when qbbfl is
 *   clear before one (an unbind past the frame's block) and running the
 *   sequence-break reinstatement after each (15.6, 15.7).
 *
 * Each completes (true) or traps or stops with the report filled (false),
 * as the handlers do; `in` is the instruction the report names.
 */
bool lm_t0_qbbfl(lm_t *vm, const insn_t *in, bool *set);
bool lm_t0_set_qbbfl(lm_t *vm, const insn_t *in, bool set);
bool lm_t0_bind_entry(lm_t *vm, const insn_t *in, lm_vaddr_t s, lm_q_t v);
bool lm_t0_unbind_block(lm_t *vm, const insn_t *in);
bool lm_t0_unbind_to(lm_t *vm, const insn_t *in, lm_vaddr_t d);

/*
 * The closure bindings a callee's activation makes (docs/callee-contract.md
 * 1.3), records with the closure bit in the current frame's block:
 * lm_t0_bind_closure_cell binds cell c to v unless it holds v already
 * (bind-cell), lm_t0_bind_variable binds the A-memory variable at x to v
 * (bind-variable), and lm_t0_save_variable records x's value with no
 * overflow check or block start (save-variable).
 */
bool lm_t0_bind_closure_cell(lm_t *vm, const insn_t *in, lm_vaddr_t c,
    lm_q_t v);
bool lm_t0_bind_variable(lm_t *vm, const insn_t *in, lm_vaddr_t x, lm_q_t v);
bool lm_t0_save_variable(lm_t *vm, const insn_t *in, lm_vaddr_t x);

/* The binding handlers, one per catalog row (UNBIND-n shares one). */
bool lm_t0_op_bind_obsolete(lm_t *vm, const insn_t *in);
bool lm_t0_op_bind_nil(lm_t *vm, const insn_t *in);
bool lm_t0_op_bind_pop(lm_t *vm, const insn_t *in);
bool lm_t0_op_unbind(lm_t *vm, const insn_t *in);
bool lm_t0_op_misc_bind(lm_t *vm, const insn_t *in);
bool lm_t0_op_special_pdl_index(lm_t *vm, const insn_t *in);
bool lm_t0_op_unbind_to_index(lm_t *vm, const insn_t *in);
bool lm_t0_op_unbind_to_index_move(lm_t *vm, const insn_t *in);
bool lm_t0_op_unbind_to_index_under_n(lm_t *vm, const insn_t *in);

/*
 * The array element reads and stores, the leader and the instance slot
 * accessors (op_array.c, 16.7-16.11 and 18.B1-18.B5), one handler per
 * catalog row.
 */
bool lm_t0_op_ar_1(lm_t *vm, const insn_t *in);
bool lm_t0_op_ar_2(lm_t *vm, const insn_t *in);
bool lm_t0_op_ar_3(lm_t *vm, const insn_t *in);
bool lm_t0_op_set_ar_1(lm_t *vm, const insn_t *in);
bool lm_t0_op_set_ar_2(lm_t *vm, const insn_t *in);
bool lm_t0_op_set_ar_3(lm_t *vm, const insn_t *in);
bool lm_t0_op_as_1(lm_t *vm, const insn_t *in);
bool lm_t0_op_as_2(lm_t *vm, const insn_t *in);
bool lm_t0_op_as_3(lm_t *vm, const insn_t *in);
bool lm_t0_op_arefi_set_ar_1(lm_t *vm, const insn_t *in);
bool lm_t0_op_old_arefi_as_1(lm_t *vm, const insn_t *in);
bool lm_t0_op_common_lisp_ar_1(lm_t *vm, const insn_t *in);
bool lm_t0_op_array_leader(lm_t *vm, const insn_t *in);
bool lm_t0_op_set_array_leader(lm_t *vm, const insn_t *in);
bool lm_t0_op_instance_ref(lm_t *vm, const insn_t *in);
bool lm_t0_op_set_instance_ref(lm_t *vm, const insn_t *in);
bool lm_t0_op_arefi_ar_1(lm_t *vm, const insn_t *in);
bool lm_t0_op_arefi_common_lisp_ar_1(lm_t *vm, const insn_t *in);
bool lm_t0_op_arefi_array_leader(lm_t *vm, const insn_t *in);
bool lm_t0_op_arefi_set_array_leader(lm_t *vm, const insn_t *in);
bool lm_t0_op_arefi_instance_ref(lm_t *vm, const insn_t *in);
bool lm_t0_op_arefi_set_instance_ref(lm_t *vm, const insn_t *in);
bool lm_t0_op_ap_1(lm_t *vm, const insn_t *in);
bool lm_t0_op_ap_leader(lm_t *vm, const insn_t *in);

/*
 * The property-list rows, NTH and its relatives and
 * TYPEP-STRUCTURE-OR-FLAVOR of section 20 (op_plist.c), one handler per
 * catalog row.
 */
bool lm_t0_op_internal_get_2(lm_t *vm, const insn_t *in);
bool lm_t0_op_internal_get_3(lm_t *vm, const insn_t *in);
bool lm_t0_op_get_location_or_nil(lm_t *vm, const insn_t *in);
bool lm_t0_op_getl(lm_t *vm, const insn_t *in);
bool lm_t0_op_nthcdr(lm_t *vm, const insn_t *in);
bool lm_t0_op_nth(lm_t *vm, const insn_t *in);
bool lm_t0_op_nthcdr_safe(lm_t *vm, const insn_t *in);
bool lm_t0_op_nth_safe(lm_t *vm, const insn_t *in);
bool lm_t0_op_typep_structure_or_flavor(lm_t *vm, const insn_t *in);

/* The TV rows of section 21.6-21.8 (op_tv.c), one handler per catalog row. */
bool lm_t0_op_draw_char(lm_t *vm, const insn_t *in);
bool lm_t0_op_draw_rectangle(lm_t *vm, const insn_t *in);

/*
 * The device models (src/dev, docs/device-contract.md) the interpreter
 * calls. Each returns false, or LM_DELIVERY_STOPPED, after stopping the run
 * with the report naming `in`.
 *
 * lm_disk_transfer runs one controller command (contract 2.4), for
 * %DISK-OP and the pager's swap, and fills *out with the four read
 * registers. lm_devices_tick runs the 60 Hz tick at a boundary where it is
 * due (section 4). lm_kbd_deliver delivers one key code at a boundary
 * (3.2), and lm_chaos_receive one `chaos` event's n words (13.6); each
 * returns LM_DELIVERY_WAITS, changing nothing, when the device cannot take
 * it. lm_chaos_service runs the Chaosnet interrupt service at a boundary
 * where its request (lm_chaos_request, lm/devices.h) holds (13.4).
 * lm_devices_charge takes up to n units from the slice budget for
 * work inside the running instruction, leaving the unit the run loop
 * takes when the instruction completes.
 */
typedef struct lm_disk_result {
	uint32_t status;
	uint32_t memory_address;
	uint32_t final_address;
	uint32_t ecc;
} lm_disk_result_t;

typedef enum lm_delivery {
	LM_DELIVERY_DONE,
	LM_DELIVERY_WAITS,
	LM_DELIVERY_STOPPED
} lm_delivery_t;

bool lm_disk_transfer(lm_t *vm, const insn_t *in, uint32_t command,
    uint32_t clp, uint32_t da, lm_disk_result_t *out);
bool lm_devices_tick(lm_t *vm, const insn_t *in);
lm_delivery_t lm_kbd_deliver(lm_t *vm, const insn_t *in, uint32_t code);
lm_delivery_t lm_chaos_receive(lm_t *vm, const insn_t *in,
    const uint16_t *words, size_t n);
bool lm_chaos_service(lm_t *vm, const insn_t *in);
void lm_devices_charge(lm_t *vm, uint64_t n);

/* The device primitives (contract 2.5, 5.3, 13.5). */
bool lm_t0_op_disk_op(lm_t *vm, const insn_t *in);
bool lm_t0_op_beep(lm_t *vm, const insn_t *in);
bool lm_t0_op_chaos_wakeup(lm_t *vm, const insn_t *in);

/*
 * The allocator (alloc.c, docs/allocator-contract.md), the contract's
 * lm_alloc, lm_alloc_write_test, lm_alloc_clean_pdl and lm_alloc_uncons.
 * Each completes (true) or traps or stops with the report filled (false),
 * and each may allocate, so no guest pointer is held in a C local across
 * a call (design 7).
 *
 * lm_t0_alloc allocates n words of representation rep in the area spec
 *   `spec` (NIL: A-CNSADF) and returns the first address in *a, the words
 *   unwritten (section 3, with 4 and 6). `transport` is the extra-PDL
 *   copy's allocation. `roots` names the live pointer operands the
 *   extra-PDL overflow purge visits and rewrites (NULL: none).
 * lm_t0_alloc_write_test runs section 7's test on the word w just stored
 *   at va, which may copy an extra-PDL object and rewrite va.
 * lm_t0_alloc_clean_pdl runs it on each regular PDL word from first to
 *   last, ascending, without the PDL exemption (rule 3), passing over a
 *   DTP-STACK-CLOSURE word (section 12).
 * lm_t0_alloc_uncons gives back the k words at a (section 8).
 * lm_t0_write_tested and lm_t0_write_typed are the funnel's tested raw
 *   and typed writes with the allocator's barrier: every interpreter
 *   store the CADR follows with GC-WRITE-TEST goes through one of them.
 *   lm_t0_write_tested_status is the tested write returning the funnel's
 *   status, for a caller that handles some stops itself; it passes any
 *   other to lm_t0_mem_stop, which keeps the barrier's own report.
 */
typedef enum {
	ALLOC_LIST = LM_REGION_REPRESENTATION_TYPE_LIST,
	ALLOC_STRUCTURE = LM_REGION_REPRESENTATION_TYPE_STRUCTURE
} alloc_rep_t;

/* The CADR registers a purge root can live in, in the purge's order. */
enum { ROOT_M_ZR, ROOT_M_A, ROOT_M_B, ROOT_M_C, ROOT_M_D, ROOT_M_E,
    ROOT_M_T, ROOT_M_R, ROOT_M_Q, ROOT_M_I, ROOT_M_J, ROOT_REGS };

/* The words a primitive holds across a number-cons allocation, by register
 * (NULL: none there); the purge reads and rewrites each (section 6). */
typedef struct alloc_roots {
	lm_q_t *reg[ROOT_REGS];
} alloc_roots_t;

bool lm_t0_alloc(lm_t *vm, const insn_t *in, alloc_rep_t rep, lm_q_t spec,
    uint32_t n, bool transport, alloc_roots_t *roots, lm_vaddr_t *a);
bool lm_t0_alloc_write_test(lm_t *vm, const insn_t *in, lm_vaddr_t va,
    lm_q_t w);
bool lm_t0_alloc_clean_pdl(lm_t *vm, const insn_t *in, lm_vaddr_t first,
    lm_vaddr_t last);
bool lm_t0_alloc_uncons(lm_t *vm, const insn_t *in, lm_vaddr_t a,
    uint32_t k);
/*
 * NCONS's operation on car (section 12's lm_cons with cdr NIL): *out :=
 * the DTP-LIST pointer to a new cons of car and NIL in the default cons
 * area, or the allocation's or write test's trap or stop.
 */
bool lm_t0_ncons(lm_t *vm, const insn_t *in, lm_q_t car, lm_q_t *out);
bool lm_t0_write_tested(lm_t *vm, const insn_t *in, lm_vaddr_t va,
    lm_q_t word, const char *what);
lm_mem_status_t lm_t0_write_tested_status(lm_t *vm, const insn_t *in,
    lm_vaddr_t va, lm_q_t word);
bool lm_t0_write_typed(lm_t *vm, const insn_t *in, lm_vaddr_t va,
    lm_access_kind_t kind, lm_q_t word, const char *what);

/*
 * The pager's touch (docs/allocator-contract.md section 13, pager
 * contract section 18): makes the page of va present, creating it without
 * a disk read when `create`, as a raw read of va does. pager.c holds it.
 */
bool lm_pager_touch(lm_t *vm, const insn_t *in, lm_vaddr_t va, bool create);

/*
 * The generic arithmetic (op_arith.c) and its number paths (numbers.c,
 * docs/numbers-contract.md). The two-operand operations of instruction
 * contract 13.4 and 16.6, and the one-operand operations of 13.7 and 16.6.
 */
typedef enum binop {
	OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_AND, OP_XOR, OP_IOR,
	OP_EQL, OP_GRP, OP_LSP, OP_MAX, OP_MIN,
	OP_RATIO, /* %DIV (numbers contract 7.6) */
} binop_t;

typedef enum unop {
	OP_1PLUS, OP_1MINUS, OP_ZEROP, OP_PLUSP, OP_MINUSP, OP_MINUS, OP_ABS,
	OP_ODDP, OP_EVENP, OP_HAULONG, OP_FIX, OP_FLOAT, OP_SMALL_FLOAT,
} unop_t;

/* The rows that coerce their operand with GET-FLONUM (numbers 7.4). */
typedef enum fltop {
	FLT_EXPONENT, FLT_FRACTION, FLT_SCALE,
} fltop_t;

/*
 * An operand's kind (numbers contract 6.1). lm_t0_num_type gives it from
 * the data type alone, NK_EXTENDED for an extended number whose header is
 * not read yet; lm_t0_num_classify reads that header and refines it.
 */
typedef enum numkind {
	NK_FIXNUM,       /* DTP-FIX or DTP-CHARACTER */
	NK_SMALL_FLONUM,
	NK_EXTENDED,     /* DTP-EXTENDED-NUMBER, the header unread */
	NK_FLONUM,
	NK_BIGNUM,
	NK_OUT,          /* a rational or complex number: Lisp's (6.5) */
	NK_WRONG,        /* not a number: the routine's ARGTYP trap */
	NK_HALT,         /* the CADR halts (ILLOP) */
} numkind_t;

/*
 * A classified operand. For an extended number, `ref` is
 * DTP-EXTENDED-NUMBER at the address the transporting header read ended
 * at (the number itself, followed if forwarded) and `header` the header
 * read there; both are 0 otherwise.
 */
typedef struct num {
	lm_q_t word;
	numkind_t kind;
	lm_q_t ref;
	lm_q_t header;
} num_t;

/*
 * How a row reaches the state its number routine runs in, once the
 * routine has decided it will not stop (numbers contract 10): the operand
 * at `slot` (a two-operand row's a, a one-operand row's operand) and
 * everything above it popped, so sp = slot - 1, and t = typed `t` (b, or
 * the operand). With `push` (SETE-1+, SETE-1-) the word `t` is first
 * pushed at slot, as those rows hand their operand to X1PLS and X1MNS.
 */
typedef struct num_entry {
	lm_vaddr_t slot;
	bool push;
	lm_q_t t;
} num_entry_t;

numkind_t lm_t0_num_type(lm_q_t q);
bool lm_t0_num_classify(lm_t *vm, const insn_t *in, lm_q_t q,
    lm_q_t t_at_trap, num_t *n);

/*
 * The number path of a two-operand row whose operands are classified, of
 * a number kind, and not both fixnums (lm_t0_num_binary); of a one-operand
 * row whose operand is a small flonum, flonum or bignum, or a fixnum for
 * OP_FLOAT and OP_SMALL_FLOAT (lm_t0_num_unary); and of a fixnum result r
 * outside the fixnum range (lm_t0_num_overflow, 5.7). Each returns true
 * with the result in *result, CDR code 0 (a number, or T or NIL; a small
 * flonum packed by SFLPACK carries CDR-NEXT), the state entered as `e` says and
 * the row's delivery left to the caller; or false after a trap (the state
 * entered) or a stop (the state as the instruction found it, unless a
 * memory access or the allocator stopped later).
 */
bool lm_t0_num_binary(lm_t *vm, const insn_t *in, binop_t op,
    const num_entry_t *e, const num_t *a, const num_t *b, lm_q_t *result);
bool lm_t0_num_unary(lm_t *vm, const insn_t *in, unop_t op,
    const num_entry_t *e, const num_t *q, lm_q_t *result);
bool lm_t0_num_overflow(lm_t *vm, const insn_t *in, const num_entry_t *e,
    int64_t r, lm_q_t *result);

/*
 * lm_t0_num_ratio: %DIV of the fixnums a and b (numbers contract 7.6): the
 * quotient, or the rational in lowest terms, its parts pushed at e->slot
 * (numerator) and e->slot + 1 (denominator) and popped again; the
 * conventions above. lm_t0_num_float_part: FLOAT-EXPONENT, FLOAT-FRACTION
 * or SCALE-FLOAT by the fixnum n of x, whose data type GET-FLONUM accepts
 * (7.4); likewise.
 * lm_t0_num_make_rational: MAKE-RATIONAL (7.6) of the words at `slot`
 * (numerator) and slot + 1, read again after the cons; *result is the
 * rational, nothing popped.
 */
bool lm_t0_num_ratio(lm_t *vm, const insn_t *in, const num_entry_t *e,
    lm_q_t a, lm_q_t b, lm_q_t *result);
bool lm_t0_num_float_part(lm_t *vm, const insn_t *in, fltop_t op,
    const num_entry_t *e, const num_t *x, lm_q_t n, lm_q_t *result);
bool lm_t0_num_make_rational(lm_t *vm, const insn_t *in, lm_vaddr_t slot,
    lm_q_t *result);

/*
 * An arithmetic row's stop (instruction contract 13.9) and trap (13.5),
 * reporting its operand words in argument order (op_arith.c).
 */
bool lm_t0_arith_stop(lm_t *vm, const insn_t *in, lm_run_t reason,
    const char *what, const lm_q_t *ops, size_t n);
bool lm_t0_arith_trap(lm_t *vm, const insn_t *in, const char *entry,
    const lm_q_t *ops, size_t n);

/*
 * The CDR store of RPLACD (instruction contract 19.3), the contract's
 * lm_rplacd: the cdr of x := v for a list (by its cell's CDR code), a
 * locative (its cell, keeping the cell's CDR code) or a symbol in
 * cdr-of-symbol mode 3 (its property cell), with 19.3's traps and stops.
 * It neither pops nor sets t; the CDR-NEXT path pushes x and three more
 * words and pops them again, and allocates (lm_t0_alloc), so no guest
 * pointer is held in a C local across it. Completes (true) or traps or
 * stops with the report filled (false). It does not undo its work: after
 * a trap or stop in the CDR-NEXT path, up to four words stay pushed and
 * the new cons may be allocated, which a caller that must leave the state
 * as it found it restores (sp) or accepts (the cons).
 */
bool lm_t0_rplacd(lm_t *vm, const insn_t *in, lm_q_t x, lm_q_t v);

/* The list stores, symbol cells, predicates and pointer subprimitives of
 * section 19 (op_store.c), one handler per catalog row. */
bool lm_t0_op_rplaca(lm_t *vm, const insn_t *in);
bool lm_t0_op_rplacd(lm_t *vm, const insn_t *in);
bool lm_t0_op_setcar(lm_t *vm, const insn_t *in);
bool lm_t0_op_setcdr(lm_t *vm, const insn_t *in);
bool lm_t0_op_value_cell_location(lm_t *vm, const insn_t *in);
bool lm_t0_op_package_cell_location(lm_t *vm, const insn_t *in);
bool lm_t0_op_fboundp(lm_t *vm, const insn_t *in);
bool lm_t0_op_numberp(lm_t *vm, const insn_t *in);
bool lm_t0_op_fixnump(lm_t *vm, const insn_t *in);
bool lm_t0_op_stringp(lm_t *vm, const insn_t *in);
bool lm_t0_op_named_structure_p(lm_t *vm, const insn_t *in);
bool lm_t0_op_array_length(lm_t *vm, const insn_t *in);
bool lm_t0_op_assq(lm_t *vm, const insn_t *in);
bool lm_t0_op_pointer_difference(lm_t *vm, const insn_t *in);
bool lm_t0_op_p_ldb(lm_t *vm, const insn_t *in);
bool lm_t0_op_p_dpb(lm_t *vm, const insn_t *in);

/* The allocating and pointer-making misc handlers (alloc.c, section 9). */
bool lm_t0_op_ncons(lm_t *vm, const insn_t *in);
bool lm_t0_op_ncons_in_area(lm_t *vm, const insn_t *in);
bool lm_t0_op_cons(lm_t *vm, const insn_t *in);
bool lm_t0_op_cons_in_area(lm_t *vm, const insn_t *in);
bool lm_t0_op_xcons(lm_t *vm, const insn_t *in);
bool lm_t0_op_xcons_in_area(lm_t *vm, const insn_t *in);
bool lm_t0_op_make_list(lm_t *vm, const insn_t *in);
bool lm_t0_op_list_function(lm_t *vm, const insn_t *in);
bool lm_t0_op_allocate_and_initialize(lm_t *vm, const insn_t *in);
bool lm_t0_op_allocate_and_initialize_array(lm_t *vm, const insn_t *in);
bool lm_t0_op_make_pointer(lm_t *vm, const insn_t *in);
bool lm_t0_op_make_pointer_offset(lm_t *vm, const insn_t *in);
bool lm_t0_op_gc_cons_work(lm_t *vm, const insn_t *in);
bool lm_t0_op_gc_scav_reset(lm_t *vm, const insn_t *in);
bool lm_t0_op_make_region(lm_t *vm, const insn_t *in);

#endif
