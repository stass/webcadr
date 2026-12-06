/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * What the emitter's two files share (docs/design-ucode-compiler.md 5, 6):
 * the writer, the WebAssembly 1.0 encodings, a block function's locals,
 * and the fields compiled code reaches, each a row of the interface table.
 *
 * Every byte goes through a writer that only appends and checks every
 * append against its capacity; a writer that ran out is full, and stays
 * full, and a full writer makes the module TOO_LARGE. Integers are
 * written as minimal LEB128. Nothing here reads a clock, the environment,
 * a pointer value or the host's byte order.
 */

#ifndef LM_AOT_EMIT_H
#define LM_AOT_EMIT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "aot.h"
#include "lm/t1_seed.h"

/* WebAssembly 1.0 encodings (the core specification's chapter 5). */
enum {
	TYPE_FUNC = 0x60,
	TYPE_I32 = 0x7f,
	TYPE_I64 = 0x7e,
	TYPE_FUNCREF = 0x70,
	BLOCK_EMPTY = 0x40,
};
enum {
	OP_BLOCK = 0x02,
	OP_IF = 0x04,
	OP_ELSE = 0x05,
	OP_END = 0x0b,
	OP_BR_TABLE = 0x0e,
	OP_RETURN = 0x0f,
	OP_CALL_INDIRECT = 0x11,
	OP_DROP = 0x1a,
	OP_LOCAL_GET = 0x20,
	OP_LOCAL_SET = 0x21,
	OP_LOCAL_TEE = 0x22,
	OP_I32_LOAD = 0x28,
	OP_I64_LOAD = 0x29,
	OP_I32_LOAD8_U = 0x2d,
	OP_I32_LOAD16_U = 0x2f,
	OP_I32_STORE = 0x36,
	OP_I64_STORE = 0x37,
	OP_I32_STORE8 = 0x3a,
	OP_I32_STORE16 = 0x3b,
	OP_I32_CONST = 0x41,
	OP_I64_CONST = 0x42,
	OP_I32_EQZ = 0x45,
	OP_I32_ADD = 0x6a,
	OP_I32_SUB = 0x6b,
	OP_I32_AND = 0x71,
	OP_I32_OR = 0x72,
	OP_I32_XOR = 0x73,
	OP_I32_SHL = 0x74,
	OP_I32_SHR_S = 0x75,
	OP_I32_SHR_U = 0x76,
	OP_I32_ROTL = 0x77,
	OP_I64_ADD = 0x7c,
	OP_I64_SUB = 0x7d,
	OP_I64_SHR_U = 0x88,
	OP_I32_WRAP_I64 = 0xa7,
	OP_I64_EXTEND_I32_S = 0xac,
};

/*
 * A block function's locals (4.3, 5.1): the working values' address, its
 * one parameter; the status the instruction's operations returned, ORed
 * together (5.3); the step's values M, A and RESULT (5.2); two the inline
 * ALU form computes through, the ALU's output before the output bus and,
 * for an arithmetic function, its exact sum; and the machine structure's
 * address, which the block loads from the working values once, at its
 * entry, and every access to a machine field starts from.
 */
enum {
	LOCAL_WORKING = 0,
	LOCAL_STATUS,
	LOCAL_M,
	LOCAL_A,
	LOCAL_RESULT,
	LOCAL_VALUE,
	LOCAL_MACHINE,
	LOCAL_EXACT, /* the one i64 */
};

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

static inline writer_t
writer(uint8_t *bytes, size_t capacity)
{
	return (writer_t){ .bytes = bytes,
	    .capacity = capacity < LM_T1_MODULE_BYTES ? capacity : LM_T1_MODULE_BYTES };
}

static inline void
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

static inline void
put(writer_t *w, uint8_t byte)
{
	put_bytes(w, &byte, 1);
}

static inline void
put_u32(writer_t *w, uint32_t value)
{
	do {
		uint8_t byte = value & 0x7f;

		value >>= 7;
		put(w, value != 0 ? (uint8_t)(byte | 0x80) : byte);
	} while (value != 0);
}

/* The signed LEB128 of value read as two's complement. */
static inline void
put_s64(writer_t *w, uint64_t value)
{
	for (;;) {
		uint8_t byte = value & 0x7f;
		bool negative = (value >> 63) != 0;
		bool done;

		value = value >> 7 | (negative ? UINT64_C(0xfe00000000000000) : 0); /* arithmetic shift */
		done = (value == 0 && !(byte & 0x40)) || (value == UINT64_MAX && (byte & 0x40));
		put(w, done ? byte : (uint8_t)(byte | 0x80));
		if (done)
			return;
	}
}

/* An i32 constant: the signed LEB128 of value read as two's complement. */
static inline void
put_s32(writer_t *w, uint32_t value)
{
	put_s64(w, value & 0x80000000u ? value | UINT64_C(0xffffffff00000000) : value);
}

