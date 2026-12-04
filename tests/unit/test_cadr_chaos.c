/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The Chaosnet interface (docs/device-contract.md section 9), reached as
 * the guest reaches it, through the bus access at Unibus 764140-764156,
 * and as the host reaches it, through lm/cadr_chaos.h. Interrupts are
 * observed in the bus interface's interrupt status, which the funnel sets.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/cadr.h"
#include "lm/cadr_chaos.h"
#include "lm/cadr_iob.h"
#include "lm/cadr_memory.h"
#include "lm_test.h"

#define FRAMES 4u

/* The physical word address of a Unibus byte address. */
#define UNIBUS(a) (LM_CADR_ADDR_UNIBUS_FIRST + (uint32_t)(a) / 2u)

#define CSR 0764140u
#define HOST_ADDRESS 0764142u
#define RECEIVE 0764144u
#define BIT_COUNT 0764146u
#define OBSOLETE_150 0764150u
#define TRANSMIT 0764152u
#define OBSOLETE_154 0764154u
#define OBSOLETE_156 0764156u
#define INTERRUPT_STATUS 0766040u
#define INTERRUPT_CLEAR 0766042u

/* The reference's host address, MIT-LISPM-1 (docs/reference.md). */
#define HOST 03050u

#define ACCEPT_UNIBUS (UINT32_C(1) << 10)
#define VECTOR_BITS UINT32_C(01774)

static uint64_t fetch_storage[18432];
static lm_cadr_fetch_t *fetch_source;
static lm_cadr_t machine;
static uint32_t memory_words[FRAMES * LM_CADR_PAGE_WORDS];
static lm_cadr_memory_t memory;
static lm_cadr_chaos_t chaos;
static lm_cadr_chao_t saved;

/* What the host's transmit service was given. */
static unsigned sent;
static uint32_t sent_count;
static uint32_t sent_words[LM_CADR_CHAOS_BUFFER_WORDS];

static void
host_transmit(void *context, const uint32_t *words, uint32_t count)
{
	LM_CHECK(context == &sent);
	LM_CHECK(count >= 2 && count <= LM_CADR_CHAOS_BUFFER_WORDS);
	sent++;
	sent_count = count;
	for (uint32_t i = 0; i < count; i++) {
		LM_CHECK(words[i] <= 0177777u);
		sent_words[i] = words[i];
	}
}

/* A fresh machine, memory and interface with the transmit service attached, or none. */
static void
setup_host(bool network)
{
	if (fetch_source == NULL)
		fetch_source = lm_cadr_fetch_init(fetch_storage, sizeof(fetch_storage));
	LM_CHECK(fetch_source != NULL);
	lm_cadr_fetch_power_on(fetch_source);
	lm_cadr_init(&machine, fetch_source);
	LM_CHECK(lm_cadr_memory_init(&memory, memory_words, FRAMES * LM_CADR_PAGE_WORDS, FRAMES));
	sent = 0;
	sent_count = 0;
	LM_CHECK(lm_cadr_chaos_init(&chaos, &memory, HOST,
	                            network ? &(lm_cadr_chaos_host_t){.transmit = host_transmit,
	                                                              .context = &sent}
	                                    : &(lm_cadr_chaos_host_t){.transmit = NULL}));
}

static void
setup(void)
{
	setup_host(true);
}

static uint32_t
reg_read(uint32_t unibus)
{
	uint32_t value = 0x55555555;
	lm_cadr_access_t access;

	LM_CHECK(lm_cadr_memory_read(&machine, &memory, UNIBUS(unibus), &value, &access) ==
	         LM_CADR_BUS_OK);
	return value;
}

static void
reg_write(uint32_t unibus, uint32_t value)
{
	lm_cadr_access_t access;

	LM_CHECK(lm_cadr_memory_write(&machine, &memory, UNIBUS(unibus), value, &access) ==
	         LM_CADR_BUS_OK);
}

static bool
records_equal(const lm_cadr_chao_t *a, const lm_cadr_chao_t *b)
{
	bool equal = a->csr == b->csr && a->host_address == b->host_address &&
	             a->receive_size == b->receive_size && a->receive_pointer == b->receive_pointer &&
	             a->transmit_pointer == b->transmit_pointer && a->flags == b->flags;

	for (uint32_t i = 0; i < LM_CADR_CHAOS_BUFFER_WORDS; i++) {
		equal = equal && a->receive_buffer[i] == b->receive_buffer[i] &&
		        a->transmit_buffer[i] == b->transmit_buffer[i];
	}
	return equal;
}

/* Whether the Unibus interrupt with vector is pending in the interrupt status. */
static bool
vector_pending(uint32_t vector)
{
	uint32_t status = memory.busi.interrupt_status;

	return (status & LM_CADR_INTERRUPT_UNIBUS) && (status & VECTOR_BITS) == (vector & VECTOR_BITS);
}

/* The guest writes count words to the transmit buffer. */
static void
append(const uint32_t *words, uint32_t count)
{
	for (uint32_t i = 0; i < count; i++)
		reg_write(HOST_ADDRESS, words[i]);
}

