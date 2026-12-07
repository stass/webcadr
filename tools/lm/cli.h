/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_CLI_H
#define LM_TOOL_CLI_H

#include <stddef.h>

/*
 * What a command's entry returns for arguments it cannot use (a missing
 * required option, a repeated one, options that do not go together, a
 * value it cannot read). main.c prints that command's usage, from the one
 * command table the help also prints, and exits 2. It is not 2 itself
 * because commands exit 2 for other refusals too, which print their own
 * message.
 */
#define LM_EXIT_USAGE 64

/*
 * One option as given on the command line. id is the constant the
 * command's row in main.c's table gives the option, from the command's
 * own enum; value is the argument that followed it, or NULL for an option
 * the row lists without a value. A command never sees an option's name:
 * the row is the one place that says what the option is called and
 * whether it takes a value, so the help and the parser cannot differ.
 */
typedef struct lm_cli_option {
	int id;
	const char *value;
} lm_cli_option_t;

/*
 * A command's arguments, parsed by main.c against its row: the options in
 * the order given, each one its row lists, and the operands (the other
 * arguments) in order, as many as the row allows.
 */
typedef struct lm_cli_args {
	const lm_cli_option_t *options;
	size_t noptions;
	char *const *operands;
	size_t noperands;
} lm_cli_args_t;

#endif
