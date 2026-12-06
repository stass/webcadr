/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * T1's emitter (docs/design-ucode-compiler.md 4, 5, 6): the control store
 * cut into blocks, each block one function whose steps follow `step()`
 * from a quiet state, and the module that holds them.
 *
 * A section, and a function body inside the code section, is assembled in
 * its own writer and appended with its length, so no byte is patched and
 * every byte below a writer's length has been written (6.4). Functions are
 * written in address order.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifdef LM_T1_SEEDED
#include <unistd.h> /* getpid, for MODULE_HOLDS_PROCESS_ID */
#endif

#include "emit.h"

enum {
	SECTION_CUSTOM = 0,
	SECTION_TYPE = 1,
	SECTION_IMPORT = 2,
	SECTION_FUNCTION = 3,
	SECTION_ELEMENT = 9,
	SECTION_CODE = 10,
};
enum {
	IMPORT_TABLE = 0x01,
	IMPORT_MEMORY = 0x02,
	LIMITS_MIN = 0x00,
};

#define WORDS LM_CADR_CONTROL_STORE_WORDS
#define ADDRESS_MASK (WORDS - 1u)

static const uint8_t magic_and_version[8] = { 0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00 };

/* Operations (5.2) */

/* An operation's row of the interface table: the values it takes, in order, and what it yields. */
typedef struct operation {
	const char *name;
	uint8_t arguments[3]; /* LM_T1_VALUE_*, or 0 for a parameter passed zero */
	uint8_t yields;       /* LM_T1_YIELDS_* */
} operation_t;

#define OPERATION_ROW(name, index, a1, a2, a3, yields) [index] = { #name, { a1, a2, a3 }, yields },
static const operation_t operations[LM_T1_OPERATIONS] = { LM_T1_OPERATION_ROWS(OPERATION_ROW) };
#undef OPERATION_ROW

/*
 * The local that holds a step's value. The generator admits no other
 * code in a row (tools/lib/lm/t1_abi.rb), and a row's codes are
 * constants, so the default is unreachable.
 */
static uint32_t
value_local(uint8_t value)
{
	switch (value) {
	case LM_T1_VALUE_M:
		return LOCAL_M;
	case LM_T1_VALUE_A:
		return LOCAL_A;
	case LM_T1_VALUE_RESULT:
	default:
		return LOCAL_RESULT;
	}
}

/* Loads a working-values member an operation yields into its local. */
static void
put_yield(writer_t *w, field_t member, uint32_t local)
{
	put_load(w, member, 0);
	put_local(w, OP_LOCAL_SET, local);
}

/*
 * The routine that emits an operation call and its status test (5.2,
 * 5.3): from the operation's row, the working values' address, the local
 * of each value the row names in order and a zero for each parameter left
 * over; then entry `op` of the vector whose address the working values
 * hold, and a call_indirect of the operation type. The status is ORed
 * into LOCAL_STATUS; a FAULT returns FAULT at once, and an EXIT stays in
 * LOCAL_STATUS for the end of the instruction. Last, the locals the row
 * says the operation yields are loaded from the working values. op is
 * below LM_T1_OPERATIONS, which every caller ensures. Returns op's bit,
 * for the report.
 */