/* A packet whose destination, word 2, is another host. */
static const uint32_t to_other[] = {0x0102, 0x0304, 0x0506};

LM_TEST(cadr_chaos_power_on_sets_receive_empty_and_keeps_the_host_address)
{
	setup();
	chaos.state.csr = 0113767;
	chaos.state.receive_size = 5;
	chaos.state.receive_pointer = 2;
	chaos.state.transmit_pointer = 9;
	chaos.state.flags = 0;
	chaos.state.receive_buffer[4095] = 1;
	chaos.state.transmit_buffer[17] = 2;
	lm_cadr_memory_reset(&memory, LM_CADR_RESET_POWER_ON);
	LM_CHECK(records_equal(&chaos.state, &(lm_cadr_chao_t){.host_address = HOST,
	                                                       .flags = LM_CADR_CHAOS_RECEIVE_EMPTY}));
}

LM_TEST(cadr_chaos_bus_reset_changes_nothing)
{
	setup();
	chaos.state.csr = 0100220;
	chaos.state.receive_size = 5;
	chaos.state.transmit_pointer = 9;
	chaos.state.flags = 0;
	saved = chaos.state;
	lm_cadr_memory_reset(&memory, LM_CADR_RESET_BUS);
	LM_CHECK(records_equal(&chaos.state, &saved));
}

LM_TEST(cadr_chaos_init_refuses_a_host_address_wider_than_16_bits_and_null_arguments)
{
	lm_cadr_chaos_host_t none = {0};

	setup();
	LM_CHECK(!lm_cadr_chaos_init(&chaos, &memory, 0200000u, &none));
	LM_CHECK(!lm_cadr_chaos_init(NULL, &memory, HOST, &none));
	LM_CHECK(!lm_cadr_chaos_init(&chaos, NULL, HOST, &none));
	LM_CHECK(!lm_cadr_chaos_init(&chaos, &memory, HOST, NULL));
}

LM_TEST(cadr_chaos_registers_are_routed_to_their_own_slot_inside_the_board_range)
{
	lm_cadr_access_t access;
	uint32_t value;

	setup();
	/* The board's slot is the placeholder here: reaching it would stop. */
	for (uint32_t a = CSR; a <= OBSOLETE_156; a += 2)
		LM_CHECK(lm_cadr_memory_read(&machine, &memory, UNIBUS(a), &value, &access) ==
		         LM_CADR_BUS_OK);
	LM_CHECK(lm_cadr_memory_read(&machine, &memory, UNIBUS(0764136u), &value, &access) ==
	         LM_CADR_BUS_UNIMPLEMENTED);
	LM_CHECK(lm_cadr_memory_read(&machine, &memory, UNIBUS(0764160u), &value, &access) ==
	         LM_CADR_BUS_UNIMPLEMENTED);
	LM_CHECK(memory.busi.error_status == 0);
}

LM_TEST(cadr_chaos_csr_write_keeps_bits_3_7_11_14_15_and_takes_the_rest)
{
	setup();
	reg_write(CSR, 0013107); /* bits 0-2, 6, 9, 10 and 12: no step acts */
	LM_CHECK(reg_read(CSR) == 0013107);
	reg_write(CSR, 0);
	LM_CHECK(chaos.state.csr == 0);
	chaos.state.csr = LM_CADR_CHAOS_CSR_TRANSMIT_DONE;
	reg_write(CSR, 0044000); /* bits 11 and 14 are kept, both 0 */
	LM_CHECK(chaos.state.csr == LM_CADR_CHAOS_CSR_TRANSMIT_DONE);
	LM_CHECK(memory.busi.error_status == 0);
}

LM_TEST(cadr_chaos_csr_reset_clears_the_pointers_and_sets_transmit_done)
{
	static const uint32_t packet[] = {1, 2, 3, 4};

	setup();
	LM_CHECK(lm_cadr_chaos_offer(&chaos, packet, 4) == LM_CADR_CHAOS_TAKEN);
	(void)reg_read(RECEIVE);
	append(to_other, 3);
	reg_write(CSR, LM_CADR_CHAOS_CSR_RESET | LM_CADR_CHAOS_CSR_TRANSMIT_ABORTED);
	LM_CHECK(chaos.state.csr ==
	         (LM_CADR_CHAOS_CSR_TRANSMIT_DONE | LM_CADR_CHAOS_CSR_TRANSMIT_ABORTED));
	LM_CHECK(chaos.state.receive_size == 0 && chaos.state.receive_pointer == 0);
	LM_CHECK(chaos.state.transmit_pointer == 0);
	/* A packet unread stays unread: receive_empty is not set (device contract 9.2). */
	LM_CHECK(chaos.state.flags == 0);
	LM_CHECK(lm_cadr_chaos_offer(&chaos, packet, 4) == LM_CADR_CHAOS_BUSY);
}

