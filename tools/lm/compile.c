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
#include "cli.h"
#include "file.h"
#include "micro_machine.h"
#include "../../src/aot/aot.h"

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
	const char *report;
	bool no_inline_forms;
	uint64_t capacity;
} options_t;

/* A path, given once. */
static bool
take_path(const char **slot, const char *value)
{
	if (*slot != NULL)
		return false;
	*slot = value;
	return true;
}

/* Every option at most once, but --capacity, of which the last counts. */
static bool
take_option(options_t *o, const lm_cli_option_t *option)
{
	const char *value = option->value;

	switch ((lm_compile_option_t)option->id) {
	case LM_COMPILE_OPT_PROM:
		return take_path(&o->prom, value);
	case LM_COMPILE_OPT_DISK:
		return take_path(&o->disk, value);
	case LM_COMPILE_OPT_CONTROL_STORE:
		return take_path(&o->control_store, value);
	case LM_COMPILE_OPT_OUT:
		return take_path(&o->out, value);
	case LM_COMPILE_OPT_REPORT:
		return take_path(&o->report, value);
	case LM_COMPILE_OPT_NO_INLINE_FORMS:
		if (o->no_inline_forms)
			return false;
		o->no_inline_forms = true;
		return true;
	case LM_COMPILE_OPT_CAPACITY:
		/* A test lowers the bound to reach the refusal; nothing raises it (6.3). */
		return lm_parse_count(value, &o->capacity) && o->capacity <= LM_T1_MODULE_BYTES;
	}
	return false;
}

static bool
parse(const lm_cli_args_t *args, options_t *o)
{
	*o = (options_t){ .capacity = LM_T1_MODULE_BYTES };
	if (args->noperands != 0)
		return false;
	for (size_t i = 0; i < args->noptions; i++)
		if (!take_option(o, &args->options[i]))
			return false;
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
	lm_micro_machine_t *vm = lm_micro_machine_power_on(o->prom, o->disk, NULL, error, sizeof error);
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

/* Appends s to text[*at, end); false, appending nothing, when it does not fit. */
static bool
append(char *text, size_t *at, size_t end, const char *s)
{
	size_t size = strlen(s);

	if (size > end - *at)
		return false;
	memcpy(text + *at, s, size);
	*at += size;
	return true;
}

/*
 * The emitter's report (docs/design-ucode-compiler.md 5.4 rule 4): a line
 * for each compiled address, in octal, then its word and the operations
 * its step calls, or "-" for none. Each line is held to LINE_BYTES, so an
 * operation renamed longer fails the report rather than its buffer.
 * Returns false after a report.
 */
static bool
write_report(const char *path, lm_cadr_fetch_t *fetch, const lm_aot_report_t *report)
{
	enum { LINE_BYTES = 160 };
	char *text = malloc((size_t)LM_CADR_CONTROL_STORE_WORDS * LINE_BYTES);
	size_t at = 0;
	bool fits = true, written;

	if (text == NULL) {
		fprintf(stderr, "lm compile: out of memory\n");
		return false;
	}
	for (uint32_t a = 0; fits && a < LM_CADR_CONTROL_STORE_WORDS; a++) {
		size_t end = at + LINE_BYTES;
		char head[32];

		if (!report->compiled[a])
			continue;
		(void)snprintf(head, sizeof head, "%05o %016llo", (unsigned)a,
		    (unsigned long long)lm_cadr_fetch_control_word(fetch, a));
		fits = append(text, &at, end, head);
		for (uint32_t op = 0; fits && op < LM_T1_OPERATIONS; op++)
			if (report->calls[a] & (1u << op))
				fits = append(text, &at, end, " ") && append(text, &at, end, lm_aot_operation_name(op));
		fits = fits && append(text, &at, end, report->calls[a] != 0 ? "\n" : " -\n");
	}
	if (!fits) {
		fprintf(stderr, "lm compile: a report line is over %d bytes\n", LINE_BYTES);
		free(text);
		return false;
	}
	written = lm_write_private(path, (const uint8_t *)text, at);
	if (!written)
		fprintf(stderr, "lm compile: cannot create %s\n", path);
	free(text);
	return written;
}

static uint32_t
compiled_words(const lm_aot_report_t *report)
{
	uint32_t count = 0;

	for (uint32_t a = 0; a < LM_CADR_CONTROL_STORE_WORDS; a++)
		count += report->compiled[a];
	return count;
}

int
lm_compile_main(const lm_cli_args_t *args)
{
	options_t o;
	lm_micro_machine_t *vm = NULL;
	void *storage = NULL;
	lm_cadr_fetch_t *fetch;
	uint8_t *module = NULL;
	lm_aot_report_t *report = NULL;
	size_t length = 0;
	lm_aot_status_t status;
	int rc = 1;

	if (!parse(args, &o))
		return LM_EXIT_USAGE;
	if (o.control_store != NULL)
		fetch = load_control_store(o.control_store, &storage);
	else {
		vm = boot(&o);
		fetch = vm != NULL ? lm_micro_machine_cadr(vm)->fetch : NULL;
	}
	if (fetch == NULL)
		goto out;
	module = malloc(o.capacity > 0 ? (size_t)o.capacity : 1);
	report = malloc(sizeof *report);
	status = module != NULL && report != NULL
	             ? lm_aot_emit(fetch, &(lm_aot_options_t){ .no_inline_forms = o.no_inline_forms, .report = report },
	                   module, (size_t)o.capacity, &length)
	             : LM_AOT_NO_MEMORY;
	if (status == LM_AOT_TOO_LARGE)
		fprintf(stderr, "lm compile: the module does not fit %llu bytes\n",
		    (unsigned long long)o.capacity);
	else if (status != LM_AOT_OK)
		fprintf(stderr, "lm compile: %s\n", lm_aot_status_name(status));
	else if (o.report != NULL && !write_report(o.report, fetch, report))
		; /* reported */
	else if (!lm_write_private(o.out, module, length))
		fprintf(stderr, "lm compile: cannot create %s\n", o.out);
	else {
		printf("lm compile: %zu bytes, %u words compiled", length, (unsigned)compiled_words(report));
		if (vm != NULL)
			printf(" at step %llu",
			    (unsigned long long)lm_micro_machine_cadr(vm)->counts.steps);
		printf("\n");
		rc = 0;
	}
out:
	free(report);
	free(module);
	free(storage);
	lm_micro_machine_free(vm);
	return rc;
}