static uint8_t
put_operation_call(writer_t *w, uint32_t op)
{
	const operation_t *row = &operations[op];

	put_local(w, OP_LOCAL_GET, LOCAL_WORKING);
	for (size_t i = 0; i < 3; i++) {
		size_t k = LM_T1_SEED(ARGUMENTS_EXCHANGED) && i < 2 && row->arguments[1] != 0 ? 1 - i : i;

		if (row->arguments[k] != 0)
			put_local(w, OP_LOCAL_GET, value_local(row->arguments[k]));
		else
			put_i32_const(w, 0);
	}
	put_load(w, WORKING_FIELD(OPS), 0);
	put(w, OP_I32_LOAD);
	put_u32(w, ALIGN_I32);
	put_u32(w, op * LM_T1_OP_ENTRY_BYTES);
	put(w, OP_CALL_INDIRECT);
	put_u32(w, LM_T1_TYPE_OPERATION);
	put(w, 0x00); /* table 0 */

	put_local(w, OP_LOCAL_GET, LOCAL_STATUS);
	put(w, OP_I32_OR);
	put_local(w, OP_LOCAL_TEE, LOCAL_STATUS);
	put_i32_const(w, LM_T1_STATUS_FAULT);
	put(w, OP_I32_AND);
	if (LM_T1_SEED(STATUS_TEST_OMITTED) && op == LM_T1_OP_WRITE_DESTINATION) {
		put(w, OP_DROP);
	} else {
		put(w, OP_IF);
		put(w, BLOCK_EMPTY);
		put_i32_const(w, LM_T1_SEED(FAULT_AS_EXIT) ? LM_T1_STATUS_EXIT : LM_T1_STATUS_FAULT);
		put(w, OP_RETURN);
		put(w, OP_END);
	}

	switch (row->yields) {
	case LM_T1_YIELDS_SOURCES:
		put_yield(w, LM_T1_SEED(YIELD_FROM_NEIGHBOUR) ? WORKING_FIELD(A_VALUE) : WORKING_FIELD(M_VALUE), LOCAL_M);
		put_yield(w, WORKING_FIELD(A_VALUE), LOCAL_A);
		break;
	case LM_T1_YIELDS_RESULT:
		put_yield(w, WORKING_FIELD(RESULT), LOCAL_RESULT);
		break;
	default: /* LM_T1_YIELDS_NOTHING */
		break;
	}
	return (uint8_t)(1u << op);
}

/* Blocks (4.2) */

#ifdef LM_T1_SEEDED
/* WORD_OF_FIRST_STEP's word: the first step's of the block being emitted. */
static uint64_t seed_first_word;
/* DISPATCH_TARGET_AT_BUILD's dispatch memory (lm_aot_options_t). */
static const uint32_t *seed_dmem;
#else
#define seed_first_word UINT64_C(0)
#endif

typedef struct block {
	uint32_t first;
	uint32_t count; /* 1 to LM_T1_BLOCK_STEPS */
} block_t;

/* The control store cut into blocks, and the function in each address's slot. */
typedef struct plan {
	uint64_t words[WORDS];
	block_t blocks[WORDS];
	uint32_t block_count;
	uint16_t slot[WORDS]; /* the address's block, or block_count, the declining function */
	bool inline_forms;
	lm_aot_report_t *report;
} plan_t;

_Static_assert(WORDS <= UINT16_MAX, "a slot's function index fits 16 bits");

static bool
is_dispatch(uint64_t word)
{
	return lm_cadr_decode(word).opcode == LM_CADR_CLASS_DISPATCH;
}

/*
 * Rules 2 and 4 of the cut: a word after which its block ends. A DISPATCH
 * is a block of its own; a word with the POPJ bit, or a JUMP whose
 * condition is always true, cannot fall through.
 */
static bool
ends_block(uint64_t word)
{
	const lm_cadr_fields_t f = lm_cadr_decode(word);
	bool always_jumps = f.opcode == LM_CADR_CLASS_JUMP && f.jump_test_kind &&
	                    f.jump_test == LM_CADR_JCOND_JUMP_ALWAYS && !f.jump_invert;

	return f.opcode == LM_CADR_CLASS_DISPATCH || f.popj || always_jumps;
}

/*
 * One forward scan (4.2): a block is a maximal run of compiled words, at
 * most LM_T1_BLOCK_STEPS, that ends after a word of ends_block() and at
 * address 16,383, and that a DISPATCH can only start.
 */
static void
cut(plan_t *p)
{
	uint32_t address = 0;

	p->block_count = 0;
	while (address < WORDS) {
		block_t *b;
		bool ends;

		if (!lm_aot_compiled(p->words[address])) {
			address++;
			continue;
		}
		b = &p->blocks[p->block_count++];
		*b = (block_t){ .first = address };
		do {
			ends = ends_block(p->words[address]);
			address++;
			b->count++;
		} while (!ends && address < WORDS && b->count < LM_T1_BLOCK_STEPS &&
		    lm_aot_compiled(p->words[address]) &&
		    (!is_dispatch(p->words[address]) || LM_T1_SEED(DISPATCH_MID_BLOCK)));
	}
	for (address = 0; address < WORDS; address++)
		p->slot[address] = (uint16_t)p->block_count;
	for (uint32_t i = 0; i < p->block_count; i++)
		for (uint32_t k = 0; k < p->blocks[i].count; k++)
			p->slot[p->blocks[i].first + k] = (uint16_t)i;
}