LM_TEST(cadr_chaos_receiver_clear_drops_the_packet_and_bit_15)
{
	static const uint32_t packet[] = {1, 2, 3};

	setup();
	LM_CHECK(lm_cadr_chaos_offer(&chaos, packet, 3) == LM_CADR_CHAOS_TAKEN);
	append(to_other, 2);
	reg_write(CSR, LM_CADR_CHAOS_CSR_RECEIVER_CLEAR);
	LM_CHECK(chaos.state.csr == 0);
	LM_CHECK(chaos.state.receive_size == 0 && chaos.state.receive_pointer == 0);
	LM_CHECK(chaos.state.transmit_pointer == 2);
	LM_CHECK(reg_read(BIT_COUNT) == 07777);
}

LM_TEST(cadr_chaos_transmitter_clear_or_done_resets_the_transmit_pointer)
{
	setup();
	append(to_other, 3);
	chaos.state.csr |= LM_CADR_CHAOS_CSR_TRANSMIT_ABORTED;
	reg_write(CSR, LM_CADR_CHAOS_CSR_TRANSMITTER_CLEAR | LM_CADR_CHAOS_CSR_TRANSMIT_ABORTED);
	LM_CHECK(chaos.state.transmit_pointer == 0);
	LM_CHECK(chaos.state.csr ==
	         (LM_CADR_CHAOS_CSR_TRANSMIT_DONE | LM_CADR_CHAOS_CSR_TRANSMITTER_CLEAR));
	append(to_other, 3);
	LM_CHECK((chaos.state.csr & LM_CADR_CHAOS_CSR_TRANSMIT_DONE) == 0);
	reg_write(CSR, LM_CADR_CHAOS_CSR_TRANSMIT_DONE);
	LM_CHECK(chaos.state.transmit_pointer == 0);
	LM_CHECK(chaos.state.csr == LM_CADR_CHAOS_CSR_TRANSMIT_DONE);
}

LM_TEST(cadr_chaos_receive_enable_restarts_reading_an_unread_packet)
{
	static const uint32_t packet[] = {011, 022, 033};

	setup();
	LM_CHECK(lm_cadr_chaos_offer(&chaos, packet, 3) == LM_CADR_CHAOS_TAKEN);
	LM_CHECK(reg_read(RECEIVE) == 011 && reg_read(RECEIVE) == 022);
	reg_write(CSR, LM_CADR_CHAOS_CSR_RECEIVE_ENABLE);
	LM_CHECK(chaos.state.receive_pointer == 0 && chaos.state.receive_size == 3);
	LM_CHECK(chaos.state.csr ==
	         (LM_CADR_CHAOS_CSR_RECEIVE_ENABLE | LM_CADR_CHAOS_CSR_RECEIVE_DONE));
	LM_CHECK(reg_read(RECEIVE) == 011);
}

LM_TEST(cadr_chaos_receive_enable_with_receive_empty_zeroes_the_size_and_keeps_bit_15)
{
	static const uint32_t packet[] = {011};

	setup();
	LM_CHECK(lm_cadr_chaos_offer(&chaos, packet, 1) == LM_CADR_CHAOS_TAKEN);
	LM_CHECK(reg_read(RECEIVE) == 011);
	LM_CHECK(chaos.state.flags == LM_CADR_CHAOS_RECEIVE_EMPTY);
	reg_write(CSR, LM_CADR_CHAOS_CSR_RECEIVE_ENABLE);
	LM_CHECK(chaos.state.receive_size == 0 && chaos.state.receive_pointer == 0);
	LM_CHECK(chaos.state.csr ==
	         (LM_CADR_CHAOS_CSR_RECEIVE_ENABLE | LM_CADR_CHAOS_CSR_RECEIVE_DONE));
}

LM_TEST(cadr_chaos_transmit_enable_sets_transmit_done)
{
	setup();
	reg_write(CSR, LM_CADR_CHAOS_CSR_TRANSMIT_ENABLE);
	LM_CHECK(chaos.state.csr ==
	         (LM_CADR_CHAOS_CSR_TRANSMIT_ENABLE | LM_CADR_CHAOS_CSR_TRANSMIT_DONE));
}

LM_TEST(cadr_chaos_transmit_buffer_stops_at_7776_and_drops_the_rest)
{
	setup();
	for (uint32_t i = 0; i < LM_CADR_CHAOS_TRANSMIT_LIMIT; i++)
		reg_write(HOST_ADDRESS, i & 0177777u);
	LM_CHECK(chaos.state.transmit_pointer == 07776);
	chaos.state.csr = LM_CADR_CHAOS_CSR_TRANSMIT_DONE;
	saved = chaos.state;
	reg_write(HOST_ADDRESS, 0177777);
	saved.csr = 0;
	LM_CHECK(records_equal(&chaos.state, &saved));
	LM_CHECK(chaos.state.transmit_buffer[07776] == 0 && chaos.state.transmit_buffer[07777] == 0);
}

