/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * `lm disasm WORDS ADDRESS` and `lm disasm --band IMAGE BAND ADDRESS`:
 * print the header facts (with the function name, names.h), the ADL and
 * the disassembly of the FEF at ADDRESS. The file I/O is here; reading
 * and checking the FEF are the core's (lm/fef.h).
 *
 * WORDS is a word file, a text file of guest words (docs/build.md, "The
 * word file"): one "ADDRESS WORD" pair per line in octal, blank lines and
 * text from "#" to the end of a line ignored. Every address is a virtual
 * address, every word fits in 32 bits, and no address appears twice.
 * Addresses not in the file cannot be read.
 *
 * With --band the words are those band partition BAND of disk image IMAGE
 * carries (pages.h); a word on a page the band does not carry cannot be
 * read.
 */

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "disasm.h"
#include "lm/fef.h"
#include "lm/fef_layout.h"
#include "names.h"
#include "pages.h"

/* The most words a word file may hold, and the longest line. */
#define MAX_WORDS (1u << 20)
#define MAX_LINE 256

typedef struct entry {
	uint32_t addr;
	lm_q_t   word;
} entry_t;

typedef struct words {
	entry_t *entries; /* sorted by address */
	size_t   count;
} words_t;

static int
by_addr(const void *a, const void *b)
{
	uint32_t x = ((const entry_t *)a)->addr, y = ((const entry_t *)b)->addr;

	return (x > y) - (x < y);
}

static int
read_words(void *ctx, uint32_t vaddr, lm_q_t *out)
{
	const words_t *w = ctx;
	entry_t key = {vaddr, 0};
	const entry_t *e = bsearch(&key, w->entries, w->count, sizeof(key), by_addr);

	if (e == NULL)
		return -1;
	*out = e->word;
	return 0;
}

/*
 * Parses one octal number of at most `max`, skipping leading blanks.
 * Returns the position after it, or NULL when there is none or it is too
 * large.
 */
static const char *
parse_octal(const char *s, uint32_t max, uint32_t *out)
{
	uint64_t v = 0;
	const char *start;

	while (*s == ' ' || *s == '\t')
		s++;
	start = s;
	for (; *s >= '0' && *s <= '7'; s++) {
		v = v * 8 + (uint64_t)(*s - '0');
		if (v > max)
			return NULL;
	}
	if (s == start)
		return NULL;
	*out = (uint32_t)v;
	return s;
}

/* Parses a line into *e; returns 1 for a pair, 0 for none, -1 on error. */
static int
parse_line(char *line, entry_t *e)
{
	const char *s;
	char *hash = strchr(line, '#');

	if (hash != NULL)
		*hash = '\0';
	line[strcspn(line, "\r\n")] = '\0';
	if (line[strspn(line, " \t")] == '\0')
		return 0;
	s = parse_octal(line, LM_Q_POINTER_MASK, &e->addr);
	if (s == NULL || (*s != ' ' && *s != '\t'))
		return -1;
	s = parse_octal(s, UINT32_MAX, &e->word);
	if (s == NULL)
		return -1;
	return s[strspn(s, " \t")] == '\0' ? 1 : -1;
}

/* Reads the word file at `path`; prints a message and returns -1 on error. */
static int
load_words(const char *path, words_t *w)
{
	char line[MAX_LINE];
	unsigned long lineno = 0;
	entry_t e;
	size_t i;
	FILE *f = fopen(path, "r");
	int r = 0;

	if (f == NULL) {
		fprintf(stderr, "lm disasm: %s: %s\n", path, strerror(errno));
		return -1;
	}
	w->entries = malloc(MAX_WORDS * sizeof(entry_t));
	w->count = 0;
	if (w->entries == NULL) {
		fprintf(stderr, "lm disasm: out of memory\n");
		fclose(f);
		return -1;
	}
	while (r == 0 && fgets(line, sizeof(line), f) != NULL) {
		lineno++;
		if (strchr(line, '\n') == NULL && !feof(f)) {
			fprintf(stderr, "lm disasm: %s:%lu: line too long\n", path, lineno);
			r = -1;
			break;
		}
		switch (parse_line(line, &e)) {
		case 1:
			if (w->count == MAX_WORDS) {
				fprintf(stderr, "lm disasm: %s: more than %u words\n", path, MAX_WORDS);
				r = -1;
				break;
			}
			w->entries[w->count++] = e;
			break;
		case 0:
			break;
		default:
			fprintf(stderr, "lm disasm: %s:%lu: not an octal address and word\n",
			    path, lineno);
			r = -1;
			break;
		}
	}
	if (r == 0 && ferror(f)) {
		fprintf(stderr, "lm disasm: %s: read error\n", path);
		r = -1;
	}
	fclose(f);
	if (r == 0) {
		qsort(w->entries, w->count, sizeof(entry_t), by_addr);
		for (i = 1; i < w->count; i++) {
			if (w->entries[i].addr == w->entries[i - 1].addr) {
				fprintf(stderr, "lm disasm: %s: address %" PRIo32 " appears twice\n",
				    path, w->entries[i].addr);
				r = -1;
				break;
			}
		}
	}
	if (r != 0)
		free(w->entries);
	return r;
}

static int
print_line(void *ctx, uint32_t pc, const char *line)
{
	(void)ctx;
	(void)pc;
	return puts(line) < 0;
}

/* One ADL entry: number, word index, the entry word and its syntax and
 * init option, then the name and init words that follow it. */
static int
print_adl_entry(void *ctx, const lm_fef_adl_entry_t *e)
{
	(void)ctx;
	printf("ADL %" PRIo32 " at %" PRIo32 ": %011" PRIo32 " syntax %" PRIo32
	    " init option %" PRIo32, e->number, e->index, e->entry,
	    LM_FIELD_GET(e->entry, FEF_ARG_SYNTAX),
	    LM_FIELD_GET(e->entry, FEF_INIT_OPTION));
	if (e->has_name)
		printf(" ; name: dtp %" PRIo32 " pointer %" PRIo32,
		    lm_q_data_type(e->name), lm_q_pointer(e->name));
	if (e->has_init)
		printf(" ; init: dtp %" PRIo32 " pointer %" PRIo32,
		    lm_q_data_type(e->init), lm_q_pointer(e->init));
	putchar('\n');
	return 0;
}

/* The header facts and the ADL; LM_FEF_OK unless the ADL walk fails. */
static lm_fef_error_t
print_header(const lm_fef_t *fef)
{
	printf("FEF at %" PRIo32 ": length %" PRIo32 ", start PC %" PRIo32
	    ", limit PC %" PRIo32 "\n", fef->addr, fef->length, fef->start_pc,
	    fef->limit_pc);
	printf("name: ");
	lm_print_name(stdout, fef->reader, fef->name);
	printf("\n");
	printf("flags:%s%s%s%s%s\n", fef->no_adl ? " no-adl" : "",
	    fef->fast_arg ? " fast-arg" : "",
	    fef->specials_bound ? " specials-bound" : "",
	    fef->self_mapping ? " self-mapping-table" : "",
	    fef->no_adl || fef->fast_arg || fef->specials_bound ||
	    fef->self_mapping ? "" : " none");
	if (fef->fast_arg)
		printf("fast argument option: min %o max %o\n",
		    fef->fast_min_args, fef->fast_max_args);
	printf("local block length: %o\n", fef->local_block_length);
	if (fef->no_adl)
		return LM_FEF_OK;
	printf("ADL: origin %o length %o end %" PRIo32 "%s\n", fef->adl_origin,
	    fef->adl_length, fef->adl_end, fef->unverified ? " ; unverified" : "");
	return lm_fef_walk_adl(fef, print_adl_entry, NULL);
}

/* Prints the FEF at `addr`; returns the exit status. */
static int
disassemble(lm_word_reader_t reader, uint32_t addr)
{
	lm_fef_t fef;
	lm_fef_error_t error = lm_fef_open(reader, addr, &fef);

	if (error == LM_FEF_OK)
		error = print_header(&fef);
	if (error == LM_FEF_OK)
		error = lm_fef_disassemble(&fef, print_line, NULL);
	if (fflush(stdout) != 0 || ferror(stdout)) {
		fprintf(stderr, "lm disasm: write error\n");
		return 1;
	}
	if (error != LM_FEF_OK) {
		fprintf(stderr, "lm disasm: FEF at %" PRIo32 ": %s\n", addr,
		    lm_fef_strerror(error));
		return 1;
	}
	return 0;
}

static int
parse_address(const char *address, uint32_t *addr)
{
	const char *end = parse_octal(address, UINT32_MAX, addr);

	if (end == NULL || *end != '\0') {
		fprintf(stderr, "lm disasm: %s: not an octal address\n", address);
		return -1;
	}
	return 0;
}

int
lm_disasm_main(const char *path, const char *address)
{
	words_t words;
	uint32_t addr;
	int status;

	if (parse_address(address, &addr) != 0 || load_words(path, &words) != 0)
		return 1;
	status = disassemble((lm_word_reader_t){read_words, &words}, addr);
	free(words.entries);
	return status;
}

int
lm_disasm_band_main(const char *image, const char *band, const char *address)
{
	lm_pages_t *pages;
	uint32_t addr;
	int status;

	if (parse_address(address, &addr) != 0 ||
	    (pages = lm_pages_load("lm disasm", image, band)) == NULL)
		return 1;
	status = disassemble(lm_pages_reader(pages), addr);
	lm_pages_free(pages);
	return status;
}