/* A step (5.1) and the tail (4.4) */

/*
 * The state a step starts in. A block's own step starts quiet: its unpc is
 * its address plus one and it executes its word. A tail starts in the
 * state its block's transfer left (4.4): unpc is the target where that is
 * a constant, after a JUMP's branch or call, and is loaded after a return
 * or a DISPATCH; the step is inhibited where the transfer's N bit is set,
 * and may be after a DISPATCH, whose N bit is in dispatch memory.
 */
typedef enum { EXECUTES, INHIBITED, MAY_BE_INHIBITED } inhibit_t;
typedef struct start {
	bool unpc_loaded; /* else unpc is the constant below */
	uint32_t unpc;
	inhibit_t inhibit;
} start_t;

/*
 * Where a step is emitted: as a block's own step, whose transfer is
 * followed by its tail, or as a tail, whose own transfer ends the block,
 * since there is no tail of a tail.
 */
typedef enum { OWN_STEP, TAIL } position_t;

static start_t
quiet_start(uint32_t address)
{
	return (start_t){ .unpc = address + 1u, .inhibit = EXECUTES };
}

static void
put_store_constant(writer_t *w, field_t field, uint32_t value)
{
	put_base(w, field);
	put_i32_const(w, value);
	put_store(w, field, 0);
}

/* Returns the instruction's status. */
static void
put_return_status(writer_t *w)
{
	put_local(w, OP_LOCAL_GET, LOCAL_STATUS);
	put(w, OP_RETURN);
}

/* Returns EXIT when an operation of the instruction asked for it (5.3). */
static void
put_exit_test(writer_t *w)
{
	put_local(w, OP_LOCAL_GET, LOCAL_STATUS);
	put(w, OP_IF);
	put(w, BLOCK_EMPTY);
	put_i32_const(w, LM_T1_STATUS_EXIT);
	put(w, OP_RETURN);
	put(w, OP_END);
}

/* Pushes field's value plus addend, modulo 16,384. */
static void
put_address_of(writer_t *w, field_t field, uint32_t addend)
{
	put_load(w, field, 0);
	if (addend != 0) {
		put_i32_const(w, addend);
		put(w, OP_I32_ADD);
	}
	put_i32_const(w, ADDRESS_MASK);
	put(w, OP_I32_AND);
}

/*
 * Rule 3, in T0's order: upc gets unpc and unpc moves on one, both modulo
 * 16,384, and OPC slot 0 gets the step's address. From a quiet state the
 * first two are upc = address + 1 and unpc = address + 2.
 */
static void
put_advance(writer_t *w, uint32_t address, start_t start)
{
	const field_t upc = MACHINE_FIELD(UPC), unpc = MACHINE_FIELD(UNPC);

	if (start.unpc_loaded) {
		put_base(w, upc);
		put_address_of(w, unpc, 0);
		put_store(w, upc, 0);
		put_base(w, unpc);
		put_address_of(w, unpc, 1);
		put_store(w, unpc, 0);
	} else {
		if (!LM_T1_SEED(STORE_UPC_OMITTED))
			put_store_constant(w, upc, start.unpc & ADDRESS_MASK);
		if (!LM_T1_SEED(STORE_UNPC_OMITTED))
			put_store_constant(w, unpc, (start.unpc + 1u) & ADDRESS_MASK);
	}
	if (!LM_T1_SEED(STORE_OPC_OMITTED))
		put_store_constant(w, MACHINE_FIELD(OPC0), address);
}

