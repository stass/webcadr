/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The Wasm core's interface to its host. Every function the module exports
 * is defined here, and every host function it imports is declared here with
 * import_module/import_name attributes and listed in
 * src/host/wasm-imports.txt, which `make check` compares with the module's
 * import section. The module also exports its linear memory as "memory";
 * docs/build.md says why the core owns the memory rather than importing it.
 */

#include "lm/core.h"

#define LM_WASM_EXPORT(name) __attribute__((export_name(name)))

LM_WASM_EXPORT("lm_version") const char *lm_wasm_version(void);
LM_WASM_EXPORT("lm_selftest") int lm_wasm_selftest(void);

/* Returns the version line's address in the exported memory. */
const char *
lm_wasm_version(void)
{
	return lm_version();
}

int
lm_wasm_selftest(void)
{
	return lm_selftest();
}
