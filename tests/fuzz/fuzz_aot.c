/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * libFuzzer target for T1's emitter (docs/design-ucode-compiler.md
 * section 10): lm_aot_emit over arbitrary control-store contents. The
 * input's first byte holds three flags: bit 0, emit again with a capacity
 * one byte below the module, which must give TOO_LARGE with nothing
 * written; bit 1, --no-inline-forms; bit 2, a report. The rest is records
 * of 8 bytes, each a little-endian 16-bit address, masked to the control
 * store, and a little-endian 48-bit word, stored in order over a zeroed
 * control store. A trailing partial record is ignored.
 *
 * Each input must give a module, within LM_T1_MODULE_BYTES, that passes
 * the in-process framing check (tests/unit/aot_module.h) and that
 * `wasm-tools validate` (WASM_TOOLS, default wasm-tools), run as a child
 * process, accepts, or TOO_LARGE with nothing written. Every module
 * emitted is validated; anything else aborts. A zeroed store's module is
 * about 2.8 MB, so the refusal at one byte below the module, and not a
 * smaller fixed capacity, is what reaches TOO_LARGE.
 */

#include <stdint.h>
#include <stdlib.h>

#include "../unit/aot_module.h"
#include "lm/cadr.h"
#include "lm/t1_abi.h"
#include "../../src/aot/aot.h"

enum { RECORD_BYTES = 8, REFUSE_BELOW = 1, NO_INLINE_FORMS = 2, REPORT = 4 };

static uint8_t out[LM_T1_MODULE_BYTES];
static lm_aot_report_t report;

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

/* The fetch source, made once and zeroed for each input. */
static lm_cadr_fetch_t *
fetch_source(void)
{
	static void *storage;
	static size_t bytes;
	size_t align = lm_cadr_fetch_align();

	if (storage == NULL) {
		bytes = (lm_cadr_fetch_size() + align - 1) / align * align;
		storage = aligned_alloc(align, bytes);
		if (storage == NULL)
			abort();
	}
	return lm_cadr_fetch_init(storage, bytes);
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	lm_cadr_fetch_t *fetch;
	lm_aot_options_t options;
	size_t length = 1;
	lm_aot_status_t status;

	if (size < 1)
		return 0;
	fetch = fetch_source();
	if (fetch == NULL)
		abort();
	options = (lm_aot_options_t){ .no_inline_forms = (data[0] & NO_INLINE_FORMS) != 0,
	    .report = (data[0] & REPORT) != 0 ? &report : NULL };
	for (size_t at = 1; size - at >= RECORD_BYTES; at += RECORD_BYTES) {
		const uint8_t *r = data + at;
		uint32_t address = ((uint32_t)r[0] | (uint32_t)r[1] << 8) & (LM_CADR_CONTROL_STORE_WORDS - 1u);
		uint64_t word = 0;

		for (unsigned i = 0; i < 6; i++)
			word |= (uint64_t)r[2 + i] << (8 * i);
		lm_cadr_fetch_store(fetch, address, word);
	}

	status = lm_aot_emit(fetch, &options, out, sizeof out, &length);
	if (status == LM_AOT_TOO_LARGE && length == 0)
		return 0;
	if (status != LM_AOT_OK || length == 0 || length > sizeof out || !well_formed(out, length) ||
	    !validates(out, length))
		abort();
	if (data[0] & REFUSE_BELOW) {
		size_t module = length;

		length = 1;
		if (lm_aot_emit(fetch, &options, out, module - 1, &length) != LM_AOT_TOO_LARGE || length != 0)
			abort();
	}
	return 0;
}
