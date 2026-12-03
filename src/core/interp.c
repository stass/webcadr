/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The T0 interpreter's run loop, operand fetch, stores and destination
 * delivery (docs/instruction-contract.md), and the handlers built on them.
 * Section numbers below are the contract's.
 *
 * Every step returns true to go on and false when it stopped; a stop
 * fills vm->state.stop through stop_at() or mem_stop() and nothing after
 * it runs. A guest trap whose error handler does not exist yet (S3) is
 * such a stop: trap() first leaves the state as the contract defines it
 * at the trap, then stops LM_STOP_UNIMPLEMENTED naming the trap.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/decode.h"
#include "lm/fef.h"
#include "lm/interp.h"
#include "lm/interp_layout.h"
#include "lm/mem.h"
#include "lm/word.h"

#include "interp_internal.h"

/* Destination codes (section 6.1). */
enum { DEST_IGNORE, DEST_PDL, DEST_RETURN, DEST_LAST };

static const char TRAP_PENDING[] =
    "a guest trap, whose error handler is not implemented yet (S3)";

const char *
lm_run_name(lm_run_t reason)
{
	switch (reason) {
	case LM_STOP_BUDGET:        return "BUDGET";
	case LM_STOP_IDLE:          return "IDLE";
	case LM_STOP_HALT:          return "HALT";
	case LM_STOP_UNIMPLEMENTED: return "UNIMPLEMENTED";
	case LM_STOP_FAULT:         return "FAULT";
	}
	return "?";
}

bool
stop_at(lm_t *vm, const insn_t *in, lm_run_t reason, const char *what,
    const char *trap, uint32_t address)
{
	vm->state.stop = (lm_stop_t){
		.reason = reason, .what = what, .trap = trap, .band = vm->band,
		.fef = vm->state.fef, .pc = in->pc, .op = in->op, .row = in->row,
		.address = address,
	};
	return false;
}

/* The stop for a funnel status. */
static lm_run_t
mem_reason(lm_mem_status_t status)
{
	switch (status) {
	case LM_MEM_HALT:            /* the microcode's ILLOP */
		return LM_STOP_HALT;
	case LM_MEM_PAGE_FAULT:      /* the pager (S3.2) */
	case LM_MEM_WRITE_FAULT:     /* a guest trap (S3) */
	case LM_MEM_TRAP:            /* a guest trap (S3) */
	case LM_MEM_NEEDS_TRANSPORT: /* the collector (S3) */
	case LM_MEM_UNIMPLEMENTED:   /* an outcome the tables leave open */
	case LM_MEM_UNSUPPORTED:     /* an access the funnel does not define */
	case LM_MEM_NO_DEVICE:       /* a device not modelled yet */
	case LM_MEM_DEVICE_ERROR:    /* a word no device model holds (state
	                                contract D4) */
		return LM_STOP_UNIMPLEMENTED;
	case LM_MEM_OK:
	case LM_MEM_GAP:             /* addresses no guest code forms */
	case LM_MEM_BAD_VADDR:
	case LM_MEM_BAD_PADDR:
	case LM_MEM_CODE_BOUND:      /* code run past its FEF */
	case LM_MEM_FORWARD_LIMIT:   /* a resource limit of the runtime */
	case LM_MEM_BAD_ARGUMENT:    /* a runtime bug */
		break;
	}
	return LM_STOP_FAULT;
}

bool
mem_stop(lm_t *vm, const insn_t *in, lm_mem_status_t status, const char *what)
{
	const lm_mem_report_t *r = lm_mem_report();

	stop_at(vm, in, mem_reason(status), what,
	    status == LM_MEM_TRAP ? r->name : NULL, r->address);
	vm->state.stop.has_mem = true;
	vm->state.stop.mem = *r;
	return false;
}

bool
trap(lm_t *vm, const insn_t *in, const char *name, uint32_t address)
{
	return stop_at(vm, in, LM_STOP_UNIMPLEMENTED, TRAP_PENDING, name,
	    address);
}

