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
		if (row->arguments[i] != 0)
			put_local(w, OP_LOCAL_GET, value_local(row->arguments[i]));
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
	put(w, OP_IF);
	put(w, BLOCK_EMPTY);
	put_i32_const(w, LM_T1_STATUS_FAULT);
	put(w, OP_RETURN);
	put(w, OP_END);

	switch (row->yields) {
	case LM_T1_YIELDS_SOURCES:
		put_yield(w, WORKING_FIELD(M_VALUE), LOCAL_M);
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

/* A step (5.1) */

static void
put_store_constant(writer_t *w, field_t field, uint32_t value)
{
	put_base(w, field);
	put_i32_const(w, value);
	put_store(w, field, 0);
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

/*
 * The step at address of an ALU or BYTE word from a quiet state (5.1,
 * 5.5): each part is the inline form where a row covers it and the
 * operation otherwise. Returns the operations it calls, a bit each.
 */
static uint8_t
put_step(writer_t *w, uint32_t address, uint64_t word, bool inline_forms)
{
	const lm_cadr_fields_t f = lm_cadr_decode(word);
	const field_t word_field = WORKING_FIELD(WORD), steps = MACHINE_FIELD(STEPS);
	uint8_t calls = 0;

	/* Rule 1: the executing address and the word, which a stop report reads and every operation decodes. */
	put_store_constant(w, WORKING_FIELD(PC), address);
	put_base(w, word_field);
	put_i64_const(w, word);
	put_store(w, word_field, 0);

	/* Rule 3: upc, unpc and OPC slot 0, in T0's order. */
	put_store_constant(w, MACHINE_FIELD(UPC), (address + 1u) & ADDRESS_MASK);
	put_store_constant(w, MACHINE_FIELD(UNPC), (address + 2u) & ADDRESS_MASK);
	put_store_constant(w, MACHINE_FIELD(OPC0), address);

	put_md_delivery(w);

	/* Rules 6 and 7: read both sources, compute, write, then the POPJ bit's return. */
	if (!(inline_forms && put_form_sources(w, &f)))
		calls |= put_operation_call(w, LM_T1_OP_READ_SOURCES);
	if (!(inline_forms && put_form_compute(w, &f)))
		calls |= put_operation_call(w, f.opcode == LM_CADR_CLASS_ALU ? LM_T1_OP_ALU : LM_T1_OP_BYTE);
	if (!(inline_forms && put_form_destination(w, &f)))
		calls |= put_operation_call(w, LM_T1_OP_WRITE_DESTINATION);
	if (f.popj)
		calls |= put_operation_call(w, LM_T1_OP_RETURN);

	/* Rule 11. */
	put_base(w, steps);
	put_load(w, steps, 0);
	put_i64_const(w, 1);
	put(w, OP_I64_ADD);
	put_store(w, steps, 0);
	return calls;
}

/* Blocks (4.2, 4.3) */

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
	lm_jit_report_t *report;
} plan_t;

_Static_assert(WORDS <= UINT16_MAX, "a slot's function index fits 16 bits");

/*
 * One forward scan (4.2): a block is a maximal run of compiled words, at
 * most LM_T1_BLOCK_STEPS, ending after a word with the POPJ bit and at
 * address 16,383. No DISPATCH or JUMP is compiled, so no other word ends
 * one.
 */
static void
cut(plan_t *p)
{
	uint32_t address = 0;

	p->block_count = 0;
	while (address < WORDS) {
		block_t *b;
		bool ends;

		if (!lm_jit_compiled(p->words[address])) {
			address++;
			continue;
		}
		b = &p->blocks[p->block_count++];
		*b = (block_t){ .first = address };
		do {
			ends = lm_cadr_decode(p->words[address]).popj != 0;
			address++;
			b->count++;
		} while (!ends && address < WORDS && b->count < LM_T1_BLOCK_STEPS &&
		    lm_jit_compiled(p->words[address]));
	}
	for (address = 0; address < WORDS; address++)
		p->slot[address] = (uint16_t)p->block_count;
	for (uint32_t i = 0; i < p->block_count; i++)
		for (uint32_t k = 0; k < p->blocks[i].count; k++)
			p->slot[p->blocks[i].first + k] = (uint16_t)i;
}

/*
 * A block's function (4.3): a br_table on upc minus the block's first
 * address enters at the step for that address; one outside the block
 * returns CONTINUE having done nothing. Each step falls into the next.
 * After a step that called an operation the instruction's status is
 * tested, and an EXIT returns at the end of that instruction (5.3). The
 * last step returns the status, as the block ends there.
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

	put_u32(body, 2); /* two runs of locals */
	put_u32(body, LOCAL_EXACT - LOCAL_STATUS);
	put(body, TYPE_I32);
	put_u32(body, 1);
	put(body, TYPE_I64);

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
		calls = put_step(body, address, p->words[address], p->inline_forms);
		if (p->report != NULL)
			p->report->calls[address] = calls;
		if (calls != 0 && i + 1 < b.count) {
			put_local(body, OP_LOCAL_GET, LOCAL_STATUS);
			put(body, OP_IF);
			put(body, BLOCK_EMPTY);
			put_i32_const(body, LM_T1_STATUS_EXIT);
			put(body, OP_RETURN);
			put(body, OP_END);
		}
	}
	put_local(body, OP_LOCAL_GET, LOCAL_STATUS);
	put(body, OP_RETURN);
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
	put_u32(body, 2);
	put_u32(body, LOCAL_EXACT - LOCAL_STATUS);
	put(body, TYPE_I32);
	put_u32(body, 1);
	put(body, TYPE_I64);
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
static lm_jit_status_t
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
		return LM_JIT_TOO_LARGE;
	scratch = malloc(2 * module.capacity);
	if (scratch == NULL)
		return LM_JIT_NO_MEMORY;
	section = writer(scratch, module.capacity);
	body = writer(scratch + module.capacity, module.capacity);

	put_bytes(&module, magic_and_version, sizeof magic_and_version);

	put_name(&section, LM_JIT_KEY_SECTION);
	put_bytes(&section, version, sizeof version);
	put_bytes(&section, digest, LM_SHA256_BYTES);
	put_section(&module, SECTION_CUSTOM, &section);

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
	if (module.full)
		return LM_JIT_TOO_LARGE;
	*length = module.length;
	return LM_JIT_OK;
}

