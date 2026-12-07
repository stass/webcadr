/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_UCENSUS_H
#define LM_TOOL_UCENSUS_H

#include "cli.h"

/*
 * lm ucensus prom PROM
 * lm ucensus imem IMEM [COUNT]
 *   The T0 census (docs/microcode-engine.md 4.5): what a step would do
 *   with each control-store word of a microload, from the step's own
 *   classification (lm_cadr_word_class). PROM is a boot PROM image, whose
 *   section the census reads as lm_cadr_prom_read() does. IMEM is a file
 *   of little-endian 64-bit words holding 48-bit control-store words, in
 *   address order (tests/fixtures/100/microload/mcr1.imem), of which the
 *   first COUNT are loaded (default: the whole file, at most 16,384).
 *
 *   Output, one line each, addresses decimal:
 *     stop ADDRESS Sn WORD   the word stops the step by form Sn (S1-S7)
 *     reserved ADDRESS N     the word reads reserved source N (13 or 22),
 *                            which T0 reads as 0: not a stop
 *     form NAME COUNT        words with each census form (lm_cadr_form_t)
 *     words N executes N stops N reserved N
 *   Exits 0 when every word executes, 1 when a word stops, 2 on a usage
 *   error or a refused file.
 */

int lm_ucensus_main(const lm_cli_args_t *args);

#endif