LM_TEST(cadr_chaos_full_transmit_buffer_sends_a_packet_of_10000_words)
{
	setup();
	for (uint32_t i = 0; i < LM_CADR_CHAOS_TRANSMIT_LIMIT; i++)
		reg_write(HOST_ADDRESS, 07);
	LM_CHECK(reg_read(TRANSMIT) == HOST);
	LM_CHECK(sent == 1 && sent_count == LM_CADR_CHAOS_BUFFER_WORDS);
	LM_CHECK(sent_words[07776] == HOST);
}

LM_TEST(cadr_chaos_receive_register_reads_each_word_then_reports_the_end)
{
	static const uint32_t packet[] = {0177777, 2, 3};

	setup();
	LM_CHECK(lm_cadr_chaos_offer(&chaos, packet, 3) == LM_CADR_CHAOS_TAKEN);
	LM_CHECK(reg_read(BIT_COUNT) == 16u * 3u - 1u);
	LM_CHECK(reg_read(RECEIVE) == 0177777);
	LM_CHECK(reg_read(RECEIVE) == 2);
	LM_CHECK(chaos.state.flags == 0);
	LM_CHECK(reg_read(RECEIVE) == 3);
	LM_CHECK(chaos.state.flags == LM_CADR_CHAOS_RECEIVE_EMPTY);
	/* The bit count does not fall as words are read. */
	LM_CHECK(reg_read(BIT_COUNT) == 16u * 3u - 1u);
	LM_CHECK(chaos.state.csr == LM_CADR_CHAOS_CSR_RECEIVE_DONE);
	/* Past the end: 0, bit 15 clear, the size 0, the pointer kept. */
	LM_CHECK(reg_read(RECEIVE) == 0);
	LM_CHECK(chaos.state.csr == 0 && chaos.state.receive_size == 0);
	LM_CHECK(chaos.state.receive_pointer == 3);
	LM_CHECK(reg_read(RECEIVE) == 0);
	LM_CHECK(reg_read(BIT_COUNT) == 07777);
	LM_CHECK(memory.busi.error_status == 0);
}

LM_TEST(cadr_chaos_read_only_registers_drop_writes_and_obsolete_ones_read_0)
{
	static const uint32_t packet[] = {5, 6};

	setup();
	LM_CHECK(lm_cadr_chaos_offer(&chaos, packet, 2) == LM_CADR_CHAOS_TAKEN);
	chaos.state.csr |= LM_CADR_CHAOS_CSR_TRANSMIT_DONE;
	saved = chaos.state;
	reg_write(RECEIVE, 1);
	reg_write(BIT_COUNT, 1);
	reg_write(OBSOLETE_150, 1);
	reg_write(TRANSMIT, 1);
	LM_CHECK(records_equal(&chaos.state, &saved));
	LM_CHECK(reg_read(OBSOLETE_150) == 0);
	LM_CHECK(reg_read(OBSOLETE_154) == 0);
	LM_CHECK(reg_read(OBSOLETE_156) == 0);
	LM_CHECK(reg_read(HOST_ADDRESS) == HOST);
	LM_CHECK(records_equal(&chaos.state, &saved));
	LM_CHECK(memory.busi.error_status == 0 && sent == 0);
}

LM_TEST(cadr_chaos_writes_of_764154_and_764156_stop_with_the_record_untouched)
{
	static const uint32_t packet[] = {5, 6};
	lm_cadr_access_t access;

	setup();
	LM_CHECK(lm_cadr_chaos_offer(&chaos, packet, 2) == LM_CADR_CHAOS_TAKEN);
	append(to_other, 3);
	memory.busi.interrupt_status = ACCEPT_UNIBUS;
	chaos.state.csr |= LM_CADR_CHAOS_CSR_RECEIVE_ENABLE;
	saved = chaos.state;
	LM_CHECK(lm_cadr_memory_write(&machine, &memory, UNIBUS(OBSOLETE_154), 1, &access) ==
	         LM_CADR_BUS_UNIMPLEMENTED);
	LM_CHECK(access.address == UNIBUS(OBSOLETE_154) && access.write);
	LM_CHECK(lm_cadr_memory_write(&machine, &memory, UNIBUS(OBSOLETE_156), 1, &access) ==
	         LM_CADR_BUS_UNIMPLEMENTED);
	LM_CHECK(records_equal(&chaos.state, &saved));
	LM_CHECK(memory.busi.interrupt_status == ACCEPT_UNIBUS && memory.busi.error_status == 0);
}

LM_TEST(cadr_chaos_transmit_appends_source_and_check_word_and_hands_the_packet_to_the_host)
{
	setup();
	append(to_other, 3);
	LM_CHECK(reg_read(TRANSMIT) == HOST);
	/* Swapped: 0201 + 0403 + 0605 + 2806 (hex) = 340f; its complement is cbf0. */
	LM_CHECK(sent == 1 && sent_count == 5);
	LM_CHECK(sent_words[0] == 0x0102 && sent_words[1] == 0x0304 && sent_words[2] == 0x0506);
	LM_CHECK(sent_words[3] == HOST && sent_words[4] == 0xcbf0);
	LM_CHECK(chaos.state.transmit_pointer == 0);
	LM_CHECK(chaos.state.csr == LM_CADR_CHAOS_CSR_TRANSMIT_DONE);
	LM_CHECK(chaos.state.receive_size == 0 && chaos.state.flags == LM_CADR_CHAOS_RECEIVE_EMPTY);
}

