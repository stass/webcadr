/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * lm compile (docs/design-ucode-compiler.md 6.5): T1's module for a
 * control store, from a boot of the release or from a file of words.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "compile.h"
#include "file.h"
#include "micro_machine.h"
#include "../../src/jit/jit.h"

/*
 * The boot form's step limit (P9): ten times the 1,352,365 steps the
 * release boot takes to bring PROM-disable into force.
 */
#define BOOT_STEP_LIMIT 13523650u
/* A control-store file: each word 8 bytes, little-endian, in address order. */
#define CONTROL_STORE_FILE_BYTES (8u * LM_CADR_CONTROL_STORE_WORDS)
#define WORD_MASK ((UINT64_C(1) << 48) - 1)

typedef struct options {
	const char *prom;
	const char *disk;
	const char *control_store;
	const char *out;
	uint64_t capacity;
} options_t;

static int
usage(void)
{
	fputs("usage: lm compile [--capacity BYTES] --prom PROM --disk DISK -o MODULE\n"
	    "       lm compile [--capacity BYTES] --control-store FILE -o MODULE\n",
	    stderr);
	return 2;
}

static bool
parse(int argc, char **argv, options_t *o)
{
	*o = (options_t){ .capacity = LM_T1_MODULE_BYTES };
	for (int i = 0; i < argc; i++) {
		const char **slot = NULL;

		if (i + 1 >= argc)
			return false;
		if (strcmp(argv[i], "--prom") == 0)
			slot = &o->prom;
		else if (strcmp(argv[i], "--disk") == 0)
			slot = &o->disk;
		else if (strcmp(argv[i], "--control-store") == 0)
			slot = &o->control_store;
		else if (strcmp(argv[i], "-o") == 0)
			slot = &o->out;
		else if (strcmp(argv[i], "--capacity") == 0) {
			/* A test lowers the bound to reach the refusal; nothing raises it (6.3). */
			if (!lm_parse_count(argv[++i], &o->capacity) || o->capacity > LM_T1_MODULE_BYTES)
				return false;
			continue;
		} else
			return false;
		if (*slot != NULL)
			return false;
		*slot = argv[++i];
	}
	if (o->out == NULL)
		return false;
	if (o->control_store != NULL)
		return o->prom == NULL && o->disk == NULL;
	return o->prom != NULL && o->disk != NULL;
}

/*
 * Boots T0 from the PROM until PROM-disable is in force with no change
 * due, and requires the control store there to have a microload record,
 * so the page's module is for a microload the profile knows.
 */
static lm_micro_machine_t *
boot(const options_t *o)
{
	char error[256];
	lm_micro_machine_t *vm = lm_micro_machine_power_on(o->prom, o->disk, error, sizeof error);
	const lm_cadr_t *m;
	bool computed;

	if (vm == NULL) {
		fprintf(stderr, "lm compile: %s\n", error);
		return NULL;
	}
	m = lm_micro_machine_cadr(vm);
	while (!((lm_cadr_fetch_mode(m->fetch) >> LM_CADR_MODE_PROMDISABLE_POS) & 1) ||
	    lm_cadr_fetch_prom_disable_due(m->fetch)) {
		lm_cadr_stop_t stop;

		if (m->counts.steps >= BOOT_STEP_LIMIT) {
			fprintf(stderr, "lm compile: PROM-disable not in force after %u steps\n",
			    BOOT_STEP_LIMIT);
			lm_micro_machine_free(vm);
			return NULL;
		}
		if (lm_micro_machine_step(vm, &stop) != LM_CADR_BUDGET) {
			fprintf(stderr, "lm compile: the boot stopped at step %llu: status %d, cause %d, "
			    "upc %05o, word %012llo\n", (unsigned long long)m->counts.steps, (int)stop.status,
			    (int)stop.cause, (unsigned)stop.upc, (unsigned long long)stop.word);
			lm_micro_machine_free(vm);
			return NULL;
		}
	}
	if (lm_cadr_fetch_lookup(m->fetch, &computed) == NULL) {
		fprintf(stderr, "lm compile: the control store at step %llu has no microload record\n",
		    (unsigned long long)m->counts.steps);
		lm_micro_machine_free(vm);
		return NULL;
	}
	return vm;
}

/* A fetch source holding the file's words; NULL after a report. */
static lm_cadr_fetch_t *
load_control_store(const char *path, void **storage)
{
	size_t align = lm_cadr_fetch_align();
	size_t size = (lm_cadr_fetch_size() + align - 1) / align * align;
	lm_file_bytes_t file;
	lm_cadr_fetch_t *fetch;

	*storage = NULL;
	if (!lm_read_file(path, CONTROL_STORE_FILE_BYTES, &file)) {
		fprintf(stderr, "lm compile: cannot read %s, or it is over %u bytes\n", path,
		    CONTROL_STORE_FILE_BYTES);
		return NULL;
	}
	if (file.size != CONTROL_STORE_FILE_BYTES) {
		fprintf(stderr, "lm compile: %s holds %zu bytes, not %u\n", path, file.size,
		    CONTROL_STORE_FILE_BYTES);
		free(file.bytes);
		return NULL;
	}
	*storage = aligned_alloc(align, size);
	fetch = *storage != NULL ? lm_cadr_fetch_init(*storage, size) : NULL;
	if (fetch == NULL)
		fprintf(stderr, "lm compile: out of memory\n");
	for (uint32_t a = 0; fetch != NULL && a < LM_CADR_CONTROL_STORE_WORDS; a++) {
		uint64_t word = 0;

		for (unsigned b = 0; b < 8; b++)
			word |= (uint64_t)file.bytes[8u * a + b] << (8 * b);
		if (word & ~WORD_MASK) {
			fprintf(stderr, "lm compile: %s: the word at %05o is wider than 48 bits\n", path,
			    (unsigned)a);
			fetch = NULL;
			break;
		}
		lm_cadr_fetch_store(fetch, a, word);
	}
	free(file.bytes);
	return fetch;
}

int
lm_compile_main(int argc, char **argv)
{
	options_t o;
	lm_micro_machine_t *vm = NULL;
	void *storage = NULL;
	lm_cadr_fetch_t *fetch;
	uint8_t *module = NULL;
	size_t length = 0;
	lm_jit_status_t status;
	int rc = 1;

	if (!parse(argc, argv, &o))
		return usage();
	if (o.control_store != NULL)
		fetch = load_control_store(o.control_store, &storage);
	else {
		vm = boot(&o);
		fetch = vm != NULL ? lm_micro_machine_cadr(vm)->fetch : NULL;
	}
	if (fetch == NULL)
		goto out;
	module = malloc(o.capacity > 0 ? (size_t)o.capacity : 1);
	status = module != NULL ? lm_jit_emit(fetch, module, (size_t)o.capacity, &length) : LM_JIT_NO_MEMORY;
	if (status == LM_JIT_TOO_LARGE)
		fprintf(stderr, "lm compile: the module does not fit %llu bytes\n",
		    (unsigned long long)o.capacity);
	else if (status != LM_JIT_OK)
		fprintf(stderr, "lm compile: %s\n", lm_jit_status_name(status));
	else if (!lm_write_private(o.out, module, length))
		fprintf(stderr, "lm compile: cannot create %s\n", o.out);
	else {
		printf("lm compile: %zu bytes", length);
		if (vm != NULL)
			printf(" at step %llu",
			    (unsigned long long)lm_micro_machine_cadr(vm)->counts.steps);
		printf("\n");
		rc = 0;
	}
out:
	free(module);
	free(storage);
	lm_micro_machine_free(vm);
	return rc;
}
