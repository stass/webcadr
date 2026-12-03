/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_FIXTURE_H
#define LM_TOOL_FIXTURE_H

/*
 * `lm fixture ENTRY EXIT FRAMES TRACE DIR` (docs/fixtures.md section 6).
 * Returns the process exit status.
 */
int lm_fixture_main(const char *entry, const char *exit_path,
    const char *frames, const char *trace, const char *dir);

#endif
