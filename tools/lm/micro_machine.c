/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* The machine of lm micro-record; micro_machine.h describes it. */

#include "micro_machine.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "lm/cadr_memory.h"

/* The reference's memory, 2048K words ([memory] size in reference/run-usim.sh). */
#define MEMORY_FRAMES 8192u
#define FRAME_WORDS 256u

struct lm_micro_machine {
	lm_cadr_t m;
	lm_cadr_measure_t measure;
	lm_cadr_memory_t memory;
	lm_cadr_bus_t bus;
	void *fetch_storage;
	uint32_t *words;
};

static bool
read_prom(const char *path, uint64_t prom[LM_CADR_PROM_WORDS], size_t *count, char *error,
          size_t size)
{
	static uint8_t image[LM_CADR_PROM_IMAGE_BYTES + 1u];
	FILE *f = fopen(path, "rb");
	size_t n;

	if (f == NULL) {
		snprintf(error, size, "%s: cannot open the PROM image", path);
		return false;
	}
	/* One byte more than the image shows a file that is too long. */
	n = fread(image, 1, sizeof image, f);
	fclose(f);
	if (!lm_cadr_prom_read(image, n, prom, count)) {
		snprintf(error, size, "%s: not the profile's PROM image (size or SHA-256)", path);
		return false;
	}
	return true;
}

lm_micro_machine_t *
lm_micro_machine_power_on(const char *prom_path, const char *disk_path, char *error, size_t size)
{
	uint64_t prom[LM_CADR_PROM_WORDS];
	size_t count, align = lm_cadr_fetch_align();
	/* aligned_alloc takes a whole number of alignments. */
	size_t storage = (lm_cadr_fetch_size() + align - 1u) / align * align;
	size_t words = (size_t)MEMORY_FRAMES * FRAME_WORDS;
	lm_cadr_fetch_t *fetch;
	lm_micro_machine_t *vm;
	FILE *disk;

	if (!read_prom(prom_path, prom, &count, error, size))
		return NULL;
	disk = fopen(disk_path, "rb");
	if (disk == NULL) {
		snprintf(error, size, "%s: cannot open the disk image", disk_path);
		return NULL;
	}
	fclose(disk);

	vm = calloc(1, sizeof *vm);
	if (vm == NULL || (vm->fetch_storage = aligned_alloc(align, storage)) == NULL ||
	    (vm->words = calloc(words, sizeof vm->words[0])) == NULL) {
		lm_micro_machine_free(vm);
		snprintf(error, size, "out of memory");
		return NULL;
	}
	fetch = lm_cadr_fetch_init(vm->fetch_storage, storage);
	if (fetch == NULL || !lm_cadr_memory_init(&vm->memory, vm->words, words, MEMORY_FRAMES) ||
	    !lm_cadr_power_on(&vm->m, fetch, &vm->measure, prom, count)) {
		lm_micro_machine_free(vm);
		snprintf(error, size, "power-on failed");
		return NULL;
	}
	vm->bus = lm_cadr_memory_bus(&vm->memory);
	return vm;
}

void
lm_micro_machine_free(lm_micro_machine_t *vm)
{
	if (vm != NULL) {
		free(vm->fetch_storage);
		free(vm->words);
	}
	free(vm);
}

lm_cadr_status_t
lm_micro_machine_step(lm_micro_machine_t *vm, lm_cadr_stop_t *stop)
{
	return lm_cadr_run(&vm->m, &vm->measure, &vm->bus, 1, stop);
}

const lm_cadr_t *
lm_micro_machine_cadr(const lm_micro_machine_t *vm)
{
	return &vm->m;
}

const lm_cadr_executed_t *
lm_micro_machine_executed(const lm_micro_machine_t *vm)
{
	return &vm->measure.executed;
}

bool
lm_micro_machine_interrupt(lm_micro_machine_t *vm)
{
	uint32_t value = 0;
	lm_cadr_access_t access = {0};

	return vm->bus.call(vm->bus.context, &vm->m, LM_CADR_REQUEST_INTERRUPT, &value, &access) ==
	           LM_CADR_BUS_OK &&
	       value != 0;
}
