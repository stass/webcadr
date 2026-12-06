/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * T1's emitter (docs/design-ucode-compiler.md 4, 5, 6, section 11's
 * Framing, Key and Validity rows): a module's framing read back, the key
 * section, determinism, the size bound, the words compiled and the cut
 * into blocks, the table of inline forms against T0's ALU, section 10's
 * generator for the four classes with the emitter's report, the tail of
 * a transfer, and the routine that emits an operation call. A module is checked by
 * `wasm-tools validate` (WASM_TOOLS, default wasm-tools) run as a child
 * process, against WebAssembly 1.0 alone; nothing here executes one.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "jit_module.h"
#include "lm/cadr.h"
#include "lm/sha256.h"
#include "lm/t1_abi.h"
#include "lm_test.h"
#include "../../src/jit/emit.h"
#include "../../src/jit/jit.h"

#define CAPACITY LM_T1_MODULE_BYTES

/* A powered-on fetch source, its control store all zero. */
static lm_cadr_fetch_t *
fetch_new(void **storage)
{
	size_t align = lm_cadr_fetch_align();
	size_t size = (lm_cadr_fetch_size() + align - 1) / align * align;

	*storage = aligned_alloc(align, size);
	return *storage != NULL ? lm_cadr_fetch_init(*storage, size) : NULL;
}

/* Emits fetch's module into a new buffer; NULL unless the emitter said OK. */
static uint8_t *
emit(lm_cadr_fetch_t *fetch, size_t capacity, size_t *length)
{
	uint8_t *out = malloc(capacity > 0 ? capacity : 1);

	if (out == NULL || lm_jit_emit(fetch, NULL, out, capacity, length) != LM_JIT_OK) {
		free(out);
		return NULL;
	}
	return out;
}


/* Whether needle occurs in the module. */
static bool
contains(const uint8_t *m, size_t length, const uint8_t *needle, size_t size)
{
	for (size_t i = 0; i + size <= length; i++)
		if (memcmp(m + i, needle, size) == 0)
			return true;
	return false;
}

LM_TEST(jit_zero_control_store_emits_a_module_that_validates)
{
	void *storage;
	lm_cadr_fetch_t *fetch = fetch_new(&storage);
	size_t length = 0;
	uint8_t *m = fetch != NULL ? emit(fetch, CAPACITY, &length) : NULL;
	uint8_t key[LM_JIT_KEY_BYTES];

	LM_CHECK(m != NULL);
	if (m != NULL) {
		LM_CHECK(framing(m, length, key) && well_formed(m, length));
		LM_CHECK(validates(m, length));
	}
	free(m);
	free(storage);
}

LM_TEST(jit_key_section_holds_the_abi_version_then_the_control_store_digest)
{
	static const uint8_t version[LM_T1_ABI_VERSION_BYTES] = LM_T1_ABI_VERSION;
	void *storage;
	lm_cadr_fetch_t *fetch = fetch_new(&storage);
	uint8_t digest[LM_SHA256_BYTES], key[LM_JIT_KEY_BYTES], zero_key[LM_JIT_KEY_BYTES];
	size_t length = 0;
	uint8_t *m;

	if (fetch == NULL) {
		LM_CHECK(fetch != NULL);
		return;
	}
	m = emit(fetch, CAPACITY, &length);
	LM_CHECK(m != NULL && framing(m, length, zero_key));
	free(m);

	lm_cadr_fetch_store(fetch, 01234, UINT64_C(0x123456789abc));
	(void)lm_cadr_fetch_digest(fetch, digest);
	m = emit(fetch, CAPACITY, &length);
	LM_CHECK(m != NULL && framing(m, length, key));
	LM_CHECK(memcmp(key, version, sizeof version) == 0);
	LM_CHECK(memcmp(key + sizeof version, digest, sizeof digest) == 0);
	LM_CHECK(memcmp(zero_key, version, sizeof version) == 0);
	LM_CHECK(memcmp(zero_key + sizeof version, digest, sizeof digest) != 0);
	free(m);
	free(storage);
}

LM_TEST(jit_two_emissions_of_one_control_store_are_identical)
{
	void *storage_a, *storage_b;
	lm_cadr_fetch_t *a = fetch_new(&storage_a);
	lm_cadr_fetch_t *b = fetch_new(&storage_b);
	size_t length_a = 0, length_b = 0;
	uint8_t *ma, *mb;

	if (a == NULL || b == NULL) {
		LM_CHECK(a != NULL && b != NULL);
		free(storage_a);
		free(storage_b);
		return;
	}
	for (uint32_t address = 0; address < LM_CADR_CONTROL_STORE_WORDS; address += 97) {
		lm_cadr_fetch_store(a, address, UINT64_C(0x9e3779b97f4a) * address & UINT64_C(0xffffffffffff));
		lm_cadr_fetch_store(b, address, UINT64_C(0x9e3779b97f4a) * address & UINT64_C(0xffffffffffff));
	}
	ma = emit(a, CAPACITY, &length_a);
	mb = emit(b, CAPACITY, &length_b);
	LM_CHECK(ma != NULL && mb != NULL && length_a == length_b && memcmp(ma, mb, length_a) == 0);
	free(ma);
	free(mb);
	free(storage_a);
	free(storage_b);
}

