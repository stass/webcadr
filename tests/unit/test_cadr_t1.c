/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * T1's dispatcher natively (docs/design-ucode-compiler.md 3, 5.2, 5.3 and
 * 11): the fetch source's claim, offer and answer, and lm_cadr_retire()
 * entering a block written in C that stands for a module. The block makes
 * the step of 5.1 for each word the emitter compiles, calling the
 * operations through the working values' vector as compiled code does,
 * so a run with it offered must leave T0's state at every exit.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "lm/cadr.h"
#include "lm/cadr_iob.h"
#include "lm/cadr_memory.h"
#include "lm/cadr_tv.h"
#include "lm/t1_abi.h"
#include "lm_test.h"
#include "../../src/cadr/step.h"
#include "../../src/aot/aot.h"

#define MCR1 "tests/fixtures/100/microload/mcr1.imem"
#define PROM_IMAGE "tests/fixtures/100/microload/promh.mcr"
#define FRAMES 4u
#define BOUNDARY_UPC 0166u
#define ZERO_WORD_UPC 030241u /* an MCR1 word that is 0 */
#define PROM_DISABLE (UINT32_C(1) << LM_CADR_MODE_PROMDISABLE_POS)
/* An SPC word's bit 14: a return through it makes a stream advance due (machine contract 7.2). */
#define SPC_ADVANCE_BIT (UINT32_C(1) << 14)
#define UPC_MASK LM_CADR_INDEX_MASK(LM_CADR_CONTROL_STORE_INDEX_BITS)

/*
 * What a scripted bus does at one access of a run, counted from 1 (the
 * other accesses are answered OK, a read with ANSWER_BASE plus the
 * access's number): it answers UNIMPLEMENTED, reports WORK_UNITS of
 * device work, or writes 0 to the mode register, clearing PROM-disable.
 */
typedef enum { ANSWERS, UNIMPLEMENTED, DEVICE_WORK, CLEARS_PROM_DISABLE } act_t;
typedef struct script {
	uint32_t at;
	act_t act;
	uint32_t accesses;
	uint64_t work;
} script_t;

#define ANSWER_BASE 0x1230u
#define WORK_UNITS 1000u

/* One machine with its own fetch source, memory and devices. */
typedef struct rig {
	script_t script;
	uint64_t fetch_storage[20000];
	uint32_t memory_words[FRAMES * LM_CADR_PAGE_WORDS];
	lm_cadr_memory_t memory;
	lm_cadr_bus_t bus;
	lm_cadr_iob_t iob;
	lm_cadr_tv_t tv;
	lm_cadr_t m;
	lm_cadr_measure_t measure;
	lm_cadr_stop_t stop;
} rig_t;

static rig_t t0_rig, t1_rig;
static uint64_t mcr1[LM_CADR_CONTROL_STORE_WORDS];
static uint8_t mcr1_digest[LM_SHA256_BYTES];

static void
read_mcr1(void)
{
	FILE *f = fopen(MCR1, "rb");
	uint8_t bytes[8];

	LM_CHECK(f != NULL);
	if (f == NULL)
		return;
	for (size_t i = 0; i < LM_CADR_CONTROL_STORE_WORDS; i++) {
		uint64_t w = 0;

		LM_CHECK(fread(bytes, 1, sizeof(bytes), f) == sizeof(bytes));
		for (unsigned b = 0; b < 8; b++)
			w |= (uint64_t)bytes[b] << (8u * b);
		mcr1[i] = w;
	}
	fclose(f);
}

/*
 * A new fetch source and a powered-on machine with the control store
 * MCR1, PROM-disable in force and upc at the boundary DISPATCH, in
 * interactive time; mcr1_digest is the control store's digest.
 */
