/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The bounded line writer the instruction and FEF printers share. It
 * stores what fits in `size` bytes, leaving room for the NUL, and counts
 * everything, so `len` is the full length of the text written to it.
 */

#ifndef LM_ISA_OUT_H
#define LM_ISA_OUT_H

#include <stddef.h>
#include <stdint.h>

typedef struct lm_out {
	char  *buf;
	size_t size, len;
} lm_out_t;

static inline void put_char(lm_out_t *out, char c)
{
	if (out->len + 1 < out->size)
		out->buf[out->len] = c;
	out->len++;
}

static inline void put_str(lm_out_t *out, const char *s)
{
	while (*s != '\0')
		put_char(out, *s++);
}

/* `value` in octal, with at least `min_digits` digits. */
static inline void put_octal(lm_out_t *out, int64_t value, unsigned min_digits)
{
	char digits[24];
	unsigned n = 0;
	uint64_t v;

	if (value < 0)
		put_char(out, '-');
	v = value < 0 ? (uint64_t)0 - (uint64_t)value : (uint64_t)value;
	do {
		digits[n++] = (char)('0' + (v & 7u));
		v >>= 3;
	} while (v != 0);
	while (n < min_digits && n < sizeof(digits))
		digits[n++] = '0';
	while (n > 0)
		put_char(out, digits[--n]);
}

/* NUL-terminates the text, cut to fit, when there is room for anything. */
static inline void put_end(lm_out_t *out)
{
	if (out->size > 0)
		out->buf[out->len < out->size ? out->len : out->size - 1] = '\0';
}

#endif