/* base + disp as a 25-bit pointer; a wider sum stops (section 1). */
bool
form_address(lm_t *vm, const insn_t *in, uint32_t base, uint32_t disp,
    lm_vaddr_t *va)
{
	uint64_t sum = (uint64_t)base + disp;

	if (sum > LM_Q_POINTER_MASK)
		return stop_at(vm, in, LM_STOP_FAULT,
		    "an address does not fit in the 25-bit pointer", NULL, base);
	*va = (lm_vaddr_t)sum;
	return true;
}

/*
 * The PDL word `index` words from `base`, which must lie from pdl_origin
 * to sp (section 1). The sum is taken in int64_t; one in that range is a
 * virtual address, since lm_run keeps sp below LM_PAGED_LIMIT.
 */
bool
pdl_address(lm_t *vm, const insn_t *in, lm_vaddr_t base, int64_t index,
    lm_vaddr_t *va)
{
	int64_t a = (int64_t)base + index;

	if (a < (int64_t)vm->pdl_origin)
		return stop_at(vm, in, LM_STOP_FAULT,
		    "a PDL address is below the regular PDL", NULL,
		    a < 0 ? 0 : (uint32_t)a);
	if (a > (int64_t)vm->state.sp)
		return stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a PDL address is above sp (instruction contract Q1)", NULL,
		    (uint32_t)a);
	*va = (lm_vaddr_t)a;
	return true;
}

/* Raw read of a PDL word. */
bool
pdl_read(lm_t *vm, const insn_t *in, lm_vaddr_t base, int64_t index,
    lm_q_t *out)
{
	lm_vaddr_t va;
	lm_mem_status_t status;

	if (!pdl_address(vm, in, base, index, &va))
		return false;
	if ((status = lm_mem_read(va, out)) != LM_MEM_OK)
		return mem_stop(vm, in, status, "a PDL read stopped");
	return true;
}

/* The push of section 6.3: a raw write at sp + 1, bounded by pdl_limit. */
bool
push(lm_t *vm, const insn_t *in, lm_q_t word)
{
	lm_vaddr_t va = vm->state.sp + 1;
	lm_mem_status_t status;

	if (va > vm->pdl_limit)
		return stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a push would pass the regular PDL's limit (state contract D6)",
		    NULL, va);
	if ((status = lm_mem_write(va, word)) != LM_MEM_OK)
		return mem_stop(vm, in, status, "a push stopped");
	vm->state.sp = va;
	return true;
}

bool
pop(lm_t *vm, const insn_t *in, lm_q_t *out)
{
	if (!pdl_read(vm, in, vm->state.sp, 0, out))
		return false;
	vm->state.sp--;
	return true;
}

bool
read_typed(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_access_kind_t kind,
    lm_q_t t_at_trap, lm_q_t *q, lm_vaddr_t *where)
{
	lm_q_t trapped;
	lm_mem_status_t status = lm_mem_read_typed(va, kind, q, where);

	if (status == LM_MEM_OK)
		return true;
	if (status != LM_MEM_TRAP)
		return mem_stop(vm, in, status, "a typed read stopped");
	if (vm->pdl_limit - vm->state.sp < 2)
		return stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "the transport trap's two words would pass the regular PDL's limit (state contract D6)",
		    NULL, vm->state.sp + 1);
	/* A push that succeeds leaves the funnel's report of the trap. */
	trapped = lm_mem_report()->word;
	if (!push(vm, in, lm_q_make(0, LM_DTP_FIX, lm_q_pointer(trapped))) ||
	    !push(vm, in, lm_q_make(0, LM_DTP_FIX, lm_q_data_type(trapped))))
		return false;
	vm->state.t = t_at_trap;
	return mem_stop(vm, in, LM_MEM_TRAP, TRAP_PENDING);
}

/*
 * A typed (TRANSPORT) operand read of va into t, as its typed pointer; a
 * transport trap leaves t_at_trap, what the mode had set before the read.
 */
static bool
read_typed_operand(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t t_at_trap)
{
	lm_q_t q;

	if (!read_typed(vm, in, va, LM_KIND_TRANSPORT, t_at_trap, &q, NULL))
		return false;
	vm->state.t = typed_pointer(q);
	return true;
}

