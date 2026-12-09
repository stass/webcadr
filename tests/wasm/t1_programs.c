/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The generated microprograms of T1's equivalence harness
 * (docs/design-ucode-compiler.md 10 and 11): for each program, a state
 * image of the machine about to run it and T1's module for its control
 * store, with and without inline forms, which tests/wasm/t1.mjs runs on
 * two instances of the Wasm core and compares at every exit.
 *
 * Every program enters the same way: address 0 holds a DISPATCH whose
 * dispatch-memory entry goes to ENTRY with N. The run loop's lookup
 * before that DISPATCH computes the control store's digest, which brings
 * the module into force (design 3.3), so the DISPATCH itself is
 * compiled. Its N inhibits the step at address 1 (machine contract 7.4
 * rule 7), whose word is declined, so the DISPATCH's block has no tail
 * there (4.4) and T0 takes that step, not quiet. Each program states the
 * steps T0 takes, that one and those its own words leave to T0, and the
 * harness requires every other step it retired to have been retired in
 * a block. A program ends at STOP_WORD, which T0 refuses with a stop, or
 * at an access that stops; it states that stop, its address and the steps
 * the whole run takes, so a run that stops anywhere else fails.
 *
 *   t1-programs PROM DISK DIR [CONTROL_STORE]
 *
 * writes DIR/NAME.lmstate, DIR/NAME.wasm, DIR/NAME-calls.wasm and
 * DIR/MANIFEST, one line per program: NAME T0_STEPS STEPS STATUS CAUSE
 * UPC, the steps T0 takes, the steps the run takes and its terminal stop
 * (lm_cadr_status_t and lm_cadr_cause_t, as numbers, and the address of
 * the word that stops). With CONTROL_STORE,
 * a file of 16,384 little-endian 8-byte words (MCR1's), it also writes
 * DIR/boot.wasm, that control store's module, for the boot's seeds. Built
 * with LM_T1_SEEDED, the modules carry the seed LM_T1_SEED names.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lm/cadr.h"
#include "lm/state_core.h"
#include "lm/t1_abi.h"
#include "../../src/aot/aot.h"
#include "../../tools/lm/file.h"
#include "../../tools/lm/micro_machine.h"

#define FIELD(name, value) \
	(((uint64_t)(value) & ((UINT64_C(1) << LM_CADR_F_##name##_SIZE) - 1)) << LM_CADR_F_##name##_POS)
#define ALU_WORD FIELD(OPCODE, LM_CADR_CLASS_ALU)
#define BYTE_WORD FIELD(OPCODE, LM_CADR_CLASS_BYTE)
#define JUMP_WORD FIELD(OPCODE, LM_CADR_CLASS_JUMP)
#define DISPATCH_WORD FIELD(OPCODE, LM_CADR_CLASS_DISPATCH)
#define SETM (FIELD(ALU_FUNCTION, LM_CADR_ALU_SETM) | FIELD(OUTPUT_BUS, LM_CADR_OBUS_OUTPUT_SELECTOR_NORMAL))
#define ALWAYS (FIELD(JUMP_TEST_KIND, 1) | FIELD(JUMP_TEST, LM_CADR_JCOND_JUMP_ALWAYS))
#define IF_LESS (FIELD(JUMP_TEST_KIND, 1) | FIELD(JUMP_TEST, LM_CADR_JCOND_JUMP_LESS_THAN))
#define POPJ FIELD(POPJ, 1)
/* The statistics bit is stop form S1: declined, and T0 stops. */
#define STOP_WORD FIELD(STATISTICS, 1)
/* Dispatch memory's N, P and R bits above its 14-bit target. */
#define DISPATCH_N (UINT32_C(1) << 14)
#define DISPATCH_P (UINT32_C(1) << 15)
#define DISPATCH_R (UINT32_C(1) << 16)
/* An SPC word's bit 14: a return through it makes a stream advance due (machine contract 7.2). */
#define SPC_MAIN_LOOP (UINT32_C(1) << 14)
/* A level-2 map entry's access and write bits above its physical page (machine contract 8.2). */
#define MAP_READ_WRITE ((UINT32_C(1) << 23) | (UINT32_C(1) << 22))

#define ENTRY 2u
/* The step at address 1, declined, which the entry DISPATCH's N inhibits. */
#define ENTRY_T0_STEPS 1u
#define WORDS LM_CADR_CONTROL_STORE_WORDS
/* The frame a partial image leaves absent, and the virtual pages mapped (machine contract 8.2). */
#define ABSENT_FRAME 4u
#define ABSENT_PAGE 2u
#define UNIBUS_PAGE 1u
/* The Unibus map's window, Unibus address 140000, where an access stops (machine contract 8.12). */
#define UNIBUS_WINDOW (UINT32_C(017400000) + UINT32_C(0140000) / 2u)

typedef struct program {
	uint64_t words[WORDS];
	uint32_t dmem[16];
	uint32_t t0_steps; /* the steps T0 takes after the entry's */
	/* The steps the run takes up to its stop, the entry's two and every inhibited step included. */
	uint32_t steps;
	lm_cadr_status_t status; /* the terminal stop, and the address of the word that makes it */
	lm_cadr_cause_t cause;
	uint32_t upc;
	bool partial;      /* saved as a partial image, ABSENT_FRAME absent */
	uint32_t m[2];     /* M memory 30 and 31, which the vectors otherwise fill */
	uint32_t a_last;    /* A memory 01777, when nonzero */
} program_t;

static program_t program;

/* A word's sources and destination replaced: M memory i & 31 and A memory i * 37 & 0577 into A 0700 + (i & 077). */
static uint64_t
place(uint64_t word, uint32_t i)
{
	const uint64_t mask = FIELD(M_FUNCTIONAL, ~0u) | FIELD(M_ADDRESS, ~0u) | FIELD(A_SOURCE, ~0u) |
	                      FIELD(DEST_A_SELECT, ~0u) | FIELD(DEST_A_ADDRESS, ~0u);

	return (word & ~mask) | FIELD(M_ADDRESS, i) | FIELD(A_SOURCE, (i * 37u) & 0577u) | FIELD(DEST_A_SELECT, 1) |
	       FIELD(DEST_A_ADDRESS, 0700u + (i & 077u));
}

static uint64_t
copy(uint32_t i)
{
	return place(ALU_WORD | SETM, i);
}

/* M memory i (30 or 31) into functional destination `destination`. */
static uint64_t
to_functional(uint32_t i, uint32_t destination)
{
	return (copy(i) & ~FIELD(DEST_A_SELECT, 1) & ~FIELD(DEST_A_ADDRESS, ~0u)) |
	       FIELD(DEST_FUNCTIONAL, destination);
}

/* Every address copy(address) up to `end`, STOP_WORD there and after. */
static void
straight_line(uint32_t end)
{
	memset(&program, 0, sizeof program);
	program.status = LM_CADR_UNIMPLEMENTED; /* the stop STOP_WORD makes */
	program.cause = LM_CADR_CAUSE_S1_STATISTICS;
	program.upc = end;
	for (uint32_t a = 0; a < WORDS; a++)
		program.words[a] = a < end ? copy(a) : STOP_WORD;
}

/*
 * The forms test (5.4 rule 3), as one straight line: every ALU function
 * with each carry, output bus, Q control and conditional bit, and every
 * BYTE mode with every rotation and length and each misc, each over
 * different sources (the vectors of write_image) into an A-memory mark,
 * 0700 plus the word's index modulo 64: a mark is reused only 64 steps
 * later, after an exit (every 32 steps at most) has compared it. Words the
 * emitter declines are left out, so every step is compiled.
 */
static void
forms(void)
{
	uint32_t n = 0;

	straight_line(0);
	for (uint32_t i = 0; i < 2 * 32 * 2 * 4 * 4; i++) {
		uint64_t w = ALU_WORD | FIELD(ALU_CONDITIONAL, i & 1u) | FIELD(ALU_FUNCTION, (i >> 1) & 31u) |
		             FIELD(CARRY_IN, (i >> 6) & 1u) | FIELD(OUTPUT_BUS, (i >> 7) & 3u) | FIELD(Q_CONTROL, i >> 9);

		if (lm_aot_compiled(place(w, n)) && ENTRY + n < WORDS)
			program.words[ENTRY + n] = place(w, n), n++;
	}
	for (uint32_t i = 0; i < 4 * 4 * 32 * 32; i++) {
		uint64_t w = BYTE_WORD | FIELD(BYTE_MODE, i >> 12) | FIELD(MISC, (i >> 10) & 3u) |
		             FIELD(ROTATION, (i >> 5) & 31u) | FIELD(BYTE_LENGTH_MINUS_1, i & 31u);

		if (((i >> 10) & 3u) != 0 && (i & 0x3ffu) % 97u != 0)
			continue; /* each misc on a sample of rotations and lengths */
		if (lm_aot_compiled(place(w, n)) && ENTRY + n < WORDS)
			program.words[ENTRY + n] = place(w, n), n++;
	}
	program.steps = ENTRY + n; /* 0 to ENTRY + n - 1; the stop at ENTRY + n */
	program.upc = ENTRY + n;
}

static uint64_t
jump(uint32_t transfer, uint64_t condition, uint32_t target, uint32_t n)
{
	return JUMP_WORD | FIELD(M_ADDRESS, 5) | FIELD(A_SOURCE, 0123) | condition | FIELD(JUMP_TRANSFER, transfer) |
	       FIELD(JUMP_NEW_PC, target) | FIELD(JUMP_N, n);
}

/* A JUMP's call, taken, to `target`. */
static uint64_t
call(uint32_t target, uint32_t n)
{
	return jump(LM_CADR_XFER_CALL, ALWAYS, target, n);
}

/* A JUMP's return, taken; its target field holds 0, which the return ignores. */
static uint64_t
jump_return(uint32_t n)
{
	return jump(LM_CADR_XFER_RETURN, ALWAYS, 0, n);
}

static uint64_t
dispatch(uint32_t entry)
{
	return DISPATCH_WORD | FIELD(DISPATCH_ADDRESS, entry);
}

/*
 * The transfers (4.4) and the tails they leave, in the order the run
 * takes them (machine contract 7.2-7.5 and 7.9): a JUMP's call, return
 * and branch, each with and without N; a POPJ; a conditional JUMP;
 * DISPATCHes whose dispatch-memory entry branches, calls and returns,
 * with and without N, two with the POPJ bit (cancelled by the branch,
 * taken by the fall-through); a DISPATCH in a JUMP's delay slot, which
 * T0 takes; a POPJ followed by its tail. Subroutines are at 100 and up,
 * reached only by their calls; the main line ends at 99.
 */
static void
transfers(void)
{
	straight_line(300);
	program.words[99] = STOP_WORD;
	program.words[4] = call(100, 0);         /* pushes 6; tail 5 executes */
	program.words[102] = jump_return(0);     /* to 6; tail 103 executes */
	program.words[6] = call(110, 1);         /* pushes 7; tail 7 inhibited */
	program.words[111] = copy(111) | POPJ;   /* to 7; tail 112 executes */
	program.words[8] = call(120, 0);         /* pushes 10; tail 9 */
	program.words[120] = jump_return(1);     /* to 10; tail 121 inhibited */
	program.words[10] = call(130, 0);        /* pushes 12; tail 11 */
	program.words[130] = dispatch(5);        /* returns to 12; tail 131 */
	program.dmem[5] = DISPATCH_R;
	program.words[13] = jump(LM_CADR_XFER_BRANCH, ALWAYS, 20, 1);   /* tail 14 inhibited */
	program.words[20] = jump(LM_CADR_XFER_BRANCH, IF_LESS, 22, 0);
	program.words[25] = dispatch(2);         /* to 27; tail 26 executes */
	program.dmem[2] = 27;
	program.words[27] = dispatch(3);         /* to 30 with N; tail 28 inhibited */
	program.dmem[3] = DISPATCH_N | 30;
	program.words[30] = dispatch(6);         /* calls 140, pushing 32; tail 31 */
	program.dmem[6] = DISPATCH_P | 140;
	program.words[141] = dispatch(7) | POPJ; /* to 143, the branch cancelling the POPJ; tail 142 */
	program.dmem[7] = 143;
	program.words[143] = dispatch(8) | POPJ; /* falls through, the POPJ returning to 32; tail 144 */
	program.dmem[8] = DISPATCH_R | DISPATCH_P;
	program.words[32] = dispatch(9);         /* calls 150 with N, pushing 33; tail 33 inhibited */
	program.dmem[9] = DISPATCH_P | DISPATCH_N | 150;
	program.words[151] = jump_return(0);     /* to 33; tail 152 */
	program.words[35] = jump(LM_CADR_XFER_BRANCH, ALWAYS, 38, 0);   /* the delay slot 36 a DISPATCH */
	program.words[36] = dispatch(10);        /* T0's, not quiet: to 39; 38 executes */
	program.dmem[10] = 39;
	program.t0_steps = 1;
	program.words[40] = call(160, 0);        /* pushes 42; tail 41 */
	program.words[160] = copy(160) | POPJ;   /* to 42; tail 161 */
	/* 0-98 but 15-19, 29 and 37; 100-103, 110-112, 120-121, 130-131, 140-144, 150-152 and 160-161; 7 and 33 again */
	program.steps = 92 + 21 + 2;
	program.upc = 99;
}

/*
 * MD in flight across a transfer (5.1 rule 5): a read started just
 * before a JUMP, so the word arrives in its tail.
 */
static void
md_in_a_tail(void)
{
	straight_line(30);
	program.words[2] = place(ALU_WORD | SETM, 3) & ~FIELD(DEST_A_SELECT, 1) & ~FIELD(DEST_A_ADDRESS, ~0u);
	program.words[2] |= FIELD(DEST_FUNCTIONAL, LM_CADR_DEST_VMA_START_READ);
	program.words[3] = jump(LM_CADR_XFER_BRANCH, ALWAYS, 10, 0);
	/* place() replaces the M source, so the functional source is set after it. */
	program.words[4] = place(ALU_WORD | SETM, 4) & ~FIELD(M_ADDRESS, ~0u);
	program.words[4] |= FIELD(M_FUNCTIONAL, 1) | FIELD(M_ADDRESS, LM_CADR_MSRC_READ_MEMORY_DATA);
	program.steps = 5 + 20; /* 0-4, 10-29 */
}

/*
 * A read that stops UNIMPLEMENTED (machine contract 8.12) in the fourth
 * step of a block, by a word with the POPJ bit: the step goes on to its
 * end, POPJ included, and the stop is terminal.
 */
static void
unimplemented(void)
{
	straight_line(20);
	program.m[0] = UNIBUS_PAGE * LM_CADR_PAGE_WORDS + (UNIBUS_WINDOW & 0xffu);
	program.words[5] = to_functional(30, LM_CADR_DEST_VMA_START_READ) | POPJ;
	program.steps = 6; /* 0-5: the read at 5 stops at its step's end */
	program.cause = LM_CADR_CAUSE_ACCESS;
	program.upc = 5;
}

/* A read of an absent frame, which stops FAULT, in the fourth step of a block. */
static void
fault(void)
{
	straight_line(20);
	program.partial = true;
	program.m[0] = ABSENT_PAGE * LM_CADR_PAGE_WORDS + 7u;
	program.words[5] = to_functional(30, LM_CADR_DEST_VMA_START_READ);
	program.steps = 5; /* 0-4: the read at 5 faults, and its step is not counted */
	program.status = LM_CADR_FAULT;
	program.cause = LM_CADR_CAUSE_ACCESS;
	program.upc = 5;
}

/*
 * A return through an SPC word with bit 14, which makes a stream advance
 * due (machine contract 7.2 rule 3): the block exits before the tail, and
 * T0 takes the tail, whose end makes the advance.
 */
static void
advance(void)
{
	straight_line(30);
	program.m[1] = SPC_MAIN_LOOP | 20u;
	program.words[2] = to_functional(31, LM_CADR_DEST_MICRO_STACK_DATA_PUSH);
	program.words[3] = jump_return(0);
	program.t0_steps = 1;
	program.steps = 5 + 8; /* 0-4, 22-29: need-fetch is clear in the image, so the return sets bit 1 of 20 (7.2 rule 3) */
}

/*
 * A control-store write (machine contract 7.6), declined and so T0's: the
 * next step has the write due and is not quiet, and after the write the
 * fetch source answers no code until a DISPATCH's lookup, so T0 takes
 * every step from the write to the stop.
 */
static void
cs_write(void)
{
	straight_line(20);
	program.words[10] = JUMP_WORD | FIELD(M_ADDRESS, 5) | FIELD(A_SOURCE, 0123) |
	                    FIELD(JUMP_TRANSFER, LM_CADR_XFER_WRITE_I_MEM) | FIELD(JUMP_NEW_PC, 50);
	program.t0_steps = 20 - 10;
	program.steps = 20; /* 0-19 */
}

/*
 * A dispatch-memory write (machine contract 7.7), then a DISPATCH through
 * the entry written: the target is the one written, 30, not the one the
 * module was built with, 20 (design 2.1). The write is declined (design
 * 4.1), and T0 takes it.
 */
static void
dmem_write(void)
{
	straight_line(40);
	program.a_last = 30;
	program.dmem[11] = 20;
	program.words[4] = DISPATCH_WORD | FIELD(MISC, LM_CADR_MISC_WRITE_DISPATCH_RAM) | FIELD(DISPATCH_ADDRESS, 11) |
	                   FIELD(A_SOURCE, 01777);
	program.words[8] = dispatch(11); /* to 30; tail 9 */
	program.t0_steps = 1;
	program.steps = 10 + 10; /* 0-9, 30-39 */
}

static const struct {
	const char *name;
	void (*build)(void);
} programs[] = {
	{ "dmem-write", dmem_write },
	{ "forms", forms },
	{ "transfers", transfers },
	{ "md-in-a-tail", md_in_a_tail },
	{ "unimplemented", unimplemented },
	{ "fault", fault },
	{ "advance", advance },
	{ "cs-write", cs_write },
};

/* A fixed pseudo-random sequence, with the edge vectors first. */
static uint32_t
vector(uint32_t i)
{
	static const uint32_t edges[] = { 0, 1, 0xffffffffu, 0x80000000u, 0x7fffffffu, 0x55555555u, 0xaaaaaaaau };
	uint32_t x = 0x9e3779b9u * (i + 1u);

	if (i < sizeof edges / sizeof edges[0])
		return edges[i];
	x ^= x >> 15;
	x *= 0x2c1b3c6du;
	return x ^ (x >> 12);
}

/* The module of the control store in `fetch`; a seeded build also gives the emitter `dmem`, the build's dispatch memory. */
static bool
write_module(lm_cadr_fetch_t *fetch, const uint32_t *dmem, bool no_inline_forms, const char *path, uint8_t *out)
{
	size_t length = 0;
	lm_aot_options_t options = { .no_inline_forms = no_inline_forms };

#ifdef LM_T1_SEEDED
	options.seed_dmem = dmem;
#else
	(void)dmem;
#endif

	return lm_aot_emit(fetch, &options, out, LM_T1_MODULE_BYTES, &length) == LM_AOT_OK &&
	       lm_write_private(path, out, length);
}

/* The module of the control store in the file `words`, 16,384 little-endian 8-byte words, as DIR/boot.wasm. */
static bool
write_boot(lm_cadr_fetch_t *fetch, const char *words, const char *dir, uint8_t *out)
{
	char path[1024];
	uint8_t word[8];
	FILE *f = fopen(words, "rb");
	bool ok = f != NULL;

	for (uint32_t a = 0; ok && a < WORDS; a++) {
		uint64_t w = 0;

		ok = fread(word, sizeof word, 1, f) == 1;
		for (int i = 7; ok && i >= 0; i--)
			w = w << 8 | word[i];
		lm_cadr_fetch_store(fetch, a, w);
	}
	ok = ok && fgetc(f) == EOF;
	if (f != NULL)
		fclose(f);
	snprintf(path, sizeof path, "%s/boot.wasm", dir);
	if (!ok || !write_module(fetch, NULL, false, path, out)) {
		fprintf(stderr, "t1-programs: %s: the boot's module was not written\n", words);
		return false;
	}
	return true;
}

int
main(int argc, char **argv)
{
	char error[256], path[1024];
	lm_micro_machine_t *vm;
	lm_state_core_t *core;
	uint8_t *out = malloc(LM_T1_MODULE_BYTES);
	FILE *manifest;

	if ((argc != 4 && argc != 5) || out == NULL) {
		fprintf(stderr, "usage: t1-programs PROM DISK DIR [CONTROL_STORE]\n");
		return 2;
	}
	/* Room in path for DIR and the longest name written in it. */
	if (strlen(argv[3]) > sizeof path - 64) {
		fprintf(stderr, "t1-programs: %s: the directory's name is too long\n", argv[3]);
		return 2;
	}
	if ((vm = lm_micro_machine_power_on(argv[1], argv[2], NULL, error, sizeof error)) == NULL ||
	    (core = lm_micro_machine_core(vm, error, sizeof error)) == NULL ||
	    !lm_micro_machine_set_interactive(vm)) {
		fprintf(stderr, "t1-programs: %s\n", error);
		return 2;
	}
	snprintf(path, sizeof path, "%s/MANIFEST", argv[3]);
	if ((manifest = fopen(path, "w")) == NULL) {
		perror(path);
		return 2;
	}
	for (size_t k = 0; k < sizeof programs / sizeof programs[0]; k++) {
		lm_cadr_t *m = core->cpu;

		programs[k].build();
		for (uint32_t a = 0; a < WORDS; a++)
			lm_cadr_fetch_store(m->fetch, a, a == 0 ? dispatch(0) : a == 1 ? STOP_WORD : program.words[a]);
		memcpy(m->dmem, program.dmem, sizeof program.dmem);
		m->dmem[0] = DISPATCH_N | ENTRY;
		for (uint32_t i = 0; i < LM_CADR_A_MEMORY_WORDS; i++)
			*lm_cadr_a(m, i) = vector(i);
		for (uint32_t i = 0; i < LM_CADR_M_MEMORY_WORDS; i++)
			*lm_cadr_m(m, i) = vector(i + 0400u);
		for (uint32_t i = 0; i < 2; i++)
			if (program.m[i] != 0)
				*lm_cadr_m(m, 30u + i) = program.m[i];
		if (program.a_last != 0)
			*lm_cadr_a(m, 01777u) = program.a_last;
		*lm_cadr_map_2(m, UNIBUS_PAGE) = MAP_READ_WRITE | UNIBUS_WINDOW / LM_CADR_PAGE_WORDS;
		*lm_cadr_map_2(m, ABSENT_PAGE) = MAP_READ_WRITE | ABSENT_FRAME;
		m->md = 0x5a5aa5a5u; /* so that a store of 0 to MD shows */
		core->partial = program.partial;
		lm_cadr_physical_reset_frame(&core->memory->physical, ABSENT_FRAME, !program.partial);
		lm_cadr_fetch_load_mode(m->fetch, UINT32_C(1) << LM_CADR_MODE_PROMDISABLE_POS, false);
		m->upc = 0;
		m->pending = (lm_cadr_pending_t){ .unpc = 1 };
		if (snprintf(path, sizeof path, "%s/%s.lmstate", argv[3], programs[k].name) >= (int)sizeof path ||
		    !lm_micro_machine_save_state(vm, path, error, sizeof error)) {
			fprintf(stderr, "t1-programs: %s: %s\n", programs[k].name, error);
			return 2;
		}
		for (int calls = 0; calls < 2; calls++) {
			snprintf(path, sizeof path, "%s/%s%s.wasm", argv[3], programs[k].name, calls ? "-calls" : "");
			if (!write_module(m->fetch, m->dmem, calls != 0, path, out)) {
				fprintf(stderr, "t1-programs: %s: the module was not written\n", path);
				return 2;
			}
		}
		fprintf(manifest, "%s %u %u %u %u %u\n", programs[k].name, ENTRY_T0_STEPS + program.t0_steps, program.steps,
		        (unsigned)program.status, (unsigned)program.cause, program.upc);
	}
	if (argc == 5 && !write_boot(core->cpu->fetch, argv[4], argv[3], out))
		return 2;
	free(out);
	lm_micro_machine_free(vm);
	return fclose(manifest) == 0 ? 0 : 2;
}