LM_TEST(cadr_chaos_check_word_adds_the_carry_end_around)
{
	static const uint32_t words[] = {0x00ff, 0x00ff, 0x0000};

	setup_host(true);
	LM_CHECK(lm_cadr_chaos_init(&chaos, &memory, 0x0100,
	                            &(lm_cadr_chaos_host_t){.transmit = host_transmit,
	                                                    .context = &sent}));
	append(words, 3);
	(void)reg_read(TRANSMIT);
	/* ff00 + ff00 + 0000 + 0001 = 1fe01, folded fe02, complemented 01fd. */
	LM_CHECK(sent == 1 && sent_count == 5 && sent_words[4] == 0x01fd);
}

LM_TEST(cadr_chaos_transmit_without_a_network_completes_and_drops_the_packet)
{
	setup_host(false);
	append(to_other, 3);
	LM_CHECK(reg_read(TRANSMIT) == HOST);
	LM_CHECK(chaos.state.transmit_pointer == 0);
	LM_CHECK(chaos.state.csr == LM_CADR_CHAOS_CSR_TRANSMIT_DONE);
	LM_CHECK(chaos.state.receive_size == 0 && chaos.state.flags == LM_CADR_CHAOS_RECEIVE_EMPTY);
}

LM_TEST(cadr_chaos_loopback_receives_the_packet_at_once)
{
	setup();
	reg_write(CSR, LM_CADR_CHAOS_CSR_LOOPBACK);
	append(to_other, 3);
	(void)reg_read(TRANSMIT);
	LM_CHECK(sent == 0);
	LM_CHECK(chaos.state.csr == (LM_CADR_CHAOS_CSR_LOOPBACK | LM_CADR_CHAOS_CSR_TRANSMIT_DONE |
	                             LM_CADR_CHAOS_CSR_RECEIVE_DONE));
	LM_CHECK(reg_read(BIT_COUNT) == 16u * 5u - 1u);
	LM_CHECK(reg_read(RECEIVE) == 0x0102 && reg_read(RECEIVE) == 0x0304);
	LM_CHECK(reg_read(RECEIVE) == 0x0506 && reg_read(RECEIVE) == HOST);
	LM_CHECK(reg_read(RECEIVE) == 0xcbf0);
	LM_CHECK(chaos.state.flags == LM_CADR_CHAOS_RECEIVE_EMPTY);
}

LM_TEST(cadr_chaos_self_addressed_packet_is_received_and_replaces_an_unread_one)
{
	static const uint32_t unread[] = {7, 7, 7, 7, 7, 7};
	const uint32_t to_self[] = {1, 2, HOST};

	setup();
	LM_CHECK(lm_cadr_chaos_offer(&chaos, unread, 6) == LM_CADR_CHAOS_TAKEN);
	(void)reg_read(RECEIVE);
	append(to_self, 3);
	(void)reg_read(TRANSMIT);
	LM_CHECK(sent == 0);
	LM_CHECK(chaos.state.receive_size == 5 && chaos.state.receive_pointer == 0);
	LM_CHECK(chaos.state.flags == 0);
	LM_CHECK(reg_read(RECEIVE) == 1);
}

LM_TEST(cadr_chaos_offer_refuses_bad_lengths_and_wide_words_with_nothing_changed)
{
	static uint32_t big[LM_CADR_CHAOS_BUFFER_WORDS + 1u];
	const uint32_t wide[] = {1, 0200000};

	setup();
	saved = chaos.state;
	LM_CHECK(lm_cadr_chaos_offer(&chaos, big, 0) == LM_CADR_CHAOS_REFUSED);
	LM_CHECK(lm_cadr_chaos_offer(&chaos, big, LM_CADR_CHAOS_BUFFER_WORDS + 1u) ==
	         LM_CADR_CHAOS_REFUSED);
	LM_CHECK(lm_cadr_chaos_offer(&chaos, wide, 2) == LM_CADR_CHAOS_REFUSED);
	LM_CHECK(lm_cadr_chaos_offer(&chaos, NULL, 1) == LM_CADR_CHAOS_REFUSED);
	LM_CHECK(records_equal(&chaos.state, &saved));
}