/* Raw read of a PDL operand into t, as its typed pointer. */
static bool
read_pdl_operand(lm_t *vm, const insn_t *in, lm_vaddr_t va)
{
	lm_q_t q;

	if (!pdl_read(vm, in, va, 0, &q))
		return false;
	vm->state.t = typed_pointer(q);
	return true;
}

/* The FEF address (4.1): the pointer of the word at ap plus the index. */
bool
fef_address(lm_t *vm, const insn_t *in, lm_vaddr_t *va)
{
	lm_q_t base;

	return pdl_read(vm, in, vm->state.ap, LM_LP_FEF, &base) &&
	    form_address(vm, in, lm_q_pointer(base), in->op.index, va);
}

/*
 * The LOCAL address (4.3): ap plus the entry state's local block origin
 * plus the offset; it stops while the boot leaves A-LOCALP open (D7).
 */
bool
local_address(lm_t *vm, const insn_t *in, lm_vaddr_t *va)
{
	lm_q_t entry;

	if (!vm->localp_known)
		return stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a LOCAL address before the first frame returns (state contract D7)",
		    NULL, 0);
	if (!pdl_read(vm, in, vm->state.ap, LM_LP_ENTRY_STATE, &entry))
		return false;
	return pdl_address(vm, in, vm->state.ap,
	    (int64_t)LM_FIELD_GET(entry, LP_ENS_MACRO_LOCAL_BLOCK_ORIGIN) +
	    in->op.offset, va);
}

/* The ARG address (4.4): ap + 1 + offset. */
bool
arg_address(lm_t *vm, const insn_t *in, lm_vaddr_t *va)
{
	return pdl_address(vm, in, vm->state.ap,
	    (int64_t)LM_LP_FIRST_ARGUMENT + in->op.offset, va);
}

/*
 * Reads SELF and checks that bits 25-31 are DTP-INSTANCE with CDR code
 * 0; otherwise traps SELF-NOT-INSTANCE with t the word SELF with its
 * pointer zero (4.6, step 2).
 */
static bool
read_self(lm_t *vm, const insn_t *in, lm_q_t *self)
{
	lm_mem_status_t status = lm_mem_read(LM_AVAR_SELF, self);

	if (status != LM_MEM_OK)
		return mem_stop(vm, in, status, "the read of SELF stopped");
	if (lm_q_cdr_code(*self) != 0 || lm_q_data_type(*self) != LM_DTP_INSTANCE) {
		vm->state.t = lm_q_with_pointer(*self, 0);
		return trap(vm, in, "SELF-NOT-INSTANCE", 0);
	}
	return true;
}

/* SELF (4.6): the instance's slot `offset` after its header. */
static bool
fetch_self(lm_t *vm, const insn_t *in)
{
	lm_q_t self;
	lm_vaddr_t va;

	return read_self(vm, in, &self) &&
	    form_address(vm, in, lm_q_pointer(self), 1u + in->op.offset, &va) &&
	    read_typed_operand(vm, in, va, lm_q_with_pointer(self, 0));
}

/*
 * SELF-MAP (4.7): the slot named by element `offset` of the 16-bit
 * SELF-MAPPING-TABLE, whose data starts one word after its pointer, two
 * elements a word, the even one in bits 0-15.
 */
static bool
fetch_self_map(lm_t *vm, const insn_t *in)
{
	uint32_t offset = in->op.offset, slot;
	lm_q_t self, table, pair;
	lm_vaddr_t va;
	lm_mem_status_t status;

	if (!read_self(vm, in, &self))
		return false;
	if ((status = lm_mem_read(LM_AVAR_SELF_MAPPING_TABLE, &table)) != LM_MEM_OK)
		return mem_stop(vm, in, status, "the read of SELF-MAPPING-TABLE stopped");
	if (!form_address(vm, in, lm_q_pointer(table), 1u + (offset >> 1), &va))
		return false;
	if ((status = lm_mem_read(va, &pair)) != LM_MEM_OK)
		return mem_stop(vm, in, status, "the mapping table read stopped");
	slot = (offset & 1u) != 0 ? pair >> 16 : pair & 0xffffu;
	return form_address(vm, in, lm_q_pointer(self), 1u + slot, &va) &&
	    read_typed_operand(vm, in, va, offset >> 1);
}

