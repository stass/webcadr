/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* lm ucensus; ucensus.h describes it. */

#include "ucensus.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lm/cadr.h"
#include "state.h"

/* The name of each census form. */
static const char *const form_names[LM_CADR_FORMS] = {
	[LM_CADR_FORM_STATISTICS] = "STATISTICS",
	[LM_CADR_FORM_M_SOURCE] = "M_SOURCE",
	[LM_CADR_FORM_DEST_UNUSED_24] = "DEST_UNUSED_24",
	[LM_CADR_FORM_DEST_FUNCTIONAL] = "DEST_FUNCTIONAL",
	[LM_CADR_FORM_POP_AND_PUSH] = "POP_AND_PUSH",
	[LM_CADR_FORM_JUMP_TEST] = "JUMP_TEST",
	[LM_CADR_FORM_POPJ] = "POPJ",
	[LM_CADR_FORM_UNUSED_47] = "UNUSED_47",
	[LM_CADR_FORM_M_SOURCE_OPC] = "M_SOURCE_OPC",
	[LM_CADR_FORM_BYTE_MODE_0] = "BYTE_MODE_0",
	[LM_CADR_FORM_JUMP_BIT_MISC_3] = "JUMP_BIT_MISC_3",
	[LM_CADR_FORM_MISC_1] = "MISC_1",
	[LM_CADR_FORM_DMEM_WRITE_LENGTH] = "DMEM_WRITE_LENGTH",
	[LM_CADR_FORM_OUTPUT_BUS_0] = "OUTPUT_BUS_0",
	[LM_CADR_FORM_ALU_UNUSED_9] = "ALU_UNUSED_9",
	[LM_CADR_FORM_DISPATCH_UNUSED_23] = "DISPATCH_UNUSED_23",
};

/* Printing a stop as S1-S7 counts from the first stop cause. */
_Static_assert(LM_CADR_CAUSE_S7_POPJ - LM_CADR_CAUSE_S1_STATISTICS == 6,
               "S1 to S7 are consecutive causes");

#define IMEM_BYTES (8u * LM_CADR_CONTROL_STORE_WORDS)

static int
usage(void)
{
	fputs("usage: lm ucensus prom PROM\n"
	      "       lm ucensus imem IMEM [COUNT]\n",
	      stderr);
	return 2;
}

/* Prints the report of words[0..count) and returns the exit status. */
static int
census(const uint64_t *words, size_t count)
{
	size_t stops = 0, reserved = 0;
	size_t forms[LM_CADR_FORMS] = {0};

	for (size_t a = 0; a < count; a++) {
		lm_cadr_word_class_t c = lm_cadr_word_class(words[a]);

		for (size_t i = 0; i < LM_CADR_FORMS; i++)
			forms[i] += (c.forms >> i) & 1u;
		if (c.stop != LM_CADR_CAUSE_NONE) {
			stops++;
			printf("stop %zu S%d %012" PRIx64 "\n", a,
			       (int)(c.stop - LM_CADR_CAUSE_S1_STATISTICS) + 1, words[a]);
		}
		if (c.reserved_source) {
			reserved++;
			printf("reserved %zu %u\n", a, (unsigned)lm_cadr_decode(words[a]).m_address);
		}
	}
	for (size_t i = 0; i < LM_CADR_FORMS; i++)
		printf("form %s %zu\n", form_names[i], forms[i]);
	printf("words %zu executes %zu stops %zu reserved %zu\n", count, count - stops, stops,
	       reserved);
	return stops == 0 ? 0 : 1;
}

static int
census_prom(const char *path)
{
	static uint64_t words[LM_CADR_PROM_WORDS];
	lm_file_bytes_t file;
	size_t count = 0;
	bool ok;

	if (!lm_state_read_file(path, LM_CADR_PROM_IMAGE_BYTES, &file))
		return 2;
	ok = lm_cadr_prom_read(file.bytes, file.size, words, &count);
	free(file.bytes);
	if (!ok) {
		fprintf(stderr, "lm: %s: not the profile's PROM image (size or SHA-256)\n", path);
		return 2;
	}
	return census(words, count);
}

/* A decimal number of words, at most max; false when text is anything else. */
static bool
parse_count(const char *text, size_t max, size_t *count)
{
	char *end;
	unsigned long long n;

	errno = 0;
	n = strtoull(text, &end, 10);
	if (*text < '0' || *text > '9' || *end != '\0' || errno != 0 || n > max)
		return false;
	*count = (size_t)n;
	return true;
}

/* The words of file's first count; false when one is wider than 48 bits. */
static bool
unpack_imem(const char *path, const lm_file_bytes_t *file, size_t count, uint64_t *words)
{
	for (size_t i = 0; i < count; i++) {
		uint64_t w = 0;

		for (size_t b = 0; b < 8; b++)
			w |= (uint64_t)file->bytes[8 * i + b] << (8 * b);
		if (w > LM_CADR_WORD48_MASK) {
			fprintf(stderr, "lm: %s: word %zu is wider than 48 bits\n", path, i);
			return false;
		}
		words[i] = w;
	}
	return true;
}

static int
census_imem(const char *path, const char *count_text)
{
	static uint64_t words[LM_CADR_CONTROL_STORE_WORDS];
	lm_file_bytes_t file;
	size_t count;
	int status = 2;

	if (!lm_state_read_file(path, IMEM_BYTES, &file))
		return 2;
	count = file.size / 8u;
	if (file.size % 8u != 0)
		fprintf(stderr, "lm: %s: not a whole number of 64-bit words\n", path);
	else if (count == 0)
		fprintf(stderr, "lm: %s: no words\n", path);
	else if (count_text != NULL && !parse_count(count_text, count, &count))
		fprintf(stderr, "lm: COUNT is not a number of words within %s\n", path);
	else if (count == 0)
		fprintf(stderr, "lm: nothing to census\n");
	else if (unpack_imem(path, &file, count, words))
		status = census(words, count);
	free(file.bytes);
	return status;
}

int
lm_ucensus_main(int argc, char **argv)
{
	if (argc == 2 && strcmp(argv[0], "prom") == 0)
		return census_prom(argv[1]);
	if ((argc == 2 || argc == 3) && strcmp(argv[0], "imem") == 0)
		return census_imem(argv[1], argc == 3 ? argv[2] : NULL);
	return usage();
}
