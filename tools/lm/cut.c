/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* The cut-at-every-step harness; cut.h describes it. */

#include "cut.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "file.h"
#include "lm/sha256.h"
#include "lm/state_core.h"

/* An image buffer that grows to the largest image saved into it. */
typedef struct image_buffer {
	uint8_t *bytes;
	size_t capacity;
	size_t size;
} image_buffer_t;

/* The window's run: the stop and the image's digest after each step. */
typedef struct step_result {
	lm_cadr_status_t status;
	bool saved; /* false: the stop refused the save */
	uint8_t digest[LM_SHA256_BYTES];
} step_result_t;

static bool
save(lm_state_core_t *core, image_buffer_t *b, char *error, size_t size)
{
	uint64_t need = lm_save_state_size(core);
	lm_state_rule_t rule;

	if (need > b->capacity) {
		uint8_t *bytes = need > SIZE_MAX ? NULL : realloc(b->bytes, (size_t)need);

		if (bytes == NULL) {
			snprintf(error, size, "out of memory");
			return false;
		}
		b->bytes = bytes;
		b->capacity = (size_t)need;
	}
	if ((rule = lm_save_state(core, b->bytes, b->capacity, &b->size)) != LM_STATE_OK) {
		snprintf(error, size, "the save is refused: %s", lm_state_rule_name(rule));
		return false;
	}
	return true;
}

/* Empties the overlay, as a fresh machine's, and loads b. */
static bool
reload(lm_micro_machine_t *vm, lm_state_core_t *core, const image_buffer_t *b, char *error, size_t size)
{
	lm_state_rule_t rule;

	lm_micro_machine_discard_overlay(vm);
	rule = lm_load_state(core, b->bytes, b->size, lm_micro_machine_state_limit(vm), lm_micro_machine_prom(vm),
	                     LM_CADR_PROM_IMAGE_BYTES, NULL, 0, NULL, 0);
	if (rule != LM_STATE_OK) {
		snprintf(error, size, "the load is refused: %s", lm_state_rule_name(rule));
		return false;
	}
	return true;
}

/*
 * Steps vm once and records the stop and, when the stop allows a save, the
 * image's digest. A one-unit call can end before its step when a lookup
 * computes the control store's digest first (engine 9.3), as it does after
 * every load; the next call then steps, so the calls repeat until the step
 * count moves or the machine stops. A load that does not grow the step
 * count is not a step.
 */
static bool
step(lm_micro_machine_t *vm, lm_state_core_t *core, image_buffer_t *b, step_result_t *r, char *error,
     size_t size)
{
	uint64_t before = core->cpu->counts.steps;
	lm_cadr_status_t status;
	lm_cadr_stop_t stop;

	do
		status = lm_micro_machine_step(vm, &stop);
	while (status == LM_CADR_BUDGET && core->cpu->counts.steps == before);
	*r = (step_result_t){.status = status};
	if (r->status == LM_CADR_FAULT || r->status == LM_CADR_UNIMPLEMENTED)
		return true;
	if (!save(core, b, error, size))
		return false;
	r->saved = true;
	lm_sha256(b->bytes, b->size, r->digest);
	return true;
}

lm_cut_result_t
lm_cut_check(lm_micro_machine_t *vm, uint64_t steps, uint64_t *checked, char *error, size_t size)
{
	lm_state_core_t *core = lm_micro_machine_core(vm, error, size);
	image_buffer_t start = {0}, image = {0};
	step_result_t *uncut = NULL, cut;
	lm_cut_result_t result = LM_CUT_ERROR;
	uint64_t window = 0;

	*checked = 0;
	if (core == NULL || !save(core, &start, error, size))
		goto out;
	if (steps > SIZE_MAX / sizeof *uncut || (uncut = calloc(steps > 0 ? (size_t)steps : 1u, sizeof *uncut)) == NULL) {
		snprintf(error, size, "out of memory");
		goto out;
	}
	/* The uncut run, to the window's end or a stop that ends it. */
	while (window < steps) {
		if (!step(vm, core, &image, &uncut[window], error, size))
			goto out;
		if (!uncut[window++].saved)
			break;
	}
	/* The cut run: the start loaded, then a cut before every step. */
	if (!reload(vm, core, &start, error, size) || !save(core, &image, error, size))
		goto out;
	if (image.size != start.size || memcmp(image.bytes, start.bytes, start.size) != 0) {
		result = LM_CUT_DIFFER;
		goto out;
	}
	for (; *checked < window; ++*checked) {
		const step_result_t *u = &uncut[*checked];

		if (!save(core, &image, error, size) || !reload(vm, core, &image, error, size) ||
		    !step(vm, core, &image, &cut, error, size))
			goto out;
		if (cut.status != u->status || cut.saved != u->saved ||
		    memcmp(cut.digest, u->digest, sizeof cut.digest) != 0) {
			result = LM_CUT_DIFFER;
			goto out;
		}
	}
	result = LM_CUT_SAME;
out:
	free(start.bytes);
	free(image.bytes);
	free(uncut);
	return result;
}

