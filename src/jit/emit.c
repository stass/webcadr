/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * T1's emitter: the writer, the module's framing and the routine that
 * emits an operation call (docs/design-ucode-compiler.md 5.2, 5.3, 6).
 *
 * Every byte goes through a writer that only appends and checks every
 * append against its capacity; a writer that ran out is full, and stays
 * full, and a full writer makes the module TOO_LARGE. A section, and a
 * function body inside the code section, is assembled in its own writer
 * and appended with its length, so no byte is patched and every byte
 * below a writer's length has been written (6.4). Integers are written as
 * minimal LEB128. Nothing here reads a clock, the environment, a pointer
 * value or the host's byte order.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "jit.h"

/* WebAssembly 1.0 encodings (the core specification's chapter 5). */
enum {
	SECTION_CUSTOM = 0,
	SECTION_TYPE = 1,
	SECTION_IMPORT = 2,
	SECTION_FUNCTION = 3,
	SECTION_ELEMENT = 9,
	SECTION_CODE = 10,
};
enum {
	TYPE_FUNC = 0x60,
	TYPE_I32 = 0x7f,
	TYPE_FUNCREF = 0x70,
	BLOCK_EMPTY = 0x40,
	IMPORT_TABLE = 0x01,
	IMPORT_MEMORY = 0x02,
	LIMITS_MIN = 0x00,
};
enum {
	OP_IF = 0x04,
	OP_END = 0x0b,
	OP_RETURN = 0x0f,
	OP_CALL_INDIRECT = 0x11,
	OP_LOCAL_GET = 0x20,
	OP_LOCAL_TEE = 0x22,
	OP_I32_LOAD = 0x28,
	OP_I32_CONST = 0x41,
	OP_I32_AND = 0x71,
	OP_I32_OR = 0x72,
};
/* An i32 load's alignment hint, log2 of 4 bytes. */
#define ALIGN_I32 2u

static const uint8_t magic_and_version[8] = { 0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00 };

/*
 * A block function's locals (4.3): the working values' address, its one
 * parameter, then the status the instruction's operations returned, ORed
 * together (5.3).
 */
enum { LOCAL_WORKING = 0, LOCAL_STATUS = 1 };

/*
 * No writer holds more than the bound (6.3), so a length is a u32 and the
 * scratch buffers' size cannot overflow; a larger capacity is the bound.
 */
_Static_assert(LM_T1_MODULE_BYTES <= UINT32_MAX / 2, "a writer's length is a u32");
typedef struct writer {
	uint8_t *bytes;
	size_t capacity;
	size_t length;
	bool full;
} writer_t;

static writer_t
writer(uint8_t *bytes, size_t capacity)
{
	return (writer_t){ .bytes = bytes,
	    .capacity = capacity < LM_T1_MODULE_BYTES ? capacity : LM_T1_MODULE_BYTES };
}

static void
put_bytes(writer_t *w, const uint8_t *bytes, size_t size)
{
	if (w->full || size > w->capacity - w->length) {
		w->full = true;
		return;
	}
	if (size > 0)
		memcpy(w->bytes + w->length, bytes, size);
	w->length += size;
}

static void
put(writer_t *w, uint8_t byte)
{
	put_bytes(w, &byte, 1);
}

static void
put_u32(writer_t *w, uint32_t value)
{
	do {
		uint8_t byte = value & 0x7f;

		value >>= 7;
		put(w, value != 0 ? (uint8_t)(byte | 0x80) : byte);
	} while (value != 0);
}

/* An i32 constant: the signed LEB128 of value read as two's complement. */
static void
put_s32(writer_t *w, uint32_t value)
{
	uint64_t v = value & 0x80000000u ? value | 0xffffffff00000000u : value;

	for (;;) {
		uint8_t byte = v & 0x7f;
		bool negative = (v >> 63) != 0;
		bool done;

		v = v >> 7 | (negative ? 0xfe00000000000000u : 0);  /* arithmetic shift */
		done = (v == 0 && !(byte & 0x40)) || (v == UINT64_MAX && (byte & 0x40));
		put(w, done ? byte : (uint8_t)(byte | 0x80));
		if (done)
			return;
	}
}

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
put_load(writer_t *w, uint32_t offset)
{
	put(w, OP_I32_LOAD);
	put_u32(w, ALIGN_I32);
	put_u32(w, offset);
}

/*
 * The routine that emits an operation call and its status test (5.2,
 * 5.3): the working values and three constant arguments, then operation
 * `op`'s table index, entry `op` of the vector whose address the working
 * values hold, and a call_indirect of the operation type. The status is
 * ORed into LOCAL_STATUS; a FAULT returns FAULT at once, and an EXIT
 * stays in LOCAL_STATUS for the end of the instruction. op is below
 * LM_T1_OPERATIONS, which every caller ensures.
 */
