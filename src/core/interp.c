/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The T0 interpreter's run loop, operand fetch, stores and destination
 * delivery (docs/instruction-contract.md), and the handlers built on them.
 * Section numbers below are the contract's.
 *
 * Every step returns true to go on and false when it stopped; a stop
 * fills vm->state.stop through lm_t0_stop_at() or lm_t0_mem_stop() and
 * nothing after
 * it runs. A guest trap whose error handler does not exist yet (S3) is
 * such a stop: lm_t0_trap() first leaves the state as the contract defines it
 * at the trap, then stops LM_STOP_UNIMPLEMENTED naming the trap.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/decode.h"
#include "lm/devices.h"
#include "lm/fef.h"
#include "lm/interp.h"
#include "lm/interp_layout.h"
#include "lm/mem.h"
#include "lm/word.h"

#include "interp_internal.h"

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
lm_t0_stop_at(lm_t *vm, const insn_t *in, lm_run_t reason, const char *what,
    const char *trap, uint32_t address)
{
	vm->state.stop = (lm_stop_t){
		.reason = reason, .what = what, .trap = trap, .band = vm->band,
		.fef = in->fef, .pc = in->pc, .op = in->op, .row = in->row,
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
	case LM_MEM_RUNNING_WORD:    /* the CADR runs the halfword it fetched
	                                (state contract 1.1) */
		return LM_STOP_UNIMPLEMENTED;
	case LM_MEM_OK:
	case LM_MEM_GAP:             /* addresses no guest code forms */
	case LM_MEM_BAD_VADDR:
	case LM_MEM_BAD_PADDR:
	case LM_MEM_ABSENT:          /* a frame a partial image lacks; the
	                                report names it */
	case LM_MEM_CODE_BOUND:      /* code run past its FEF */
	case LM_MEM_FORWARD_LIMIT:   /* a resource limit of the runtime */
	case LM_MEM_BAD_ARGUMENT:    /* a runtime bug */
	case LM_MEM_BAD_TABLE:       /* a broken page hash table */
	case LM_MEM_BARRIER:         /* a barrier that failed without its own
	                                report (lm_t0_mem_stop keeps one) */
		break;
	}
	return LM_STOP_FAULT;
}

bool
lm_t0_mem_stop(lm_t *vm, const insn_t *in, lm_mem_status_t status,
    const char *what)
{
	const lm_mem_report_t *r = lm_mem_report();

	if (status == LM_MEM_BARRIER && vm->state.stop.what != NULL)
		return false; /* the barrier filled the stop (lm_t0_write_tested) */
	lm_t0_stop_at(vm, in, mem_reason(status), what,
	    status == LM_MEM_TRAP ? r->name : NULL, r->address);
	vm->state.stop.has_mem = true;
	vm->state.stop.mem = *r;
	return false;
}

bool
lm_t0_trap(lm_t *vm, const insn_t *in, const char *name, uint32_t address)
{
	return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED, TRAP_PENDING, name,
	    address);
}

/* base + disp as a 25-bit pointer; a wider sum stops (section 1). */
bool
lm_t0_form_address(lm_t *vm, const insn_t *in, uint32_t base, uint32_t disp,
    lm_vaddr_t *va)
{
	uint64_t sum = (uint64_t)base + disp;

	if (sum > LM_Q_POINTER_MASK)
		return lm_t0_stop_at(vm, in, LM_STOP_FAULT,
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
lm_t0_pdl_address(lm_t *vm, const insn_t *in, lm_vaddr_t base, int64_t index,
    lm_vaddr_t *va)
{
	int64_t a = (int64_t)base + index;

	if (a < (int64_t)vm->pdl_origin)
		return lm_t0_stop_at(vm, in, LM_STOP_FAULT,
		    "a PDL address is below the regular PDL", NULL,
		    a < 0 ? 0 : (uint32_t)a);
	if (a > (int64_t)vm->state.sp)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a PDL address is above sp (instruction contract Q1)", NULL,
		    (uint32_t)a);
	*va = (lm_vaddr_t)a;
	return true;
}

/* Raw read of a PDL word. */
bool
lm_t0_pdl_read(lm_t *vm, const insn_t *in, lm_vaddr_t base, int64_t index,
    lm_q_t *out)
{
	lm_vaddr_t va;
	lm_mem_status_t status;

	if (!lm_t0_pdl_address(vm, in, base, index, &va))
		return false;
	if ((status = lm_mem_read(va, out)) != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status, "a PDL read stopped");
	return true;
}

/*
 * The push of section 6.3: a raw write at sp + 1, which must be below
 * pdl_limit, the first address past the PDL.
 */
bool
lm_t0_push(lm_t *vm, const insn_t *in, lm_q_t word)
{
	lm_vaddr_t va = vm->state.sp + 1;
	lm_mem_status_t status;

	if (va >= vm->pdl_limit)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a push would pass the regular PDL's limit (state contract D6)",
		    NULL, va);
	if ((status = lm_mem_write(va, word)) != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status, "a push stopped");
	vm->state.sp = va;
	return true;
}

bool
lm_t0_pop(lm_t *vm, const insn_t *in, lm_q_t *out)
{
	if (!lm_t0_pdl_read(vm, in, vm->state.sp, 0, out))
		return false;
	vm->state.sp--;
	return true;
}

bool
lm_t0_read_typed(lm_t *vm, const insn_t *in, lm_vaddr_t va,
    lm_access_kind_t kind,
    lm_q_t t_at_trap, lm_q_t *q, lm_vaddr_t *where)
{
	lm_q_t trapped;
	lm_mem_status_t status = lm_mem_read_typed(va, kind, q, where);

	if (status == LM_MEM_OK)
		return true;
	if (status != LM_MEM_TRAP)
		return lm_t0_mem_stop(vm, in, status, "a typed read stopped");
	if ((uint64_t)vm->state.sp + 2u >= vm->pdl_limit)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "the transport trap's two words would pass the regular PDL's limit (state contract D6)",
		    NULL, vm->state.sp + 1);
	/* A push that succeeds leaves the funnel's report of the trap. */
	trapped = lm_mem_report()->word;
	if (!lm_t0_push(vm, in,
	    lm_q_make(0, LM_DTP_FIX, lm_q_pointer(trapped))) ||
	    !lm_t0_push(vm, in,
	    lm_q_make(0, LM_DTP_FIX, lm_q_data_type(trapped))))
		return false;
	vm->state.t = t_at_trap;
	return lm_t0_mem_stop(vm, in, LM_MEM_TRAP, TRAP_PENDING);
}

bool
lm_t0_read_no_restart(lm_t *vm, const insn_t *in, lm_vaddr_t va,
    lm_access_kind_t kind, const char *what, lm_q_t *q)
{
	lm_mem_status_t status = lm_mem_read_typed(va, kind, q, NULL);

	if (status == LM_MEM_OK)
		return true;
	if (status != LM_MEM_TRAP)
		return lm_t0_mem_stop(vm, in, status, "a typed read stopped");
	/* Not a guest trap: the funnel's report says what trapped. */
	lm_t0_mem_stop(vm, in, status, what);
	vm->state.stop.trap = NULL;
	vm->state.stop.address = va;
	return false;
}

/*
 * A typed (TRANSPORT) operand read of va into t, as its typed pointer; a
 * transport trap leaves t_at_trap, what the mode had set before the read.
 */
static bool
read_typed_operand(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t t_at_trap)
{
	lm_q_t q;

	if (!lm_t0_read_typed(vm, in, va, LM_KIND_TRANSPORT, t_at_trap, &q,
	    NULL))
		return false;
	vm->state.t = typed_pointer(q);
	return true;
}