/* Rule 5: if md_due is nonzero, decrement it, and at zero move md_word to MD and clear it. */
static void
put_md_delivery(writer_t *w)
{
	const field_t due = MACHINE_FIELD(MD_DUE), word = MACHINE_FIELD(MD_WORD), md = MACHINE_FIELD(MD);

	put_load(w, due, 0);
	put(w, OP_IF);
	put(w, BLOCK_EMPTY);
	put_base(w, due);
	put_load(w, due, 0);
	put_i32_const(w, 1);
	put(w, OP_I32_SUB);
	put_store(w, due, 0);
	put_load(w, due, 0);
	put(w, OP_I32_EQZ);
	put(w, OP_IF);
	put(w, BLOCK_EMPTY);
	put_base(w, md);
	put_load(w, word, 0);
	put_store(w, md, 0);
	put_store_constant(w, word, 0);
	put(w, OP_END);
	put(w, OP_END);
}

/* Rule 11. */
static void
put_count(writer_t *w)
{
	const field_t steps = MACHINE_FIELD(STEPS);

	if (LM_T1_SEED(STORE_COUNT_OMITTED))
		return;
	put_base(w, steps);
	put_load(w, steps, 0);
	put_i64_const(w, 1);
	put(w, OP_I64_ADD);
	put_store(w, steps, 0);
}

static uint8_t put_step(writer_t *w, const plan_t *p, uint32_t address, start_t start, position_t position);

/*
 * The tail (4.4): the step at the next address, address 0 after 16,383,
 * from the state the transfer left. It is not emitted when that word is
 * declined or a DISPATCH, which T0 executes after the run loop's tests,
 * unless a constant N inhibits it, so that it executes no word. What it
 * calls is not reported: an address's entry is its own step's.
 */
static void
put_tail(writer_t *w, const plan_t *p, uint32_t address, start_t next)
{
	uint32_t at = (address + 1u) & ADDRESS_MASK;
	uint64_t word = p->words[at];

	if (next.inhibit == INHIBITED ||
	    (lm_aot_compiled(word) && (!is_dispatch(word) || LM_T1_SEED(DISPATCH_AS_TAIL))))
		(void)put_step(w, p, at, next, TAIL);
}

/*
 * The end of an instruction that made a transfer (4.4, 5.3): rule 11; in
 * a block's own step, EXIT if an operation asked for it, else the tail
 * from the state next; then the status is returned. A tail's transfer
 * returns after rule 11.
 */
static void
put_transferred(writer_t *w, const plan_t *p, uint32_t address, position_t position, start_t next)
{
	put_count(w);
	if (position == OWN_STEP) {
		put_exit_test(w);
		put_tail(w, p, address, next);
	}
	put_return_status(w);
}

/*
 * The states the three kinds of transfer leave, as jump(), call(),
 * transfer_return() and dispatch() leave them (4.4, 5.5). A taken JUMP's
 * branch or call sets unpc to the word's target, its return to the
 * address it pops, and each inhibits for the word's N bit. A POPJ's
 * return never inhibits. A DISPATCH's target and N bit are dispatch
 * memory's, read at run time.
 */
static start_t
after_jump(const lm_cadr_fields_t *f)
{
	return (start_t){ .unpc_loaded = f->jump_transfer == LM_CADR_XFER_RETURN &&
	                                 !LM_T1_SEED(TAIL_CONSTANT_UNPC_AFTER_RETURN),
	    .unpc = f->jump_new_pc, .inhibit = f->jump_n ? INHIBITED : EXECUTES };
}

static const start_t after_popj = { .unpc_loaded = true, .inhibit = EXECUTES };
static const start_t after_dispatch = { .unpc_loaded = true, .inhibit = MAY_BE_INHIBITED };

/*
 * Rules 6 and 7 for an executed word, in the order of `execute()` (5.5):
 * each part is the inline form where a row covers it and the operation
 * otherwise. Each transfer ends the instruction in put_transferred, which
 * returns; *calls gets the operations called, a bit each. Returns whether
 * the step can fall through to its rule 11.
 */
