/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Guest words (design.md section 4.1). A word is 32 bits: a CDR code, a
 * data type and a pointer field, whose top bit is the sign of a fixnum.
 * Field positions, data-type and CDR-code numbers and the fixnum range are
 * the profile's word table, generated into lm/word_table.h; this header
 * only reads and builds words with them. Everything here is pure bit
 * arithmetic on values: no memory access, no allocation, no host calls.
 *
 * A field is named once, by its table name without the LM_ prefix:
 * LM_FIELD_GET(q, ARRAY_TYPE_FIELD) reads the bits LM_ARRAY_TYPE_FIELD_POS
 * and LM_ARRAY_TYPE_FIELD_MASK describe, so a position cannot be paired with
 * another field's mask. Constructors and setters keep only the bits of an
 * argument that fit its field and drop the rest, so they always produce a
 * well-formed word; a caller holding an untrusted value checks it first
 * (lm_data_type_is_defined, lm_array_type_is_defined, lm_fixnum_in_range).
 */

#ifndef LM_WORD_H
#define LM_WORD_H

#include <stdbool.h>
#include <stdint.h>

#include "lm/word_table.h"

typedef uint32_t lm_q_t; /* a guest word, all fields present */

/* The field at pos (below 32) with in-place mask, shifted down to bit 0. */
static inline uint32_t
lm_field_get(lm_q_t q, unsigned pos, uint32_t mask)
{
	return (q & mask) >> pos;
}

/* q with the field at pos and mask replaced by the low bits of value. */
static inline lm_q_t
lm_field_put(lm_q_t q, unsigned pos, uint32_t mask, uint32_t value)
{
	return (q & ~mask) | ((value << pos) & mask);
}

/* The word-table field F (such as Q_POINTER) of q, and q with F replaced. */
#define LM_FIELD_GET(q, F) lm_field_get((q), LM_##F##_POS, LM_##F##_MASK)
#define LM_FIELD_PUT(q, F, value) \
	lm_field_put((q), LM_##F##_POS, LM_##F##_MASK, (value))

static inline uint32_t
lm_q_cdr_code(lm_q_t q)
{
	return LM_FIELD_GET(q, Q_CDR_CODE);
}

static inline uint32_t
lm_q_data_type(lm_q_t q)
{
	return LM_FIELD_GET(q, Q_DATA_TYPE);
}

static inline uint32_t
lm_q_pointer(lm_q_t q)
{
	return LM_FIELD_GET(q, Q_POINTER);
}

static inline lm_q_t
lm_q_make(uint32_t cdr_code, uint32_t data_type, uint32_t pointer)
{
	lm_q_t q = 0;

	q = LM_FIELD_PUT(q, Q_CDR_CODE, cdr_code);
	q = LM_FIELD_PUT(q, Q_DATA_TYPE, data_type);
	return LM_FIELD_PUT(q, Q_POINTER, pointer);
}

static inline lm_q_t
lm_q_with_cdr_code(lm_q_t q, uint32_t cdr_code)
{
	return LM_FIELD_PUT(q, Q_CDR_CODE, cdr_code);
}

static inline lm_q_t
lm_q_with_data_type(lm_q_t q, uint32_t data_type)
{
	return LM_FIELD_PUT(q, Q_DATA_TYPE, data_type);
}

static inline lm_q_t
lm_q_with_pointer(lm_q_t q, uint32_t pointer)
{
	return LM_FIELD_PUT(q, Q_POINTER, pointer);
}

/*
 * Whether the table names data type code data_type. The data-type field
 * holds more codes than the table defines; a word read from a band may
 * carry any of them.
 */
static inline bool
lm_data_type_is_defined(uint32_t data_type)
{
	return data_type < LM_DATA_TYPE_COUNT;
}

/*
 * Whether the table names array type code array_type. The element-size
 * tables cover every code the array-type field can hold, but only defined
 * codes have entries.
 */
static inline bool
lm_array_type_is_defined(uint32_t array_type)
{
	return array_type < LM_ARRAY_TYPE_COUNT;
}

static inline bool
lm_q_is_fixnum(lm_q_t q)
{
	return lm_q_data_type(q) == LM_DTP_FIX;
}

/*
 * Fixnums. A fixnum is the pointer field read as an LM_FIXNUM_BITS-bit
 * two's-complement number, so every pointer value is exactly one fixnum and
 * there is no negative zero. word.c checks at compile time that the table's
 * range is that of the pointer field.
 */

static inline bool
lm_fixnum_in_range(int64_t n)
{
	return n >= LM_FIXNUM_MIN && n <= LM_FIXNUM_MAX;
}

/*
 * Stores in *out the fixnum word for n, with CDR code LM_CDR_NORMAL, and
 * returns true; returns false and leaves *out alone when n is outside
 * LM_FIXNUM_MIN..LM_FIXNUM_MAX.
 */
static inline bool
lm_q_from_fixnum(int64_t n, lm_q_t *out)
{
	if (!lm_fixnum_in_range(n))
		return false;
	/* Conversion to unsigned is modular, so a negative n keeps its low
	 * LM_FIXNUM_BITS bits in two's complement. */
	*out = lm_q_make(LM_CDR_NORMAL, LM_DTP_FIX, (uint32_t)n);
	return true;
}

/*
 * The pointer field of q as a fixnum, whatever q's data type; callers check
 * lm_q_is_fixnum when it matters. Flipping the sign bit and subtracting its
 * weight sign-extends without any signed overflow or shift of a negative
 * number.
 */
static inline int32_t
lm_q_fixnum_value(lm_q_t q)
{
	const uint32_t sign = UINT32_C(1) << (LM_FIXNUM_BITS - 1);

	return (int32_t)(lm_q_pointer(q) ^ sign) - (int32_t)sign;
}

#endif