const char *
lm_jit_status_name(lm_jit_status_t status)
{
	switch (status) {
	case LM_JIT_OK:
		return "OK";
	case LM_JIT_TOO_LARGE:
		return "TOO_LARGE";
	case LM_JIT_NO_MEMORY:
		return "NO_MEMORY";
	case LM_JIT_INVALID:
		return "INVALID";
	}
	return "unknown";
}

const char *
lm_jit_operation_name(uint32_t op)
{
	return op < LM_T1_OPERATIONS ? operations[op].name : NULL;
}

/*
 * 4.1: the ALU and BYTE classes, but a word with a stop form, which T0
 * stops on. No ALU or BYTE word writes the control store or dispatch
 * memory or halts.
 */
bool
lm_jit_compiled(uint64_t word)
{
	uint32_t opcode = lm_cadr_decode(word).opcode;

	return (opcode == LM_CADR_CLASS_ALU || opcode == LM_CADR_CLASS_BYTE) &&
	       lm_cadr_word_class(word).stop == LM_CADR_CAUSE_NONE;
}

lm_jit_status_t
lm_jit_emit(lm_cadr_fetch_t *fetch, const lm_jit_options_t *options, uint8_t *out, size_t capacity,
            size_t *length)
{
	uint8_t digest[LM_SHA256_BYTES];
	plan_t *p = malloc(sizeof *p);
	lm_jit_status_t status;

	*length = 0;
	if (p == NULL)
		return LM_JIT_NO_MEMORY;
	p->inline_forms = options == NULL || !options->no_inline_forms;
	p->report = options != NULL ? options->report : NULL;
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

lm_jit_status_t
lm_jit_emit_call_module(const uint8_t digest[LM_SHA256_BYTES], uint32_t operation, uint8_t *out,
                        size_t capacity, size_t *length)
{
	static const uint16_t first[WORDS]; /* every slot holds function 0 */

	*length = 0;
	if (operation >= LM_T1_OPERATIONS)
		return LM_JIT_INVALID;
	return emit_module(digest,
	    &(contents_t){ .functions = 1, .put_body = put_call_test_body, .arg = &operation, .slot = first },
	    out, capacity, length);
}