LM_TEST(cadr_chaos_offer_takes_a_full_buffer_and_waits_while_a_packet_is_unread)
{
	static uint32_t full[LM_CADR_CHAOS_BUFFER_WORDS];
	static const uint32_t next[] = {9};

	setup();
	for (uint32_t i = 0; i < LM_CADR_CHAOS_BUFFER_WORDS; i++)
		full[i] = i;
	LM_CHECK(lm_cadr_chaos_offer(&chaos, full, LM_CADR_CHAOS_BUFFER_WORDS) ==
	         LM_CADR_CHAOS_TAKEN);
	LM_CHECK(reg_read(BIT_COUNT) == 0177777);
	saved = chaos.state;
	LM_CHECK(lm_cadr_chaos_offer(&chaos, next, 1) == LM_CADR_CHAOS_BUSY);
	LM_CHECK(records_equal(&chaos.state, &saved));
	for (uint32_t i = 0; i < LM_CADR_CHAOS_BUFFER_WORDS; i++)
		LM_CHECK(reg_read(RECEIVE) == i);
	LM_CHECK(chaos.state.receive_pointer == LM_CADR_CHAOS_BUFFER_WORDS);
	LM_CHECK(lm_cadr_chaos_offer(&chaos, next, 1) == LM_CADR_CHAOS_TAKEN);
	LM_CHECK(reg_read(RECEIVE) == 9);
}

LM_TEST(cadr_chaos_reception_with_receive_enable_presents_vector_270)
{
	static const uint32_t packet[] = {1};

	setup();
	memory.busi.interrupt_status = ACCEPT_UNIBUS;
	reg_write(CSR, LM_CADR_CHAOS_CSR_RECEIVE_ENABLE);
	LM_CHECK(!vector_pending(0270));
	LM_CHECK(lm_cadr_chaos_offer(&chaos, packet, 1) == LM_CADR_CHAOS_TAKEN);
	LM_CHECK(vector_pending(0270));
}

LM_TEST(cadr_chaos_reception_without_receive_enable_presents_nothing)
{
	static const uint32_t packet[] = {1};

	setup();
	memory.busi.interrupt_status = ACCEPT_UNIBUS;
	LM_CHECK(lm_cadr_chaos_offer(&chaos, packet, 1) == LM_CADR_CHAOS_TAKEN);
	LM_CHECK(memory.busi.interrupt_status == ACCEPT_UNIBUS);
}

LM_TEST(cadr_chaos_transmission_and_csr_write_with_transmit_enable_present_vector_270)
{
	setup();
	memory.busi.interrupt_status = ACCEPT_UNIBUS;
	reg_write(CSR, LM_CADR_CHAOS_CSR_TRANSMIT_ENABLE);
	LM_CHECK(vector_pending(0270));
	reg_write(INTERRUPT_CLEAR, 0); /* the handler's clear; transmit done is still set */
	LM_CHECK(vector_pending(0270));
	/* Filling the buffer clears transmit done, and with it the request. */
	append(to_other, 3);
	reg_write(INTERRUPT_CLEAR, 0);
	LM_CHECK(memory.busi.interrupt_status == ACCEPT_UNIBUS);
	(void)reg_read(TRANSMIT);
	LM_CHECK(vector_pending(0270));
}

LM_TEST(cadr_chaos_request_is_not_presented_over_a_pending_vector)
{
	static const uint32_t packet[] = {1};

	setup();
	memory.busi.interrupt_status = ACCEPT_UNIBUS;
	LM_CHECK(lm_cadr_interrupt_raise_unibus(&memory, LM_CADR_IOB_VECTOR_KEYBOARD));
	reg_write(CSR, LM_CADR_CHAOS_CSR_RECEIVE_ENABLE);
	LM_CHECK(lm_cadr_chaos_offer(&chaos, packet, 1) == LM_CADR_CHAOS_TAKEN);
	LM_CHECK(vector_pending(LM_CADR_IOB_VECTOR_KEYBOARD));
	/* The handler clears bit 15: the held request is presented again. */
	reg_write(INTERRUPT_CLEAR, 0);
	LM_CHECK(vector_pending(0270));
}

LM_TEST(cadr_chaos_request_refused_with_bit_10_clear_is_presented_at_the_766040_write)
{
	static const uint32_t packet[] = {1};

	setup();
	reg_write(CSR, LM_CADR_CHAOS_CSR_RECEIVE_ENABLE);
	LM_CHECK(lm_cadr_chaos_offer(&chaos, packet, 1) == LM_CADR_CHAOS_TAKEN);
	LM_CHECK(memory.busi.interrupt_status == 0);
	reg_write(INTERRUPT_STATUS, ACCEPT_UNIBUS);
	LM_CHECK(vector_pending(0270));
	/* Reading past the end drops bit 15 and with it the request. */
	(void)reg_read(RECEIVE);
	(void)reg_read(RECEIVE);
	reg_write(INTERRUPT_CLEAR, 0);
	reg_write(INTERRUPT_STATUS, ACCEPT_UNIBUS);
	LM_CHECK(memory.busi.interrupt_status == ACCEPT_UNIBUS);
}

LM_TEST(cadr_chaos_reset_with_receive_enable_drops_an_unread_packet_without_an_interrupt)
{
	static const uint32_t packet[] = {1, 2, 3};

	setup();
	memory.busi.interrupt_status = ACCEPT_UNIBUS;
	LM_CHECK(lm_cadr_chaos_offer(&chaos, packet, 3) == LM_CADR_CHAOS_TAKEN);
	(void)reg_read(RECEIVE);
	reg_write(CSR, LM_CADR_CHAOS_CSR_RESET | LM_CADR_CHAOS_CSR_RECEIVE_ENABLE);
	LM_CHECK(chaos.state.csr ==
	         (LM_CADR_CHAOS_CSR_RECEIVE_ENABLE | LM_CADR_CHAOS_CSR_TRANSMIT_DONE));
	LM_CHECK(chaos.state.receive_size == 0 && chaos.state.receive_pointer == 0);
	LM_CHECK(chaos.state.flags == 0);
	LM_CHECK(memory.busi.interrupt_status == ACCEPT_UNIBUS);
}