static lm_cadr_t *
at_boundary(rig_t *r)
{
	lm_cadr_fetch_t *fetch = lm_cadr_fetch_init(r->fetch_storage, sizeof(r->fetch_storage));
	lm_cadr_t *m = &r->m;

	read_mcr1();
	LM_CHECK(fetch != NULL);
	LM_CHECK(lm_cadr_power_on(m, fetch, &r->measure, NULL, 0));
	for (uint32_t i = 0; i < LM_CADR_CONTROL_STORE_WORDS; i++)
		lm_cadr_fetch_store(m->fetch, i, mcr1[i]);
	lm_cadr_fetch_load_mode(m->fetch, PROM_DISABLE, false);
	m->upc = BOUNDARY_UPC;
	m->pending = (lm_cadr_pending_t){.unpc = BOUNDARY_UPC + 1u};
	memset(r->memory_words, 0, sizeof(r->memory_words));
	LM_CHECK(lm_cadr_memory_init(&r->memory, r->memory_words, FRAMES * LM_CADR_PAGE_WORDS, FRAMES));
	r->bus = lm_cadr_memory_bus(&r->memory);
	LM_CHECK(lm_cadr_iob_init(&r->iob, m, &r->memory, &(lm_cadr_iob_host_t){.click = NULL}));
	LM_CHECK(lm_cadr_tv_init(&r->tv, &r->memory));
	(void)lm_cadr_fetch_digest(m->fetch, mcr1_digest);
	return m;
}

/*
 * A new fetch source and a machine just powered on whose control store
 * holds the PROM's words, with PROM-disable in force, so the PROM's run
 * from power-on executes from the control store, where a module may hold
 * its words; the claim is for that control store's digest.
 */
static lm_cadr_t *
prom_in_control_store(rig_t *r)
{
	static uint8_t image[LM_CADR_PROM_IMAGE_BYTES];
	static uint64_t prom[LM_CADR_PROM_WORDS];
	FILE *f = fopen(PROM_IMAGE, "rb");
	size_t count = 0;
	lm_cadr_t *m = at_boundary(r);

	LM_CHECK(f != NULL && fread(image, 1, sizeof image, f) == sizeof image);
	if (f != NULL)
		fclose(f);
	LM_CHECK(lm_cadr_prom_read(image, sizeof image, prom, &count));
	LM_CHECK(lm_cadr_power_on(m, m->fetch, &r->measure, NULL, 0));
	for (uint32_t i = 0; i < LM_CADR_CONTROL_STORE_WORDS; i++)
		lm_cadr_fetch_store(m->fetch, i, i < count ? prom[i] : 0);
	lm_cadr_fetch_load_mode(m->fetch, PROM_DISABLE, false);
	LM_CHECK(lm_cadr_iob_init(&r->iob, m, &r->memory, &(lm_cadr_iob_host_t){.click = NULL}));
	(void)lm_cadr_fetch_digest(m->fetch, mcr1_digest);
	return m;
}

static lm_cadr_status_t
run(rig_t *r, uint64_t budget, bool one)
{
	return lm_cadr_run(&r->m, &r->measure, &r->bus, &(lm_cadr_run_t){.iob = &r->iob, .tv = &r->tv, .one = one},
	                   budget, &r->stop);
}

/* Calls operation k as compiled code does: through the vector the working values carry. */
static uint32_t
call(struct lm_cadr_step *s, unsigned k, uint32_t a1, uint32_t a2)
{
	return s->ops[k](s, a1, a2, 0);
}

/*
 * The block of a module, in C: from address, the step of 5.1 for each
 * compiled word in turn, until the word is declined or, after the first,
 * a DISPATCH; the instruction transfers; a status is EXIT; or the block
 * has LM_T1_BLOCK_STEPS steps. A declined first word retires nothing.
 */
/* The status of the last instruction that transferred in c_block, which ends the block there. */
static uint32_t transfer_status;

