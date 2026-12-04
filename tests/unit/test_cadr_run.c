/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * T0 between steps: power-on (docs/machine-contract.md 12.5), the boot
 * signal (12.3), the run loop and its stops (2.3; engine 9.3, 10), the
 * control-store digest and the microload-record lookup (engine 3.6), and
 * the H12 counter of forms only OA modification builds (engine 4.5).
 * Each test names the rule it checks. Words are built from the generated
 * field positions; a stub stands in for the bus interface.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "lm/cadr.h"
#include "lm/sha256.h"
#include "lm_test.h"

#define F(field, value) ((uint64_t)(value) << LM_CADR_F_##field##_POS)
#define PROM_DISABLE (UINT32_C(1) << LM_CADR_MODE_PROMDISABLE_POS)

/* Word builders, constant expressions so tables can hold them. */

/* A JUMP that always branches to target. */
#define JUMP_TO(target, fields)                                                            \
	(F(OPCODE, LM_CADR_CLASS_JUMP) | F(JUMP_TRANSFER, LM_CADR_XFER_BRANCH) |             \
	 F(JUMP_NEW_PC, target) | F(JUMP_TEST_KIND, 1) | F(JUMP_TEST, LM_CADR_JCOND_JUMP_ALWAYS) | \
	 (fields))

/* An ALU word computing 0 onto the normal output bus. */
#define ALU_SETZ(fields)                                                                    \
	(F(OPCODE, LM_CADR_CLASS_ALU) | F(OUTPUT_BUS, LM_CADR_OBUS_OUTPUT_SELECTOR_NORMAL) |  \
	 F(ALU_FUNCTION, LM_CADR_ALU_SETZ) | (fields))

/* The bus stub: answers 0, or with the result set for a request. */

static lm_cadr_bus_result_t results[LM_CADR_REQUEST_INTERRUPT + 1];

static lm_cadr_bus_result_t
stub_call(void *context, lm_cadr_t *m, lm_cadr_request_t request, uint32_t *value,
          lm_cadr_access_t *access)
{
	(void)context;
	(void)m;
	(void)value;
	if (results[request] != LM_CADR_BUS_OK)
		access->address = 0777u;
	return results[request];
}

static const lm_cadr_bus_t bus = {stub_call, NULL};
static uint64_t fetch_storage[18560];
static lm_cadr_fetch_t *fetch_source;
static lm_cadr_t machine;
static lm_cadr_measure_t measure;
static lm_cadr_stop_t stop;
static uint32_t keyboard_word;

static lm_cadr_fetch_t *
fetch(void)
{
	if (fetch_source == NULL)
		fetch_source = lm_cadr_fetch_init(fetch_storage, sizeof(fetch_storage));
	LM_CHECK(fetch_source != NULL);
	return fetch_source;
}

/* A powered-on machine whose PROM holds words; the bus answers OK. */
static lm_cadr_t *
powered_on(const uint64_t *words, size_t count)
{
	memset(results, 0, sizeof(results));
	LM_CHECK(lm_cadr_power_on(&machine, fetch(), &measure, words, count));
	return &machine;
}

static lm_cadr_status_t
run(lm_cadr_t *m, uint64_t budget)
{
	return lm_cadr_run(m, &measure, &bus, budget, &stop);
}

static lm_cadr_status_t
step(lm_cadr_t *m)
{
	return lm_step(m, &measure, &bus, &stop);
}

/* Fills every byte of the machine and the measure with ones. */
static void
dirty(lm_cadr_t *m)
{
	lm_cadr_fetch_t *f = m->fetch;

	memset(m, 0xff, sizeof(*m));
	m->fetch = f;
	memset(&measure, 0xff, sizeof(measure));
	lm_cadr_fetch_load_mode(f, 0xff, true);
	lm_cadr_fetch_store(f, 77, LM_CADR_WORD48_MASK);
}

static bool
all_zero(const void *p, size_t size)
{
	const uint8_t *b = p;

	for (size_t i = 0; i < size; i++)
		if (b[i] != 0)
			return false;
	return true;
}

/* 12.5: power-on */