static bool
put_execute(writer_t *w, const plan_t *p, uint32_t address, position_t position, uint8_t *calls)
{
	const lm_cadr_fields_t f = lm_cadr_decode(p->words[address]);

	if (LM_T1_SEED(REGISTER_STORED_BEFORE_FAULT) && f.dest_functional == LM_CADR_DEST_VMA_START_READ)
		put_store_constant(w, MACHINE_FIELD(MD), 0);
	if (!(p->inline_forms && put_form_sources(w, &f)))
		*calls |= put_operation_call(w, LM_T1_OP_READ_SOURCES);
	switch (f.opcode) {
	case LM_CADR_CLASS_DISPATCH:
		/* The operation makes the transfer, the POPJ the dispatch left and the stream advance. */
		*calls |= put_operation_call(w, LM_T1_OP_DISPATCH);
#ifdef LM_T1_SEEDED
		if (LM_T1_SEED(DISPATCH_TARGET_AT_BUILD) && seed_dmem != NULL)
			put_store_constant(w, MACHINE_FIELD(UNPC), seed_dmem[f.dispatch_address] & ADDRESS_MASK);
#endif
		if (LM_T1_SEED(DISPATCH_EMITS_POPJ) && f.popj)
			*calls |= put_operation_call(w, LM_T1_OP_RETURN);
		put_transferred(w, p, address, position, after_dispatch);
		return false;
	case LM_CADR_CLASS_JUMP:
		/* A taken JUMP cancels its POPJ bit: its path returns before the POPJ below. */
		*calls |= put_operation_call(w, LM_T1_OP_JUMP_CONDITION);
		put_local(w, OP_LOCAL_GET, LOCAL_RESULT);
		put(w, OP_IF);
		put(w, BLOCK_EMPTY);
		*calls |= put_operation_call(w, LM_T1_OP_JUMP_TRANSFER);
		put_transferred(w, p, address, position, after_jump(&f));
		put(w, OP_END);
		break;
	default: /* LM_CADR_CLASS_ALU, LM_CADR_CLASS_BYTE */
		if (!(p->inline_forms && put_form_compute(w, &f)))
			*calls |= put_operation_call(w, f.opcode == LM_CADR_CLASS_ALU ? LM_T1_OP_ALU : LM_T1_OP_BYTE);
		if (!(p->inline_forms && put_form_destination(w, &f)))
			*calls |= put_operation_call(w, LM_T1_OP_WRITE_DESTINATION);
		break;
	}
	if (f.popj) {
		if (LM_T1_SEED(EXIT_BEFORE_POPJ))
			put_exit_test(w);
		*calls |= put_operation_call(w, LM_T1_OP_RETURN);
		put_transferred(w, p, address, position, after_popj);
		return false;
	}
	return true;
}

/*
 * The step at address from start (5.1, 4.4). An inhibited step clears
 * inhibit and executes nothing, and is counted. Returns the operations
 * the step calls, a bit each, not its tail's.
 */
static uint8_t
put_step(writer_t *w, const plan_t *p, uint32_t address, start_t start, position_t position)
{
	const uint64_t word = p->words[address];
	const field_t word_field = WORKING_FIELD(WORD), inhibit = MACHINE_FIELD(INHIBIT);
	uint8_t calls = 0;
	bool falls = true;

	/* Rule 1: the executing address and the word, which a stop report reads and every operation decodes. */
	if (!LM_T1_SEED(STORE_PC_OMITTED))
		put_store_constant(w, WORKING_FIELD(PC), address);
	if (!LM_T1_SEED(STORE_WORD_OMITTED)) {
		put_base(w, word_field);
		put_i64_const(w, LM_T1_SEED(WORD_OF_FIRST_STEP) ? seed_first_word : word);
		put_store(w, word_field, 0);
	}

	put_advance(w, address, start);
	if (!(LM_T1_SEED(TAIL_MD_UNDELIVERED) && position == TAIL))
		put_md_delivery(w);

	switch (LM_T1_SEED(INHIBITED_TAIL_EXECUTES) && start.inhibit == INHIBITED ? EXECUTES : start.inhibit) {
	case INHIBITED:
		put_store_constant(w, inhibit, 0);
		break;
	case MAY_BE_INHIBITED:
		put_load(w, inhibit, 0);
		put(w, OP_IF);
		put(w, BLOCK_EMPTY);
		put_store_constant(w, inhibit, 0);
		put(w, OP_ELSE);
		/* A transfer in this branch counts and returns; one that falls through is counted below. */
		(void)put_execute(w, p, address, position, &calls);
		put(w, OP_END);
		break;
	case EXECUTES:
		falls = put_execute(w, p, address, position, &calls);
		break;
	}
	if (falls)
		put_count(w);
	return calls;
}

