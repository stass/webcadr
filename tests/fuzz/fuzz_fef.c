/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * libFuzzer target for the FEF reader and disassembler.
 *
 * Input: a 4-byte FEF address (least significant byte first), then words
 * of 4 bytes each, least significant byte first. The FEF's word i, for
 * i below MAX_WORDS, reads as data word i mod n, n being the number of
 * data words (the last one zero padded); every other address cannot be
 * read, and with no data no address can. So a few hundred bytes describe
 * a FEF of up to MAX_WORDS words, and a walk stays short. Every FEF the
 * reader accepts is disassembled to the end, each line checked to be
 * whole and each PC to be inside the code and increasing. Every operand
 * word with an even pointer is named with a name of LM_FEF_NAME_MAX
 * characters, so the length check covers the longest annotation; the
 * others keep the data type and pointer form.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "lm/fef.h"

#define MAX_WORDS 4096u

typedef struct fuzz_fef {
	const uint8_t *data;
	size_t size;    /* bytes of word data */
	uint32_t words; /* data words, the last possibly partial */
	uint32_t base;  /* the FEF's address */
} fuzz_fef_t;

static int
fuzz_read(void *ctx, uint32_t vaddr, lm_q_t *out)
{
	const fuzz_fef_t *f = ctx;
	uint8_t bytes[4] = {0};
	size_t at;

	if (f->words == 0 || vaddr < f->base || vaddr - f->base >= MAX_WORDS)
		return -1;
	at = (size_t)((vaddr - f->base) % f->words) * 4;
	memcpy(bytes, f->data + at, f->size - at < 4 ? f->size - at : 4);
	*out = (lm_q_t)bytes[0] | (lm_q_t)bytes[1] << 8 |
	    (lm_q_t)bytes[2] << 16 | (lm_q_t)bytes[3] << 24;
	return 0;
}

/*
 * A namer that names an operand word with an even pointer with the longest
 * name a namer may give, and gives the others no name.
 */
static size_t
longest_name(void *ctx, lm_q_t word, char *name, size_t size)
{
	(void)ctx;
	if ((lm_q_pointer(word) & 1u) != 0 || size < LM_FEF_NAME_MAX)
		return 0;
	memset(name, 'N', LM_FEF_NAME_MAX);
	return LM_FEF_NAME_MAX;
}

static const lm_fef_namer_t namer = {longest_name, NULL};

/* The walk so far: the FEF and the PC of the last line, or none yet. */
typedef struct walk {
	const lm_fef_t *fef;
	uint32_t last_pc;
	int      started;
} walk_t;

/*
 * Each line's PC is inside the code and above the last one, its next PC is
 * past it within the code and is the one lm_fef_format_line gives, and the
 * line was not cut: its full length is below LM_FEF_LINE_MAX.
 */
static int
check_line(void *ctx, uint32_t pc, uint32_t next, const char *line)
{
	walk_t *w = ctx;
	size_t len;
	uint32_t formatted;

	if (pc < w->fef->start_pc || pc >= w->fef->limit_pc ||
	    (w->started && pc <= w->last_pc) || next <= pc || next > w->fef->limit_pc)
		__builtin_trap();
	(void)lm_fef_format_line(w->fef, pc, &namer, NULL, 0, &len, &formatted);
	if (len >= LM_FEF_LINE_MAX || strlen(line) != len || formatted != next)
		__builtin_trap();
	w->last_pc = pc;
	w->started = 1;
	return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	fuzz_fef_t f;
	lm_fef_t fef;

	if (size < 4)
		return 0;
	f.base = (uint32_t)data[0] | (uint32_t)data[1] << 8 |
	    (uint32_t)data[2] << 16 | (uint32_t)data[3] << 24;
	f.data = data + 4;
	f.size = size - 4;
	f.words = (uint32_t)((f.size + 3) / 4 > MAX_WORDS ? MAX_WORDS : (f.size + 3) / 4);
	if (lm_fef_open((lm_word_reader_t){fuzz_read, &f}, f.base, &fef) == LM_FEF_OK) {
		walk_t w = {&fef, 0, 0};

		(void)lm_fef_disassemble(&fef, &namer, check_line, &w);
	}
	return 0;
}
