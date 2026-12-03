/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Compile-time checks that the generated word table has the shape the
 * accessors in lm/word.h assume. Being a core source, this file also
 * compiles lm/word.h in every core build, the freestanding Wasm one
 * included.
 */

#include "lm/word.h"

/* lm_q_fixnum_value sign-extends the whole pointer field. */
_Static_assert(LM_FIXNUM_BITS == LM_Q_POINTER_SIZE,
    "a fixnum fills the pointer field");
_Static_assert(LM_Q_BOXED_SIGN_BIT_SIZE == 1 &&
    LM_Q_BOXED_SIGN_BIT_POS == LM_Q_POINTER_POS + LM_Q_POINTER_SIZE - 1,
    "the fixnum sign is the top bit of the pointer field");
_Static_assert(LM_FIXNUM_BITS < 32, "a fixnum is narrower than a word");
_Static_assert(LM_FIXNUM_MIN == -(INT32_C(1) << (LM_FIXNUM_BITS - 1)) &&
    LM_FIXNUM_MAX == (INT32_C(1) << (LM_FIXNUM_BITS - 1)) - 1,
    "the fixnum range is the two's-complement range of its bits");

/* lm_q_make builds every word from these three fields alone. */
_Static_assert((LM_Q_CDR_CODE_MASK | LM_Q_DATA_TYPE_MASK |
    LM_Q_POINTER_MASK) == UINT32_C(0xffffffff) &&
    (LM_Q_CDR_CODE_MASK & LM_Q_DATA_TYPE_MASK) == 0 &&
    (LM_Q_CDR_CODE_MASK & LM_Q_POINTER_MASK) == 0 &&
    (LM_Q_DATA_TYPE_MASK & LM_Q_POINTER_MASK) == 0,
    "CDR code, data type and pointer tile the word");