static void
put_operation_call(writer_t *w, uint32_t op, const uint32_t arguments[3])
{
	put(w, OP_LOCAL_GET);
	put_u32(w, LOCAL_WORKING);
	for (size_t i = 0; i < 3; i++) {
		put(w, OP_I32_CONST);
		put_s32(w, arguments[i]);
	}
	put(w, OP_LOCAL_GET);
	put_u32(w, LOCAL_WORKING);
	put_load(w, LM_T1_WORKING_OPS_OFFSET);
	put_load(w, op * LM_T1_OP_ENTRY_BYTES);
	put(w, OP_CALL_INDIRECT);
	put_u32(w, LM_T1_TYPE_OPERATION);
	put(w, 0x00);  /* table 0 */

	put(w, OP_LOCAL_GET);
	put_u32(w, LOCAL_STATUS);
	put(w, OP_I32_OR);
	put(w, OP_LOCAL_TEE);
	put_u32(w, LOCAL_STATUS);
	put(w, OP_I32_CONST);
	put_s32(w, LM_T1_STATUS_FAULT);
	put(w, OP_I32_AND);
	put(w, OP_IF);
	put(w, BLOCK_EMPTY);
	put(w, OP_I32_CONST);
	put_s32(w, LM_T1_STATUS_FAULT);
	put(w, OP_RETURN);
	put(w, OP_END);
}

/* The declining function's body (4.3): CONTINUE, nothing done. */
static void
put_declining_body(writer_t *body, const void *unused)
{
	(void)unused;
	put_u32(body, 0);  /* no locals */
	put(body, OP_I32_CONST);
	put_s32(body, LM_T1_STATUS_CONTINUE);
	put(body, OP_END);
}

typedef struct call_test {
	uint32_t op;
	const uint32_t *arguments;
} call_test_t;

/* The test entry's body: one operation call, then the status it left. */
static void
put_call_test_body(writer_t *body, const void *arg)
{
	const call_test_t *test = arg;

	put_u32(body, 1);  /* one run of locals: LOCAL_STATUS */
	put_u32(body, 1);
	put(body, TYPE_I32);
	put_operation_call(body, test->op, test->arguments);
	put(body, OP_LOCAL_GET);
	put_u32(body, LOCAL_STATUS);
	put(body, OP_END);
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
 * The module (6.1): the key, the two types, the memory and table imports,
 * one function, an element segment that puts it in all 16,384 slots of
 * the block region, and its body. lm_jit_compiled() is false for every
 * word, so no address belongs to a block and the function is the
 * declining function, or a test entry's.
 */
typedef void body_t(writer_t *body, const void *arg);

static lm_jit_status_t
emit_module(const uint8_t digest[LM_SHA256_BYTES], body_t *put_body, const void *arg, uint8_t *out,
            size_t capacity, size_t *length)
{
	static const uint8_t version[LM_T1_ABI_VERSION_BYTES] = LM_T1_ABI_VERSION;
	_Static_assert(LM_T1_TYPE_BLOCK == 0 && LM_T1_TYPE_OPERATION == 1, "types in table order");
	_Static_assert(LM_T1_SLOT_COUNT == LM_CADR_CONTROL_STORE_WORDS, "one slot per control-store address");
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

	put_u32(&section, 1);
	put_u32(&section, LM_T1_TYPE_BLOCK);
	put_section(&module, SECTION_FUNCTION, &section);

	put_u32(&section, 1);
	put_u32(&section, 0);  /* table 0, an offset expression, function indexes */
	put(&section, OP_I32_CONST);
	put_s32(&section, LM_T1_SLOT_BASE);
	put(&section, OP_END);
	put_u32(&section, LM_T1_SLOT_COUNT);
	for (uint32_t address = 0; address < LM_T1_SLOT_COUNT; address++)
		put_u32(&section, 0);
	put_section(&module, SECTION_ELEMENT, &section);

	put_u32(&section, 1);
	put_body(&body, arg);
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

bool
lm_jit_compiled(uint64_t word)
{
	(void)word;
	return false;
}

lm_jit_status_t
lm_jit_emit(lm_cadr_fetch_t *fetch, uint8_t *out, size_t capacity, size_t *length)
{
	uint8_t digest[LM_SHA256_BYTES];

	(void)lm_cadr_fetch_digest(fetch, digest);
	return emit_module(digest, put_declining_body, NULL, out, capacity, length);
}

lm_jit_status_t
lm_jit_emit_call_module(const uint8_t digest[LM_SHA256_BYTES], uint32_t operation,
                        const uint32_t arguments[3], uint8_t *out, size_t capacity, size_t *length)
{
	call_test_t test = { .op = operation, .arguments = arguments };

	*length = 0;
	if (operation >= LM_T1_OPERATIONS)
		return LM_JIT_INVALID;
	return emit_module(digest, put_call_test_body, &test, out, capacity, length);
}