/* Raw read of a PDL operand into t, as its typed pointer. */
static bool
read_pdl_operand(lm_t *vm, const insn_t *in, lm_vaddr_t va)
{
	lm_q_t q;

	if (!lm_t0_pdl_read(vm, in, va, 0, &q))
		return false;
	vm->state.t = typed_pointer(q);
	return true;
}

/* The FEF address (4.1): the pointer of the word at ap plus the index. */
bool
lm_t0_fef_address(lm_t *vm, const insn_t *in, lm_vaddr_t *va)
{
	lm_q_t base;

	return lm_t0_pdl_read(vm, in, vm->state.ap, LM_LP_FEF, &base) &&
	    lm_t0_form_address(vm, in, lm_q_pointer(base), in->op.index, va);
}

/*
 * The LOCAL address (4.3): ap plus the entry state's local block origin
 * plus the offset; it stops while the boot leaves A-LOCALP open (D7).
 */
bool
lm_t0_local_address(lm_t *vm, const insn_t *in, lm_vaddr_t *va)
{
	lm_q_t entry;

	if (!vm->localp_known)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a LOCAL address before the first frame is entered or returns (state contract D7)",
		    NULL, 0);
	if (!lm_t0_pdl_read(vm, in, vm->state.ap, LM_LP_ENTRY_STATE, &entry))
		return false;
	return lm_t0_pdl_address(vm, in, vm->state.ap,
	    (int64_t)LM_FIELD_GET(entry, LP_ENS_MACRO_LOCAL_BLOCK_ORIGIN) +
	    in->op.offset, va);
}

/* The ARG address (4.4): ap + 1 + offset. */
bool
lm_t0_arg_address(lm_t *vm, const insn_t *in, lm_vaddr_t *va)
{
	return lm_t0_pdl_address(vm, in, vm->state.ap,
	    (int64_t)LM_LP_FIRST_ARGUMENT + in->op.offset, va);
}

/*
 * Sets bit 15 of the frame's entry state (%%LP-ENS-UNSAFE-REST-ARG), as
 * the microcode does when it makes a locative to a LOCAL or ARG slot
 * (QVMALCL, QVMAARG; 12.9, 15.5).
 */
bool
lm_t0_mark_slot_located(lm_t *vm, const insn_t *in)
{
	lm_vaddr_t entry_at;
	lm_q_t entry;
	lm_mem_status_t status;

	if (!lm_t0_pdl_address(vm, in, vm->state.ap, LM_LP_ENTRY_STATE,
	    &entry_at))
		return false;
	if ((status = lm_mem_read(entry_at, &entry)) != LM_MEM_OK ||
	    (status = lm_mem_write(entry_at,
	    entry | LM_LP_ENS_UNSAFE_REST_ARG_MASK)) != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status,
		    "the entry state's update stopped");
	return true;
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
		return lm_t0_mem_stop(vm, in, status,
		    "the read of SELF stopped");
	if (lm_q_cdr_code(*self) != 0 || lm_q_data_type(*self) != LM_DTP_INSTANCE) {
		vm->state.t = lm_q_with_pointer(*self, 0);
		return lm_t0_trap(vm, in, "SELF-NOT-INSTANCE", 0);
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
	    lm_t0_form_address(vm, in, lm_q_pointer(self), 1u + in->op.offset,
	    &va) &&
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
		return lm_t0_mem_stop(vm, in, status,
		    "the read of SELF-MAPPING-TABLE stopped");
	if (!lm_t0_form_address(vm, in, lm_q_pointer(table), 1u + (offset >> 1),
	    &va))
		return false;
	if ((status = lm_mem_read(va, &pair)) != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status,
		    "the mapping table read stopped");
	slot = (offset & 1u) != 0 ? pair >> 16 : pair & 0xffffu;
	return lm_t0_form_address(vm, in, lm_q_pointer(self), 1u + slot, &va) &&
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
	return lm_t0_trap(vm, in, "ILLEGAL-INSTRUCTION", 0);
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
lm_t0_run_mode(const lm_op_t *op)
{
	return has_address(op) && op->len == 2 ? LM_AMODE_UNDEFINED :
	    (lm_amode_t)op->mode;
}

/* The operand fetch (section 4): sets t, and pops for PDL-POP. */
bool
lm_t0_fetch_operand(lm_t *vm, const insn_t *in)
{
	lm_vaddr_t va;

	switch (lm_t0_run_mode(&in->op)) {
	case LM_AMODE_FEF:
		return lm_t0_fef_address(vm, in, &va) &&
		    read_typed_operand(vm, in, va, vm->state.t);
	case LM_AMODE_QAQT:
		if (!vm->constants_known)
			return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "a register-4 operand needs the constants origin (boot contract, S3.1)",
			    NULL, 0);
		return lm_t0_form_address(vm, in, vm->constants_origin, in->op.offset, &va) &&
		    read_typed_operand(vm, in, va, vm->state.t);
	case LM_AMODE_LOCAL:
		return lm_t0_local_address(vm, in, &va) && read_pdl_operand(vm, in, va);
	case LM_AMODE_ARG:
		return lm_t0_arg_address(vm, in, &va) &&
		    read_pdl_operand(vm, in, va);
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
	return lm_t0_stop_at(vm, in, LM_STOP_FAULT,
	    "an operand with no address mode",
	    NULL, 0);
}

/*
 * The store of section 5: t to the instruction's address. A FEF slot is
 * a typed write, which keeps the target's CDR code, and leaves t its
 * typed pointer; a LOCAL or ARG slot is a raw write of the whole word.
 */
bool
lm_t0_store_operand(lm_t *vm, const insn_t *in)
{
	lm_vaddr_t va;
	lm_mem_status_t status;

	switch (lm_t0_run_mode(&in->op)) {
	case LM_AMODE_FEF:
		if (!lm_t0_fef_address(vm, in, &va))
			return false;
		if (!lm_t0_write_typed(vm, in, va, LM_KIND_TRANSPORT_WRITE,
		    vm->state.t, "a FEF store stopped"))
			return false;
		vm->state.t = typed_pointer(vm->state.t);
		return true;
	case LM_AMODE_LOCAL:
		if (!lm_t0_local_address(vm, in, &va))
			return false;
		break;
	case LM_AMODE_ARG:
		if (!lm_t0_arg_address(vm, in, &va))
			return false;
		break;
	case LM_AMODE_QAQT:
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a store to register 4: the microcode traps with no error-table entry (instruction contract U4)",
		    NULL, 0);
	case LM_AMODE_SELF:
	case LM_AMODE_SELF_MAP:
	case LM_AMODE_PDL_POP:
	case LM_AMODE_UNDEFINED:
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a store to register 7: the microcode traps with no error-table entry (instruction contract U4)",
		    NULL, 0);
	case LM_AMODE_NONE:
	case LM_AMODE_COUNT:
	default:
		return lm_t0_stop_at(vm, in, LM_STOP_FAULT,
		    "a store with no address mode", NULL, 0);
	}
	if ((status = lm_mem_write(va, vm->state.t)) != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status, "a PDL store stopped");
	return true;
}

/* Destination delivery (section 6) of t. */
bool
lm_t0_deliver(lm_t *vm, const insn_t *in)
{
	switch (in->op.dest) {
	case DEST_IGNORE:
		return true;
	case DEST_PDL:
		return lm_t0_push(vm, in, lm_q_with_cdr_code(typed_pointer(vm->state.t),
		    LM_CDR_NEXT));
	case DEST_RETURN:
		return lm_t0_return(vm, in);
	case DEST_LAST:
		return lm_t0_push(vm, in, lm_q_with_cdr_code(typed_pointer(vm->state.t),
		    LM_CDR_NIL)) && lm_t0_call_activate(vm, in);
	default:
		return lm_t0_stop_at(vm, in, LM_STOP_FAULT,
		    "a destination code outside 0-3", NULL, in->op.dest);
	}
}

