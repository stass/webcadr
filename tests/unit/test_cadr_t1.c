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
#include "../../src/jit/jit.h"

#define MCR1 "tests/fixtures/100/microload/mcr1.imem"
#define PROM_IMAGE "tests/fixtures/100/microload/promh.mcr"
#define FRAMES 4u
#define BOUNDARY_UPC 0166u
#define ZERO_WORD_UPC 030241u /* an MCR1 word that is 0 */
#define PROM_DISABLE (UINT32_C(1) << LM_CADR_MODE_PROMDISABLE_POS)
#define UPC_MASK LM_CADR_INDEX_MASK(LM_CADR_CONTROL_STORE_INDEX_BITS)

/* One machine with its own fetch source, memory and devices. */
typedef struct rig {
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

		if (!lm_jit_compiled(w) || (n > 0 && f.opcode == LM_CADR_CLASS_DISPATCH))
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
	/* A change due, as a state image may hold it. */
	lm_cadr_fetch_load_mode(m->fetch, PROM_DISABLE, true);
	LM_CHECK(lm_cadr_fetch_code(m->fetch) == NULL);
	lm_cadr_fetch_load_mode(m->fetch, PROM_DISABLE, false);
	(void)lm_cadr_fetch_digest(m->fetch, digest);
	LM_CHECK(lm_cadr_fetch_code(m->fetch) == c_block);
}

LM_TEST(cadr_t1_c_block_leaves_t0s_state_at_every_exit_of_the_prom_run)
{
	prom_in_control_store(&t0_rig);
	lm_cadr_t *m = prom_in_control_store(&t1_rig);
	uint64_t retires = 0;

	LM_CHECK(lm_cadr_fetch_claim(m->fetch, mcr1_digest) && lm_cadr_fetch_offer(m->fetch, c_block));
	LM_CHECK(same_state(&t0_rig, &t1_rig));
	for (; retires < 20000; retires++) {
		lm_cadr_status_t status = run(&t1_rig, LM_CADR_DIGEST_UNITS + LM_T1_BLOCK_STEPS + 1u, true);

		if (!t0_to(m->counts.steps) || !same_state(&t0_rig, &t1_rig)) {
			LM_CHECK(false);
			printf("  differs after retire %llu, step %llu\n", (unsigned long long)retires,
			       (unsigned long long)m->counts.steps);
			return;
		}
		/* A stop at an exit is S6.6's terminal comparison; this run has none. */
		if (status != LM_CADR_BUDGET) {
			LM_CHECK(false);
			printf("  t1 stopped %d at retire %llu\n", (int)status, (unsigned long long)retires);
			return;
		}
	}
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