LM_TEST(cadr_chaos_receiver_clear_with_receive_enable_drops_an_unread_packet)
{
	static const uint32_t packet[] = {1, 2, 3};

	setup();
	memory.busi.interrupt_status = ACCEPT_UNIBUS;
	LM_CHECK(lm_cadr_chaos_offer(&chaos, packet, 3) == LM_CADR_CHAOS_TAKEN);
	(void)reg_read(RECEIVE);
	reg_write(CSR, LM_CADR_CHAOS_CSR_RECEIVER_CLEAR | LM_CADR_CHAOS_CSR_RECEIVE_ENABLE);
	LM_CHECK(chaos.state.csr == LM_CADR_CHAOS_CSR_RECEIVE_ENABLE);
	LM_CHECK(chaos.state.receive_size == 0 && chaos.state.receive_pointer == 0);
	LM_CHECK(chaos.state.flags == 0);
	LM_CHECK(memory.busi.interrupt_status == ACCEPT_UNIBUS);
}

LM_TEST(cadr_chaos_short_transmissions_carry_only_source_and_check_word)
{
	static const uint32_t long_packet[] = {0x1111, 0x2222, 0x3333, 0x4444};
	const uint32_t one[] = {0x0102};

	setup();
	append(long_packet, 4);
	(void)reg_read(TRANSMIT);
	LM_CHECK(sent == 1 && sent_count == 6);
	/* Pointer 0: the source and its check word; word 2 still holds 3333, not HOST. */
	(void)reg_read(TRANSMIT);
	LM_CHECK(sent == 2 && sent_count == 2);
	LM_CHECK(sent_words[0] == HOST && sent_words[1] == (~0x2806u & 0xffffu));
	/* Pointer 1: one data word; word 2 becomes the check word. */
	append(one, 1);
	(void)reg_read(TRANSMIT);
	LM_CHECK(sent == 3 && sent_count == 3);
	LM_CHECK(sent_words[0] == 0x0102 && sent_words[1] == HOST);
	LM_CHECK(sent_words[2] == (~(0x0201u + 0x2806u) & 0xffffu));
	LM_CHECK(chaos.state.receive_size == 0);
}

LM_TEST(cadr_chaos_stale_words_of_a_longer_packet_are_never_read)
{
	static const uint32_t long_packet[] = {7, 7, 7, 7, 7};
	static const uint32_t short_packet[] = {1, 2};

	setup();
	LM_CHECK(lm_cadr_chaos_offer(&chaos, long_packet, 5) == LM_CADR_CHAOS_TAKEN);
	for (unsigned i = 0; i < 5; i++)
		(void)reg_read(RECEIVE);
	LM_CHECK(lm_cadr_chaos_offer(&chaos, short_packet, 2) == LM_CADR_CHAOS_TAKEN);
	LM_CHECK(reg_read(RECEIVE) == 1 && reg_read(RECEIVE) == 2);
	LM_CHECK(reg_read(RECEIVE) == 0 && reg_read(RECEIVE) == 0);
	LM_CHECK(reg_read(BIT_COUNT) == 07777);
}

LM_TEST(cadr_chaos_csr_write_and_transmission_wait_behind_a_pending_vector)
{
	setup();
	memory.busi.interrupt_status = ACCEPT_UNIBUS;
	LM_CHECK(lm_cadr_interrupt_raise_unibus(&memory, LM_CADR_IOB_VECTOR_KEYBOARD));
	reg_write(CSR, LM_CADR_CHAOS_CSR_TRANSMIT_ENABLE);
	LM_CHECK(vector_pending(LM_CADR_IOB_VECTOR_KEYBOARD));
	append(to_other, 3);
	(void)reg_read(TRANSMIT);
	LM_CHECK(vector_pending(LM_CADR_IOB_VECTOR_KEYBOARD));
	/* A write of 766040 with bit 15 still set presents nothing either. */
	reg_write(INTERRUPT_STATUS, ACCEPT_UNIBUS);
	LM_CHECK(vector_pending(LM_CADR_IOB_VECTOR_KEYBOARD));
	reg_write(INTERRUPT_CLEAR, 0);
	LM_CHECK(vector_pending(0270));
	/* Once the request is gone, clearing bit 15 presents nothing. */
	reg_write(CSR, 0);
	append(to_other, 1);
	reg_write(INTERRUPT_CLEAR, 0);
	LM_CHECK(memory.busi.interrupt_status == ACCEPT_UNIBUS);
}