/* QIMOVE MOVE: fetch, no operation, deliver (sections 3, 4, 6). */
static bool
lm_t0_op_move(lm_t *vm, const insn_t *in)
{
	return lm_t0_fetch_operand(vm, in) && lm_t0_deliver(vm, in);
}

/* QIND3 MOVEM: t := the whole word at sp, no pop; store it (section 5). */
static bool
lm_t0_op_movem(lm_t *vm, const insn_t *in)
{
	return lm_t0_pdl_read(vm, in, vm->state.sp, 0, &vm->state.t) &&
	    lm_t0_store_operand(vm, in);
}

/* QIND3 POP: t := the whole word at sp, pop; store it (section 5). */
static bool
lm_t0_op_pop(lm_t *vm, const insn_t *in)
{
	if (!lm_t0_pdl_read(vm, in, vm->state.sp, 0, &vm->state.t))
		return false;
	vm->state.sp--;
	return lm_t0_store_operand(vm, in);
}

typedef bool (*handler_fn_t)(lm_t *vm, const insn_t *in);

typedef struct handler {
	lm_handler_info_t info;
	handler_fn_t      run;
} handler_t;

/*
 * The handlers, by catalog row and the row's encoding
 * (profiles/100/catalog/catalog.json): the form, the opcode, and the
 * sub-opcode or, for MISC, the misc number (bits 4-6 of it for an old
 * AREFI misc form, below 128: misc_arefi_row). The unit tests check each
 * against the generated rows of the catalog. HANDLER names the function
 * once, for both the report and the call.
 */