static uint32_t
c_block(struct lm_cadr_step *s, uint32_t address)
{
	lm_cadr_t *m = s->m;

	for (uint32_t n = 0; n < LM_T1_BLOCK_STEPS; n++) {
		uint32_t x = (address + n) & UPC_MASK;
		uint64_t w = lm_cadr_fetch_control_word(m->fetch, x);
		lm_cadr_fields_t f = lm_cadr_decode(w);
		bool transferred = f.opcode == LM_CADR_CLASS_DISPATCH || f.popj;
		uint32_t status;

		if (!lm_aot_compiled(w) || (n > 0 && f.opcode == LM_CADR_CLASS_DISPATCH))
			return LM_T1_STATUS_CONTINUE;
		s->pc = x;                                     /* rule 1 */
		s->word = w;
		m->upc = (x + 1u) & UPC_MASK;                  /* rule 3 */
		m->pending.unpc = (x + 2u) & UPC_MASK;
		m->opc[0] = x;
		if (m->pending.md_due != 0 && --m->pending.md_due == 0) { /* rule 5 */
			m->md = m->pending.md_word;
			m->pending.md_word = 0;
		}
		status = call(s, LM_T1_OP_READ_SOURCES, 0, 0);
		if (status & LM_T1_STATUS_FAULT)
			return LM_T1_STATUS_FAULT;
		uint32_t mv = s->m_value, av = s->a_value;

		switch (f.opcode) {
		case LM_CADR_CLASS_ALU:
		case LM_CADR_CLASS_BYTE:
			status |= call(s, f.opcode == LM_CADR_CLASS_ALU ? LM_T1_OP_ALU : LM_T1_OP_BYTE, mv, av);
			if (!(status & LM_T1_STATUS_FAULT))
				status |= call(s, LM_T1_OP_WRITE_DESTINATION, s->result, 0);
			if (!(status & LM_T1_STATUS_FAULT) && f.popj)
				status |= call(s, LM_T1_OP_RETURN, 0, 0);
			break;
		case LM_CADR_CLASS_JUMP:
			status |= call(s, LM_T1_OP_JUMP_CONDITION, mv, av);
			if (!(status & LM_T1_STATUS_FAULT) && s->result) {
				status |= call(s, LM_T1_OP_JUMP_TRANSFER, 0, 0);
				transferred = true;
			} else if (!(status & LM_T1_STATUS_FAULT) && f.popj) {
				status |= call(s, LM_T1_OP_RETURN, 0, 0);
			}
			break;
		default:
			status |= call(s, LM_T1_OP_DISPATCH, mv, av);
			break;
		}
		if (status & LM_T1_STATUS_FAULT)
			return LM_T1_STATUS_FAULT;
		m->counts.steps++;                             /* rule 11 */
		if (transferred)
			transfer_status = status;
		if (status == LM_T1_STATUS_EXIT)
			return LM_T1_STATUS_EXIT;
		if (transferred)
			return LM_T1_STATUS_CONTINUE;
	}
	return LM_T1_STATUS_CONTINUE;
}

/* Whether two machines hold the same state: the machine structure, memory, the control store and the mode. */
static bool
same_state(rig_t *a, rig_t *b)
{
	lm_cadr_t ma = a->m, mb = b->m;

	ma.fetch = mb.fetch = NULL;
	if (memcmp(&ma, &mb, sizeof ma) != 0 || memcmp(a->memory_words, b->memory_words, sizeof a->memory_words) != 0 ||
	    memcmp(&a->stop, &b->stop, sizeof a->stop) != 0 ||
	    lm_cadr_fetch_mode(a->m.fetch) != lm_cadr_fetch_mode(b->m.fetch) ||
	    lm_cadr_fetch_prom_disable_due(a->m.fetch) != lm_cadr_fetch_prom_disable_due(b->m.fetch))
		return false;
	for (uint32_t i = 0; i < LM_CADR_CONTROL_STORE_WORDS; i++)
		if (lm_cadr_fetch_control_word(a->m.fetch, i) != lm_cadr_fetch_control_word(b->m.fetch, i))
			return false;
	return true;
}