/*
 * Every function body's start but the declining function's: its locals
 * (emit.h), and LOCAL_MACHINE loaded, so that no body reaches a machine
 * field from an unset address.
 */
static void
put_prologue(writer_t *body)
{
	put_u32(body, 2); /* two runs of locals */
	put_u32(body, LOCAL_EXACT - LOCAL_STATUS);
	put(body, TYPE_I32);
	put_u32(body, 1);
	put(body, TYPE_I64);
	put_machine_local(body);
}

/*
 * A block's function (4.3): a br_table on upc minus the block's first
 * address enters at the step for that address; one outside the block
 * returns CONTINUE having done nothing. A step that does not transfer
 * falls into the next. After a step that called an operation the
 * instruction's status is tested, and an EXIT returns at the end of that
 * instruction (5.3). The last step returns the status, as the block ends
 * there.
 *
 * The entry is a ladder of count + 1 nested empty blocks around the
 * br_table: label i branches to the end of the i-th innermost block,
 * where step i's code begins, and the default, label count, to the end
 * of the outermost, past the last step's return. The function's arg is
 * the plan; its report, when there is one, gets each step's calls.
 */
static void
put_block_body(writer_t *body, uint32_t index, const void *arg)
{
	const plan_t *p = arg;
	const block_t b = p->blocks[index];

	put_prologue(body);
#ifdef LM_T1_SEEDED
	seed_first_word = p->words[b.first];
#endif
	for (uint32_t i = 0; i <= b.count; i++) {
		put(body, OP_BLOCK);
		put(body, BLOCK_EMPTY);
	}
	put_load(body, MACHINE_FIELD(UPC), 0);
	put_i32_const(body, b.first);
	put(body, OP_I32_SUB);
	put(body, OP_BR_TABLE);
	put_u32(body, b.count);
	for (uint32_t i = 0; i < b.count; i++)
		put_u32(body, i);
	put_u32(body, b.count); /* the default: outside the block */

	for (uint32_t i = 0; i < b.count; i++) {
		uint32_t address = b.first + i;
		uint8_t calls;

		put(body, OP_END);
		calls = put_step(body, p, address, quiet_start(address), OWN_STEP);
		if (p->report != NULL)
			p->report->calls[address] = calls;
		if (calls != 0 && i + 1 < b.count)
			put_exit_test(body);
	}
	put_return_status(body);
	put(body, OP_END);
	put_i32_const(body, LM_T1_STATUS_CONTINUE);
	put(body, OP_END);
}

/* The declining function's body (4.3): CONTINUE, nothing done. */
static void
put_declining_body(writer_t *body)
{
	put_u32(body, 0); /* no locals */
	put_i32_const(body, LM_T1_STATUS_CONTINUE);
	put(body, OP_END);
}

/* The test entry's body: one operation call, then the status it left. */
static void
put_call_test_body(writer_t *body, uint32_t index, const void *arg)
{
	const uint32_t *op = arg;

	(void)index;
	put_prologue(body);
	(void)put_operation_call(body, *op);
	put_local(body, OP_LOCAL_GET, LOCAL_STATUS);
	put(body, OP_END);
}

/* The module (6.1) */

static void
put_name(writer_t *w, const char *name)
{
	size_t size = strlen(name);

	put_u32(w, (uint32_t)size);
	put_bytes(w, (const uint8_t *)name, size);
}

/* Appends inner's bytes after their length, and empties inner for reuse. */
static void
put_framed(writer_t *w, writer_t *inner)
{
	if (inner->full)
		w->full = true;
	put_u32(w, (uint32_t)inner->length);
	put_bytes(w, inner->bytes, inner->length);
	inner->length = 0;
	inner->full = false;
}