LM_TEST(cadr_power_on_sets_every_element_to_its_power_on_value)
{
	static const uint64_t prom[] = {JUMP_TO(7, 0)};
	lm_cadr_t *m = powered_on(prom, 1);

	dirty(m);
	LM_CHECK(lm_cadr_power_on(m, fetch(), &measure, prom, 1));

	/* Set by the boot signal (12.3) and reset (12.2). */
	LM_CHECK(m->upc == 0 && m->pending.unpc == 0 && m->pending.inhibit);
	LM_CHECK(m->page_fault && !m->halted);
	LM_CHECK(lm_cadr_fetch_mode(m->fetch) == 0 && !lm_cadr_fetch_prom_disable_due(m->fetch));
	LM_CHECK(m->counts.next_tick == 16667);

/* Every other element 0. */
LM_CHECK(all_zero(m->a_memory, sizeof(m->a_memory)) && all_zero(m->m_memory, sizeof(m->m_memory)));
LM_CHECK(all_zero(m->pdl, sizeof(m->pdl)) && all_zero(m->spc, sizeof(m->spc)));
LM_CHECK(all_zero(m->map_1, sizeof(m->map_1)) && all_zero(m->map_2, sizeof(m->map_2)));
LM_CHECK(all_zero(m->dmem, sizeof(m->dmem)) && all_zero(m->opc, sizeof(m->opc)));
LM_CHECK(m->pdl_pointer == 0 && m->pdl_index == 0 && m->spc_pointer == 0);
LM_CHECK(m->q == 0 && m->vma == 0 && m->md == 0 && m->lc == 0 && !m->need_fetch);
LM_CHECK(m->interrupt_control == 0 && m->dispatch_constant == 0);
	LM_CHECK(m->pending.oa == 0 && m->pending.md_due == 0 && m->pending.md_word == 0);
	LM_CHECK(!m->pending.cs_write_due && m->pending.cs_write_address == 0 &&
	         m->pending.cs_write_word == 0);
	LM_CHECK(m->counts.steps == 0 && m->counts.icount == 0 && m->counts.vtime == 0 &&
	         !m->counts.timer_due && m->counts.events_delivered == 0);
	LM_CHECK(all_zero(&m->stopped, sizeof(m->stopped)));
	LM_CHECK(measure.h18 == 0 && all_zero(measure.h12, sizeof(measure.h12)));
	LM_CHECK(!measure.marks.pdl_marked && !measure.marks.spc_marked && !measure.marks.map_marked);
	LM_CHECK(measure.marks.pdl_mark == 0 && measure.marks.spc_mark == 0);

	/* The control store is 0, the PROM the image, the rest of it 0. */
	lm_cadr_fetch_load_mode(m->fetch, PROM_DISABLE, false);
	LM_CHECK(lm_cadr_fetch_word(m->fetch, 77) == 0);
	lm_cadr_fetch_load_mode(m->fetch, 0, false);
	LM_CHECK(lm_cadr_fetch_word(m->fetch, 0) == prom[0]);
	LM_CHECK(lm_cadr_fetch_word(m->fetch, 1) == 0);
}

LM_TEST(cadr_power_on_installs_the_prom_without_resetting_the_generation)
{
	static const uint64_t prom[] = {JUMP_TO(7, 0)};
	lm_cadr_t *m = powered_on(prom, 1);
	uint64_t before = lm_cadr_fetch_generation(m->fetch);

	LM_CHECK(lm_cadr_power_on(m, fetch(), &measure, prom, 1));
	LM_CHECK(lm_cadr_fetch_generation(m->fetch) > before);
}

LM_TEST(cadr_power_on_refuses_a_prom_larger_than_the_profile_with_nothing_changed)
{
	static uint64_t big[LM_CADR_PROM_WORDS + 1];
	static lm_cadr_t copy;
	lm_cadr_t *m = powered_on(NULL, 0);

	m->a_memory[3] = 5;
	memcpy(&copy, m, sizeof(copy));

	uint64_t generation = lm_cadr_fetch_generation(m->fetch);

	LM_CHECK(!lm_cadr_power_on(m, fetch(), &measure, big, LM_CADR_PROM_WORDS + 1));
	LM_CHECK(!lm_cadr_power_on(m, fetch(), &measure, NULL, 1));
	LM_CHECK(memcmp(&copy, m, sizeof(copy)) == 0);
	LM_CHECK(lm_cadr_fetch_generation(m->fetch) == generation);
	LM_CHECK(lm_cadr_power_on(m, fetch(), &measure, big, LM_CADR_PROM_WORDS));
}