/* Runs t0 to the step count t1 stands at; false if any run stops other than at its budget. */
static bool
t0_to(uint64_t steps)
{
	while (t0_rig.m.counts.steps < steps)
		if (run(&t0_rig, steps - t0_rig.m.counts.steps, false) != LM_CADR_BUDGET)
			return false;
	return t0_rig.m.counts.steps == steps;
}

/*
 * The equivalence at every exit (design 11): t1 makes `retires` single
 * retires, the budget lm_t1_retire gives; after each, t0 runs to t1's step
 * count and the two must hold the same state. When t1 stops, t0 instead
 * runs with the budget the retire had, so it also attempts the instruction
 * that stopped, and the stops, the step counts and the states must agree
 * (the terminal comparison). Returns false at the first difference,
 * printing where; *stopped says whether the run ended in a terminal stop.
 */
static bool
lockstep(unsigned retires, bool *stopped)
{
	const uint64_t budget = LM_CADR_DIGEST_UNITS + LM_T1_BLOCK_STEPS + 1u;

	*stopped = false;
	for (unsigned i = 0; i < retires && !*stopped; i++) {
		lm_cadr_status_t status = run(&t1_rig, budget, true);
		bool agree;

		*stopped = status != LM_CADR_BUDGET;
		agree = *stopped ? run(&t0_rig, budget, false) == status && t0_rig.m.counts.steps == t1_rig.m.counts.steps
		                 : t0_to(t1_rig.m.counts.steps);
		if (!agree || !same_state(&t0_rig, &t1_rig)) {
			printf("  differs after retire %u, step %llu, t1 status %d\n", i,
			       (unsigned long long)t1_rig.m.counts.steps, (int)status);
			return false;
		}
	}
	return true;
}

/* Words of the test programs */