static void
put_section(writer_t *module, uint8_t id, writer_t *section)
{
	put(module, id);
	put_framed(module, section);
}

static void
put_type(writer_t *w, uint32_t params, uint32_t results)
{
	put(w, TYPE_FUNC);
	put_u32(w, params);
	for (uint32_t i = 0; i < params; i++)
		put(w, TYPE_I32);
	put_u32(w, results);
	for (uint32_t i = 0; i < results; i++)
		put(w, TYPE_I32);
}

/*
 * What a module holds: `functions` bodies written by put_body, then the
 * declining function, and in each control-store address's slot the index
 * of one of them.
 */
typedef struct contents {
	uint32_t functions;
	void (*put_body)(writer_t *body, uint32_t index, const void *arg);
	const void *arg;
	const uint16_t *slot; /* WORDS entries, each at most functions */
} contents_t;

/*
 * The module (6.1): the key, the two types, the memory and table imports,
 * the functions, an element segment that fills all 16,384 slots of the
 * block region, and the bodies.
 */
static lm_aot_status_t
emit_module(const uint8_t digest[LM_SHA256_BYTES], const contents_t *c, uint8_t *out, size_t capacity,
            size_t *length)
{
	static const uint8_t version[LM_T1_ABI_VERSION_BYTES] = LM_T1_ABI_VERSION;
	_Static_assert(LM_T1_TYPE_BLOCK == 0 && LM_T1_TYPE_OPERATION == 1, "types in table order");
	_Static_assert(LM_T1_SLOT_COUNT == WORDS, "one slot per control-store address");
	writer_t module = writer(out, capacity);
	writer_t section, body;
	uint8_t *scratch;

	*length = 0;
	if (module.capacity < sizeof magic_and_version)
		return LM_AOT_TOO_LARGE;
	scratch = malloc(2 * module.capacity);
	if (scratch == NULL)
		return LM_AOT_NO_MEMORY;
	section = writer(scratch, module.capacity);
	body = writer(scratch + module.capacity, module.capacity);

	put_bytes(&module, magic_and_version, sizeof magic_and_version);

	put_name(&section, LM_AOT_KEY_SECTION);
	put_bytes(&section, version, sizeof version);
	put_bytes(&section, digest, LM_SHA256_BYTES);
	put_section(&module, SECTION_CUSTOM, &section);
#ifdef LM_T1_SEEDED
	if (LM_T1_SEED(MODULE_HOLDS_PROCESS_ID)) {
		put_name(&section, "lm.t1.seed");
		put_u32(&section, (uint32_t)getpid());
		put_section(&module, SECTION_CUSTOM, &section);
	}
#endif

	put_u32(&section, 2);
	put_type(&section, LM_T1_TYPE_BLOCK_PARAMS, LM_T1_TYPE_BLOCK_RESULTS);
	put_type(&section, LM_T1_TYPE_OPERATION_PARAMS, LM_T1_TYPE_OPERATION_RESULTS);
	put_section(&module, SECTION_TYPE, &section);

	put_u32(&section, 2);
	put_name(&section, "env");
	put_name(&section, "memory");
	put(&section, IMPORT_MEMORY);
	put(&section, LIMITS_MIN);
	put_u32(&section, 0);
	put_name(&section, "env");
	put_name(&section, "table");
	put(&section, IMPORT_TABLE);
	put(&section, TYPE_FUNCREF);
	put(&section, LIMITS_MIN);
	put_u32(&section, LM_T1_SLOT_BASE + LM_T1_SLOT_COUNT);
	put_section(&module, SECTION_IMPORT, &section);

	put_u32(&section, c->functions + 1);
	for (uint32_t i = 0; i <= c->functions; i++)
		put_u32(&section, LM_T1_TYPE_BLOCK);
	put_section(&module, SECTION_FUNCTION, &section);

	put_u32(&section, 1);
	put_u32(&section, 0); /* table 0, an offset expression, function indexes */
	put_i32_const(&section, LM_T1_SLOT_BASE);
	put(&section, OP_END);
	put_u32(&section, LM_T1_SLOT_COUNT);
	for (uint32_t address = 0; address < LM_T1_SLOT_COUNT; address++)
		put_u32(&section, c->slot[address]);
	put_section(&module, SECTION_ELEMENT, &section);

	put_u32(&section, c->functions + 1);
	for (uint32_t i = 0; i < c->functions; i++) {
		c->put_body(&body, i, c->arg);
		put_framed(&section, &body);
	}
	put_declining_body(&body);
	put_framed(&section, &body);
	put_section(&module, SECTION_CODE, &section);

	free(scratch);
	if (module.full && !LM_T1_SEED(MODULE_FULL_IGNORED))
		return LM_AOT_TOO_LARGE;
	*length = module.length;
	return LM_AOT_OK;
}