LM_TEST(cadr_power_on_step_0_is_inhibited_and_step_1_executes_prom_word_0)
{
	static const uint64_t prom[] = {JUMP_TO(7, 0)};
	lm_cadr_t *m = powered_on(prom, 1);

	/* micro-record 3: upc 0, next 0, unpc 1, no word executed. */
	LM_CHECK(step(m) == LM_CADR_OK);
	LM_CHECK(m->counts.steps == 1 && m->upc == 0 && m->pending.unpc == 1 && !m->pending.inhibit);
	LM_CHECK(step(m) == LM_CADR_OK);
	LM_CHECK(m->counts.steps == 2 && m->opc[0] == 0 && m->upc == 1 && m->pending.unpc == 7);
}

/* 12.3: the boot signal */

static const lm_cadr_boot_t kinds[] = {LM_CADR_BOOT_COLD, LM_CADR_BOOT_WARM};
/* 12.3: the keyboard word each kind presents. */
static const uint32_t words[] = {077600046, 077600062};

LM_TEST(cadr_boot_signal_resets_and_traps_to_0_leaving_the_rest)
{
	static const uint64_t prom[] = {JUMP_TO(7, 0)};

	for (size_t k = 0; k < 2; k++) {
		lm_cadr_t *m = powered_on(prom, 1);

		lm_cadr_fetch_load_mode(m->fetch, PROM_DISABLE | 4u, false);
		m->halted = true;
		m->page_fault = false;
		m->upc = 40;
		m->pending.unpc = 123;
		m->pending.oa = 0x3ff;
		m->pending.md_due = 2;
		m->pending.md_word = 9;
		m->pending.cs_write_due = true;
		m->pending.cs_write_address = 5;
		m->pending.cs_write_word = 6;
		m->spc_pointer = 5;
		m->a_memory[3] = 7;
		m->counts.steps = 11;

		keyboard_word = 0;
		LM_CHECK(lm_cadr_boot_signal(m, kinds[k], &keyboard_word));
		LM_CHECK(keyboard_word == words[k]);
		LM_CHECK(!m->halted && m->page_fault);
		LM_CHECK(m->pending.unpc == 0 && m->pending.inhibit && m->pending.oa == 0);
		/* 11.3 rule 2: mode 0, the next fetch still uses the control store. */
		LM_CHECK(lm_cadr_fetch_mode(m->fetch) == 0 && lm_cadr_fetch_prom_disable_due(m->fetch));
		LM_CHECK(m->upc == 40 && m->pending.md_due == 2 && m->pending.md_word == 9);
		LM_CHECK(m->pending.cs_write_due && m->pending.cs_write_address == 5 &&
		         m->pending.cs_write_word == 6);
		LM_CHECK(m->spc_pointer == 5 && m->a_memory[3] == 7 && m->counts.steps == 11);
	}
}

LM_TEST(cadr_boot_signal_first_step_is_inhibited_and_the_second_executes_prom_word_0)
{
	static const uint64_t prom[] = {JUMP_TO(7, 0)};
	lm_cadr_t *m = powered_on(prom, 1);

	lm_cadr_fetch_load_mode(m->fetch, PROM_DISABLE, false);
	lm_cadr_fetch_store(m->fetch, 40, JUMP_TO(300, 0));
	m->upc = 40;
	m->pending.unpc = 41;
	m->pending.inhibit = false;
	LM_CHECK(lm_cadr_boot_signal(m, LM_CADR_BOOT_WARM, &keyboard_word));
	LM_CHECK(step(m) == LM_CADR_OK);
	LM_CHECK(m->opc[0] == 40 && m->upc == 0 && m->pending.unpc == 1);
	LM_CHECK(step(m) == LM_CADR_OK);
	LM_CHECK(m->opc[0] == 0 && m->pending.unpc == 7);
}