/*
 * Register 7's undefined offsets and every extended address (4.8, 4.9):
 * the SELF check, then ILLEGAL-INSTRUCTION, t the word SELF with its
 * pointer zero.
 */
static bool
fetch_undefined(lm_t *vm, const insn_t *in)
{
	lm_q_t self;

	if (!read_self(vm, in, &self))
		return false;
	vm->state.t = lm_q_with_pointer(self, 0);
	return trap(vm, in, "ILLEGAL-INSTRUCTION", 0);
}

/* Whether the form carries the source address of section 4. */
static bool
has_address(const lm_op_t *op)
{
	return op->form == LM_FORM_MAIN || op->form == LM_FORM_ND1 ||
	    op->form == LM_FORM_ND2 || op->form == LM_FORM_ND3;
}

/*
 * The address mode the microcode runs: the decoder's for a one-word
 * address, register 7 offset 76 (undefined) for an extended one, whose
 * second halfword the microcode never reads (4.9).
 */
lm_amode_t
run_mode(const lm_op_t *op)
{
	return has_address(op) && op->len == 2 ? LM_AMODE_UNDEFINED :
	    (lm_amode_t)op->mode;
}

/* The operand fetch (section 4): sets t, and pops for PDL-POP. */
bool
fetch_operand(lm_t *vm, const insn_t *in)
{
	lm_vaddr_t va;

	switch (run_mode(&in->op)) {
	case LM_AMODE_FEF:
		return fef_address(vm, in, &va) &&
		    read_typed_operand(vm, in, va, vm->state.t);
	case LM_AMODE_QAQT:
		if (!vm->constants_known)
			return stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "a register-4 operand needs the constants origin (boot contract, S3.1)",
			    NULL, 0);
		return form_address(vm, in, vm->constants_origin, in->op.offset, &va) &&
		    read_typed_operand(vm, in, va, vm->state.t);
	case LM_AMODE_LOCAL:
		return local_address(vm, in, &va) && read_pdl_operand(vm, in, va);
	case LM_AMODE_ARG:
		return arg_address(vm, in, &va) && read_pdl_operand(vm, in, va);
	case LM_AMODE_PDL_POP:
		if (!read_pdl_operand(vm, in, vm->state.sp))
			return false;
		vm->state.sp--;
		return true;
	case LM_AMODE_SELF:
		return fetch_self(vm, in);
	case LM_AMODE_SELF_MAP:
		return fetch_self_map(vm, in);
	case LM_AMODE_UNDEFINED:
		return fetch_undefined(vm, in);
	case LM_AMODE_NONE:
	case LM_AMODE_COUNT:
		break;
	}
	return stop_at(vm, in, LM_STOP_FAULT, "an operand with no address mode",
	    NULL, 0);
}

/*
 * The store of section 5: t to the instruction's address. A FEF slot is
 * a typed write, which keeps the target's CDR code, and leaves t its
 * typed pointer; a LOCAL or ARG slot is a raw write of the whole word.
 */
bool
store_operand(lm_t *vm, const insn_t *in)
{
	lm_vaddr_t va;
	lm_mem_status_t status;

	switch (run_mode(&in->op)) {
	case LM_AMODE_FEF:
		if (!fef_address(vm, in, &va))
			return false;
		if ((status = lm_mem_write_typed(va, LM_KIND_TRANSPORT_WRITE,
		    vm->state.t)) != LM_MEM_OK)
			return mem_stop(vm, in, status, "a FEF store stopped");
		vm->state.t = typed_pointer(vm->state.t);
		return true;
	case LM_AMODE_LOCAL:
		if (!local_address(vm, in, &va))
			return false;
		break;
	case LM_AMODE_ARG:
		if (!arg_address(vm, in, &va))
			return false;
		break;
	case LM_AMODE_QAQT:
		return stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a store to register 4: the microcode traps with no error-table entry (instruction contract U4)",
		    NULL, 0);
	case LM_AMODE_SELF:
	case LM_AMODE_SELF_MAP:
	case LM_AMODE_PDL_POP:
	case LM_AMODE_UNDEFINED:
		return stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a store to register 7: the microcode traps with no error-table entry (instruction contract U4)",
		    NULL, 0);
	case LM_AMODE_NONE:
	case LM_AMODE_COUNT:
	default:
		return stop_at(vm, in, LM_STOP_FAULT,
		    "a store with no address mode", NULL, 0);
	}
	if ((status = lm_mem_write(va, vm->state.t)) != LM_MEM_OK)
		return mem_stop(vm, in, status, "a PDL store stopped");
	return true;
}