#define HANDLER(row, fn, form, opcode, sub_or_misc) \
	{{(row), #fn, (form), (opcode), (sub_or_misc)}, fn}

static const handler_t handlers[] = {
	HANDLER("QIMOVE MOVE", lm_t0_op_move, LM_FORM_MAIN, 2, -1),
	HANDLER("QIND3 MOVEM", lm_t0_op_movem, LM_FORM_ND3, 11, 6),
	HANDLER("QIND3 POP", lm_t0_op_pop, LM_FORM_ND3, 11, 7),
	HANDLER("QICALL CALL", lm_t0_op_call, LM_FORM_MAIN, 0, -1),
	HANDLER("QICAL0 CALL0", lm_t0_op_call0, LM_FORM_MAIN, 1, -1),
	HANDLER("QIBRN BR", lm_t0_op_br, LM_FORM_BRANCH, 12, 0),
	HANDLER("QIBRN BR-NIL", lm_t0_op_br_nil, LM_FORM_BRANCH, 12, 1),
	HANDLER("QIBRN BR-NOT-NIL", lm_t0_op_br_not_nil,
	    LM_FORM_BRANCH, 12, 2),
	HANDLER("QIBRN BR-NIL-POP", lm_t0_op_br_nil_pop,
	    LM_FORM_BRANCH, 12, 3),
	HANDLER("QIBRN BR-NOT-NIL-POP", lm_t0_op_br_not_nil_pop,
	    LM_FORM_BRANCH, 12, 4),
	HANDLER("QIBRN BR-ATOM", lm_t0_op_br_atom, LM_FORM_BRANCH, 12, 5),
	HANDLER("QIBRN BR-NOT-ATOM", lm_t0_op_br_not_atom,
	    LM_FORM_BRANCH, 12, 6),
	HANDLER("QIBRN BR-ILL-7", lm_t0_op_br_ill_7, LM_FORM_BRANCH, 12, 7),
	HANDLER("QICAR CAR", lm_t0_op_car, LM_FORM_MAIN, 3, -1),
	HANDLER("QICDR CDR", lm_t0_op_cdr, LM_FORM_MAIN, 4, -1),
	HANDLER("QICADR CADR", lm_t0_op_cadr, LM_FORM_MAIN, 5, -1),
	HANDLER("QICDDR CDDR", lm_t0_op_cddr, LM_FORM_MAIN, 6, -1),
	HANDLER("QICDAR CDAR", lm_t0_op_cdar, LM_FORM_MAIN, 7, -1),
	HANDLER("QICAAR CAAR", lm_t0_op_caar, LM_FORM_MAIN, 8, -1),
	HANDLER("QIND2 EQ", lm_t0_op_eq, LM_FORM_ND2, 10, 3),
	HANDLER("QIND2 SETE-CDR", lm_t0_op_sete_cdr, LM_FORM_ND2, 10, 4),
	HANDLER("QIND2 SETE-CDDR", lm_t0_op_sete_cddr, LM_FORM_ND2, 10, 5),
	HANDLER("QIND3 SET-NIL", lm_t0_op_set_nil, LM_FORM_ND3, 11, 3),
	HANDLER("QIND3 SET-ZERO", lm_t0_op_set_zero, LM_FORM_ND3, 11, 4),
	HANDLER("QIND3 PUSH-E", lm_t0_op_push_e, LM_FORM_ND3, 11, 5),
	HANDLER("QIND4 PUSH-NUMBER", lm_t0_op_push_number, LM_FORM_ND4, 14, 3),
	HANDLER("QIND4 MAKE-STACK-CLOSURE", lm_t0_op_make_stack_closure,
	    LM_FORM_ND4, 14, 2),
	HANDLER("MISC 192", lm_t0_op_load_from_higher_context, LM_FORM_MISC, 13,
	    192),
	HANDLER("MISC 193", lm_t0_op_locate_in_higher_context, LM_FORM_MISC, 13,
	    193),
	HANDLER("MISC 194", lm_t0_op_store_in_higher_context, LM_FORM_MISC, 13,
	    194),
	HANDLER("QIND4 PUSH-CDR-STORE-CAR-IF-CONS",
	    lm_t0_op_push_cdr_store_car_if_cons, LM_FORM_ND4, 14, 6),
	HANDLER("MISC 146", lm_t0_op_poppdl, LM_FORM_MISC, 13, 146),
	HANDLER("MISC 148", lm_t0_op_poppdl, LM_FORM_MISC, 13, 148),
	HANDLER("MISC 153", lm_t0_op_poppdl, LM_FORM_MISC, 13, 153),
	HANDLER("MISC 171", lm_t0_op_caddr, LM_FORM_MISC, 13, 171),
	HANDLER("MISC 183", lm_t0_op_cadddr, LM_FORM_MISC, 13, 183),
	HANDLER("MISC 226", lm_t0_op_not, LM_FORM_MISC, 13, 226),
	HANDLER("MISC 227", lm_t0_op_atom, LM_FORM_MISC, 13, 227),
	HANDLER("MISC 264", lm_t0_op_memq, LM_FORM_MISC, 13, 264),
	HANDLER("MISC 292", lm_t0_op_p_data_type, LM_FORM_MISC, 13, 292),
	HANDLER("MISC 343", lm_t0_op_p_contents_offset, LM_FORM_MISC, 13, 343),
	HANDLER("MISC 411", lm_t0_op_misc_eq, LM_FORM_MISC, 13, 411),
	HANDLER("MISC 438", lm_t0_op_disk_op, LM_FORM_MISC, 13, 438),
	HANDLER("MISC 441", lm_t0_op_beep, LM_FORM_MISC, 13, 441),
	HANDLER("MISC 200", lm_t0_op_make_pointer, LM_FORM_MISC, 13, 200),
	HANDLER("MISC 244", lm_t0_op_ncons, LM_FORM_MISC, 13, 244),
	HANDLER("MISC 245", lm_t0_op_ncons_in_area, LM_FORM_MISC, 13, 245),
	HANDLER("MISC 246", lm_t0_op_cons, LM_FORM_MISC, 13, 246),
	HANDLER("MISC 247", lm_t0_op_cons_in_area, LM_FORM_MISC, 13, 247),
	HANDLER("MISC 248", lm_t0_op_xcons, LM_FORM_MISC, 13, 248),
	HANDLER("MISC 249", lm_t0_op_xcons_in_area, LM_FORM_MISC, 13, 249),
	HANDLER("MISC 285", lm_t0_op_make_list, LM_FORM_MISC, 13, 285),
	HANDLER("MISC 286", lm_t0_op_list_function, LM_FORM_MISC, 13, 286),
	HANDLER("MISC 287", lm_t0_op_list_function, LM_FORM_MISC, 13, 287),
	HANDLER("MISC 288", lm_t0_op_list_function, LM_FORM_MISC, 13, 288),
	HANDLER("MISC 289", lm_t0_op_list_function, LM_FORM_MISC, 13, 289),
	HANDLER("MISC 342", lm_t0_op_gc_cons_work, LM_FORM_MISC, 13, 342),
	HANDLER("MISC 357", lm_t0_op_gc_scav_reset, LM_FORM_MISC, 13, 357),
	HANDLER("MISC 397", lm_t0_op_allocate_and_initialize,
	    LM_FORM_MISC, 13, 397),
	HANDLER("MISC 398", lm_t0_op_allocate_and_initialize_array,
	    LM_FORM_MISC, 13, 398),
	HANDLER("MISC 399", lm_t0_op_make_pointer_offset,
	    LM_FORM_MISC, 13, 399),
	HANDLER("MISC 436", lm_t0_op_make_region, LM_FORM_MISC, 13, 436),
	HANDLER("MISC 431", lm_t0_op_page_status, LM_FORM_MISC, 13, 431),
	HANDLER("MISC 401", lm_t0_op_change_page_status, LM_FORM_MISC, 13, 401),
	HANDLER("MISC 363", lm_t0_op_compute_page_hash, LM_FORM_MISC, 13, 363),
	HANDLER("MISC 402", lm_t0_op_create_physical_page, LM_FORM_MISC, 13, 402),
	HANDLER("MISC 403", lm_t0_op_delete_physical_page, LM_FORM_MISC, 13, 403),
	HANDLER("MISC 444", lm_t0_op_findcore, LM_FORM_MISC, 13, 444),
	HANDLER("MISC 445", lm_t0_op_page_in, LM_FORM_MISC, 13, 445),
	HANDLER("MISC 439", lm_t0_op_physical_address, LM_FORM_MISC, 13, 439),
	HANDLER("MISC 294", lm_t0_op_page_trace, LM_FORM_MISC, 13, 294),
	HANDLER("MISC 368", lm_t0_op_chaos_wakeup, LM_FORM_MISC, 13, 368),
	HANDLER("QIND3 BIND-OBSOLETE?", lm_t0_op_bind_obsolete,
	    LM_FORM_ND3, 11, 0),
	HANDLER("QIND3 BIND-NIL", lm_t0_op_bind_nil, LM_FORM_ND3, 11, 1),
	HANDLER("QIND3 BIND-POP", lm_t0_op_bind_pop, LM_FORM_ND3, 11, 2),
	HANDLER("MISC 128", lm_t0_op_unbind, LM_FORM_MISC, 13, 128),
	HANDLER("MISC 129", lm_t0_op_unbind, LM_FORM_MISC, 13, 129),
	HANDLER("MISC 130", lm_t0_op_unbind, LM_FORM_MISC, 13, 130),
	HANDLER("MISC 131", lm_t0_op_unbind, LM_FORM_MISC, 13, 131),
	HANDLER("MISC 132", lm_t0_op_unbind, LM_FORM_MISC, 13, 132),
	HANDLER("MISC 133", lm_t0_op_unbind, LM_FORM_MISC, 13, 133),
	HANDLER("MISC 134", lm_t0_op_unbind, LM_FORM_MISC, 13, 134),
	HANDLER("MISC 135", lm_t0_op_unbind, LM_FORM_MISC, 13, 135),
	HANDLER("MISC 136", lm_t0_op_unbind, LM_FORM_MISC, 13, 136),
	HANDLER("MISC 137", lm_t0_op_unbind, LM_FORM_MISC, 13, 137),
	HANDLER("MISC 138", lm_t0_op_unbind, LM_FORM_MISC, 13, 138),
	HANDLER("MISC 139", lm_t0_op_unbind, LM_FORM_MISC, 13, 139),
	HANDLER("MISC 140", lm_t0_op_unbind, LM_FORM_MISC, 13, 140),
	HANDLER("MISC 141", lm_t0_op_unbind, LM_FORM_MISC, 13, 141),
	HANDLER("MISC 142", lm_t0_op_unbind, LM_FORM_MISC, 13, 142),
	HANDLER("MISC 143", lm_t0_op_unbind, LM_FORM_MISC, 13, 143),
	HANDLER("MISC 261", lm_t0_op_unbind_to_index_under_n,
	    LM_FORM_MISC, 13, 261),
	HANDLER("MISC 262", lm_t0_op_misc_bind, LM_FORM_MISC, 13, 262),
	HANDLER("MISC 420", lm_t0_op_special_pdl_index, LM_FORM_MISC, 13, 420),
	HANDLER("MISC 421", lm_t0_op_unbind_to_index, LM_FORM_MISC, 13, 421),
	HANDLER("MISC 422", lm_t0_op_unbind_to_index_move,
	    LM_FORM_MISC, 13, 422),
	HANDLER("QIND1 ND1-UNUSED", lm_t0_op_nd1_unused, LM_FORM_ND1, 9, 0),
	HANDLER("QIND1 +", lm_t0_op_add, LM_FORM_ND1, 9, 1),
	HANDLER("QIND1 -", lm_t0_op_sub, LM_FORM_ND1, 9, 2),
	HANDLER("QIND1 *", lm_t0_op_mul, LM_FORM_ND1, 9, 3),
	HANDLER("QIND1 /", lm_t0_op_div, LM_FORM_ND1, 9, 4),
	HANDLER("QIND1 LOGAND", lm_t0_op_logand, LM_FORM_ND1, 9, 5),
	HANDLER("QIND1 LOGXOR", lm_t0_op_logxor, LM_FORM_ND1, 9, 6),
	HANDLER("QIND1 LOGIOR", lm_t0_op_logior, LM_FORM_ND1, 9, 7),
	HANDLER("QIND2 =", lm_t0_op_eql, LM_FORM_ND2, 10, 0),
	HANDLER("QIND2 >", lm_t0_op_greater, LM_FORM_ND2, 10, 1),
	HANDLER("QIND2 <", lm_t0_op_less, LM_FORM_ND2, 10, 2),
	HANDLER("QIND2 SETE-1+", lm_t0_op_sete_1plus, LM_FORM_ND2, 10, 6),
	HANDLER("QIND2 SETE-1-", lm_t0_op_sete_1minus, LM_FORM_ND2, 10, 7),
	HANDLER("MISC 205", lm_t0_op_ldb, LM_FORM_MISC, 13, 205),
	HANDLER("MISC 206", lm_t0_op_dpb, LM_FORM_MISC, 13, 206),
	HANDLER("MISC 213", lm_t0_op_1plus, LM_FORM_MISC, 13, 213),
	HANDLER("MISC 214", lm_t0_op_1minus, LM_FORM_MISC, 13, 214),
	HANDLER("MISC 217", lm_t0_op_zerop, LM_FORM_MISC, 13, 217),
	HANDLER("MISC 236", lm_t0_op_plusp, LM_FORM_MISC, 13, 236),
	HANDLER("MISC 237", lm_t0_op_minusp, LM_FORM_MISC, 13, 237),
	HANDLER("MISC 265", lm_t0_op_internal_less,
	    LM_FORM_MISC, 13, 265),
	HANDLER("MISC 266", lm_t0_op_internal_greater,
	    LM_FORM_MISC, 13, 266),
	HANDLER("MISC 267", lm_t0_op_internal_eql,
	    LM_FORM_MISC, 13, 267),
	HANDLER("MISC 168", lm_t0_op_caaar, LM_FORM_MISC, 13, 168),
	HANDLER("MISC 169", lm_t0_op_caadr, LM_FORM_MISC, 13, 169),
	HANDLER("MISC 170", lm_t0_op_cadar, LM_FORM_MISC, 13, 170),
	HANDLER("MISC 172", lm_t0_op_cdaar, LM_FORM_MISC, 13, 172),
	HANDLER("MISC 173", lm_t0_op_cdadr, LM_FORM_MISC, 13, 173),
	HANDLER("MISC 174", lm_t0_op_cddar, LM_FORM_MISC, 13, 174),
	HANDLER("MISC 175", lm_t0_op_cdddr, LM_FORM_MISC, 13, 175),
	HANDLER("MISC 195", lm_t0_op_data_type, LM_FORM_MISC, 13, 195),
	HANDLER("MISC 212", lm_t0_op_length, LM_FORM_MISC, 13, 212),
	HANDLER("MISC 239", lm_t0_op_minus, LM_FORM_MISC, 13, 239),
	HANDLER("MISC 370", lm_t0_op_max, LM_FORM_MISC, 13, 370),
	HANDLER("MISC 371", lm_t0_op_min, LM_FORM_MISC, 13, 371),
	HANDLER("MISC 377", lm_t0_op_symbolp, LM_FORM_MISC, 13, 377),
	HANDLER("MISC 407", lm_t0_op_abs, LM_FORM_MISC, 13, 407),
	HANDLER("MISC 273", lm_t0_op_m_plus, LM_FORM_MISC, 13, 273),
	HANDLER("MISC 274", lm_t0_op_m_dif, LM_FORM_MISC, 13, 274),
	HANDLER("MISC 275", lm_t0_op_m_times, LM_FORM_MISC, 13, 275),
	HANDLER("MISC 276", lm_t0_op_m_quo, LM_FORM_MISC, 13, 276),
	HANDLER("MISC 329", lm_t0_op_xeql, LM_FORM_MISC, 13, 329),
	HANDLER("MISC 228", lm_t0_op_oddp, LM_FORM_MISC, 13, 228),
	HANDLER("MISC 229", lm_t0_op_evenp, LM_FORM_MISC, 13, 229),
	HANDLER("MISC 396", lm_t0_op_haulong, LM_FORM_MISC, 13, 396),
	HANDLER("MISC 423", lm_t0_op_fix, LM_FORM_MISC, 13, 423),
	HANDLER("MISC 199", lm_t0_op_internal_float, LM_FORM_MISC, 13, 199),
	HANDLER("MISC 425", lm_t0_op_small_float, LM_FORM_MISC, 13, 425),
	HANDLER("MISC 299", lm_t0_op_float_exponent, LM_FORM_MISC, 13, 299),
	HANDLER("MISC 300", lm_t0_op_float_fraction, LM_FORM_MISC, 13, 300),
	HANDLER("MISC 301", lm_t0_op_scale_float, LM_FORM_MISC, 13, 301),
	HANDLER("MISC 305", lm_t0_op_ratio_div, LM_FORM_MISC, 13, 305),
	HANDLER("MISC 541", lm_t0_op_ratio_cons, LM_FORM_MISC, 13, 541),
	HANDLER("MISC 330", lm_t0_op_ar_1, LM_FORM_MISC, 13, 330),
	HANDLER("MISC 528", lm_t0_op_common_lisp_ar_1, LM_FORM_MISC, 13, 528),
	HANDLER("MISC 280", lm_t0_op_array_leader, LM_FORM_MISC, 13, 280),
	HANDLER("MISC 485", lm_t0_op_set_array_leader, LM_FORM_MISC, 13, 485),
	HANDLER("MISC 336", lm_t0_op_instance_ref, LM_FORM_MISC, 13, 336),
	HANDLER("MISC 486", lm_t0_op_set_instance_ref, LM_FORM_MISC, 13, 486),
	HANDLER("MISC 331", lm_t0_op_ar_2, LM_FORM_MISC, 13, 331),
	HANDLER("MISC 332", lm_t0_op_ar_3, LM_FORM_MISC, 13, 332),
	HANDLER("MISC 480", lm_t0_op_set_ar_1, LM_FORM_MISC, 13, 480),
	HANDLER("MISC 481", lm_t0_op_set_ar_2, LM_FORM_MISC, 13, 481),
	HANDLER("MISC 482", lm_t0_op_set_ar_3, LM_FORM_MISC, 13, 482),
	HANDLER("MISC 333", lm_t0_op_as_1, LM_FORM_MISC, 13, 333),
	HANDLER("MISC 334", lm_t0_op_as_2, LM_FORM_MISC, 13, 334),
	HANDLER("MISC 335", lm_t0_op_as_3, LM_FORM_MISC, 13, 335),
	HANDLER("MISC AS-1", lm_t0_op_old_arefi_as_1, LM_FORM_MISC, 13, 4),
	HANDLER("AREFI-NEW AR-1", lm_t0_op_arefi_ar_1, LM_FORM_AREFI, 16, 0),
	HANDLER("AREFI-NEW ARRAY-LEADER", lm_t0_op_arefi_array_leader,
	    LM_FORM_AREFI, 16, 1),
	HANDLER("AREFI-NEW %INSTANCE-REF", lm_t0_op_arefi_instance_ref,
	    LM_FORM_AREFI, 16, 2),
	HANDLER("AREFI-NEW COMMON-LISP-AR-1", lm_t0_op_arefi_common_lisp_ar_1,
	    LM_FORM_AREFI, 16, 3),
	HANDLER("AREFI-NEW SET-AR-1", lm_t0_op_arefi_set_ar_1,
	    LM_FORM_AREFI, 16, 4),
	HANDLER("AREFI-NEW SET-ARRAY-LEADER", lm_t0_op_arefi_set_array_leader,
	    LM_FORM_AREFI, 16, 5),
	HANDLER("AREFI-NEW SET-%INSTANCE-REF", lm_t0_op_arefi_set_instance_ref,
	    LM_FORM_AREFI, 16, 6),
	HANDLER("MISC 238", lm_t0_op_rem, LM_FORM_MISC, 13, 238),
	HANDLER("MISC 277", lm_t0_op_m_logand, LM_FORM_MISC, 13, 277),
	HANDLER("MISC 278", lm_t0_op_m_logxor, LM_FORM_MISC, 13, 278),
	HANDLER("MISC 279", lm_t0_op_m_logior, LM_FORM_MISC, 13, 279),
	HANDLER("MISC 232", lm_t0_op_lsh, LM_FORM_MISC, 13, 232),
	HANDLER("MISC 446", lm_t0_op_ash, LM_FORM_MISC, 13, 446),
	HANDLER("MISC 234", lm_t0_op_boole, LM_FORM_MISC, 13, 234),
	HANDLER("MISC 203", lm_t0_op_logldb, LM_FORM_MISC, 13, 203),
	HANDLER("MISC 204", lm_t0_op_logdpb, LM_FORM_MISC, 13, 204),
	HANDLER("MISC 221", lm_t0_op_equal, LM_FORM_MISC, 13, 221),
	HANDLER("MISC 466", lm_t0_op_equalp, LM_FORM_MISC, 13, 466),
	HANDLER("QIND4 PUSH-CDR-IF-CAR-EQUAL", lm_t0_op_push_cdr_if_car_equal,
	    LM_FORM_ND4, 14, 5),
	HANDLER("MISC 270", lm_t0_op_string_equal, LM_FORM_MISC, 13, 270),
	HANDLER("MISC 268", lm_t0_op_internal_char_equal, LM_FORM_MISC, 13, 268),
	HANDLER("MISC 350", lm_t0_op_assure_pdl_room, LM_FORM_MISC, 13, 350),
	HANDLER("MISC 447", lm_t0_op_make_explicit_stack_list,
	    LM_FORM_MISC, 13, 447),
	HANDLER("MISC 467", lm_t0_op_make_explicit_stack_list_star,
	    LM_FORM_MISC, 13, 467),
	HANDLER("MISC 201", lm_t0_op_spread, LM_FORM_MISC, 13, 201),
	HANDLER("MISC 419", lm_t0_op_shrink_pdl_save_top, LM_FORM_MISC, 13, 419),
	HANDLER("MISC 215", lm_t0_op_rplaca, LM_FORM_MISC, 13, 215),
	HANDLER("MISC 216", lm_t0_op_rplacd, LM_FORM_MISC, 13, 216),
	HANDLER("MISC 468", lm_t0_op_setcar, LM_FORM_MISC, 13, 468),
	HANDLER("MISC 469", lm_t0_op_setcdr, LM_FORM_MISC, 13, 469),
	HANDLER("MISC 241", lm_t0_op_value_cell_location,
	    LM_FORM_MISC, 13, 241),
	HANDLER("MISC 536", lm_t0_op_package_cell_location,
	    LM_FORM_MISC, 13, 536),
	HANDLER("MISC 380", lm_t0_op_fboundp, LM_FORM_MISC, 13, 380),
	HANDLER("MISC 235", lm_t0_op_numberp, LM_FORM_MISC, 13, 235),
	HANDLER("MISC 512", lm_t0_op_fixnump, LM_FORM_MISC, 13, 512),
	HANDLER("MISC 381", lm_t0_op_stringp, LM_FORM_MISC, 13, 381),
	HANDLER("MISC 361", lm_t0_op_array_length, LM_FORM_MISC, 13, 361),
	HANDLER("MISC 510", lm_t0_op_named_structure_p,
	    LM_FORM_MISC, 13, 510),
	HANDLER("MISC 210", lm_t0_op_assq, LM_FORM_MISC, 13, 210),
	HANDLER("MISC 408", lm_t0_op_pointer_difference,
	    LM_FORM_MISC, 13, 408),
	HANDLER("MISC 314", lm_t0_op_p_ldb, LM_FORM_MISC, 13, 314),
	HANDLER("MISC 315", lm_t0_op_p_dpb, LM_FORM_MISC, 13, 315),
	HANDLER("MISC 208", lm_t0_op_internal_get_2, LM_FORM_MISC, 13, 208),
	HANDLER("MISC 530", lm_t0_op_internal_get_3, LM_FORM_MISC, 13, 530),
	HANDLER("MISC 470", lm_t0_op_get_location_or_nil, LM_FORM_MISC, 13, 470),
	HANDLER("MISC 209", lm_t0_op_getl, LM_FORM_MISC, 13, 209),
	HANDLER("MISC 272", lm_t0_op_nthcdr, LM_FORM_MISC, 13, 272),
	HANDLER("MISC 271", lm_t0_op_nth, LM_FORM_MISC, 13, 271),
	HANDLER("MISC 520", lm_t0_op_nthcdr_safe, LM_FORM_MISC, 13, 520),
	HANDLER("MISC 521", lm_t0_op_nth_safe, LM_FORM_MISC, 13, 521),
	HANDLER("MISC 385", lm_t0_op_ap_1, LM_FORM_MISC, 13, 385),
	HANDLER("MISC 511", lm_t0_op_typep_structure_or_flavor,
	    LM_FORM_MISC, 13, 511),
	HANDLER("MISC 448", lm_t0_op_draw_char, LM_FORM_MISC, 13, 448),
	HANDLER("MISC 449", lm_t0_op_draw_rectangle, LM_FORM_MISC, 13, 449),
	HANDLER("MISC 347", lm_t0_op_open_call_block, LM_FORM_MISC, 13, 347),
	HANDLER("MISC 349", lm_t0_op_activate_open_call_block,
	    LM_FORM_MISC, 13, 349),
	HANDLER("MISC 254", lm_t0_op_call_mult_value, LM_FORM_MISC, 13, 254),
	HANDLER("MISC 255", lm_t0_op_call0_mult_value, LM_FORM_MISC, 13, 255),
	HANDLER("MISC 256", lm_t0_op_return_2, LM_FORM_MISC, 13, 256),
	HANDLER("MISC 257", lm_t0_op_return_3, LM_FORM_MISC, 13, 257),
	HANDLER("MISC 258", lm_t0_op_return_n, LM_FORM_MISC, 13, 258),
	HANDLER("MISC 259", lm_t0_op_return_next_value, LM_FORM_MISC, 13, 259),
	HANDLER("MISC 494", lm_t0_op_return_n_keep_control,
	    LM_FORM_MISC, 13, 494),
	HANDLER("MISC 355", lm_t0_op_call_mult_value_list, LM_FORM_MISC, 13, 355),
	HANDLER("MISC 356", lm_t0_op_call0_mult_value_list,
	    LM_FORM_MISC, 13, 356),
	HANDLER("MISC 302", lm_t0_op_catch_open, LM_FORM_MISC, 13, 302),
	HANDLER("MISC 303", lm_t0_op_catch_open_mv, LM_FORM_MISC, 13, 303),
	HANDLER("MISC 309", lm_t0_op_catch_open_mv_list, LM_FORM_MISC, 13, 309),
	HANDLER("MISC 310", lm_t0_op_catch, LM_FORM_MISC, 13, 310),
	HANDLER("MISC 260", lm_t0_op_return_list, LM_FORM_MISC, 13, 260),
	HANDLER("MISC 495", lm_t0_op_return_spread_keep_control,
	    LM_FORM_MISC, 13, 495),
	HANDLER("MISC 415", lm_t0_op_xbus_read, LM_FORM_MISC, 13, 415),
	HANDLER("MISC 416", lm_t0_op_xbus_write, LM_FORM_MISC, 13, 416),
	HANDLER("MISC 365", lm_t0_op_unibus_read, LM_FORM_MISC, 13, 365),
	HANDLER("MISC 366", lm_t0_op_unibus_write, LM_FORM_MISC, 13, 366),
	HANDLER("MISC 388", lm_t0_op_ap_leader, LM_FORM_MISC, 13, 388),
	HANDLER("MISC 525", lm_t0_op_indicators_value, LM_FORM_MISC, 13, 525),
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
	    (op->status == LM_OP_UNDEFINED && lm_t0_run_mode(op) == LM_AMODE_UNDEFINED);
}

/* The handler of a decoded instruction, by its row's encoding, or NULL. */
static const handler_t *
find_handler(const lm_op_t *op)
{
	unsigned opcode = lm_insn_opcode(op->raw);
	unsigned sub_or_misc = op->form == LM_FORM_MISC ?
	    (op->misc < MISC_AREFI_BELOW ? misc_arefi_row(op) : op->misc) :
	    op->form == LM_FORM_AREFI ? arefi_row(op) : op->sub;

	if (!runs(op))
		return NULL;
	for (size_t i = 0; i < HANDLER_COUNT; i++) {
		const lm_handler_info_t *h = &handlers[i].info;

		if (op->form == h->form && opcode == h->opcode &&
		    (h->sub_or_misc < 0 || sub_or_misc == (unsigned)h->sub_or_misc))
			return &handlers[i];
	}
	return NULL;
}

/* A MISC instruction's opcode field, as the handler table's MISC rows. */
#define MISC_OPCODE 13u

/*
 * MISC n with destination dest, decoded as the run loop decodes it: the
 * destination at bits 14-15, the opcode at 9-13, n (below 512) at 0-8.
 */
static lm_op_t
misc_op(unsigned n, unsigned dest)
{
	return lm_decode((uint16_t)((dest << 14) | (MISC_OPCODE << 9) | n), 0);
}

bool
lm_t0_misc_row(unsigned n)
{
	return n >= MISC_AREFI_BELOW && n < MISC_APPLY_BELOW &&
	    misc_op(n, DEST_IGNORE).status == LM_OP_LEGAL;
}

/*
 * The misc rows callable as functions (callee contract 3 step 9, 17), by
 * number. A row joins once its handler has been read to pop its fixed
 * arguments, set t and deliver once through lm_t0_deliver as its last step, with no
 * operand, rest argument, activation, call block or extra push: CADDR,
 * CADDDR, NOT, ATOM, NCONS, CONS, XCONS and EQ. Every other row is not
 * callable and stops. *CATCH (310) joins with its rest argument, its count
 * given by popped_counts.
 */
static const uint16_t callable_misc[] = {
	171, 183, 226, 227, 244, 246, 248, 310, 411,
};

/*
 * The callable rows whose handler pops a count other than the misc
 * table's fixed arguments, the count it must be called with: *CATCH,
 * (tag &rest body) in the table, pops the tag and the value (nonlocal
 * contract 5).
 */
static const struct {
	uint16_t n;
	uint8_t  k;
} popped_counts[] = {
	{ 310, 2 },
};

/* The argument count misc row n, callable, is run with. */
static unsigned
popped_count(unsigned n, const lm_misc_info_t *info)
{
	for (size_t i = 0; i < sizeof(popped_counts) / sizeof(popped_counts[0]);
	    i++)
		if (popped_counts[i].n == n)
			return popped_counts[i].k;
	return info->arguments;
}

static bool
misc_callable(unsigned n)
{
	for (size_t i = 0; i < sizeof(callable_misc) / sizeof(callable_misc[0]);
	    i++)
		if (callable_misc[i] == n)
			return true;
	return false;
}

bool
lm_t0_misc_apply(lm_t *vm, const insn_t *in, unsigned n, uint32_t k,
    unsigned dest)
{
	const lm_misc_info_t *info = lm_misc_info(n);
	insn_t misc = *in;
	const handler_t *h;

	if (!lm_t0_misc_row(n) || !misc_callable(n) || info == NULL)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a misc row not marked callable as a function (callee contract 17, interp.c callable_misc); the address is the number",
		    NULL, n);
	misc.op = misc_op(n, dest);
	if (popped_count(n, info) != k)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "the misc's argument count differs from the count its args-info allowed (callee contract 3 step 9); the address is the count",
		    NULL, k);
	if ((h = find_handler(&misc.op)) == NULL)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a misc with no handler, run as a function; the address is the number",
		    NULL, n);
	misc.row = h->info.row;
	return h->run(vm, &misc);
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