LM_TEST(cadr_boot_signal_refuses_an_unknown_kind_with_nothing_changed)
{
	static lm_cadr_t copy;
	lm_cadr_t *m = powered_on(NULL, 0);

	m->halted = true;
	memcpy(&copy, m, sizeof(copy));
	keyboard_word = 1;
	LM_CHECK(!lm_cadr_boot_signal(m, (lm_cadr_boot_t)2, &keyboard_word));
	LM_CHECK(!lm_cadr_boot_signal(m, (lm_cadr_boot_t)-1, &keyboard_word));
	LM_CHECK(memcmp(&copy, m, sizeof(copy)) == 0 && keyboard_word == 1);
}

/* Engine 9.3, 10: the run loop */

LM_TEST(cadr_run_stops_when_the_budget_is_spent)
{
	static const uint64_t prom[] = {JUMP_TO(0, 0)};
	lm_cadr_t *m = powered_on(prom, 1);

	LM_CHECK(run(m, 10) == LM_CADR_BUDGET);
	LM_CHECK(stop.status == LM_CADR_BUDGET && stop.cause == LM_CADR_CAUSE_NONE);
	LM_CHECK(m->counts.steps == 10);
	LM_CHECK(run(m, 0) == LM_CADR_BUDGET && m->counts.steps == 10);
	LM_CHECK(run(m, 3) == LM_CADR_BUDGET && m->counts.steps == 13);
}

LM_TEST(cadr_run_stops_at_a_halt_and_runs_no_step_while_halted)
{
	static const uint64_t prom[] = {JUMP_TO(5, F(MISC, LM_CADR_MISC_HALT_CONS))};
	lm_cadr_t *m = powered_on(prom, 1);

	LM_CHECK(run(m, 100) == LM_CADR_HALT);
	LM_CHECK(stop.cause == LM_CADR_CAUSE_HALT && stop.upc == 0 && m->halted);
	LM_CHECK(m->counts.steps == 2);
	LM_CHECK(run(m, 100) == LM_CADR_HALT);
	LM_CHECK(stop.cause == LM_CADR_CAUSE_HALT && stop.upc == 0 && m->counts.steps == 2);

	/* The halt is machine state alone, as in a loaded image: no record is kept. */
	LM_CHECK(m->stopped.status == LM_CADR_OK && m->pending.unpc == 5);

	/* Only the boot signal runs it again. */
	LM_CHECK(lm_cadr_boot_signal(m, LM_CADR_BOOT_COLD, &keyboard_word));
	LM_CHECK(run(m, 1) == LM_CADR_BUDGET && m->counts.steps == 3);
}

LM_TEST(cadr_run_unimplemented_is_terminal_until_the_boot_signal)
{
	static const uint64_t prom[] = {JUMP_TO(0, F(STATISTICS, 1))};
	lm_cadr_t *m = powered_on(prom, 1);

	LM_CHECK(run(m, 100) == LM_CADR_UNIMPLEMENTED);
	LM_CHECK(stop.cause == LM_CADR_CAUSE_S1_STATISTICS && stop.upc == 0);
	LM_CHECK(m->counts.steps == 1);

	lm_cadr_stop_t first = stop;

	memset(&stop, 0, sizeof(stop));
	LM_CHECK(run(m, 100) == LM_CADR_UNIMPLEMENTED);
	LM_CHECK(memcmp(&first, &stop, sizeof(stop)) == 0 && m->counts.steps == 1);

	LM_CHECK(lm_cadr_boot_signal(m, LM_CADR_BOOT_COLD, &keyboard_word));
	LM_CHECK(run(m, 1) == LM_CADR_BUDGET && m->counts.steps == 2);
	LM_CHECK(run(m, 1) == LM_CADR_UNIMPLEMENTED && m->counts.steps == 2);
}

LM_TEST(cadr_run_access_stop_is_terminal_and_reports_the_access)
{
	static const uint64_t prom[] = {ALU_SETZ(F(DEST_FUNCTIONAL, LM_CADR_DEST_VMA_START_READ))};
	lm_cadr_t *m = powered_on(prom, 1);

	results[LM_CADR_REQUEST_READ] = LM_CADR_BUS_UNIMPLEMENTED;
	LM_CHECK(run(m, 100) == LM_CADR_UNIMPLEMENTED);
	LM_CHECK(stop.cause == LM_CADR_CAUSE_ACCESS && stop.access.address == 0777u);
	LM_CHECK(m->counts.steps == 2);
	LM_CHECK(run(m, 100) == LM_CADR_UNIMPLEMENTED && m->counts.steps == 2);
}