/* Destination delivery (section 6) of t. */
bool
deliver(lm_t *vm, const insn_t *in)
{
	switch (in->op.dest) {
	case DEST_IGNORE:
		return true;
	case DEST_PDL:
		return push(vm, in, lm_q_with_cdr_code(typed_pointer(vm->state.t),
		    LM_CDR_NEXT));
	case DEST_RETURN:
		return stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "D-RETURN: the return (S2.7) is not implemented", NULL, 0);
	case DEST_LAST:
		return stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "D-LAST: call activation (S2.7) is not implemented", NULL, 0);
	default:
		return stop_at(vm, in, LM_STOP_FAULT,
		    "a destination code outside 0-3", NULL, in->op.dest);
	}
}

/* QIMOVE MOVE: fetch, no operation, deliver (sections 3, 4, 6). */
static bool
op_move(lm_t *vm, const insn_t *in)
{
	return fetch_operand(vm, in) && deliver(vm, in);
}

/* QIND3 MOVEM: t := the whole word at sp, no pop; store it (section 5). */
static bool
op_movem(lm_t *vm, const insn_t *in)
{
	return pdl_read(vm, in, vm->state.sp, 0, &vm->state.t) &&
	    store_operand(vm, in);
}

/* QIND3 POP: t := the whole word at sp, pop; store it (section 5). */
static bool
op_pop(lm_t *vm, const insn_t *in)
{
	if (!pdl_read(vm, in, vm->state.sp, 0, &vm->state.t))
		return false;
	vm->state.sp--;
	return store_operand(vm, in);
}

typedef bool (*handler_fn_t)(lm_t *vm, const insn_t *in);

typedef struct handler {
	lm_handler_info_t info;
	handler_fn_t      run;
} handler_t;

/*
 * The handlers, by catalog row and the row's encoding
 * (profiles/100/catalog/catalog.json): the form, the opcode, and the
 * sub-opcode or, for MISC, the misc number. The unit tests check each
 * against the generated rows of the catalog.
 */
