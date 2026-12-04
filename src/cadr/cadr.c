/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The machine structure (docs/microcode-engine.md 3.1). The assertions
 * tie each instruction field that indexes a memory to that memory's
 * length, so every index a word supplies lies inside its array.
 */

#include "lm/cadr.h"

_Static_assert(LM_CADR_F_A_SOURCE_SIZE == LM_CADR_A_MEMORY_INDEX_BITS,
               "an A source addresses the whole A memory");
_Static_assert(LM_CADR_F_DEST_A_ADDRESS_SIZE == LM_CADR_A_MEMORY_INDEX_BITS,
               "an A destination addresses the whole A memory");
_Static_assert(LM_CADR_F_M_ADDRESS_SIZE == LM_CADR_M_MEMORY_INDEX_BITS,
               "an M source addresses the whole M memory");
_Static_assert(LM_CADR_F_DEST_M_ADDRESS_SIZE == LM_CADR_M_MEMORY_INDEX_BITS,
               "an M destination addresses the whole M memory");
_Static_assert(LM_CADR_M_MEMORY_WORDS <= LM_CADR_A_MEMORY_WORDS,
               "an M write's A copy lies inside A memory");
_Static_assert(LM_CADR_MAP_LEVEL_1_WORD_BITS + 5 == LM_CADR_MAP_LEVEL_2_INDEX_BITS,
               "a level-1 entry and five address bits index level 2");

void
lm_cadr_init(lm_cadr_t *m, lm_cadr_fetch_t *fetch)
{
	*m = (lm_cadr_t){.fetch = fetch};
}