LM_TEST(cadr_run_fault_is_terminal_and_refuses_the_boot_signal)
{
	static const uint64_t prom[] = {ALU_SETZ(F(DEST_FUNCTIONAL, LM_CADR_DEST_VMA_START_READ))};
	lm_cadr_t *m = powered_on(prom, 1);

	results[LM_CADR_REQUEST_READ] = LM_CADR_BUS_FAULT;
	LM_CHECK(run(m, 100) == LM_CADR_FAULT);
	LM_CHECK(run(m, 100) == LM_CADR_FAULT && stop.cause == LM_CADR_CAUSE_ACCESS);
	LM_CHECK(m->counts.steps == 1);
	LM_CHECK(!lm_cadr_boot_signal(m, LM_CADR_BOOT_COLD, &keyboard_word));
	LM_CHECK(m->stopped.status == LM_CADR_FAULT);

	/* Power-on builds a new machine. */
	m = powered_on(prom, 1);
	LM_CHECK(run(m, 1) == LM_CADR_BUDGET);
}

LM_TEST(cadr_run_reports_have_no_stray_bytes)
{
	static const uint64_t prom[] = {JUMP_TO(0, F(STATISTICS, 1))};
	lm_cadr_t *m = powered_on(prom, 1);
	lm_cadr_stop_t expect;

	memset(&stop, 0xa5, sizeof(stop));
	LM_CHECK(run(m, 100) == LM_CADR_UNIMPLEMENTED);
	memset(&expect, 0, sizeof(expect));
	expect.status = LM_CADR_UNIMPLEMENTED;
	expect.cause = LM_CADR_CAUSE_S1_STATISTICS;
	expect.word = prom[0];
	LM_CHECK(memcmp(&expect, &stop, sizeof(stop)) == 0);

	memset(&stop, 0xa5, sizeof(stop));
	LM_CHECK(lm_cadr_boot_signal(m, LM_CADR_BOOT_COLD, &keyboard_word));
	LM_CHECK(run(m, 1) == LM_CADR_BUDGET);
	memset(&expect, 0, sizeof(expect));
	expect.status = LM_CADR_BUDGET;
	LM_CHECK(memcmp(&expect, &stop, sizeof(stop)) == 0);
}

/* Engine 3.6: the digest and the microload record */

static void
expected_digest(lm_cadr_fetch_t *f, uint8_t digest[LM_SHA256_BYTES])
{
	lm_sha256_t ctx;
	uint32_t mode = lm_cadr_fetch_mode(f);
	bool due = lm_cadr_fetch_prom_disable_due(f);

	lm_cadr_fetch_load_mode(f, PROM_DISABLE, false);
	lm_sha256_init(&ctx);
	for (uint32_t a = 0; a < LM_CADR_CONTROL_STORE_WORDS; a++) {
		uint64_t w = lm_cadr_fetch_word(f, a);
		uint8_t b[8];

		for (int i = 0; i < 8; i++)
			b[i] = (uint8_t)(w >> (8 * i));
		lm_sha256_update(&ctx, b, sizeof(b));
	}
	lm_sha256_final(&ctx, digest);
	lm_cadr_fetch_load_mode(f, mode, due);
}

