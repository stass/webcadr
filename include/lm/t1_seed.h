/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The seeded failures of T1 (docs/design-ucode-compiler.md section 11,
 * make check-seeded). A build with LM_T1_SEEDED holds every seed, and
 * lm_t1_seed selects the one in force at run time; each seed breaks one
 * named thing, and the test named beside it must then fail. Without
 * LM_T1_SEEDED, LM_T1_SEED(name) is the constant false, so the core, lm
 * and the Wasm core carry no seed.
 *
 * The test that must catch each seed:
 * - native: the T1 tests of the seeded unit-test binary (test_cadr_t1.c
 *   and test_jit.c), the core's dispatcher with a block written in C;
 * - programs: the equivalence harness under Node (tests/wasm/t1.mjs
 *   programs) running the generated microprograms on modules the seeded
 *   writer emitted;
 * - boot: the boot comparison under Node (tests/wasm/t1.mjs) of a slice
 *   that passes macroinstruction boundaries, run on MCR1's module from
 *   the seeded writer;
 * - twice: two emissions of one control store by two processes differ.
 * A seed with two tests joined by + must be caught by each.
 */
#ifndef LM_T1_SEED_H
#define LM_T1_SEED_H

#define LM_T1_SEEDS(X) \
	/* quiet() (3.1): each condition removed in turn */ \
	X(QUIET_UPC, native) \
	X(QUIET_DELAY_SLOT, native) \
	X(QUIET_INHIBIT, native) \
	X(QUIET_OA, native) \
	X(QUIET_ADVANCE, native) \
	X(QUIET_CS_WRITE_DUE, native) \
	X(QUIET_CS_WRITE_ADDRESS, native) \
	X(QUIET_CS_WRITE_WORD, native) \
	/* the funnel (5.3): each condition removed in turn */ \
	X(FUNNEL_ACCESS, native) \
	X(FUNNEL_OA, native) \
	X(FUNNEL_ADVANCE, native) \
	X(FUNNEL_CODE, native) \
	X(FUNNEL_WORK, native) \
	/* retire (3.2) and the budget */ \
	X(RETIRE_END_STEP, native) \
	X(RETIRE_UNITS, native) \
	/* the working values: no zero written on a stopped access */ \
	X(STOPPED_ACCESS_KEEPS_VALUE, native) \
	/* the fetch source's answer, the offer, the key and the claim (3.3) */ \
	X(CODE_IGNORES_GENERATION, native) \
	X(CODE_KEEPS_PROM_DISABLE, native) \
	X(CODE_IGNORES_PROM_DISABLE_DUE, native) \
	X(OFFER_DEFERS_COMPARISON, native) \
	X(CODE_IGNORES_DIGEST, native) \
	X(CLAIM_TWICE, native) \
	/* framing (6.1, 6.4) */ \
	X(MODULE_HOLDS_PROCESS_ID, twice) \
	X(MODULE_FULL_IGNORED, native) \
	X(FORM_LEAVES_A_VALUE, native) \
	/* inline forms (5.4) */ \
	X(FORM_ALU_NEIGHBOUR, programs+boot) \
	X(FORM_MASK_OFF_BY_ONE, programs) \
	/* a step's stores (5.1 rules 1, 3, 5 and 11) */ \
	X(STORE_PC_OMITTED, programs) \
	X(STORE_WORD_OMITTED, programs) \
	X(STORE_UPC_OMITTED, programs) \
	X(STORE_UNPC_OMITTED, programs) \
	X(STORE_OPC_OMITTED, programs) \
	X(STORE_COUNT_OMITTED, programs) \
	X(TAIL_MD_UNDELIVERED, programs) \
	/* transfers and the tail (4.4) */ \
	X(TAIL_CONSTANT_UNPC_AFTER_RETURN, programs) \
	X(DISPATCH_EMITS_POPJ, programs) \
	X(INHIBITED_TAIL_EXECUTES, programs) \
	/* the status (5.3) */ \
	X(STATUS_TEST_OMITTED, programs) \
	X(FAULT_AS_EXIT, programs) \
	X(EXIT_BEFORE_POPJ, programs) \
	X(REGISTER_STORED_BEFORE_FAULT, programs) \
	/* operation arguments and yields (5.2) */ \
	X(ARGUMENTS_EXCHANGED, programs) \
	X(YIELD_FROM_NEIGHBOUR, programs) \
	X(WORD_OF_FIRST_STEP, programs) \
	/* cutting (4.2) */ \
	X(DISPATCH_MID_BLOCK, boot) \
	X(DISPATCH_AS_TAIL, programs) \
	/* dispatch memory (2.1): read at run time, never at the build */ \
	X(DISPATCH_TARGET_AT_BUILD, programs)

#ifdef LM_T1_SEEDED
typedef enum lm_t1_seed {
	LM_T1_SEED_NONE,
#define LM_T1_SEED_ENUM(name, test) LM_T1_SEED_##name,
	LM_T1_SEEDS(LM_T1_SEED_ENUM)
#undef LM_T1_SEED_ENUM
	LM_T1_SEED_COUNT
} lm_t1_seed_t;

/* The seed in force; defined by the seeded binaries (tests/seeded/t1_seed.c). */
extern lm_t1_seed_t lm_t1_seed;
#define LM_T1_SEED(name) (lm_t1_seed == LM_T1_SEED_##name)
#else
#define LM_T1_SEED(name) 0
#endif

#endif
