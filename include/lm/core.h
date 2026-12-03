/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The core's public interface. The core is freestanding C: it includes only
 * the compiler's freestanding headers (stdint.h, stddef.h, stdbool.h and the
 * like) and reaches the host only through the host interface, so the same
 * sources build natively and for Wasm32. The Wasm build searches no C
 * library headers (-nostdlibinc), so an include of any other header fails
 * there.
 */

#ifndef LM_CORE_H
#define LM_CORE_H

/*
 * A NUL-terminated ASCII line naming the core's version and the profile it
 * was built from (profile name, release archive and its SHA-256).
 */
const char *lm_version(void);

/*
 * Checks invariants of the build itself, such as that the generated profile
 * identity is well formed. The unit tests and the Wasm self-test call it to
 * prove the core runs on each target, and core subsystems add their own
 * startup invariants to it. Returns 0 when they hold and a positive number
 * naming the first failed check otherwise.
 */
int lm_selftest(void);

#endif