LM_TEST(jit_a_capacity_below_the_module_size_gives_too_large)
{
	void *storage;
	lm_cadr_fetch_t *fetch = fetch_new(&storage);
	size_t length = 0, refused = 1;
	uint8_t *m = fetch != NULL ? emit(fetch, CAPACITY, &length) : NULL;
	uint8_t *exact;
	static const size_t below[] = { 0, 1, 7, 8, 100, 16000 };

	LM_CHECK(m != NULL && length > LM_T1_SLOT_COUNT);
	if (m == NULL) {
		free(storage);
		return;
	}
	exact = emit(fetch, length, &refused);
	LM_CHECK(exact != NULL && refused == length && memcmp(exact, m, length) == 0);
	free(exact);
	for (size_t i = 0; i <= sizeof below / sizeof below[0]; i++) {
		size_t capacity = i < sizeof below / sizeof below[0] ? below[i] : length - 1;
		uint8_t *out = malloc(capacity + 1);

		refused = 1;
		LM_CHECK(out != NULL && lm_jit_emit(fetch, NULL, out, capacity, &refused) == LM_JIT_TOO_LARGE &&
		    refused == 0);
		free(out);
	}
	free(m);
	free(storage);
}

/* Words (4.1, section 10's generator) */

#define WORDS LM_CADR_CONTROL_STORE_WORDS
#define FIELD(name, value) \
	(((uint64_t)(value) & ((UINT64_C(1) << LM_CADR_F_##name##_SIZE) - 1)) << LM_CADR_F_##name##_POS)
/* A word every stage declines: the statistics bit is stop form S1. */
#define DECLINED FIELD(STATISTICS, 1)
#define ALU_WORD FIELD(OPCODE, LM_CADR_CLASS_ALU)
#define BYTE_WORD FIELD(OPCODE, LM_CADR_CLASS_BYTE)
/* M memory and A memory sources, an A-memory destination, SETM onto the bus. */
#define SCRATCHPAD_SOURCES (FIELD(M_ADDRESS, 3) | FIELD(A_SOURCE, 0555))
#define A_DESTINATION (FIELD(DEST_A_SELECT, 1) | FIELD(DEST_A_ADDRESS, 0707))
#define SETM (FIELD(ALU_FUNCTION, LM_CADR_ALU_SETM) | FIELD(OUTPUT_BUS, LM_CADR_OBUS_OUTPUT_SELECTOR_NORMAL))
#define CALL(op) ((uint8_t)(1u << LM_T1_OP_##op))

#define JUMP_WORD FIELD(OPCODE, LM_CADR_CLASS_JUMP)
#define DISPATCH_WORD FIELD(OPCODE, LM_CADR_CLASS_DISPATCH)
/* JUMP conditions: one that may hold, one that always does (4.2 rule 4), one that never does. */
#define JUMP_IF_LESS (FIELD(JUMP_TEST_KIND, 1) | FIELD(JUMP_TEST, LM_CADR_JCOND_JUMP_LESS_THAN))
#define JUMP_ALWAYS (FIELD(JUMP_TEST_KIND, 1) | FIELD(JUMP_TEST, LM_CADR_JCOND_JUMP_ALWAYS))
#define JUMP_NEVER (JUMP_ALWAYS | FIELD(JUMP_INVERT, 1))

LM_TEST(jit_compiles_every_class_but_stop_forms_memory_writes_and_halts)
{
	static const struct {
		uint64_t word;
		bool compiled;
	} cases[] = {
		{ 0, true }, /* ALU: M memory 0 to M memory 0 and its A copy */
		{ ALU_WORD | SCRATCHPAD_SOURCES | A_DESTINATION | SETM, true },
		{ BYTE_WORD | FIELD(BYTE_MODE, 2), true },
		{ BYTE_WORD, true },                      /* mode 0: a census form, not a stop */
		{ ALU_WORD | FIELD(OUTPUT_BUS, 0) | 1, true }, /* output bus 0: a census form */
		{ ALU_WORD | DECLINED, false },             /* S1 */
		{ ALU_WORD | FIELD(DEST_UNUSED_24, 1), false }, /* S3 */
		/* Bit 24 with bit 25: no effect, no stop. */
		{ BYTE_WORD | A_DESTINATION | FIELD(DEST_UNUSED_24, 1) | FIELD(BYTE_MODE, 3), true },
		{ BYTE_WORD | FIELD(DEST_FUNCTIONAL, 3), false }, /* S4 */
		{ JUMP_WORD, true },
		{ JUMP_WORD | JUMP_IF_LESS | FIELD(JUMP_TRANSFER, LM_CADR_XFER_RETURN) | FIELD(POPJ, 1), true },
		{ JUMP_WORD | FIELD(JUMP_TRANSFER, LM_CADR_XFER_WRITE_I_MEM), false }, /* writes the control store */
		{ JUMP_WORD | FIELD(MISC, LM_CADR_MISC_HALT_CONS), false },             /* halts */
		{ JUMP_WORD | FIELD(MISC, LM_CADR_MISC_INSTRUCTION_STREAM), true },     /* a census form */
		{ JUMP_WORD | FIELD(JUMP_TEST_KIND, 1), false },                        /* S6: condition 0 */
		{ DISPATCH_WORD, true },
		{ DISPATCH_WORD | FIELD(MISC, LM_CADR_MISC_INSTRUCTION_STREAM) | FIELD(POPJ, 1), true },
		{ DISPATCH_WORD | FIELD(MISC, LM_CADR_MISC_WRITE_DISPATCH_RAM), false }, /* writes dispatch memory */
		{ DISPATCH_WORD | FIELD(MISC, LM_CADR_MISC_HALT_CONS), true }, /* halts only a JUMP */
		{ DISPATCH_WORD | FIELD(DISPATCH_UNUSED_23, 1), true },        /* a census form */
	};

	for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++)
		LM_CHECK(lm_jit_compiled(cases[i].word) == cases[i].compiled);
}

/* lm_cadr_alu()'s term(), as T0 states it. */
static uint32_t
term(uint32_t table, uint32_t m, uint32_t a)
{
	return ((table & 1u) ? ~m & ~a : 0) | ((table & 2u) ? ~m & a : 0) | ((table & 4u) ? m & ~a : 0) |
	       ((table & 8u) ? m & a : 0);
}

/* The table of inline forms states each ALU function as lm_cadr_alu() computes it. */
LM_TEST(jit_alu_forms_agree_with_lm_cadr_alu)
{
	static const uint32_t values[] = { 0, 1, 2, 0x7fffffffu, 0x80000000u, 0x80000001u, 0xfffffffeu,
	    0xffffffffu, 0x12345678u, 0xdeadbeefu };
	const size_t count = sizeof values / sizeof values[0];

	for (uint32_t function = 0; function < 32; function++) {
		const lm_jit_alu_form_t *form = lm_jit_alu_form(function);

		for (uint32_t c = 0; c < 2; c++)
			for (size_t i = 0; i < count * count; i++) {
				uint32_t m = values[i / count], a = values[i % count];
				lm_cadr_alu_out_t t0 = lm_cadr_alu(function, c, m, a);
				uint32_t value = term(form->terms[0], m, a), sign = value >> 31;

				if (form->arithmetic) {
					int64_t exact = form->constant + (int64_t)c;

					for (size_t k = 0; k < 2; k++) {
						int64_t t = (int32_t)term(form->terms[k], m, a);

						exact += form->negates[k] ? -t : t;
					}
					value = (uint32_t)exact;
					sign = (uint32_t)((uint64_t)exact >> 32) & 1u;
				}
				LM_CHECK(value == t0.value && sign == t0.sign);
			}
	}
}


/*
 * The cut (4.2) of a store of zeros, every word compiled: blocks of 32
 * words, the last ending at 16,383; with a POPJ word at 10, which ends
 * its block; and with a declined word at 100, in no block.
 */
LM_TEST(jit_cut_ends_blocks_at_32_words_a_popj_and_a_declined_word)
{
	static uint32_t slot[WORDS];
	void *storage;
	lm_cadr_fetch_t *fetch = fetch_new(&storage);
	size_t length = 0;
	uint8_t *m = fetch != NULL ? emit(fetch, CAPACITY, &length) : NULL;

	LM_CHECK(m != NULL && validates(m, length));
	LM_CHECK(m != NULL && function_count(m, length) == WORDS / 32 + 1 && read_slots(m, length, slot));
	for (uint32_t a = 0; m != NULL && a < WORDS; a += 31)
		LM_CHECK(slot[a] == a / 32);
	free(m);

	if (fetch != NULL) {
		lm_cadr_fetch_store(fetch, 10, FIELD(POPJ, 1));
		lm_cadr_fetch_store(fetch, 100, DECLINED);
	}
	m = fetch != NULL ? emit(fetch, CAPACITY, &length) : NULL;
	LM_CHECK(m != NULL && validates(m, length) && read_slots(m, length, slot));
	if (m != NULL) {
		uint32_t declining = function_count(m, length) - 1;

		/* [0, 10], [11, 42], [43, 74], [75, 99], [101, 132], ..., [16357, 16383] */
		LM_CHECK(slot[0] == 0 && slot[10] == 0 && slot[11] == 1 && slot[42] == 1 && slot[43] == 2);
		LM_CHECK(slot[99] == 3 && slot[100] == declining && slot[101] == 4 && slot[132] == 4);
		LM_CHECK(slot[16383] == declining - 1 && slot[16383 - 26] == declining - 1 &&
		    slot[16383 - 27] == declining - 2);
	}
	free(m);
	free(storage);
}

/*
 * Rules 2 and 4 of the cut (4.2) in a store of zeros: a DISPATCH at 10 is
 * a block of its own and ends the block before it; a JUMP that always
 * transfers, at 20, ends its block; a JUMP that may and one that never
 * transfers, at 30 and 35, do not.
 */
LM_TEST(jit_cut_gives_a_dispatch_a_block_of_its_own_and_ends_after_a_jump_that_always_transfers)
{
	static uint32_t slot[WORDS];
	void *storage;
	lm_cadr_fetch_t *fetch = fetch_new(&storage);
	size_t length = 0;
	uint8_t *m;

	if (fetch != NULL) {
		lm_cadr_fetch_store(fetch, 10, DISPATCH_WORD);
		lm_cadr_fetch_store(fetch, 20, JUMP_WORD | JUMP_ALWAYS);
		lm_cadr_fetch_store(fetch, 30, JUMP_WORD | JUMP_IF_LESS);
		lm_cadr_fetch_store(fetch, 35, JUMP_WORD | JUMP_NEVER);
	}
	m = fetch != NULL ? emit(fetch, CAPACITY, &length) : NULL;
	LM_CHECK(m != NULL && validates(m, length) && read_slots(m, length, slot));
	/* [0, 9], [10], [11, 20], [21, 52], [53, 84], ... */
	LM_CHECK(m != NULL && slot[0] == 0 && slot[9] == 0 && slot[10] == 1 && slot[11] == 2 && slot[20] == 2);
	LM_CHECK(m != NULL && slot[21] == 3 && slot[30] == 3 && slot[35] == 3 && slot[52] == 3 && slot[53] == 4);
	free(m);
	free(storage);
}

/* A generated word and the operations its step calls with inline forms. */
typedef struct generated {
	uint64_t word;
	uint8_t calls;
} generated_t;

/*
 * Section 10's generator: every value of each field that selects
 * different code. For ALU and BYTE words, the ALU's function, conditional
 * bit, carry, output bus and Q control in every combination; every M
 * source and every functional destination; the POPJ bit; each BYTE mode
 * with each misc, and each mode the byte form covers with every rotation
 * and length. For a JUMP, each transfer with and without N and POPJ,
 * under a bit test and a condition that may hold, one that always does
 * and one that never does. A DISPATCH's fields select no code, since its
 * operation decodes them; it is generated with each that the operation
 * reads. A word with a stop form or a memory write is generated too, and
 * must be declined. The positions are the layouts of the test below.
 */
static size_t
generate(generated_t *out)
{
	static const uint64_t conditions[] = { FIELD(JUMP_TEST, 5), JUMP_IF_LESS, JUMP_ALWAYS, JUMP_NEVER };
	static const uint64_t declined[] = { JUMP_WORD | FIELD(JUMP_TRANSFER, LM_CADR_XFER_WRITE_I_MEM),
		JUMP_WORD | FIELD(MISC, LM_CADR_MISC_HALT_CONS), JUMP_WORD | FIELD(JUMP_TEST_KIND, 1),
		DISPATCH_WORD | FIELD(MISC, LM_CADR_MISC_WRITE_DISPATCH_RAM) };
	static const uint64_t dispatches[] = { 0, FIELD(POPJ, 1) | FIELD(DISPATCH_PUSH_OWN_ADDRESS, 1),
		FIELD(DISPATCH_ADVANCE_STREAM, 1) | FIELD(MISC, LM_CADR_MISC_INSTRUCTION_STREAM),
		FIELD(DISPATCH_MAP, 3) | FIELD(DISPATCH_LENGTH, 7) | FIELD(DISPATCH_ADDRESS, 01234) };
	size_t n = 0;

	for (uint32_t i = 0; i < 2 * 32 * 2 * 4 * 4; i++) {
		uint32_t conditional = i & 1u, function = (i >> 1) & 31u, carry = (i >> 6) & 1u;
		uint32_t bus = (i >> 7) & 3u, q = (i >> 9) & 3u;

		out[n++] = (generated_t){ ALU_WORD | SCRATCHPAD_SOURCES | A_DESTINATION |
		    FIELD(ALU_CONDITIONAL, conditional) | FIELD(ALU_FUNCTION, function) | FIELD(CARRY_IN, carry) |
		    FIELD(OUTPUT_BUS, bus) | FIELD(Q_CONTROL, q), conditional ? CALL(ALU) : 0 };
	}
	for (uint32_t code = 0; code < 32; code++) {
		bool plain = code == LM_CADR_MSRC_Q_R || code == LM_CADR_MSRC_VMA ||
		             code == LM_CADR_MSRC_READ_MEMORY_DATA;
		uint64_t source = FIELD(M_FUNCTIONAL, 1) | FIELD(M_ADDRESS, code) | FIELD(A_SOURCE, 01777);
		uint64_t destination = FIELD(DEST_FUNCTIONAL, code) | FIELD(DEST_M_ADDRESS, 037);

		out[n++] = (generated_t){ ALU_WORD | source | A_DESTINATION | SETM, plain ? 0 : CALL(READ_SOURCES) };
		out[n++] = (generated_t){ ALU_WORD | SCRATCHPAD_SOURCES | destination | SETM,
		    code == LM_CADR_DEST_NONE ? 0 : CALL(WRITE_DESTINATION) };
		out[n++] = (generated_t){ BYTE_WORD | source | destination | FIELD(BYTE_MODE, 3),
		    (plain ? 0 : CALL(READ_SOURCES)) | (code == LM_CADR_DEST_NONE ? 0 : CALL(WRITE_DESTINATION)) };
	}
	out[n++] = (generated_t){ ALU_WORD | SCRATCHPAD_SOURCES | A_DESTINATION | SETM | FIELD(POPJ, 1), CALL(RETURN) };
	out[n++] = (generated_t){ BYTE_WORD | SCRATCHPAD_SOURCES | A_DESTINATION | FIELD(BYTE_MODE, 1) |
	    FIELD(POPJ, 1), CALL(RETURN) };
	for (uint32_t i = 0; i < 4 * 4; i++) {
		uint32_t mode = i & 3u, misc = i >> 2;

		out[n++] = (generated_t){ BYTE_WORD | SCRATCHPAD_SOURCES | A_DESTINATION | FIELD(BYTE_MODE, mode) |
		    FIELD(MISC, misc) | FIELD(ROTATION, 17) | FIELD(BYTE_LENGTH_MINUS_1, 7),
		    mode == 0 || misc == LM_CADR_MISC_INSTRUCTION_STREAM ? CALL(BYTE) : 0 };
	}
	/* Each inline mode with every rotation and length, so every mask constant. */
	for (uint32_t i = 0; i < 3 * 32 * 32; i++) {
		uint32_t mode = 1 + i / 1024, rotation = (i >> 5) & 31u, length = i & 31u;

		out[n++] = (generated_t){ BYTE_WORD | SCRATCHPAD_SOURCES | A_DESTINATION | FIELD(BYTE_MODE, mode) |
		    FIELD(ROTATION, rotation) | FIELD(BYTE_LENGTH_MINUS_1, length), 0 };
	}
	for (uint32_t i = 0; i < 3 * 2 * 2 * 4; i++) {
		uint32_t transfer = i % 3u, n_bit = (i / 3u) & 1u, popj = (i / 6u) & 1u;

		out[n++] = (generated_t){ JUMP_WORD | SCRATCHPAD_SOURCES | conditions[i / 12u] |
		    FIELD(JUMP_TRANSFER, transfer) | FIELD(JUMP_N, n_bit) | FIELD(POPJ, popj) | FIELD(JUMP_NEW_PC, 05000 + i),
		    CALL(JUMP_CONDITION) | CALL(JUMP_TRANSFER) | (popj ? CALL(RETURN) : 0) };
	}
	for (size_t i = 0; i < sizeof dispatches / sizeof dispatches[0]; i++)
		out[n++] = (generated_t){ DISPATCH_WORD | SCRATCHPAD_SOURCES | dispatches[i], CALL(DISPATCH) };
	for (size_t i = 0; i < sizeof declined / sizeof declined[0]; i++)
		out[n++] = (generated_t){ declined[i], 0 };
	return n;
}

/* Every operation a compiled word's step calls without inline forms (rule 1 of 5.4). */
static uint8_t
every_call(const lm_cadr_fields_t *f)
{
	switch (f->opcode) {
	case LM_CADR_CLASS_JUMP:
		return CALL(READ_SOURCES) | CALL(JUMP_CONDITION) | CALL(JUMP_TRANSFER) | (f->popj ? CALL(RETURN) : 0);
	case LM_CADR_CLASS_DISPATCH:
		return CALL(READ_SOURCES) | CALL(DISPATCH);
	default:
		return CALL(READ_SOURCES) | CALL(WRITE_DESTINATION) |
		       (f->opcode == LM_CADR_CLASS_ALU ? CALL(ALU) : CALL(BYTE)) | (f->popj ? CALL(RETURN) : 0);
	}
}

/* Whether the cut ends a block after word (4.2 rules 2 and 4), as the design states it. */
static bool
ends_block(uint64_t word)
{
	const lm_cadr_fields_t f = lm_cadr_decode(word);

	return f.opcode == LM_CADR_CLASS_DISPATCH || f.popj ||
	       (f.opcode == LM_CADR_CLASS_JUMP && f.jump_test_kind && f.jump_test == LM_CADR_JCOND_JUMP_ALWAYS &&
	        !f.jump_invert);
}

/*
 * Every generated word W in each position a step can take, three
 * addresses a word: [W, W, declined] puts W first and later in its block,
 * and is a JUMP's tail where W is one; [P, W, declined] makes W the tail
 * of each prefix P, a JUMP's branch (constant unpc), a JUMP's call with N
 * (an inhibited tail), a JUMP's return and a POPJ (loaded unpc) and a
 * DISPATCH (loaded unpc and inhibit). Each layout is emitted with and
 * without inline forms; each module validates, every word is compiled as
 * lm_jit_compiled says, and the report gives each address its own step's
 * calls, never those of a tail copy of it.
 */
LM_TEST(jit_every_generated_word_in_every_position_emits_a_module_that_validates)
{
	static generated_t words[WORDS / 3];
	static lm_jit_report_t report;
	static const generated_t prefixes[] = { { 0, 0 },
		{ JUMP_WORD | SCRATCHPAD_SOURCES | JUMP_IF_LESS | FIELD(JUMP_NEW_PC, 07777),
		    CALL(JUMP_CONDITION) | CALL(JUMP_TRANSFER) },
		{ JUMP_WORD | SCRATCHPAD_SOURCES | JUMP_IF_LESS | FIELD(JUMP_TRANSFER, LM_CADR_XFER_CALL) | FIELD(JUMP_N, 1),
		    CALL(JUMP_CONDITION) | CALL(JUMP_TRANSFER) },
		{ JUMP_WORD | SCRATCHPAD_SOURCES | JUMP_IF_LESS | FIELD(JUMP_TRANSFER, LM_CADR_XFER_RETURN),
		    CALL(JUMP_CONDITION) | CALL(JUMP_TRANSFER) },
		{ ALU_WORD | SCRATCHPAD_SOURCES | A_DESTINATION | SETM | FIELD(POPJ, 1), CALL(RETURN) },
		{ DISPATCH_WORD | SCRATCHPAD_SOURCES, CALL(DISPATCH) } };
	size_t count = generate(words);
	void *storage;
	lm_cadr_fetch_t *fetch = fetch_new(&storage);
	uint8_t *out = malloc(LM_T1_MODULE_BYTES);

	LM_CHECK(count <= WORDS / 3);
	if (fetch == NULL || out == NULL || count > WORDS / 3) {
		LM_CHECK(fetch != NULL && out != NULL);
		free(out);
		free(storage);
		return;
	}
	for (size_t layout = 0; layout < sizeof prefixes / sizeof prefixes[0]; layout++) {
		uint32_t blocks = 0;

		for (uint32_t a = 0; a < WORDS; a++)
			lm_cadr_fetch_store(fetch, a, DECLINED);
		for (size_t i = 0; i < count; i++) {
			uint64_t first = layout == 0 ? words[i].word : prefixes[layout].word;

			lm_cadr_fetch_store(fetch, (uint32_t)(3 * i), first);
			lm_cadr_fetch_store(fetch, (uint32_t)(3 * i + 1), words[i].word);
			if (layout == 0 && lm_jit_compiled(words[i].word))
				blocks += ends_block(words[i].word) ? 2 : 1;
		}
		for (int no_inline = 0; no_inline < 2; no_inline++) {
			lm_jit_options_t options = { .no_inline_forms = no_inline != 0, .report = &report };
			uint8_t prefix_calls = 0;
			size_t length = 0;

			LM_CHECK(lm_jit_emit(fetch, &options, out, LM_T1_MODULE_BYTES, &length) == LM_JIT_OK);
			LM_CHECK(validates(out, length));
			LM_CHECK(layout != 0 || function_count(out, length) == blocks + 1);
			if (layout != 0) {
				const lm_cadr_fields_t f = lm_cadr_decode(prefixes[layout].word);

				prefix_calls = no_inline ? every_call(&f) : prefixes[layout].calls;
			}
			for (size_t i = 0; i < count; i++) {
				const lm_cadr_fields_t f = lm_cadr_decode(words[i].word);
				bool compiled = lm_jit_compiled(words[i].word);
				uint8_t calls = !compiled ? 0 : no_inline ? every_call(&f) : words[i].calls;
				uint32_t a = (uint32_t)(3 * i);

				LM_CHECK(report.compiled[a] == (layout != 0 || compiled));
				LM_CHECK(report.calls[a] == (layout != 0 ? prefix_calls : calls));
				LM_CHECK(report.compiled[a + 1] == compiled && report.calls[a + 1] == calls);
				LM_CHECK(!report.compiled[a + 2] && report.calls[a + 2] == 0);
			}
		}
	}
	free(out);
	free(storage);
}

/*
 * The tail test's byte patterns. They spell the opcodes as literal bytes
 * from the WebAssembly specification, not the emitter's names, so that a
 * wrong encoding in the emitter is not repeated in the expectation.
 */

/* The signed LEB128 of an i32 or i64 constant's value. */
static size_t
put_sleb(int64_t value, uint8_t *out)
{
	size_t n = 0;

	for (;;) {
		uint8_t byte = (uint8_t)(value & 0x7f);

		value >>= 7;
		if ((value == 0 && !(byte & 0x40)) || (value == -1 && (byte & 0x40))) {
			out[n++] = byte;
			return n;
		}
		out[n++] = byte | 0x80;
	}
}

static size_t
put_uleb(uint32_t value, uint8_t *out)
{
	size_t n = 0;

	do {
		uint8_t byte = value & 0x7f;

		value >>= 7;
		out[n++] = value != 0 ? (uint8_t)(byte | 0x80) : byte;
	} while (value != 0);
	return n;
}

/* How many times needle occurs in the module. */
static size_t
occurrences(const uint8_t *m, size_t length, const uint8_t *needle, size_t size)
{
	size_t found = 0;

	for (size_t i = 0; i + size <= length; i++)
		found += memcmp(m + i, needle, size) == 0;
	return found;
}

/* Rule 1's store of word: as many as the steps emitted for it, its own and tail copies. */
static size_t
copies(const uint8_t *m, size_t length, uint64_t word)
{
	uint8_t needle[24];
	size_t n = 0;

	needle[n++] = 0x42; /* i64.const word; i64.store align 3 at WORD */
	n += put_sleb((int64_t)word, needle + n);
	needle[n++] = 0x37;
	needle[n++] = 0x03;
	n += put_uleb(LM_T1_WORKING_WORD_OFFSET, needle + n);
	return occurrences(m, length, needle, n);
}

/* upc stored from a constant: i32.const value; i32.store at UPC. */
static size_t
constant_upcs(const uint8_t *m, size_t length, uint32_t value)
{
	uint8_t needle[16];
	size_t n = 0;

	needle[n++] = 0x41;
	n += put_sleb(value, needle + n);
	needle[n++] = 0x36;
	needle[n++] = 0x02;
	n += put_uleb(LM_T1_MACHINE_UPC_OFFSET, needle + n);
	return occurrences(m, length, needle, n);
}

_Static_assert(LOCAL_MACHINE < 0x80, "the local's index is a one-byte LEB128");

/* upc stored from unpc: the machine's address; i32.load UNPC; i32.const 16,383; i32.and; i32.store at UPC. */
static size_t
loaded_upcs(const uint8_t *m, size_t length)
{
	uint8_t needle[24];
	size_t n = 0;

	needle[n++] = 0x20;
	needle[n++] = LOCAL_MACHINE;
	needle[n++] = 0x28;
	needle[n++] = 0x02;
	n += put_uleb(LM_T1_MACHINE_UNPC_OFFSET, needle + n);
	needle[n++] = 0x41;
	n += put_sleb(WORDS - 1, needle + n);
	needle[n++] = 0x71;
	needle[n++] = 0x36;
	needle[n++] = 0x02;
	n += put_uleb(LM_T1_MACHINE_UPC_OFFSET, needle + n);
	return occurrences(m, length, needle, n);
}

/* The tail's test of inhibit: i32.load8_u INHIBIT; if. */
static size_t
inhibit_tests(const uint8_t *m, size_t length)
{
	uint8_t needle[16];
	size_t n = 0;

	needle[n++] = 0x20;
	needle[n++] = LOCAL_MACHINE;
	needle[n++] = 0x2d;
	needle[n++] = 0x00;
	n += put_uleb(LM_T1_MACHINE_INHIBIT_OFFSET, needle + n);
	needle[n++] = 0x04;
	needle[n++] = 0x40;
	return occurrences(m, length, needle, n);
}

/* Operation op's call: entry op of the vector, then the indirect call of the operation type. */
static size_t
calls_of(const uint8_t *m, size_t length, uint32_t op)
{
	const uint8_t needle[] = { 0x28, 0x02, (uint8_t)(op * LM_T1_OP_ENTRY_BYTES), 0x11, LM_T1_TYPE_OPERATION, 0x00 };

	return occurrences(m, length, needle, sizeof needle);
}

/* Rule 5's test of md_due: the machine's address; i32.load MD_DUE; if. One for each step emitted. */
static size_t
md_deliveries(const uint8_t *m, size_t length)
{
	uint8_t needle[16];
	size_t n = 0;
	_Static_assert(LM_T1_MACHINE_MD_DUE_WIDTH == 4, "md_due is an i32");

	needle[n++] = 0x20;
	needle[n++] = LOCAL_MACHINE;
	needle[n++] = 0x28;
	needle[n++] = 0x02;
	n += put_uleb(LM_T1_MACHINE_MD_DUE_OFFSET, needle + n);
	needle[n++] = 0x04;
	needle[n++] = 0x40;
	return occurrences(m, length, needle, n);
}

/*
 * The tail (4.4), counted by the copies of each word's rule 1 in a store
 * of declined words: a JUMP's branch, a POPJ, a JUMP's return and a
 * DISPATCH each emit the word after them a second time; a tail's own
 * transfer has no tail; a declined word or a DISPATCH after a transfer is
 * no tail, but for a declined word a constant N inhibits; address 16,383's
 * tail is address 0, here inhibited. A branch's tail stores its target as
 * a constant, a return's and a DISPATCH's load unpc, and only a DISPATCH's
 * tests inhibit. Every step emitted, own or tail, delivers MD. The report
 * gives address 0 its own step's call of ALU, not the inhibited tail's
 * nothing, though that tail is emitted last. A declined word ORed into a
 * distinct word makes a declined word whose copies can be counted.
 */
LM_TEST(jit_a_transfer_emits_the_next_step_as_its_tail_from_the_state_it_left)
{
	const uint64_t branch = JUMP_WORD | SCRATCHPAD_SOURCES | JUMP_IF_LESS | FIELD(JUMP_NEW_PC, 05555);
	const uint64_t inhibiting = branch | FIELD(JUMP_N, 1);
	const uint64_t returning = JUMP_WORD | SCRATCHPAD_SOURCES | JUMP_IF_LESS |
	                           FIELD(JUMP_TRANSFER, LM_CADR_XFER_RETURN);
	const uint64_t popj = ALU_WORD | SCRATCHPAD_SOURCES | A_DESTINATION | SETM | FIELD(POPJ, 1);
	const uint64_t second = JUMP_WORD | SCRATCHPAD_SOURCES | JUMP_IF_LESS | FIELD(JUMP_NEW_PC, 04444);
	const uint64_t dispatch = DISPATCH_WORD | SCRATCHPAD_SOURCES | FIELD(DISPATCH_ADDRESS, 0777);
	static lm_jit_report_t report;
	lm_jit_options_t options = { .report = &report };
	uint64_t word[9];
	void *storage;
	lm_cadr_fetch_t *fetch = fetch_new(&storage);
	size_t length = 0;
	uint8_t *m;

	for (uint32_t i = 0; i < 9; i++)
		word[i] = ALU_WORD | SCRATCHPAD_SOURCES | SETM | FIELD(DEST_A_SELECT, 1) | FIELD(DEST_A_ADDRESS, 01000 + i);
	if (fetch == NULL) {
		LM_CHECK(fetch != NULL);
		return;
	}
	for (uint32_t a = 0; a < WORDS; a++)
		lm_cadr_fetch_store(fetch, a, DECLINED);
	lm_cadr_fetch_store(fetch, 100, branch);
	lm_cadr_fetch_store(fetch, 101, word[1]);
	lm_cadr_fetch_store(fetch, 200, popj);
	lm_cadr_fetch_store(fetch, 201, word[2]);
	lm_cadr_fetch_store(fetch, 300, dispatch);
	lm_cadr_fetch_store(fetch, 301, word[3]);
	lm_cadr_fetch_store(fetch, 400, branch);
	lm_cadr_fetch_store(fetch, 401, second);
	lm_cadr_fetch_store(fetch, 402, word[4]);
	lm_cadr_fetch_store(fetch, 500, returning);
	lm_cadr_fetch_store(fetch, 501, word[5]);
	lm_cadr_fetch_store(fetch, 600, branch);
	lm_cadr_fetch_store(fetch, 601, DECLINED | word[6]);
	lm_cadr_fetch_store(fetch, 700, inhibiting);
	lm_cadr_fetch_store(fetch, 701, DECLINED | word[7]);
	lm_cadr_fetch_store(fetch, 800, branch);
	lm_cadr_fetch_store(fetch, 801, dispatch | FIELD(DISPATCH_LENGTH, 1));
	word[0] |= FIELD(ALU_CONDITIONAL, 1);
	lm_cadr_fetch_store(fetch, 0, word[0]);
	lm_cadr_fetch_store(fetch, WORDS - 1, inhibiting);
	m = malloc(CAPACITY);
	LM_CHECK(m != NULL && lm_jit_emit(fetch, &options, m, CAPACITY, &length) == LM_JIT_OK);
	LM_CHECK(m != NULL && validates(m, length));
	LM_CHECK(report.calls[0] == CALL(ALU) && report.calls[WORDS - 1] == (CALL(JUMP_CONDITION) | CALL(JUMP_TRANSFER)));
	if (m != NULL) {
		LM_CHECK(copies(m, length, word[0]) == 2 && copies(m, length, word[1]) == 2);
		LM_CHECK(copies(m, length, word[2]) == 2 && copies(m, length, word[3]) == 2);
		LM_CHECK(copies(m, length, second) == 2 && copies(m, length, word[4]) == 2);
		LM_CHECK(copies(m, length, word[5]) == 2);
		LM_CHECK(copies(m, length, DECLINED | word[6]) == 0 && copies(m, length, DECLINED | word[7]) == 1);
		LM_CHECK(copies(m, length, dispatch | FIELD(DISPATCH_LENGTH, 1)) == 1);
		/* The branches' tails at 101, 401, 0 and the inhibited one at 701, none at 601 or 801; 402. */
		LM_CHECK(constant_upcs(m, length, 05555) == 4 && constant_upcs(m, length, 04444) == 1);
		/* The tails after the POPJ at 200, the DISPATCH at 300 and the return at 500. */
		LM_CHECK(loaded_upcs(m, length) == 3 && inhibit_tests(m, length) == 1);
		/* 17 compiled words' own steps; the tails at 101, 201, 301, 401, 402, 501, 701 and 0. */
		LM_CHECK(md_deliveries(m, length) == 17 + 8);
		/* Only the POPJ at 200 calls RETURN; the JUMP at 500 returns through JUMP_TRANSFER. */
		LM_CHECK(calls_of(m, length, LM_T1_OP_RETURN) == 1);
	}
	free(m);
	free(storage);
}

/*
 * The POPJ bit (5.5): a JUMP's is returned by the emitter only where the
 * JUMP does not transfer, a taken JUMP cancelling it, so a lone JUMP with
 * POPJ calls RETURN once, outside its taken path; a DISPATCH's is its
 * operation's, so the emitter calls RETURN for none.
 */
LM_TEST(jit_popj_is_returned_once_for_a_jump_and_never_for_a_dispatch)
{
	const uint64_t words[] = { JUMP_WORD | SCRATCHPAD_SOURCES | JUMP_IF_LESS | FIELD(POPJ, 1),
		DISPATCH_WORD | SCRATCHPAD_SOURCES | FIELD(POPJ, 1) };
	void *storage;
	lm_cadr_fetch_t *fetch = fetch_new(&storage);

	for (size_t i = 0; fetch != NULL && i < sizeof words / sizeof words[0]; i++) {
		size_t length = 0;
		uint8_t *m;

		for (uint32_t a = 0; a < WORDS; a++)
			lm_cadr_fetch_store(fetch, a, DECLINED);
		lm_cadr_fetch_store(fetch, 100, words[i]);
		m = emit(fetch, CAPACITY, &length);
		LM_CHECK(m != NULL && validates(m, length));
		LM_CHECK(m != NULL && calls_of(m, length, LM_T1_OP_RETURN) == (i == 0 ? 1u : 0u));
		free(m);
	}
	LM_CHECK(fetch != NULL);
	free(storage);
}

/* An argument of an operation's call: the local of a step's value, or the constant zero. */
enum { ZERO = 0xff };

/*
 * Operation op's call (5.2): the working values, each argument of the
 * design's table, the vector's address and entry op, the call_indirect;
 * and after the status test, the yields loaded into their locals.
 */
static size_t
call_prefix(uint32_t op, uint8_t *out)
{
	static const uint8_t arguments[LM_T1_OPERATIONS][3] = {
		[LM_T1_OP_READ_SOURCES] = { ZERO, ZERO, ZERO },
		[LM_T1_OP_WRITE_DESTINATION] = { 4, ZERO, ZERO },
		[LM_T1_OP_JUMP_CONDITION] = { 2, 3, ZERO },
		[LM_T1_OP_JUMP_TRANSFER] = { ZERO, ZERO, ZERO },
		[LM_T1_OP_RETURN] = { ZERO, ZERO, ZERO },
		[LM_T1_OP_DISPATCH] = { 2, 3, ZERO },
		[LM_T1_OP_ALU] = { 2, 3, ZERO },
		[LM_T1_OP_BYTE] = { 2, 3, ZERO },
	};
	size_t n = 0;

	out[n++] = 0x20;
	out[n++] = 0x00;
	for (size_t i = 0; i < 3; i++) {
		out[n++] = arguments[op][i] == ZERO ? 0x41 : 0x20;
		out[n++] = arguments[op][i] == ZERO ? 0x00 : arguments[op][i];
	}
	out[n++] = 0x20;
	out[n++] = 0x00;
	out[n++] = 0x28;
	out[n++] = 0x02;
	out[n++] = LM_T1_WORKING_OPS_OFFSET;
	out[n++] = 0x28;
	out[n++] = 0x02;
	out[n++] = (uint8_t)(op * LM_T1_OP_ENTRY_BYTES);
	out[n++] = 0x11;
	out[n++] = LM_T1_TYPE_OPERATION;
	out[n++] = 0x00;
	return n;
}

/* The loads of what op yields: M_VALUE and A_VALUE into M and A, or RESULT; 0 bytes for nothing. */
static size_t
yield_loads(uint32_t op, uint8_t *out)
{
	static const uint8_t sources[] = { 0x20, 0x00, 0x28, 0x02, LM_T1_WORKING_M_VALUE_OFFSET, 0x21, 0x02,
	    0x20, 0x00, 0x28, 0x02, LM_T1_WORKING_A_VALUE_OFFSET, 0x21, 0x03 };
	static const uint8_t result[] = { 0x20, 0x00, 0x28, 0x02, LM_T1_WORKING_RESULT_OFFSET, 0x21, 0x04 };

	switch (op) {
	case LM_T1_OP_READ_SOURCES:
		memcpy(out, sources, sizeof sources);
		return sizeof sources;
	case LM_T1_OP_JUMP_CONDITION:
	case LM_T1_OP_ALU:
	case LM_T1_OP_BYTE:
		memcpy(out, result, sizeof result);
		return sizeof result;
	default:
		return 0;
	}
}

LM_TEST(jit_operation_call_module_passes_and_loads_each_operations_values)
{
	static const uint8_t digest[LM_SHA256_BYTES] = { 1 };
	uint8_t *out = malloc(CAPACITY);
	uint8_t key[LM_JIT_KEY_BYTES];
	_Static_assert(LM_T1_WORKING_RESULT_OFFSET < 0x80 && LM_T1_OPERATIONS * LM_T1_OP_ENTRY_BYTES < 0x80,
	    "the offsets are one-byte LEB128");

	for (uint32_t op = 0; out != NULL && op < LM_T1_OPERATIONS; op++) {
		uint8_t prefix[40], yields[20];
		size_t length = 0, size = call_prefix(op, prefix), loads = yield_loads(op, yields);

		LM_CHECK(lm_jit_emit_call_module(digest, op, out, CAPACITY, &length) == LM_JIT_OK);
		LM_CHECK(framing(out, length, key) && memcmp(key + LM_T1_ABI_VERSION_BYTES, digest,
		    sizeof digest) == 0);
		LM_CHECK(contains(out, length, prefix, size));
		LM_CHECK(loads == 0 || contains(out, length, yields, loads));
		LM_CHECK(validates(out, length));
	}
	LM_CHECK(out != NULL);
	free(out);
}

LM_TEST(jit_operation_call_module_refuses_an_operation_outside_the_table)
{
	static const uint8_t digest[LM_SHA256_BYTES] = { 0 };
	uint8_t out[64];
	size_t length = 1;

	LM_CHECK(lm_jit_emit_call_module(digest, LM_T1_OPERATIONS, out, sizeof out, &length) == LM_JIT_INVALID);
	LM_CHECK(length == 0);
}

/* The validator the tests rely on accepts a module and rejects it broken. */
LM_TEST(jit_validator_accepts_a_module_and_rejects_it_truncated)
{
	void *storage;
	lm_cadr_fetch_t *fetch = fetch_new(&storage);
	size_t length = 0;
	uint8_t *m = fetch != NULL ? emit(fetch, CAPACITY, &length) : NULL;

	LM_CHECK(m != NULL && validates(m, length) && !validates(m, length - 1));
	free(m);
	free(storage);
}
