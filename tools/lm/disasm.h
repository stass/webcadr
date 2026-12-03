/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_DISASM_H
#define LM_TOOL_DISASM_H

/* `lm disasm WORDS ADDRESS`. Returns the process exit status. */
int lm_disasm_main(const char *path, const char *address);

#endif
