/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_STATE_H
#define LM_TOOL_STATE_H

/* `lm state IMAGE`. Returns the process exit status. */
int lm_state_main(const char *path);

/* `lm state --rewrite IN OUT`. Returns the process exit status. */
int lm_state_rewrite_main(const char *in_path, const char *out_path);

#endif
