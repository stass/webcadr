/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * T1's emitter (docs/design-ucode-compiler.md 4, 5, 6, section 11's
 * Framing, Key and Validity rows): a module's framing read back, the key
 * section, determinism, the size bound, the words compiled and the cut
 * into blocks, the table of inline forms against T0's ALU, section 10's
 * generator for ALU and BYTE words with the emitter's report, and the
 * routine that emits an operation call. A module is checked by
 * `wasm-tools validate` (WASM_TOOLS, default wasm-tools) run as a child
 * process, against WebAssembly 1.0 alone; nothing here executes one.
 */

#include <spawn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "lm/cadr.h"
#include "lm/sha256.h"
#include "lm/t1_abi.h"
#include "lm_test.h"
#include "../../src/jit/jit.h"

extern char **environ;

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

/* Whether `wasm-tools validate` accepts bytes as WebAssembly 1.0. */
static bool
validates(const uint8_t *bytes, size_t length)
{
	const char *tool = getenv("WASM_TOOLS");
	const char *tmp = getenv("TMPDIR");
	char path[1024];
	int fd, status = -1;
	pid_t pid;
	bool written;

	if (snprintf(path, sizeof path, "%s/lm-jit-XXXXXX", tmp != NULL ? tmp : "/tmp") >= (int)sizeof path)
		return false;
	fd = mkstemp(path);
	if (fd < 0)
		return false;
	written = write(fd, bytes, length) == (ssize_t)length;
	close(fd);
	if (written) {
		char *argv[] = { (char *)(tool != NULL ? tool : "wasm-tools"), "validate",
		    "--features=-all,wasm1", path, NULL };

		if (posix_spawnp(&pid, argv[0], NULL, NULL, argv, environ) == 0)
			(void)waitpid(pid, &status, 0);
	}
	unlink(path);
	return written && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static bool
read_u32(const uint8_t *bytes, size_t length, size_t *at, uint32_t *value)
{
	*value = 0;
	for (unsigned shift = 0; shift < 35 && *at < length; shift += 7) {
		uint8_t byte = bytes[(*at)++];

		*value |= (uint32_t)(byte & 0x7f) << shift;
		if (!(byte & 0x80))
			return true;
	}
	return false;
}

/*
 * The framing read back (6.1): the header, then sections in the order
 * custom, type, import, function, element, code, each length within the
 * module; key[] gets the custom section's payload
 * after its name, which must be lm.t1.key.
 */
static bool
framing(const uint8_t *m, size_t length, uint8_t key[LM_JIT_KEY_BYTES])
{
	static const uint8_t order[] = { 0, 1, 2, 3, 9, 10 };
	static const uint8_t header[8] = { 0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00 };
	size_t at = sizeof header;

	if (length < sizeof header || memcmp(m, header, sizeof header) != 0)
		return false;
	for (size_t i = 0; i < sizeof order; i++) {
		uint32_t size;
		size_t start;

		if (at >= length || m[at++] != order[i] || !read_u32(m, length, &at, &size) ||
		    size > length - at)
			return false;
		start = at;
		if (order[i] == 0) {
			uint32_t name;

			if (!read_u32(m, length, &at, &name) || name != strlen(LM_JIT_KEY_SECTION) ||
			    memcmp(m + at, LM_JIT_KEY_SECTION, name) != 0 ||
			    start + size - (at + name) != LM_JIT_KEY_BYTES)
				return false;
			memcpy(key, m + at + name, LM_JIT_KEY_BYTES);
		}
		at = start + size;
	}
	return at == length;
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
		LM_CHECK(framing(m, length, key));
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

LM_TEST(jit_compiles_alu_and_byte_words_without_a_stop_form)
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
		{ BYTE_WORD | FIELD(DEST_FUNCTIONAL, 3), false }, /* S4 */
		{ FIELD(OPCODE, LM_CADR_CLASS_JUMP), false },
		{ FIELD(OPCODE, LM_CADR_CLASS_DISPATCH), false },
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

/* Section `id`'s payload: *at its start and *size its length; false when absent. */
static bool
find_section(const uint8_t *m, size_t length, uint8_t id, size_t *at, uint32_t *size)
{
	for (*at = 8; *at < length;) {
		uint8_t found = m[(*at)++];

		if (!read_u32(m, length, at, size) || *size > length - *at)
			return false;
		if (found == id)
			return true;
		*at += *size;
	}
	return false;
}

/* The function section's count, or 0. */
static uint32_t
function_count(const uint8_t *m, size_t length)
{
	size_t at;
	uint32_t size, count = 0;

	return find_section(m, length, 3, &at, &size) && read_u32(m, length, &at, &count) ? count : 0;
}

/* The element segment's function index for each control-store address. */
static bool
read_slots(const uint8_t *m, size_t length, uint32_t slot[WORDS])
{
	static const uint8_t prefix[] = { 1, 0, 0x41, LM_T1_SLOT_BASE, 0x0b };
	size_t at;
	uint32_t size, count;
	_Static_assert(LM_T1_SLOT_BASE < 0x40, "the offset is a one-byte LEB128");

	if (!find_section(m, length, 9, &at, &size) || size < sizeof prefix ||
	    memcmp(m + at, prefix, sizeof prefix) != 0)
		return false;
	at += sizeof prefix;
	if (!read_u32(m, length, &at, &count) || count != WORDS)
		return false;
	for (uint32_t a = 0; a < WORDS; a++)
		if (!read_u32(m, length, &at, &slot[a]))
			return false;
	return true;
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

/* A generated word and the operations its step calls with inline forms. */
typedef struct generated {
	uint64_t word;
	uint8_t calls;
} generated_t;

/*
 * Section 10's generator for ALU and BYTE words: every value of each field
 * that selects different code. The ALU's function, conditional bit, carry,
 * output bus and Q control in every combination; every M source and every
 * functional destination; the POPJ bit; each BYTE mode with each misc, and
 * each mode the byte form covers with every rotation and length. A word
 * with a stop form is generated too, and must be declined. A POPJ word as
 * a later step of its block is the cut test's word at address 10.
 */
static size_t
generate(generated_t *out)
{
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
	return n;
}

/*
 * Every generated word at two consecutive addresses, the first and a
 * later step of its block, then a declined word: emitted with and without
 * inline forms, each module validates, every word without a stop form is
 * compiled, and the report gives the operations its step calls.
 */
LM_TEST(jit_every_generated_alu_and_byte_word_emits_a_module_that_validates)
{
	static generated_t words[WORDS / 3];
	static lm_jit_report_t report;
	size_t count = generate(words);
	void *storage;
	lm_cadr_fetch_t *fetch = fetch_new(&storage);
	uint8_t *out = malloc(LM_T1_MODULE_BYTES);
	uint32_t blocks = 0;

	LM_CHECK(count <= WORDS / 3);
	if (fetch == NULL || out == NULL || count > WORDS / 3) {
		LM_CHECK(fetch != NULL && out != NULL);
		free(out);
		free(storage);
		return;
	}
	for (uint32_t a = 0; a < WORDS; a++)
		lm_cadr_fetch_store(fetch, a, DECLINED);
	for (size_t i = 0; i < count; i++) {
		lm_cadr_fetch_store(fetch, (uint32_t)(3 * i), words[i].word);
		lm_cadr_fetch_store(fetch, (uint32_t)(3 * i + 1), words[i].word);
		if (lm_cadr_word_class(words[i].word).stop == LM_CADR_CAUSE_NONE)
			blocks += lm_cadr_decode(words[i].word).popj ? 2 : 1;
	}
	for (int no_inline = 0; no_inline < 2; no_inline++) {
		lm_jit_options_t options = { .no_inline_forms = no_inline != 0, .report = &report };
		size_t length = 0;

		LM_CHECK(lm_jit_emit(fetch, &options, out, LM_T1_MODULE_BYTES, &length) == LM_JIT_OK);
		LM_CHECK(validates(out, length));
		LM_CHECK(function_count(out, length) == blocks + 1);
		for (size_t i = 0; i < count; i++) {
			const lm_cadr_fields_t f = lm_cadr_decode(words[i].word);
			bool compiled = lm_cadr_word_class(words[i].word).stop == LM_CADR_CAUSE_NONE;
			uint8_t every = CALL(READ_SOURCES) | CALL(WRITE_DESTINATION) |
			                (f.opcode == LM_CADR_CLASS_ALU ? CALL(ALU) : CALL(BYTE)) |
			                (f.popj ? CALL(RETURN) : 0);
			uint8_t calls = !compiled ? 0 : no_inline ? every : words[i].calls;

			for (uint32_t k = 0; k < 3; k++) {
				uint32_t a = (uint32_t)(3 * i + k);

				LM_CHECK(report.compiled[a] == (k < 2 && compiled));
				LM_CHECK(report.calls[a] == (k < 2 ? calls : 0));
			}
		}
	}
	free(out);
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