const char *
lm_aot_status_name(lm_aot_status_t status)
{
	switch (status) {
	case LM_AOT_OK:
		return "OK";
	case LM_AOT_TOO_LARGE:
		return "TOO_LARGE";
	case LM_AOT_NO_MEMORY:
		return "NO_MEMORY";
	case LM_AOT_INVALID:
		return "INVALID";
	}
	return "unknown";
}

const char *
lm_aot_operation_name(uint32_t op)
{
	return op < LM_T1_OPERATIONS ? operations[op].name : NULL;
}

/*
 * 4.1: every class, but a word with a stop form, which T0 stops on; the
 * JUMP that writes the control store and the JUMP that halts (misc 1, as
 * step() tests it); and the DISPATCH that writes dispatch memory. No ALU
 * or BYTE word writes either memory or halts.
 */
bool
lm_aot_compiled(uint64_t word)
{
	const lm_cadr_fields_t f = lm_cadr_decode(word);

	if (lm_cadr_word_class(word).stop != LM_CADR_CAUSE_NONE)
		return false;
	switch (f.opcode) {
	case LM_CADR_CLASS_JUMP:
		return f.jump_transfer != LM_CADR_XFER_WRITE_I_MEM && f.misc != LM_CADR_MISC_HALT_CONS;
	case LM_CADR_CLASS_DISPATCH:
		return f.misc != LM_CADR_MISC_WRITE_DISPATCH_RAM;
	default: /* LM_CADR_CLASS_ALU, LM_CADR_CLASS_BYTE */
		return true;
	}
}

lm_aot_status_t
lm_aot_emit(lm_cadr_fetch_t *fetch, const lm_aot_options_t *options, uint8_t *out, size_t capacity,
            size_t *length)
{
	uint8_t digest[LM_SHA256_BYTES];
	plan_t *p = malloc(sizeof *p);
	lm_aot_status_t status;

	*length = 0;
	if (p == NULL)
		return LM_AOT_NO_MEMORY;
	p->inline_forms = options == NULL || !options->no_inline_forms;
	p->report = options != NULL ? options->report : NULL;
#ifdef LM_T1_SEEDED
	seed_dmem = options != NULL ? options->seed_dmem : NULL;
#endif
	for (uint32_t address = 0; address < WORDS; address++)
		p->words[address] = lm_cadr_fetch_control_word(fetch, address);
	cut(p);
	if (p->report != NULL) {
		memset(p->report, 0, sizeof *p->report);
		for (uint32_t address = 0; address < WORDS; address++)
			p->report->compiled[address] = p->slot[address] != p->block_count;
	}
	(void)lm_cadr_fetch_digest(fetch, digest);
	status = emit_module(digest,
	    &(contents_t){ .functions = p->block_count, .put_body = put_block_body, .arg = p, .slot = p->slot },
	    out, capacity, length);
	free(p);
	return status;
}

lm_aot_status_t
lm_aot_emit_call_module(const uint8_t digest[LM_SHA256_BYTES], uint32_t operation, uint8_t *out,
                        size_t capacity, size_t *length)
{
	static const uint16_t first[WORDS]; /* every slot holds function 0 */

	*length = 0;
	if (operation >= LM_T1_OPERATIONS)
		return LM_AOT_INVALID;
	return emit_module(digest,
	    &(contents_t){ .functions = 1, .put_body = put_call_test_body, .arg = &operation, .slot = first },
	    out, capacity, length);
}