LM_TEST(cadr_digest_is_the_sha256_of_the_control_store_kept_until_the_generation_changes)
{
	lm_cadr_t *m = powered_on(NULL, 0);
	uint8_t want[LM_SHA256_BYTES], got[LM_SHA256_BYTES], again[LM_SHA256_BYTES];

	lm_cadr_fetch_store(m->fetch, 0, LM_CADR_WORD48_MASK);
	lm_cadr_fetch_store(m->fetch, 16383, 0x0123456789abu);
	expected_digest(m->fetch, want);
	LM_CHECK(lm_cadr_fetch_digest(m->fetch, got));
	LM_CHECK(memcmp(want, got, sizeof(got)) == 0);
	LM_CHECK(!lm_cadr_fetch_digest(m->fetch, again));
	LM_CHECK(memcmp(want, again, sizeof(again)) == 0);

	/* A store changes the generation and the digest. */
	lm_cadr_fetch_store(m->fetch, 5, 1);
	LM_CHECK(lm_cadr_fetch_digest(m->fetch, got));
	LM_CHECK(memcmp(want, got, sizeof(got)) != 0);

	/* Any generation change computes it again, the same contents giving the same digest. */
	lm_cadr_fetch_load_mode(m->fetch, 0, false);
	LM_CHECK(lm_cadr_fetch_digest(m->fetch, again));
	LM_CHECK(memcmp(got, again, sizeof(got)) == 0);
}

LM_TEST(cadr_lookup_returns_the_record_of_the_control_store_only_while_it_is_fetched)
{
	lm_cadr_t *m = powered_on(NULL, 0);
	lm_cadr_microload_t records[2] = {{.boundary = 1}, {.boundary = 02300}};
	bool computed = true;

	lm_cadr_fetch_store(m->fetch, 9, 0x77);
	lm_cadr_fetch_digest(m->fetch, records[1].digest);

	/*
	 * The PROM is enabled: nothing, and no digest computed. Storing the
	 * same word again changes the generation, so a lookup that computed
	 * the digest would say so.
	 */
	lm_cadr_fetch_store(m->fetch, 9, 0x77);
	LM_CHECK(lm_cadr_fetch_lookup(m->fetch, records, 2, &computed) == NULL && !computed);

	/* PROM-disable in force: the record whose key is the digest. */
	lm_cadr_fetch_load_mode(m->fetch, PROM_DISABLE, false);
	LM_CHECK(lm_cadr_fetch_lookup(m->fetch, records, 2, &computed) == &records[1] && computed);
	LM_CHECK(lm_cadr_fetch_lookup(m->fetch, records, 2, &computed) == &records[1] && !computed);
	LM_CHECK(lm_cadr_fetch_lookup(m->fetch, records, 1, NULL) == NULL);

	/* One word written: no record, though the digest was kept before. */
	lm_cadr_fetch_store(m->fetch, 10, 1);
	LM_CHECK(lm_cadr_fetch_lookup(m->fetch, records, 2, &computed) == NULL && computed);

	/* A PROM-disable change due: the next fetch uses the PROM. */
	lm_cadr_fetch_store(m->fetch, 10, 0);
	lm_cadr_fetch_load_mode(m->fetch, PROM_DISABLE, true);
	LM_CHECK(lm_cadr_fetch_lookup(m->fetch, records, 2, &computed) == NULL && !computed);
}

/* Engine 4.5 H12: forms only OA modification builds */

static lm_cadr_t *
oa_machine(uint64_t word, uint64_t oa)
{
	lm_cadr_t *m = powered_on(NULL, 0);

	lm_cadr_fetch_load_mode(m->fetch, PROM_DISABLE, false);
	lm_cadr_fetch_store(m->fetch, 10, word);
	m->upc = 10;
	m->pending.unpc = 11;
	m->pending.inhibit = false;
	m->pending.oa = oa;
	return m;
}

static uint64_t
h12_total(void)
{
	uint64_t n = 0;

	for (size_t i = 0; i < LM_CADR_FORMS; i++)
		n += measure.h12[i];
	return n;
}

LM_TEST(cadr_h12_counts_a_form_oa_modification_builds)
{
	lm_cadr_t *m = oa_machine(ALU_SETZ(0), F(ALU_UNUSED_9, 1));

	LM_CHECK(step(m) == LM_CADR_OK);
	LM_CHECK(measure.h12[LM_CADR_FORM_ALU_UNUSED_9] == 1 && h12_total() == 1);
}

LM_TEST(cadr_h12_does_not_count_a_word_that_stops)
{
	/* The stop report names the word; a stop leaves the measure as it was. */
	lm_cadr_t *m = oa_machine(ALU_SETZ(0), F(STATISTICS, 1));

	LM_CHECK(step(m) == LM_CADR_UNIMPLEMENTED && stop.cause == LM_CADR_CAUSE_S1_STATISTICS);
	LM_CHECK(h12_total() == 0);
}