static const handler_t handlers[] = {
	{{"QIMOVE MOVE", "op_move", LM_FORM_MAIN, 2, -1}, op_move},
	{{"QIND3 MOVEM", "op_movem", LM_FORM_ND3, 11, 6}, op_movem},
	{{"QIND3 POP", "op_pop", LM_FORM_ND3, 11, 7}, op_pop},
	{{"QIBRN BR", "op_br", LM_FORM_BRANCH, 12, 0}, op_br},
	{{"QIBRN BR-NIL", "op_br_nil", LM_FORM_BRANCH, 12, 1}, op_br_nil},
	{{"QIBRN BR-NOT-NIL", "op_br_not_nil", LM_FORM_BRANCH, 12, 2},
	    op_br_not_nil},
	{{"QIBRN BR-NIL-POP", "op_br_nil_pop", LM_FORM_BRANCH, 12, 3},
	    op_br_nil_pop},
	{{"QIBRN BR-NOT-NIL-POP", "op_br_not_nil_pop", LM_FORM_BRANCH, 12, 4},
	    op_br_not_nil_pop},
	{{"QIBRN BR-ATOM", "op_br_atom", LM_FORM_BRANCH, 12, 5}, op_br_atom},
	{{"QIBRN BR-NOT-ATOM", "op_br_not_atom", LM_FORM_BRANCH, 12, 6},
	    op_br_not_atom},
	{{"QIBRN BR-ILL-7", "op_br_ill_7", LM_FORM_BRANCH, 12, 7}, op_br_ill_7},
	{{"QICAR CAR", "op_car", LM_FORM_MAIN, 3, -1}, op_car},
	{{"QICDR CDR", "op_cdr", LM_FORM_MAIN, 4, -1}, op_cdr},
	{{"QICADR CADR", "op_cadr", LM_FORM_MAIN, 5, -1}, op_cadr},
	{{"QICDDR CDDR", "op_cddr", LM_FORM_MAIN, 6, -1}, op_cddr},
	{{"QICDAR CDAR", "op_cdar", LM_FORM_MAIN, 7, -1}, op_cdar},
	{{"QICAAR CAAR", "op_caar", LM_FORM_MAIN, 8, -1}, op_caar},
	{{"QIND2 EQ", "op_eq", LM_FORM_ND2, 10, 3}, op_eq},
	{{"QIND2 SETE-CDR", "op_sete_cdr", LM_FORM_ND2, 10, 4}, op_sete_cdr},
	{{"QIND2 SETE-CDDR", "op_sete_cddr", LM_FORM_ND2, 10, 5}, op_sete_cddr},
	{{"QIND3 SET-NIL", "op_set_nil", LM_FORM_ND3, 11, 3}, op_set_nil},
	{{"QIND3 SET-ZERO", "op_set_zero", LM_FORM_ND3, 11, 4}, op_set_zero},
	{{"QIND3 PUSH-E", "op_push_e", LM_FORM_ND3, 11, 5}, op_push_e},
	{{"QIND4 PUSH-NUMBER", "op_push_number",
	    LM_FORM_ND4, 14, 3}, op_push_number},
	{{"QIND4 PUSH-CDR-STORE-CAR-IF-CONS", "op_push_cdr_store_car_if_cons",
	    LM_FORM_ND4, 14, 6}, op_push_cdr_store_car_if_cons},
	{{"MISC 146", "op_poppdl", LM_FORM_MISC, 13, 146}, op_poppdl},
	{{"MISC 148", "op_poppdl", LM_FORM_MISC, 13, 148}, op_poppdl},
	{{"MISC 153", "op_poppdl", LM_FORM_MISC, 13, 153}, op_poppdl},
	{{"MISC 171", "op_caddr", LM_FORM_MISC, 13, 171}, op_caddr},
	{{"MISC 183", "op_cadddr", LM_FORM_MISC, 13, 183}, op_cadddr},
	{{"MISC 226", "op_not", LM_FORM_MISC, 13, 226}, op_not},
	{{"MISC 227", "op_atom", LM_FORM_MISC, 13, 227}, op_atom},
	{{"MISC 264", "op_memq", LM_FORM_MISC, 13, 264}, op_memq},
	{{"MISC 292", "op_p_data_type", LM_FORM_MISC, 13, 292}, op_p_data_type},
	{{"MISC 343", "op_p_contents_offset",
	    LM_FORM_MISC, 13, 343}, op_p_contents_offset},
	{{"MISC 411", "op_misc_eq", LM_FORM_MISC, 13, 411}, op_misc_eq},
	{{"QIND1 ND1-UNUSED", "op_nd1_unused", LM_FORM_ND1, 9, 0}, op_nd1_unused},
	{{"QIND1 +", "op_add", LM_FORM_ND1, 9, 1}, op_add},
	{{"QIND1 -", "op_sub", LM_FORM_ND1, 9, 2}, op_sub},
	{{"QIND1 *", "op_mul", LM_FORM_ND1, 9, 3}, op_mul},
	{{"QIND1 /", "op_div", LM_FORM_ND1, 9, 4}, op_div},
	{{"QIND1 LOGAND", "op_logand", LM_FORM_ND1, 9, 5}, op_logand},
	{{"QIND1 LOGXOR", "op_logxor", LM_FORM_ND1, 9, 6}, op_logxor},
	{{"QIND1 LOGIOR", "op_logior", LM_FORM_ND1, 9, 7}, op_logior},
	{{"QIND2 =", "op_eql", LM_FORM_ND2, 10, 0}, op_eql},
	{{"QIND2 >", "op_greater", LM_FORM_ND2, 10, 1}, op_greater},
	{{"QIND2 <", "op_less", LM_FORM_ND2, 10, 2}, op_less},
	{{"QIND2 SETE-1+", "op_sete_1plus", LM_FORM_ND2, 10, 6}, op_sete_1plus},
	{{"QIND2 SETE-1-", "op_sete_1minus", LM_FORM_ND2, 10, 7}, op_sete_1minus},
	{{"MISC 205", "op_ldb", LM_FORM_MISC, 13, 205}, op_ldb},
	{{"MISC 206", "op_dpb", LM_FORM_MISC, 13, 206}, op_dpb},
	{{"MISC 213", "op_1plus", LM_FORM_MISC, 13, 213}, op_1plus},
	{{"MISC 214", "op_1minus", LM_FORM_MISC, 13, 214}, op_1minus},
	{{"MISC 217", "op_zerop", LM_FORM_MISC, 13, 217}, op_zerop},
	{{"MISC 236", "op_plusp", LM_FORM_MISC, 13, 236}, op_plusp},
	{{"MISC 237", "op_minusp", LM_FORM_MISC, 13, 237}, op_minusp},
	{{"MISC 265", "op_internal_less", LM_FORM_MISC, 13, 265},
	    op_internal_less},
	{{"MISC 266", "op_internal_greater", LM_FORM_MISC, 13, 266},
	    op_internal_greater},
	{{"MISC 267", "op_internal_eql", LM_FORM_MISC, 13, 267},
	    op_internal_eql},
};

