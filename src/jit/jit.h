/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * T1's emitter (docs/design-ucode-compiler.md): the control store in force
 * compiled to one WebAssembly module at build time. It is linked into lm
 * and the tests, never into a core library or the deployed module (6.5).
 */
#ifndef LM_JIT_H
#define LM_JIT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/cadr.h"
#include "lm/sha256.h"
#include "lm/t1_abi.h"

/* The custom section that holds the key, the module's first section (6.1). */
#define LM_JIT_KEY_SECTION "lm.t1.key"
/* The key: the code ABI version, then the control store's digest (3.3). */
#define LM_JIT_KEY_BYTES (LM_T1_ABI_VERSION_BYTES + LM_SHA256_BYTES)

typedef enum lm_jit_status {
	LM_JIT_OK,
	LM_JIT_TOO_LARGE,  /* the module does not fit the capacity (6.3) */
	LM_JIT_NO_MEMORY,  /* the emitter's working buffers were not allocated */
	LM_JIT_INVALID,    /* an argument of a test entry is out of its range */
} lm_jit_status_t;

/* The name of a status, for a report. */
const char *lm_jit_status_name(lm_jit_status_t status);

/*
 * Whether a word is compiled (4.1): a pure function of the 48-bit word.
 * The emitter compiles no class of instruction, so it is false for every
 * word and every address of the control store is declined (2.1, 14).
 */
bool lm_jit_compiled(uint64_t word);

/*
 * Emits the module for the control store fetch holds, whatever its mode,
 * into out[0, capacity) and sets *length. The control store's digest is
 * the fetch source's own (lm_cadr_fetch_digest), which is why fetch is
 * not const. A module that does not fit gives LM_JIT_TOO_LARGE and
 * *length 0; out then holds no module and its bytes are not to be used.
 * The bytes are a pure function of the 16,384 words and src/jit (6.4).
 */
lm_jit_status_t lm_jit_emit(lm_cadr_fetch_t *fetch, uint8_t *out, size_t capacity, size_t *length);

/*
 * A test entry (section 11, Framing): a module, keyed as lm_jit_emit()
 * keys one with the given digest, whose one function calls operation
 * `operation` with the three arguments through the routine compiled steps
 * use, tests the status, and returns it; every slot holds it.
 * LM_JIT_INVALID when operation is not below LM_T1_OPERATIONS.
 */
lm_jit_status_t lm_jit_emit_call_module(const uint8_t digest[LM_SHA256_BYTES], uint32_t operation,
                                        const uint32_t arguments[3], uint8_t *out, size_t capacity,
                                        size_t *length);

#endif /* LM_JIT_H */
