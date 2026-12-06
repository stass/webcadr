/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_CLI_H
#define LM_TOOL_CLI_H

/*
 * What a command's entry returns for arguments it cannot use (a missing
 * required option, a repeated one, options that do not go together, the
 * wrong number of arguments). main.c prints that command's usage, from
 * the one command table the help also prints, and exits 2. It is not 2
 * itself because commands exit 2 for other refusals too, which print
 * their own message.
 */
#define LM_EXIT_USAGE 64

#endif