/*
 * Whether the image at path, just loaded into vm, saves back as the same
 * bytes: the harness at zero steps over an export.
 */
static bool
saves_back(lm_micro_machine_t *vm, const char *path, char *error, size_t size)
{
	lm_state_core_t *core = lm_micro_machine_core(vm, error, size);
	image_buffer_t image = {0};
	lm_file_bytes_t file;
	bool same;

	if (core == NULL || !lm_read_file(path, lm_micro_machine_state_limit(vm), &file))
		return false;
	same = save(core, &image, error, size) && image.size == file.size &&
	       memcmp(image.bytes, file.bytes, file.size) == 0;
	if (!same)
		snprintf(error, size, "%s does not save back as the same bytes", path);
	free(file.bytes);
	free(image.bytes);
	return same;
}

static bool
parse_count(const char *text, uint64_t *value)
{
	char *end;

	if (text[0] < '0' || text[0] > '9')
		return false;
	*value = strtoull(text, &end, 10);
	return *end == '\0' && *value < (UINT64_C(1) << 32);
}

int
lm_cut_main(int argc, char **argv)
{
	const char *events = NULL, *load = NULL;
	uint64_t start = 0, steps = 0, checked = 0;
	bool have_steps = false;
	char error[512];
	lm_micro_machine_t *vm;
	lm_cut_result_t result;
	lm_cadr_stop_t stop;
	int i = 0;

	for (; i + 1 < argc && strncmp(argv[i], "--", 2) == 0; i += 2) {
		if (strcmp(argv[i], "--start") == 0 && parse_count(argv[i + 1], &start))
			continue;
		if (strcmp(argv[i], "--steps") == 0 && !have_steps && parse_count(argv[i + 1], &steps)) {
			have_steps = true;
			continue;
		}
		if (strcmp(argv[i], "--events") == 0 && events == NULL) {
			events = argv[i + 1];
			continue;
		}
		if (strcmp(argv[i], "--load-state") == 0 && load == NULL) {
			load = argv[i + 1];
			continue;
		}
		break;
	}
	if (argc - i != 2 || !have_steps) {
		fputs("usage: lm cut [--start N] --steps N [--events LOG] [--load-state IN] PROM DISK\n", stderr);
		return 2;
	}
	vm = lm_micro_machine_power_on(argv[i], argv[i + 1], error, sizeof error);
	if (vm == NULL || (events != NULL && !lm_micro_machine_replay(vm, events, error, sizeof error)) ||
	    (load != NULL && (!lm_micro_machine_load_state(vm, load, error, sizeof error) ||
	                      !saves_back(vm, load, error, sizeof error)))) {
		fprintf(stderr, "lm cut: %s\n", error);
		lm_micro_machine_free(vm);
		return 2;
	}
	/*
	 * The window starts start steps on, reached by one-unit calls, so no
	 * call oversteps it; a call that ends before its step (cut.c, step) is
	 * repeated.
	 */
	start += lm_micro_machine_cadr(vm)->counts.steps;
	while (lm_micro_machine_cadr(vm)->counts.steps < start) {
		lm_cadr_status_t status = lm_micro_machine_step(vm, &stop);

		if (status != LM_CADR_OK && status != LM_CADR_BUDGET && status != LM_CADR_BOUNDARY) {
			fprintf(stderr, "lm cut: the machine stopped before the window, at step %" PRIu64 "\n",
			        lm_micro_machine_cadr(vm)->counts.steps);
			lm_micro_machine_free(vm);
			return 2;
		}
	}
	result = lm_cut_check(vm, steps, &checked, error, sizeof error);
	lm_micro_machine_free(vm);
	switch (result) {
	case LM_CUT_SAME:
		printf("cut at every step: %" PRIu64 " steps agree\n", checked);
		return 0;
	case LM_CUT_DIFFER:
		printf("cut at every step: step %" PRIu64 " of the window differs after a cut\n", checked);
		return 1;
	default:
		fprintf(stderr, "lm cut: %s\n", error);
		return 2;
	}
}