#define FIELD(name, value) \
	(((uint64_t)(value) & ((UINT64_C(1) << LM_CADR_F_##name##_SIZE) - 1)) << LM_CADR_F_##name##_POS)
#define SETM_WORD (FIELD(OPCODE, LM_CADR_CLASS_ALU) | FIELD(ALU_FUNCTION, LM_CADR_ALU_SETM) | \
	FIELD(OUTPUT_BUS, LM_CADR_OBUS_OUTPUT_SELECTOR_NORMAL))
/* A word every stage declines and T0 stops at: the statistics bit is stop form S1. */
#define STOP_WORD FIELD(STATISTICS, 1)
#define PROGRAM_WORDS 64u
#define ENTRY 8u

/* M memory i & 31 to A memory 0700 + i: each step leaves its own mark. */
static uint64_t
copy_word(uint32_t i)
{
	return SETM_WORD | FIELD(M_ADDRESS, i) | FIELD(DEST_A_SELECT, 1) | FIELD(DEST_A_ADDRESS, 0700u + i);
}

/* Functional source code to A memory 0700 + i. */
static uint64_t
source_word(uint32_t code, uint32_t i)
{
	return SETM_WORD | FIELD(M_FUNCTIONAL, 1) | FIELD(M_ADDRESS, code) | FIELD(DEST_A_SELECT, 1) |
	       FIELD(DEST_A_ADDRESS, 0700u + i);
}

/* M memory i & 31 to functional destination code. */
static uint64_t
destination_word(uint32_t i, uint32_t code)
{
	return SETM_WORD | FIELD(M_ADDRESS, i) | FIELD(DEST_FUNCTIONAL, code);
}

static lm_cadr_bus_result_t
scripted_call(void *context, lm_cadr_t *m, lm_cadr_request_t request, uint32_t *value, lm_cadr_access_t *access)
{
	script_t *s = context;

	(void)access;
	if (++s->accesses == s->at) {
		switch (s->act) {
		case UNIMPLEMENTED:
			return LM_CADR_BUS_UNIMPLEMENTED;
		case DEVICE_WORK:
			s->work += WORK_UNITS;
			break;
		case CLEARS_PROM_DISABLE:
			lm_cadr_fetch_write_mode(m->fetch, 0);
			break;
		case ANSWERS:
			break;
		}
	}
	if (request != LM_CADR_REQUEST_WRITE)
		*value = ANSWER_BASE + s->accesses;
	return LM_CADR_BUS_OK;
}

/*
 * A new fetch source and a powered-on machine whose control store holds
 * copy_word(i) at each address i below PROGRAM_WORDS, with word k of
 * `words` replacing address ENTRY + k, and STOP_WORD everywhere else;
 * PROM-disable in force, upc at ENTRY, M memory i holding a distinct
 * nonzero value, in interactive time, on a bus that `script` drives. The
 * digest is computed, so an offer is in force at once.
 */
static lm_cadr_t *
program(rig_t *r, const uint64_t *words, size_t count, script_t script)
{
	lm_cadr_fetch_t *fetch = lm_cadr_fetch_init(r->fetch_storage, sizeof(r->fetch_storage));
	lm_cadr_t *m = &r->m;

	LM_CHECK(fetch != NULL);
	LM_CHECK(lm_cadr_power_on(m, fetch, &r->measure, NULL, 0));
	for (uint32_t i = 0; i < LM_CADR_CONTROL_STORE_WORDS; i++)
		lm_cadr_fetch_store(m->fetch, i, i < PROGRAM_WORDS ? copy_word(i) : STOP_WORD);
	for (size_t k = 0; k < count; k++)
		lm_cadr_fetch_store(m->fetch, ENTRY + (uint32_t)k, words[k]);
	for (uint32_t i = 0; i < 32; i++)
		*lm_cadr_m(m, i) = 0x10000u * (i + 1u) + i;
	lm_cadr_fetch_load_mode(m->fetch, PROM_DISABLE, false);
	m->upc = ENTRY;
	m->pending = (lm_cadr_pending_t){.unpc = ENTRY + 1u};
	memset(r->memory_words, 0, sizeof(r->memory_words));
	LM_CHECK(lm_cadr_memory_init(&r->memory, r->memory_words, FRAMES * LM_CADR_PAGE_WORDS, FRAMES));
	r->script = script;
	r->bus = (lm_cadr_bus_t){.call = scripted_call, .context = &r->script, .work = &r->script.work};
	LM_CHECK(lm_cadr_iob_init(&r->iob, m, &r->memory, &(lm_cadr_iob_host_t){.click = NULL}));
	LM_CHECK(lm_cadr_tv_init(&r->tv, &r->memory));
	(void)lm_cadr_fetch_digest(m->fetch, mcr1_digest);
	return m;
}

/* t0 and t1 on one program, t1 offered the C block. */
static void
both(const uint64_t *words, size_t count, script_t script)
{
	program(&t0_rig, words, count, script);
	lm_cadr_t *m = program(&t1_rig, words, count, script);

	LM_CHECK(lm_cadr_fetch_claim(m->fetch, mcr1_digest) && lm_cadr_fetch_offer(m->fetch, c_block));
}

/* Lockstep over a few blocks, which must agree, and at least one step retired compiled. */
static void
check_lockstep(void)
{
	bool stopped;

	LM_CHECK(lockstep(4, &stopped));
	LM_CHECK(t1_rig.measure.compiled_steps > 0);
}

LM_TEST(cadr_t1_claim_is_granted_once_and_an_offer_needs_a_claim)
{
	lm_cadr_t *m = at_boundary(&t1_rig);
	uint8_t other[LM_SHA256_BYTES] = {0};

	LM_CHECK(!lm_cadr_fetch_offer(m->fetch, c_block));
	LM_CHECK(lm_cadr_fetch_claim(m->fetch, mcr1_digest));
	LM_CHECK(!lm_cadr_fetch_claim(m->fetch, other));
	LM_CHECK(!lm_cadr_fetch_offer(m->fetch, NULL));
	LM_CHECK(lm_cadr_fetch_offer(m->fetch, c_block));
	/* The claim outlives power-on: it belongs to the fetch source, not the machine. */
	LM_CHECK(lm_cadr_power_on(m, m->fetch, &t1_rig.measure, NULL, 0));
	LM_CHECK(!lm_cadr_fetch_claim(m->fetch, other));
}

LM_TEST(cadr_t1_fetch_code_answers_at_the_digests_generation_with_prom_disable_in_force)
{
	lm_cadr_t *m = at_boundary(&t1_rig);
	uint8_t digest[LM_SHA256_BYTES];

	LM_CHECK(lm_cadr_fetch_claim(m->fetch, mcr1_digest));
	LM_CHECK(lm_cadr_fetch_code(m->fetch) == NULL);
	/* The digest is held at this generation, so the offer takes effect at once. */
	LM_CHECK(lm_cadr_fetch_offer(m->fetch, c_block));
	LM_CHECK(lm_cadr_fetch_code(m->fetch) == c_block);

	/* A word written: no code, even with the old word back, until a lookup computes the digest. */
	lm_cadr_fetch_store(m->fetch, ZERO_WORD_UPC, 1);
	LM_CHECK(lm_cadr_fetch_code(m->fetch) == NULL);
	LM_CHECK(lm_cadr_fetch_lookup(m->fetch, NULL) == NULL && lm_cadr_fetch_code(m->fetch) == NULL);
	lm_cadr_fetch_store(m->fetch, ZERO_WORD_UPC, 0);
	LM_CHECK(lm_cadr_fetch_code(m->fetch) == NULL);
	LM_CHECK(lm_cadr_fetch_lookup(m->fetch, NULL) != NULL && lm_cadr_fetch_code(m->fetch) == c_block);

	/* A mode write that clears PROM-disable moves no generation; the answer is NULL at once. */
	lm_cadr_fetch_write_mode(m->fetch, 0);
	LM_CHECK(lm_cadr_fetch_code(m->fetch) == NULL);
	lm_cadr_fetch_write_mode(m->fetch, PROM_DISABLE);
	LM_CHECK(lm_cadr_fetch_code(m->fetch) == c_block);
	/*
	 * A step that began with PROM-disable clear and set it: the change is
	 * due, the PROM supplies the next fetch, and the generation has not
	 * moved, so only the due change keeps the answer NULL.
	 */
	lm_cadr_fetch_end_step(m->fetch, 0);
	LM_CHECK(lm_cadr_fetch_prom_disable_due(m->fetch) && lm_cadr_fetch_from_prom(m->fetch));
	LM_CHECK(lm_cadr_fetch_code(m->fetch) == NULL);
	/* The change completes one step later and moves the generation. */
	lm_cadr_fetch_end_step(m->fetch, PROM_DISABLE);
	LM_CHECK(lm_cadr_fetch_code(m->fetch) == NULL);
	(void)lm_cadr_fetch_digest(m->fetch, digest);
	LM_CHECK(lm_cadr_fetch_code(m->fetch) == c_block);
}

LM_TEST(cadr_t1_c_block_leaves_t0s_state_at_every_exit_of_the_prom_run)
{
	prom_in_control_store(&t0_rig);
	lm_cadr_t *m = prom_in_control_store(&t1_rig);
	bool stopped;

	LM_CHECK(lm_cadr_fetch_claim(m->fetch, mcr1_digest) && lm_cadr_fetch_offer(m->fetch, c_block));
	LM_CHECK(same_state(&t0_rig, &t1_rig));
	LM_CHECK(lockstep(20000, &stopped) && !stopped);
	LM_CHECK(t1_rig.measure.compiled_steps > m->counts.steps / 2);
	LM_CHECK(t0_rig.measure.compiled_steps == 0);
}

LM_TEST(cadr_t1_module_whose_digest_differs_retires_no_step)
{
	at_boundary(&t0_rig);
	lm_cadr_t *m = at_boundary(&t1_rig);
	uint8_t other[LM_SHA256_BYTES];

	memcpy(other, mcr1_digest, sizeof other);
	other[0] ^= 1;
	LM_CHECK(lm_cadr_fetch_claim(m->fetch, other) && lm_cadr_fetch_offer(m->fetch, c_block));
	LM_CHECK(lm_cadr_fetch_code(m->fetch) == NULL);
	/* Both run T0, so the same budget must end both in the same stop. */
	LM_CHECK(run(&t1_rig, 200000, false) == run(&t0_rig, 200000, false));
	LM_CHECK(t0_rig.m.counts.steps == m->counts.steps);
	LM_CHECK(memcmp(&t0_rig.stop, &t1_rig.stop, sizeof t0_rig.stop) == 0);
	LM_CHECK(t1_rig.measure.compiled_steps == 0);
	LM_CHECK(same_state(&t0_rig, &t1_rig));
}

/*
 * Quiet (3.1): the program's entry reached in each state that is not
 * quiet, set directly in both machines. The first retire must take that
 * step in T0, retiring nothing compiled, and the retires after it agree.
 */
static void
from_state(void (*unquiet)(lm_cadr_t *m), const char *name)
{
	bool stopped;

	both(NULL, 0, (script_t){0});
	unquiet(&t0_rig.m);
	unquiet(&t1_rig.m);
	LM_CHECK(lockstep(1, &stopped) && !stopped);
	if (t1_rig.measure.compiled_steps != 0) {
		LM_CHECK(false);
		printf("  %s: the step ran compiled\n", name);
	}
	LM_CHECK(lockstep(8, &stopped));
}

static void inhibited(lm_cadr_t *m) { m->pending.inhibit = true; }
static void in_a_delay_slot(lm_cadr_t *m) { m->pending.unpc = 40; }
static void with_oa_set(lm_cadr_t *m) { m->pending.oa = FIELD(DEST_A_ADDRESS, 1); }
static void with_an_advance_due(lm_cadr_t *m) { m->pending.advance_due = true; }
static void with_a_write_address_not_due(lm_cadr_t *m) { m->pending.cs_write_address = 20; }
static void with_a_write_word_not_due(lm_cadr_t *m) { m->pending.cs_write_word = copy_word(3); }
/* A change due as a step that set PROM-disable leaves it: the generation does not move. */
static void
with_a_prom_disable_change_due(lm_cadr_t *m)
{
	lm_cadr_fetch_end_step(m->fetch, lm_cadr_fetch_mode(m->fetch) ^ PROM_DISABLE);
}
static void with_upc_above_the_store(lm_cadr_t *m) { m->upc += LM_CADR_CONTROL_STORE_WORDS; }

/* A write of word 0 at address 0, so that only its due flag tells the state from a quiet one. */
static void with_a_control_store_write_due(lm_cadr_t *m) { m->pending.cs_write_due = true; }

LM_TEST(cadr_t1_a_state_that_is_not_quiet_runs_t0)
{
	from_state(inhibited, "inhibited");
	from_state(in_a_delay_slot, "in_a_delay_slot");
	from_state(with_oa_set, "with_oa_set");
	from_state(with_an_advance_due, "with_an_advance_due");
	from_state(with_a_control_store_write_due, "with_a_control_store_write_due");
	from_state(with_a_write_address_not_due, "with_a_write_address_not_due");
	from_state(with_a_write_word_not_due, "with_a_write_word_not_due");
	from_state(with_a_prom_disable_change_due, "with_a_prom_disable_change_due");
	from_state(with_upc_above_the_store, "with_upc_above_the_store");
}

/*
 * The funnel (5.3): a step in the middle of a block that leaves OA set,
 * its access stopped, PROM-disable cleared or device work done ends the
 * block there, as T0's run loop would test it. A return through an SPC
 * word with bit 14 makes a stream advance due (machine contract 7.2); it
 * ends its block, and its status must be EXIT, so that no tail is run.
 */
/* Pushes a return to 30 through which the stream advances. */
static void
push_advancing_return(lm_cadr_t *m)
{
	m->spc_pointer = (m->spc_pointer + 1u) & LM_CADR_INDEX_MASK(LM_CADR_SPC_STACK_INDEX_BITS);
	*lm_cadr_spc(m, m->spc_pointer) = SPC_ADVANCE_BIT | 30u;
}

LM_TEST(cadr_t1_the_funnel_ends_a_block_where_the_run_loop_must_test)
{
	const uint64_t oa[] = { copy_word(8), destination_word(9, LM_CADR_DEST_OA_REG_LOW), copy_word(10) };
	const uint64_t returns[] = { copy_word(8), copy_word(9) | FIELD(POPJ, 1) };
	const uint64_t map_read[] = { copy_word(8), source_word(LM_CADR_MSRC_MEMORY_MAP_DATA, 9), copy_word(10) };
	const uint64_t write[] = { copy_word(8), destination_word(9, LM_CADR_DEST_VMA_START_WRITE), copy_word(10) };
	bool stopped;

	both(oa, 3, (script_t){0});
	check_lockstep();
	both(returns, 2, (script_t){0});
	push_advancing_return(&t0_rig.m);
	push_advancing_return(&t1_rig.m);
	transfer_status = LM_T1_STATUS_CONTINUE;
	check_lockstep();
	LM_CHECK(transfer_status == LM_T1_STATUS_EXIT);
	both(map_read, 3, (script_t){.at = 1, .act = UNIMPLEMENTED});
	LM_CHECK(lockstep(4, &stopped) && stopped && t1_rig.stop.status == LM_CADR_UNIMPLEMENTED);
	LM_CHECK(t1_rig.measure.compiled_steps == 2);
	both(write, 3, (script_t){.at = 1, .act = CLEARS_PROM_DISABLE});
	check_lockstep();
	both(write, 3, (script_t){.at = 1, .act = DEVICE_WORK});
	check_lockstep();
}

/*
 * The working values (5.2): two words read the map through the M source,
 * the first answered and the second UNIMPLEMENTED; the second computes
 * with zero, as in T0, where each step has new working values.
 */
LM_TEST(cadr_t1_a_stopped_access_yields_zero_within_a_block)
{
	const uint64_t reads[] = { source_word(LM_CADR_MSRC_MEMORY_MAP_DATA, 8),
		                   source_word(LM_CADR_MSRC_MEMORY_MAP_DATA, 9) };
	bool stopped;

	both(reads, 2, (script_t){.at = 2, .act = UNIMPLEMENTED});
	LM_CHECK(lockstep(1, &stopped) && stopped && t1_rig.measure.compiled_steps == 2);
	LM_CHECK(*lm_cadr_a(&t1_rig.m, 0710) == ANSWER_BASE + 1u && *lm_cadr_a(&t1_rig.m, 0711) == 0);
}

/*
 * The budget (3.2): a run given each budget across a block, with and
 * without device work at one of its steps, stops where T0's does.
 */
LM_TEST(cadr_t1_a_run_stops_at_each_budget_where_t0_does)
{
	const uint64_t write[] = { copy_word(8), copy_word(9), destination_word(10, LM_CADR_DEST_VMA_START_WRITE) };
	const script_t scripts[] = { {0}, {.at = 1, .act = DEVICE_WORK} };

	for (size_t k = 0; k < 2; k++)
		for (uint64_t budget = 1; budget <= LM_T1_BLOCK_STEPS + 8u; budget++) {
			both(write, 3, scripts[k]);
			LM_CHECK(run(&t1_rig, budget, false) == run(&t0_rig, budget, false));
			LM_CHECK(same_state(&t0_rig, &t1_rig));
			LM_CHECK(budget <= LM_T1_BLOCK_STEPS || t1_rig.measure.compiled_steps > 0);
		}
}
