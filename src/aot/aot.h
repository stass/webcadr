/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * T1's emitter (docs/design-ucode-compiler.md): the control store in force
 * compiled to one WebAssembly module at build time. It is linked into lm
 * and the tests, never into a core library or the deployed module (6.5).
 */
#ifndef LM_AOT_H
#define LM_AOT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/cadr.h"
#include "lm/sha256.h"
#include "lm/t1_abi.h"

/* The custom section that holds the key, the module's first section (6.1). */
#define LM_AOT_KEY_SECTION "lm.t1.key"
/* The key: the code ABI version, then the control store's digest (3.3). */
#define LM_AOT_KEY_BYTES (LM_T1_ABI_VERSION_BYTES + LM_SHA256_BYTES)

typedef enum lm_aot_status {
	LM_AOT_OK,
	LM_AOT_TOO_LARGE,  /* the module does not fit the capacity (6.3) */
	LM_AOT_NO_MEMORY,  /* the emitter's working buffers were not allocated */
	LM_AOT_INVALID,    /* an argument of a test entry is out of its range */
} lm_aot_status_t;

/* The name of a status, for a report. */
const char *lm_aot_status_name(lm_aot_status_t status);

/* The name of operation op of the interface table, or NULL past its end. */
const char *lm_aot_operation_name(uint32_t op);

/*
 * Whether a word is compiled (4.1): a pure function of the 48-bit word.
 * The emitter compiles every class; a word with a stop form, a JUMP that
 * writes the control store or halts, or a DISPATCH that writes dispatch
 * memory, is declined, and T0 executes it (2.1).
 */
bool lm_aot_compiled(uint64_t word);

/*
 * The emitter's report (5.4 rule 4): for each control-store address,
 * whether its word is compiled and, bit k of calls, whether its step
 * calls operation k where no inline form covers that part of it.
 */
_Static_assert(LM_T1_OPERATIONS <= 8, "an address's calls fit a byte");
typedef struct lm_aot_report {
	bool compiled[LM_CADR_CONTROL_STORE_WORDS];
	uint8_t calls[LM_CADR_CONTROL_STORE_WORDS];
} lm_aot_report_t;

typedef struct lm_aot_options {
	/*
	 * No inline form at all, so compiled code calls every operation
	 * (5.4 rule 1). Only tests set it; the build never does.
	 */
	bool no_inline_forms;
	lm_aot_report_t *report; /* NULL, or filled for every address */
#ifdef LM_T1_SEEDED
	/* DISPATCH_TARGET_AT_BUILD's dispatch memory, LM_CADR_DISPATCH_MEMORY_WORDS words, as the build saw it. */
	const uint32_t *seed_dmem;
#endif
} lm_aot_options_t;

/*
 * Emits the module for the control store fetch holds, whatever its mode,
 * into out[0, capacity) and sets *length; options may be NULL for the
 * defaults. The control store's digest is the fetch source's own
 * (lm_cadr_fetch_digest), which is why fetch is not const. A module that
 * does not fit gives LM_AOT_TOO_LARGE and *length 0; out then holds no
 * module and its bytes are not to be used. The bytes are a pure function
 * of the 16,384 words, src/aot and no_inline_forms (6.2, 6.4).
 */
lm_aot_status_t lm_aot_emit(lm_cadr_fetch_t *fetch, const lm_aot_options_t *options, uint8_t *out,
                            size_t capacity, size_t *length);

/*
 * A test entry (section 11, Framing): a module, keyed as lm_aot_emit()
 * keys one with the given digest, whose one function calls operation
 * `operation` through the routine compiled steps use, passing the step's
 * values its row names (each 0 here), tests the status, and returns it;
 * every slot holds it. LM_AOT_INVALID when operation is not below
 * LM_T1_OPERATIONS.
 */
lm_aot_status_t lm_aot_emit_call_module(const uint8_t digest[LM_SHA256_BYTES], uint32_t operation,
                                        uint8_t *out, size_t capacity, size_t *length);

/*
 * One ALU function as the table of inline forms states it (forms.c),
 * public for the test that holds the table to lm_cadr_alu(): a term is a
 * truth table over one bit of M and one of A, bit (2m + a) its value for
 * that pair. A logical function is terms[0]; an arithmetic one is the
 * exact sum of its terms, each sign-extended and negated where negates
 * says, plus constant and the carry-in.
 */
typedef struct lm_aot_alu_form {
	bool arithmetic;
	uint8_t terms[2];
	bool negates[2];
	int8_t constant;
} lm_aot_alu_form_t;

const lm_aot_alu_form_t *lm_aot_alu_form(uint32_t function);

#endif /* LM_AOT_H */