LM_TEST(cadr_h12_does_not_count_a_form_the_fetched_word_has)
{
	/* The form is in the word; OA adds an ordinary field. */
	lm_cadr_t *m = oa_machine(ALU_SETZ(F(ALU_UNUSED_9, 1)), F(DEST_A_SELECT, 1));

	LM_CHECK(step(m) == LM_CADR_OK && h12_total() == 0);

	/* No OA: nothing is counted. */
	m = oa_machine(ALU_SETZ(F(ALU_UNUSED_9, 1)), 0);
	LM_CHECK(step(m) == LM_CADR_OK && h12_total() == 0);
}

LM_TEST(cadr_h12_does_not_count_an_inhibited_step)
{
	lm_cadr_t *m = oa_machine(ALU_SETZ(0), F(ALU_UNUSED_9, 1));

	m->pending.inhibit = true;
	LM_CHECK(step(m) == LM_CADR_OK && h12_total() == 0);
}

LM_TEST(cadr_h12_classifies_each_form)
{
	static const struct {
		uint64_t word;
		lm_cadr_form_t form;
		lm_cadr_cause_t stops; /* the stop form, or NONE when the word executes */
	} cases[] = {
	    {F(STATISTICS, 1), LM_CADR_FORM_STATISTICS, LM_CADR_CAUSE_S1_STATISTICS},
	    {F(M_FUNCTIONAL, 1) | F(M_ADDRESS, 4), LM_CADR_FORM_M_SOURCE, LM_CADR_CAUSE_S2_M_SOURCE},
	    {ALU_SETZ(F(DEST_UNUSED_24, 1)), LM_CADR_FORM_DEST_UNUSED_24, LM_CADR_CAUSE_S3_DEST_UNUSED_24},
	    {ALU_SETZ(F(DEST_A_SELECT, 1) | F(DEST_UNUSED_24, 1)), LM_CADR_FORM_DEST_UNUSED_24,
	     LM_CADR_CAUSE_S3_DEST_UNUSED_24},
	    {ALU_SETZ(F(DEST_FUNCTIONAL, 3)), LM_CADR_FORM_DEST_FUNCTIONAL, LM_CADR_CAUSE_S4_DEST_FUNCTIONAL},
	    {ALU_SETZ(F(DEST_FUNCTIONAL, LM_CADR_DEST_C_PDL_BUFFER_POINTER_PUSH) | F(M_FUNCTIONAL, 1) |
	              F(M_ADDRESS, LM_CADR_MSRC_C_PDL_BUFFER_POINTER_POP)),
	     LM_CADR_FORM_POP_AND_PUSH, LM_CADR_CAUSE_S5_POP_AND_PUSH},
	    {JUMP_TO(0, 0) & ~F(JUMP_TEST, 0x1f), LM_CADR_FORM_JUMP_TEST, LM_CADR_CAUSE_S6_JUMP_TEST},
	    {ALU_SETZ(F(POPJ, 1) | F(DEST_FUNCTIONAL, LM_CADR_DEST_MICRO_STACK_DATA_PUSH)),
	     LM_CADR_FORM_POPJ, LM_CADR_CAUSE_S7_POPJ},
	    {ALU_SETZ(F(UNUSED_47, 1)), LM_CADR_FORM_UNUSED_47, LM_CADR_CAUSE_NONE},
	    {ALU_SETZ(F(M_FUNCTIONAL, 1) | F(M_ADDRESS, 6)), LM_CADR_FORM_M_SOURCE_OPC, LM_CADR_CAUSE_NONE},
	    {F(OPCODE, LM_CADR_CLASS_BYTE), LM_CADR_FORM_BYTE_MODE_0, LM_CADR_CAUSE_NONE},
	    {F(OPCODE, LM_CADR_CLASS_JUMP) | F(MISC, LM_CADR_MISC_INSTRUCTION_STREAM),
	     LM_CADR_FORM_JUMP_BIT_MISC_3, LM_CADR_CAUSE_NONE},
	    {ALU_SETZ(F(MISC, LM_CADR_MISC_HALT_CONS)), LM_CADR_FORM_MISC_1, LM_CADR_CAUSE_NONE},
	    {F(OPCODE, LM_CADR_CLASS_DISPATCH) | F(MISC, LM_CADR_MISC_WRITE_DISPATCH_RAM) |
	         F(DISPATCH_LENGTH, 1),
	     LM_CADR_FORM_DMEM_WRITE_LENGTH, LM_CADR_CAUSE_NONE},
	    {F(OPCODE, LM_CADR_CLASS_ALU) | F(ALU_FUNCTION, 1), LM_CADR_FORM_OUTPUT_BUS_0, LM_CADR_CAUSE_NONE},
	    {ALU_SETZ(F(ALU_UNUSED_9, 1)), LM_CADR_FORM_ALU_UNUSED_9, LM_CADR_CAUSE_NONE},
	    {F(OPCODE, LM_CADR_CLASS_DISPATCH) | F(DISPATCH_UNUSED_23, 1),
	     LM_CADR_FORM_DISPATCH_UNUSED_23, LM_CADR_CAUSE_NONE},
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		/* The fetched word is 0 (an ALU word with output bus 0, the all-zero word). */
		lm_cadr_t *m = oa_machine(0, cases[i].word);

		if (cases[i].stops == LM_CADR_CAUSE_NONE) {
			LM_CHECK(step(m) == LM_CADR_OK);
			LM_CHECK(measure.h12[cases[i].form] == 1 && h12_total() == 1);
		} else {
			LM_CHECK(step(m) == LM_CADR_UNIMPLEMENTED && stop.cause == cases[i].stops);
			LM_CHECK(h12_total() == 0);
		}
	}
}