#define HANDLER_COUNT (sizeof(handlers) / sizeof(handlers[0]))

const lm_handler_info_t *
lm_handler_info(size_t i)
{
	return i < HANDLER_COUNT ? &handlers[i].info : NULL;
}

/*
 * Whether the operation runs: a legal encoding; one undefined only in its
 * address (any form with one, ND4 included), on which the microcode traps
 * (4.8, 4.9) or stops on its store (5) inside the operation's own handler;
 * or a branch, whose invalid kind 7 halts in its own handler (11.6).
 */
static bool
runs(const lm_op_t *op)
{
	return op->status == LM_OP_LEGAL || op->form == LM_FORM_BRANCH ||
	    (op->status == LM_OP_UNDEFINED && run_mode(op) == LM_AMODE_UNDEFINED);
}

/* The handler of a decoded instruction, by its row's encoding, or NULL. */
static const handler_t *
find_handler(const lm_op_t *op)
{
	if (!runs(op))
		return NULL;
	for (size_t i = 0; i < HANDLER_COUNT; i++) {
		const lm_handler_info_t *h = &handlers[i].info;

		unsigned sub = op->form == LM_FORM_MISC ? op->misc : op->sub;

		if (op->form == h->form && lm_insn_opcode(op->raw) == h->opcode &&
		    (h->sub < 0 || sub == (unsigned)h->sub))
			return &handlers[i];
	}
	return NULL;
}

/*
 * The FEF reader for lm_fef_open: the funnel's raw read, refusing the
 * direct windows, where a read reaches a device. The status of the last
 * read is left in *ctx.
 */
static int
read_code_word(void *ctx, uint32_t vaddr, lm_q_t *out)
{
	lm_mem_status_t *status = ctx;

	if (vaddr >= LM_PAGED_LIMIT) {
		*status = LM_MEM_OK;
		return 1;
	}
	*status = lm_mem_read(vaddr, out);
	return *status != LM_MEM_OK;
}