LM_TEST(cadr_chaos_receive_enable_restart_presents_vector_270)
{
	static const uint32_t packet[] = {1, 2};

	setup();
	LM_CHECK(lm_cadr_chaos_offer(&chaos, packet, 2) == LM_CADR_CHAOS_TAKEN);
	memory.busi.interrupt_status = ACCEPT_UNIBUS;
	reg_write(CSR, LM_CADR_CHAOS_CSR_RECEIVE_ENABLE);
	LM_CHECK(vector_pending(0270));
}

LM_TEST(cadr_chaos_short_packet_whose_stale_word_2_is_the_host_is_looped_back)
{
	const uint32_t to_self[] = {1, 2, HOST};

	setup();
	append(to_self, 3);
	(void)reg_read(TRANSMIT);
	(void)reg_read(RECEIVE);
	for (unsigned i = 0; i < 5; i++)
		(void)reg_read(RECEIVE);
	LM_CHECK(chaos.state.flags == LM_CADR_CHAOS_RECEIVE_EMPTY);
	/* Pointer 0: word 2 is still HOST from the packet before. */
	(void)reg_read(TRANSMIT);
	LM_CHECK(sent == 0);
	LM_CHECK(chaos.state.receive_size == 2 && chaos.state.flags == 0);
	LM_CHECK(reg_read(RECEIVE) == HOST);
}

LM_TEST(cadr_chaos_transmission_refused_with_bit_10_clear_is_presented_at_the_766040_write)
{
	setup();
	reg_write(CSR, LM_CADR_CHAOS_CSR_TRANSMIT_ENABLE);
	append(to_other, 3);
	(void)reg_read(TRANSMIT);
	LM_CHECK(memory.busi.interrupt_status == 0);
	reg_write(INTERRUPT_STATUS, ACCEPT_UNIBUS);
	LM_CHECK(vector_pending(0270));
}

LM_TEST(cadr_chaos_present_ignores_slots_without_a_request_and_unknown_devices)
{
	setup();
	memory.busi.interrupt_status = ACCEPT_UNIBUS;
	lm_cadr_interrupt_present(&memory, LM_CADR_DEVICE_IOB);
	lm_cadr_interrupt_present(&memory, LM_CADR_DEVICE_COUNT);
	LM_CHECK(memory.busi.interrupt_status == ACCEPT_UNIBUS);
	reg_write(CSR, LM_CADR_CHAOS_CSR_TRANSMIT_ENABLE);
	LM_CHECK(vector_pending(0270));
	/* A 766042 write that itself sets bit 15 with another vector keeps it. */
	reg_write(INTERRUPT_CLEAR, LM_CADR_INTERRUPT_UNIBUS | LM_CADR_IOB_VECTOR_MOUSE);
	LM_CHECK(vector_pending(LM_CADR_IOB_VECTOR_MOUSE));
}

/* The state-image reader's rules for the CHAO block (device contract 2.1; devices.json devs_fields). */
static bool
record_valid(const lm_cadr_chao_t *s)
{
	bool empty = (s->flags & LM_CADR_CHAOS_RECEIVE_EMPTY) != 0;

	return (s->csr & ~UINT32_C(0113767)) == 0 && s->host_address <= 0177777u &&
	       s->receive_size <= LM_CADR_CHAOS_BUFFER_WORDS &&
	       s->receive_pointer <= LM_CADR_CHAOS_BUFFER_WORDS &&
	       s->transmit_pointer <= LM_CADR_CHAOS_TRANSMIT_LIMIT && (s->flags & ~UINT32_C(1)) == 0 &&
	       (s->receive_size == 0 ||
	        (s->receive_pointer <= s->receive_size &&
	         (s->receive_pointer == s->receive_size) == empty &&
	         (s->csr & LM_CADR_CHAOS_CSR_RECEIVE_DONE) != 0));
}

LM_TEST(cadr_chaos_every_operation_sequence_keeps_the_reader_rules)
{
	static uint32_t packet[LM_CADR_CHAOS_BUFFER_WORDS];
	uint32_t seed = 12345;
	bool valid = true;

	setup();
	memory.busi.interrupt_status = ACCEPT_UNIBUS;
	for (unsigned step = 0; step < 200000 && valid; step++) {
		uint32_t r;

		seed = seed * 1103515245u + 12345u;
		r = seed >> 8;
		switch (r % 8u) {
		case 0:
			reg_write(CSR, (r >> 3) & 0177777u);
			break;
		case 1:
		case 2:
			reg_write(HOST_ADDRESS, (r >> 3) % 4u == 0 ? HOST : (r >> 3) & 0177777u);
			break;
		case 3:
		case 4:
			(void)reg_read(RECEIVE);
			break;
		case 5:
			(void)reg_read(TRANSMIT);
			break;
		case 6:
			(void)lm_cadr_chaos_offer(&chaos, packet, 1u + (r >> 3) % 16u);
			break;
		default:
			reg_write(INTERRUPT_CLEAR, 0);
			break;
		}
		valid = record_valid(&chaos.state);
	}
	LM_CHECK(valid);
}