/* The stop for an lm_fef_open or lm_fef_open_code error on the FEF fn. */
static bool
fef_stop(lm_t *vm, const insn_t *in, lm_q_t fn, lm_fef_error_t error,
    lm_mem_status_t status)
{
	if (error == LM_FEF_EREAD && status != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status, "reading a FEF stopped");
	return lm_t0_stop_at(vm, in, LM_STOP_FAULT, lm_fef_strerror(error), NULL,
	    lm_q_pointer(fn));
}

bool
lm_t0_fef_open(lm_t *vm, const insn_t *in, lm_q_t fn, lm_fef_t *fef)
{
	lm_mem_status_t status = LM_MEM_OK;
	lm_word_reader_t reader = {read_code_word, &status};
	lm_fef_error_t error = lm_fef_open(reader, lm_q_pointer(fn), fef);

	return error == LM_FEF_OK || fef_stop(vm, in, fn, error, status);
}

/*
 * The running function's code bounds, read from its FEF for every
 * instruction (lm_fef_open_code): nothing is cached, so they hold whatever
 * a store into the FEF or a return did before this instruction, and a run
 * split anywhere reads the same bounds as one that is not.
 */
static bool
open_code(lm_t *vm, const insn_t *in, code_t *code)
{
	lm_mem_status_t status = LM_MEM_OK;
	lm_word_reader_t reader = {read_code_word, &status};
	lm_fef_error_t error;
	lm_fef_t fef;

	if (lm_q_data_type(vm->state.fef) != LM_DTP_FEF_POINTER)
		return lm_t0_stop_at(vm, in, LM_STOP_FAULT,
		    "the running function is not a FEF pointer", NULL, vm->state.fef);
	error = lm_fef_open_code(reader, lm_q_pointer(vm->state.fef), &fef);
	if (error != LM_FEF_OK)
		return fef_stop(vm, in, vm->state.fef, error, status);
	*code = (code_t){.addr = fef.addr, .start_pc = fef.start_pc,
	    .limit_pc = fef.limit_pc};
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
 * and a long branch reads its own after deciding its test (11.3). While
 * an instruction from a word's first halfword runs, the funnel refuses a
 * store into that word (lm_mem_guard_fetched_word).
 */
static bool
step(lm_t *vm)
{
	code_t code;
	insn_t in = {.fef = vm->state.fef, .pc = vm->state.pc, .code = &code};
	const handler_t *h;
	uint16_t word;
	lm_mem_status_t status;
	bool ran;

	if (!open_code(vm, &in, &code))
		return false;
	if (in.pc < code.start_pc)
		return lm_t0_stop_at(vm, &in, LM_STOP_FAULT, "pc is before the FEF's code",
		    NULL, in.pc);
	if ((status = lm_mem_fetch_code(code.addr, in.pc, code.limit_pc,
	    &word)) != LM_MEM_OK)
		return lm_t0_mem_stop(vm, &in, status,
		    "the code fetch stopped");
	in.op = lm_decode(word, 0);
	if ((h = find_handler(&in.op)) == NULL)
		return lm_t0_stop_at(vm, &in, LM_STOP_UNIMPLEMENTED,
		    no_handler_reason(&in.op), NULL, 0);
	in.row = h->info.row;
	vm->state.pc = in.pc + 1;
	lm_mem_guard_fetched_word(in.pc % LM_FEF_HALFWORDS_PER_WORD == 0);
	/* The continuations the instruction leaves pending are part of it. */
	ran = h->run(vm, &in) && lm_t0_run_tokens(vm, &in);
	lm_mem_guard_fetched_word(false);
	return ran;
}

/*
 * What every PDL address relies on, with the exclusive high limits of
 * docs/state-contract.md section 3: the regular PDL inside the paged
 * space (stack addresses are 24-bit, that contract's 6.1) and above 0
 * (its data follows its array header), and the frame pointers in order,
 * pdl_origin <= ap <= ipmark <= sp < pdl_limit. The special PDL likewise:
 * its origin above 0, origin <= soft limit <= array end <= LM_PAGED_LIMIT,
 * and sb from one below the origin (empty) to below the array's end, not
 * the soft limit, which a trap lets sb pass (stack-group contract 11); so
 * a bind, which writes below the soft limit, and an unbind, which reads
 * from the origin up, address only the paged space (instruction contract
 * 15.2).
 */
static bool
state_valid(lm_t *vm)
{
	const insn_t in = {.fef = vm->state.fef, .pc = vm->state.pc};
	const lm_state_t *s = &vm->state;

	if (vm->pdl_origin == 0 || vm->pdl_limit > LM_PAGED_LIMIT ||
	    s->ap < vm->pdl_origin || s->ap > s->ipmark || s->ipmark > s->sp ||
	    s->sp >= vm->pdl_limit)
		return lm_t0_stop_at(vm, &in, LM_STOP_FAULT,
		    "the PDL bounds or frame pointers are out of range or order",
		    NULL, s->sp);
	if (vm->special_pdl_origin == 0 ||
	    vm->special_pdl_origin > vm->special_pdl_limit ||
	    vm->special_pdl_limit > vm->special_pdl_end ||
	    vm->special_pdl_end > LM_PAGED_LIMIT ||
	    s->sb < vm->special_pdl_origin - 1 || s->sb >= vm->special_pdl_end)
		return lm_t0_stop_at(vm, &in, LM_STOP_FAULT,
		    "the special PDL's bounds or sb are out of range or order",
		    NULL, s->sb);
	return true;
}

/*
 * The log's due events (docs/device-contract.md section 4), in log order
 * while the next one is due and deliverable: at most one key, and a key
 * or `chaos` event the device cannot take ends the delivery, so later
 * events wait behind it; an event no device takes stops the run. Each
 * delivery counts its event, and a second `chaos` event waits for the
 * receive buffer the first filled, so a boundary delivers at most a key
 * and a packet. A run resumed at a boundary delivers nothing there and
 * only stops again on an event no device takes.
 */
static bool
deliver_events(lm_t *vm, const insn_t *in, bool resumed)
{
	lm_state_t *s = &vm->state;
	bool key_taken = false;
	lm_event_t ev;

	while (vm->events != NULL &&
	    vm->events->next(vm->events->ctx, s->events_delivered, &ev) &&
	    ev.count <= s->icount) {
		lm_delivery_t d;

		if (ev.kind == LM_EVENT_OTHER)
			return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED, ev.what,
			    NULL, s->pc);
		if (resumed || (ev.kind == LM_EVENT_KEY && key_taken))
			return true;
		key_taken = key_taken || ev.kind == LM_EVENT_KEY;
		d = ev.kind == LM_EVENT_KEY ? lm_kbd_deliver(vm, in, ev.code) :
		    lm_chaos_receive(vm, in, ev.words, ev.nwords);
		if (d != LM_DELIVERY_DONE)
			return d == LM_DELIVERY_WAITS;
	}
	return true;
}