static inline void
put_i32_const(writer_t *w, uint32_t value)
{
	put(w, OP_I32_CONST);
	put_s32(w, value);
}

static inline void
put_i64_const(writer_t *w, uint64_t value)
{
	put(w, OP_I64_CONST);
	put_s64(w, value);
}

static inline void
put_local(writer_t *w, uint8_t op, uint32_t local)
{
	put(w, op);
	put_u32(w, local);
}

/*
 * A field compiled code reaches: a row of the interface table, in the
 * working values or the machine structure, of words elements (1 but for
 * an internal memory). An access names the row and an element index,
 * which is masked to the row's elements as T0 masks it (engine 3.1).
 */
typedef enum { IN_WORKING, IN_MACHINE } base_t;
typedef struct field {
	base_t base;
	uint32_t offset;
	uint32_t width; /* 1, 2, 4 or 8, as the generator admits */
	uint32_t words; /* a power of two */
} field_t;

#define WORKING_FIELD(name) \
	((field_t){ IN_WORKING, LM_T1_WORKING_##name##_OFFSET, LM_T1_WORKING_##name##_WIDTH, 1 })
#define MACHINE_FIELD(name) \
	((field_t){ IN_MACHINE, LM_T1_MACHINE_##name##_OFFSET, LM_T1_MACHINE_##name##_WIDTH, 1 })
/* The same as a plain initializer, for a static field_t. */
#define MACHINE_MEMORY_INIT(name, count) \
	{ IN_MACHINE, LM_T1_MACHINE_##name##_OFFSET, LM_T1_MACHINE_##name##_WIDTH, (count) }
#define MACHINE_MEMORY(name, count) ((field_t)MACHINE_MEMORY_INIT(name, count))

/* An i32 load's alignment hint, log2 of its 4 bytes. */
#define ALIGN_I32 2u

/*
 * The address a field is reached from: the working values, or the machine
 * structure's address, which put_machine_local() has loaded.
 */
static inline void
put_base(writer_t *w, field_t field)
{
	put_local(w, OP_LOCAL_GET, field.base == IN_MACHINE ? LOCAL_MACHINE : LOCAL_WORKING);
}

/* A block's entry: LOCAL_MACHINE gets the working values' MACHINE member. */
static inline void
put_machine_local(writer_t *w)
{
	put_local(w, OP_LOCAL_GET, LOCAL_WORKING);
	put(w, OP_I32_LOAD);
	put_u32(w, ALIGN_I32);
	put_u32(w, LM_T1_WORKING_MACHINE_OFFSET);
	put_local(w, OP_LOCAL_SET, LOCAL_MACHINE);
}

/*
 * An access to element index of field, of the field's own width: a
 * 1- or 2-byte field (a bool, such as INHIBIT) is loaded zero-extended
 * and stored narrow, so no access reaches the padding beside it. The
 * alignment hint is log2 of the width, which the generator has checked
 * the offset against.
 */
static inline void
put_access(writer_t *w, bool store, field_t field, uint32_t index)
{
	static const uint8_t loads[4] = { OP_I32_LOAD8_U, OP_I32_LOAD16_U, OP_I32_LOAD, OP_I64_LOAD };
	static const uint8_t stores[4] = { OP_I32_STORE8, OP_I32_STORE16, OP_I32_STORE, OP_I64_STORE };
	uint32_t log2 = field.width == 8 ? 3u : field.width == 4 ? 2u : field.width == 2 ? 1u : 0u;

	put(w, store ? stores[log2] : loads[log2]);
	put_u32(w, log2);
	put_u32(w, field.offset + (index & (field.words - 1)) * field.width);
}

/* Pushes element index of field. */
static inline void
put_load(writer_t *w, field_t field, uint32_t index)
{
	put_base(w, field);
	put_access(w, false, field, index);
}

/*
 * The one routine that emits a store (section 10): the caller has pushed
 * put_base(field) and then the value.
 */
static inline void
put_store(writer_t *w, field_t field, uint32_t index)
{
	put_access(w, true, field, index);
}

/*
 * The table of inline forms (5.4), in forms.c. Each emits its form and
 * returns true when a row covers the word, and emits nothing and returns
 * false when none does, so that its caller calls the operation instead.
 */

/* Both sources into LOCAL_M and LOCAL_A, as READ_SOURCES yields them. */
bool put_form_sources(writer_t *w, const lm_cadr_fields_t *f);
/* An ALU or BYTE word's output into LOCAL_RESULT, as ALU or BYTE yields it. */
bool put_form_compute(writer_t *w, const lm_cadr_fields_t *f);
/* LOCAL_RESULT to the destination, as WRITE_DESTINATION writes it. */
bool put_form_destination(writer_t *w, const lm_cadr_fields_t *f);

#endif /* LM_AOT_EMIT_H */