/* Opens the running function's FEF unless it is the one already open. */
static bool
open_code(lm_t *vm, const insn_t *in, code_t *code)
{
	lm_mem_status_t status = LM_MEM_OK;
	lm_word_reader_t reader = {read_code_word, &status};
	lm_fef_error_t error;
	lm_fef_t fef;

	if (lm_q_data_type(vm->state.fef) != LM_DTP_FEF_POINTER)
		return stop_at(vm, in, LM_STOP_FAULT,
		    "the running function is not a FEF pointer", NULL, vm->state.fef);
	if (code->open && code->addr == lm_q_pointer(vm->state.fef))
		return true;
	code->open = false;
	error = lm_fef_open(reader, lm_q_pointer(vm->state.fef), &fef);
	if (error == LM_FEF_EREAD && status != LM_MEM_OK)
		return mem_stop(vm, in, status, "reading the running function's FEF stopped");
	if (error != LM_FEF_OK)
		return stop_at(vm, in, LM_STOP_FAULT, lm_fef_strerror(error), NULL,
		    lm_q_pointer(vm->state.fef));
	*code = (code_t){.open = true, .addr = fef.addr,
	    .start_pc = fef.start_pc, .limit_pc = fef.limit_pc};
	return true;
}

/* Why an instruction has no handler. */
static const char *
no_handler_reason(const lm_op_t *op)
{
	switch (op->status) {
	case LM_OP_INVALID:
		return "an invalid encoding: the microcode's dispatch traps (S3)";
	case LM_OP_UNDEFINED:
		return "an encoding the tables define no operation for";
	default:
		return "an operation with no handler";
	}
}

/*
 * One instruction: fetch and decode at fef/pc, advance pc past the first
 * halfword (the CADR's location counter at dispatch, section 2), run the
 * handler. The second halfword of a two-halfword instruction is not
 * fetched here: the microcode never reads an extended address's (4.9),
 * and a long branch reads its own after deciding its test (11.3).
 */
static bool
step(lm_t *vm, code_t *code)
{
	insn_t in = {.pc = vm->state.pc, .code = code};
	const handler_t *h;
	uint16_t word;
	lm_mem_status_t status;

	if (!open_code(vm, &in, code))
		return false;
	if (in.pc < code->start_pc)
		return stop_at(vm, &in, LM_STOP_FAULT, "pc is before the FEF's code",
		    NULL, in.pc);
	if ((status = lm_mem_fetch_code(code->addr, in.pc, code->limit_pc,
	    &word)) != LM_MEM_OK)
		return mem_stop(vm, &in, status, "the code fetch stopped");
	in.op = lm_decode(word, 0);
	if ((h = find_handler(&in.op)) == NULL)
		return stop_at(vm, &in, LM_STOP_UNIMPLEMENTED,
		    no_handler_reason(&in.op), NULL, 0);
	in.row = h->info.row;
	vm->state.pc = in.pc + 1;
	return h->run(vm, &in);
}

/*
 * What every PDL address relies on: the regular PDL inside the paged
 * space (stack addresses are 24-bit, docs/state-contract.md 6.1) and
 * above 0 (its data follows its array header), and the frame pointers in
 * order, pdl_origin <= ap <= ipmark <= sp <= pdl_limit (section 3 of that
 * contract).
 */
static bool
state_valid(lm_t *vm)
{
	const insn_t in = {.pc = vm->state.pc};
	const lm_state_t *s = &vm->state;

	if (vm->pdl_origin == 0 || vm->pdl_limit >= LM_PAGED_LIMIT ||
	    s->ap < vm->pdl_origin || s->ap > s->ipmark || s->ipmark > s->sp ||
	    s->sp > vm->pdl_limit)
		return stop_at(vm, &in, LM_STOP_FAULT,
		    "the PDL bounds or frame pointers are out of range or order",
		    NULL, s->sp);
	return true;
}

lm_run_t
lm_run(lm_t *vm, uint32_t budget)
{
	code_t code = {.open = false};

	vm->state.budget = budget;
	vm->state.stop = (lm_stop_t){.reason = LM_STOP_BUDGET};
	if (!state_valid(vm))
		return vm->state.stop.reason;
	while (vm->state.budget > 0) {
		if (!step(vm, &code))
			return vm->state.stop.reason;
		vm->state.icount++;
		vm->state.budget--;
	}
	return LM_STOP_BUDGET;
}