/*
 * Delivers what is due at the current boundary (docs/lockstep.md 4,
 * docs/device-contract.md section 4), in order. With deterministic time
 * (next_tick nonzero exactly then, the state image reader's rule): the
 * 60 Hz tick once vtime reaches next_tick; an armed interval timer, which
 * only a loaded state can hold (its write stops), stops the run once
 * vtime reaches timer_due; then the log's due events (deliver_events). A
 * log is replayed only with deterministic time, which its caller checks.
 * Then, with or without deterministic time, the Chaosnet interrupt
 * service once if its request holds (13.4).
 *
 * A state at a boundary is after that boundary's deliveries, so a run
 * that resumes there (`resumed`) delivers nothing and only stops again on
 * what stopped it: a tick still due (its handling stopped), a due timer
 * or a due event no device takes. A key or `chaos` event due there
 * waited, or its delivery stopped; either way it is tried again at the
 * next boundary, and the Chaosnet service runs again at the next boundary
 * too. So no boundary delivers twice, however the run is sliced.
 */
static bool
deliver_due(lm_t *vm, const insn_t *in, bool resumed)
{
	lm_state_t *s = &vm->state;

	if (s->next_tick != 0) {
		if (s->vtime >= s->next_tick && resumed)
			return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "the 60 Hz tick is due: its handling stopped at this "
			    "boundary", NULL, s->pc);
		if (s->vtime >= s->next_tick && !lm_devices_tick(vm, in))
			return false;
		if (s->timer_due != 0 && s->vtime >= s->timer_due)
			return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "the interval timer is due and no timer device takes it",
			    NULL, s->pc);
		if (!deliver_events(vm, in, resumed))
			return false;
	}
	return resumed || !lm_chaos_request(vm) || lm_chaos_service(vm, in);
}

