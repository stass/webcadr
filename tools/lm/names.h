/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_NAMES_H
#define LM_TOOL_NAMES_H

#include <stdio.h>

#include "lm/fef.h"
#include "lm/word.h"

/* The most characters of a print name lm_print_name prints. */
#define LM_NAME_MAX_PRINTED 256u

/*
 * Prints a name word, such as a FEF's %FEFHI-FCTN-NAME, to `out`. A symbol
 * prints as its print name (lm_obj_print_name), each byte outside
 * printable ASCII, and the backslash, as a backslash and three octal
 * digits; a name longer than LM_NAME_MAX_PRINTED characters is cut there
 * and followed by " ... (N characters)". Any other word (a list name, for
 * one) prints as "dtp D pointer P" in octal, and a symbol whose print name
 * cannot be read as that followed by " (print name: <error>)".
 */
void lm_print_name(FILE *out, lm_word_reader_t reader, lm_q_t name);

#endif