LM_TEST(cadr_h12_does_not_count_a_near_miss_of_a_form)
{
	/* Each word misses a form by its class or one field. */
	static const uint64_t near_misses[] = {
	    JUMP_TO(0, F(MISC, LM_CADR_MISC_INSTRUCTION_STREAM)), /* misc 3, condition test */
	    JUMP_TO(0, F(MISC, LM_CADR_MISC_HALT_CONS)),          /* misc 1 in JUMP: a halt */
	    F(OPCODE, LM_CADR_CLASS_DISPATCH) | F(MISC, LM_CADR_MISC_WRITE_DISPATCH_RAM),
	    F(OPCODE, LM_CADR_CLASS_BYTE) | F(BYTE_MODE, LM_CADR_BYTE_MODE_LDB),
	    ALU_SETZ(F(M_ADDRESS, LM_CADR_MSRC_C_OPC_BUFFER)),    /* M memory 6, not source 6 */
	    JUMP_TO(0, F(DEST_UNUSED_24, 1)),                     /* bit 24 of a JUMP target */
	    F(OPCODE, LM_CADR_CLASS_DISPATCH) | F(ALU_UNUSED_9, 1),
	    ALU_SETZ(F(DISPATCH_UNUSED_23, 1)),                   /* bit 23 of an ALU destination */
	};

	for (size_t i = 0; i < sizeof(near_misses) / sizeof(near_misses[0]); i++) {
		lm_cadr_t *m = oa_machine(0, near_misses[i]);

		LM_CHECK(step(m) != LM_CADR_UNIMPLEMENTED);
		LM_CHECK(h12_total() == 0);
	}
}

/* The PROM image reader refuses an image that is not the profile's. */
LM_TEST(cadr_prom_read_refuses_another_size_or_digest)
{
	static uint8_t image[LM_CADR_PROM_IMAGE_BYTES + 1u];
	uint64_t prom[LM_CADR_PROM_WORDS] = {[0] = 7};
	size_t count = 99;

	LM_CHECK(!lm_cadr_prom_read(NULL, 0, prom, &count));
	LM_CHECK(!lm_cadr_prom_read(image, LM_CADR_PROM_IMAGE_BYTES - 1u, prom, &count));
	LM_CHECK(!lm_cadr_prom_read(image, LM_CADR_PROM_IMAGE_BYTES + 1u, prom, &count));
	/* The right size with another SHA-256. */
	LM_CHECK(!lm_cadr_prom_read(image, LM_CADR_PROM_IMAGE_BYTES, prom, &count));
	LM_CHECK(prom[0] == 7 && count == 99);
}