/*
 * Whether the run may go on from the current boundary: what is due is
 * delivered (deliver_due), and then a requested sequence break, from a
 * loaded state, an unbind's reinstatement (instruction contract 15.6) or
 * a delivery, is taken at the boundary (state contract D8), with or
 * without deterministic time; with no delivery of it (plan S3.8) it stops
 * the run there.
 */
static bool
nothing_due(lm_t *vm, bool resumed)
{
	const insn_t in = {.fef = vm->state.fef, .pc = vm->state.pc};

	if (!deliver_due(vm, &in, resumed))
		return false;
	if (vm->state.sb_request)
		return lm_t0_stop_at(vm, &in, LM_STOP_UNIMPLEMENTED,
		    "a sequence break is requested and nothing delivers it (S3.8)",
		    NULL, vm->state.pc);
	return true;
}

/*
 * Time at the boundary an instruction has just reached: deterministic
 * time advances by one microsecond (clock reads, which also advance it,
 * are the clock device's), then what is due there is delivered.
 */
static bool
advance_time(lm_t *vm)
{
	if (vm->state.next_tick != 0)
		vm->state.vtime++;
	return nothing_due(vm, false);
}

/*
 * The fetch a boundary follows (docs/lockstep.md 3). The CADR fetches an
 * instruction's word before it dispatches it, so lm_run reads the word
 * holding the halfword at fef/pc through the funnel before it returns at
 * a boundary: a page the word misses is brought in by the pager there,
 * and the boundary record finds the word resident. The CADR's fetch
 * checks no bound, so neither does this one (limit UINT32_MAX); step()
 * checks the FEF's and fetches the word again, normally a hit, and its
 * fetch is the one whose word runs. A fetch that stops stops at the
 * boundary, the instruction before it counted.
 */
static bool
fetch_at_boundary(lm_t *vm)
{
	insn_t in = {.fef = vm->state.fef, .pc = vm->state.pc};
	uint16_t word;
	lm_mem_status_t status;

	status = lm_mem_fetch_code(lm_q_pointer(in.fef), in.pc, UINT32_MAX,
	    &word);
	return status == LM_MEM_OK ||
	    lm_t0_mem_stop(vm, &in, status, "the code fetch stopped");
}

lm_run_t
lm_run(lm_t *vm, uint32_t budget)
{
	vm->state.budget = budget;
	vm->state.stop = (lm_stop_t){.reason = LM_STOP_BUDGET};
	vm->ntokens = 0;
	vm->activating = false;
	vm->activation = 0;
	/* A run resumed at a boundary with something due stops again there. */
	if (!state_valid(vm) || (budget > 0 && !nothing_due(vm, true)))
		return vm->state.stop.reason;
	while (vm->state.budget > 0) {
		if (!step(vm))
			return vm->state.stop.reason;
		vm->state.icount++;
		vm->state.budget--;
		if (!advance_time(vm) || !fetch_at_boundary(vm))
			return vm->state.stop.reason;
	}
	return LM_STOP_BUDGET;
}
