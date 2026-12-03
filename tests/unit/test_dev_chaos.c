/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The Chaosnet interface (docs/device-contract.md section 13): its
 * registers, the `chaos` event, the interrupt service, %CHAOS-WAKEUP and
 * the run loop's order, on a machine built by hand, with the worked
 * examples of 13.7. Numbers octal unless marked decimal.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "lm/a_memory.h"
#include "lm/devices.h"
#include "lm/fef_layout.h"
#include "lm/interp.h"
#include "lm/interp_layout.h"
#include "lm_test.h"
#include "test_pht.h"

#include "../../src/core/interp_internal.h"

#define FRAMES    16u
#define FEF_AT    0200000u
#define FEF_WORDS 040u
#define CODE_PC   060u
#define AP        05000u
#define SP        05010u
#define BUF_A     0300010u  /* buffer headers: leaders below, data above */
#define BUF_B     0300410u
#define BUF_C     0300210u

#define UB(u)     (0177400000u + (u) / 2u)
#define CSR       UB(0764140)
#define MY_ADDR   UB(0764142)
#define READ_BUF  UB(0764144)
#define BIT_COUNT UB(0764146)
#define START_TX  UB(0764152)

#define FREE_LIST     0420u
#define TRANSMIT_LIST 0421u
#define RECEIVE_LIST  0422u
#define A_RETRY  0257u
#define A_ABORT  0260u
#define M_SBS    (LM_MVAR_SEQUENCE_BREAK_SOURCE_ENABLE - LM_WINDOW_BASE)

#define NIL_WORD  w(0, LM_DTP_SYMBOL, 0400000u)
#define T_WORD    w(0, LM_DTP_SYMBOL, 0400005u)

enum { D_IGNORE, D_PDL };
enum { M_CHAOS_WAKEUP = 368 };

static lm_t vm;
static const insn_t in;

static lm_q_t
w(uint32_t cdr, uint32_t type, uint32_t pointer)
{
	return lm_q_make(cdr, type, pointer);
}

static lm_q_t
fix(uint32_t n)
{
	return w(0, LM_DTP_FIX, n & LM_Q_POINTER_MASK);
}

static lm_q_t
buf(uint32_t at)
{
	return w(0, LM_DTP_ARRAY_POINTER, at);
}

static void
poke(lm_vaddr_t va, lm_q_t q)
{
	LM_CHECK(lm_mem_write(va, q) == LM_MEM_OK);
}

static lm_q_t
peek(lm_vaddr_t va)
{
	lm_q_t q = 0;

	LM_CHECK(lm_mem_read(va, &q) == LM_MEM_OK);
	return q;
}

static bool
refused(lm_mem_status_t st)
{
	return st == LM_MEM_DEVICE_ERROR &&
	    lm_mem_report()->detail == LM_WINDOW_UNIBUS &&
	    lm_devices_refusal() != NULL;
}

/* A loaded machine's devices: the interface unknown, the lists NIL. */
static void
setup_loaded(void)
{
	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(test_pht_declare(FRAMES - 1));
	LM_CHECK(test_pht_map(0, 6, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(1, 7, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map((AP - 1) >> 8, 3, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(AP >> 8, 1, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(FEF_AT >> 8, 2, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(BUF_A >> 8, 4, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(BUF_B >> 8, 5, LM_XLATE_READ_WRITE, 0));

	poke(FEF_AT + LM_FEFHI_IPC, w(0, LM_DTP_HEADER,
	    (LM_HEADER_TYPE_FEF << LM_HEADER_TYPE_FIELD_POS) |
	    LM_FEFH_NO_ADL_MASK | (CODE_PC << LM_FEF_START_PC_POS)));
	poke(FEF_AT + LM_FEFHI_STORAGE_LENGTH, fix(FEF_WORDS));
	poke(FEF_AT + LM_FEFHI_FCTN_NAME, NIL_WORD);
	poke(FEF_AT + LM_FEFHI_FAST_ARG_OPT, fix(0));
	poke(FEF_AT + LM_FEFHI_SV_BITMAP, fix(0));
	poke(FEF_AT + LM_FEFHI_MISC, fix(0));
	poke(FEF_AT + FEF_WORDS - 1, 0xffffffffu);
	poke(AP - 1, fix(3));
	poke(AP, w(0, LM_DTP_FEF_POINTER, FEF_AT));
	vm = (lm_t){
		.state = {
			.fef = w(0, LM_DTP_FEF_POINTER, FEF_AT), .pc = CODE_PC,
			.ap = AP, .ipmark = AP, .sp = SP, .t = fix(1),
			.vtime = 100, .next_tick = 16667,
		},
		.pdl_origin = 04700, .pdl_limit = 05377,
		.special_pdl_origin = 1, .special_pdl_limit = 1, .special_pdl_end = 1,
		.localp_known = true, .nil_known = true, .nil = NIL_WORD,
		.true_known = true, .true_value = T_WORD,
	};
	LM_CHECK(lm_a_memory_attach(&vm) == LM_MEM_OK);
	LM_CHECK(lm_devices_attach(&vm) == LM_MEM_OK);
	poke(FREE_LIST, NIL_WORD);
	poke(TRANSMIT_LIST, NIL_WORD);
	poke(RECEIVE_LIST, NIL_WORD);
}

static void
setup(void)
{
	setup_loaded();
	lm_devices_power_on();
}

/* Example 1's resets and enable: CSR 260, the lists set by the caller. */
static void
reset_and_enable(void)
{
	poke(CSR, 020000);
	poke(CSR, 020000);
	poke(CSR, 060);
}

/* Buffer b on list `list`, threaded to `next`, holding n halfwords. */
static void
thread(lm_vaddr_t list, uint32_t b, lm_q_t next, uint32_t n)
{
	poke(b - 3, next);
	poke(b - 2, fix(n));
	poke(list, buf(b));
}

/* MISC `number` to `dest` with nothing on the stack, one instruction. */
static lm_run_t
run_misc(unsigned number, unsigned dest)
{
	vm.state.sp = SP;
	vm.state.pc = CODE_PC;
	poke(FEF_AT + CODE_PC / 2, (uint16_t)((dest << 14) | (13u << 9) |
	    number));
	return lm_run(&vm, 1);
}

/* --- Registers (13.2, 13.3) ------------------------------------------------ */

LM_TEST(dev_chaos_booted_interface_reads_csr_200_and_address_3050)
{
	lm_q_t q = 0;

	setup();
	LM_CHECK(peek(CSR) == 0200 && peek(MY_ADDR) == 03050 &&
	    peek(BIT_COUNT) == 07777);
	LM_CHECK(!lm_chaos_request(&vm));
	/* Nothing received, nothing written to send. */
	LM_CHECK(refused(lm_mem_read(READ_BUF, &q)));
	LM_CHECK(refused(lm_mem_read(START_TX, &q)));
	LM_CHECK(peek(CSR) == 0200);
}

LM_TEST(dev_chaos_registers_refuse_the_directions_they_lack)
{
	static const uint32_t neither[] = {0764150, 0764154, 0764156};
	lm_q_t q = 0;

	setup();
	LM_CHECK(refused(lm_mem_write(READ_BUF, 0)));
	LM_CHECK(refused(lm_mem_write(BIT_COUNT, 0)));
	LM_CHECK(refused(lm_mem_write(START_TX, 0)));
	for (size_t i = 0; i < sizeof neither / sizeof neither[0]; i++) {
		LM_CHECK(refused(lm_mem_read(UB(neither[i]), &q)));
		LM_CHECK(refused(lm_mem_write(UB(neither[i]), 0)));
	}
	/* Reads that may act: a typed write does not reach them. */
	LM_CHECK(lm_mem_write_typed(CSR, LM_KIND_TRANSPORT_WRITE, 0, NULL) ==
	    LM_MEM_UNSUPPORTED);
}

LM_TEST(dev_chaos_csr_write_sets_enables_and_ignores_status_bits)
{
	setup();
	poke(CSR, 060);
	LM_CHECK(peek(CSR) == 0260 && lm_chaos_request(&vm));
	/* Bits 6, 7, 9-12, 14 and 15 are status; bits above 15 are dropped. */
	poke(CSR, 0xffff0000u | 0157300u | 020);
	LM_CHECK(peek(CSR) == 0220 && !lm_chaos_request(&vm));
	poke(CSR, 040);
	LM_CHECK(peek(CSR) == 0240 && lm_chaos_request(&vm));
}

LM_TEST(dev_chaos_csr_write_of_bit_0_1_2_or_8_stops_changing_nothing)
{
	static const uint32_t bits[] = {01, 02, 04, 0400};

	setup();
	poke(CSR, 040);
	LM_CHECK(lm_chaos_receive(&vm, &in, (const uint16_t[]){1}, 1) ==
	    LM_DELIVERY_DONE);
	for (size_t i = 0; i < sizeof bits / sizeof bits[0]; i++) {
		LM_CHECK(refused(lm_mem_write(CSR, 020000 | 020 | bits[i])));
		LM_CHECK(strstr(lm_devices_refusal(), "bit 0, 1") != NULL);
		LM_CHECK(peek(CSR) == 0100240);
	}
}

LM_TEST(dev_chaos_reset_and_receiver_clear_empty_the_buffers)
{
	setup();
	poke(CSR, 020);
	poke(MY_ADDR, 1);
	LM_CHECK(lm_chaos_receive(&vm, &in, (const uint16_t[]){1, 2}, 2) ==
	    LM_DELIVERY_DONE);
	LM_CHECK(peek(CSR) == 0100020);
	/* Receiver clear empties the receive buffer only. */
	poke(CSR, 010 | 020);
	LM_CHECK(peek(CSR) == 020 && peek(BIT_COUNT) == 07777);
	LM_CHECK(lm_chaos_receive(&vm, &in, (const uint16_t[]){3}, 1) ==
	    LM_DELIVERY_DONE);
	/* Reset empties both. */
	poke(CSR, 020000);
	LM_CHECK(peek(CSR) == 0200);
}

LM_TEST(dev_chaos_write_buffer_takes_253_words_and_start_transmit_drops_them)
{
	lm_q_t q = 0;

	setup();
	for (uint32_t i = 0; i < 253; i++)
		poke(MY_ADDR, 0xabcd0000u | i);
	LM_CHECK(peek(CSR) == 0);  /* transmit-done clear while words wait */
	LM_CHECK(refused(lm_mem_write(MY_ADDR, 0)));
	LM_CHECK(peek(START_TX) == 03050 && peek(CSR) == 0200);
	LM_CHECK(refused(lm_mem_read(START_TX, &q)));
}

LM_TEST(dev_chaos_read_buffer_returns_each_received_word_once)
{
	lm_q_t q = 0;

	setup();
	LM_CHECK(lm_chaos_receive(&vm, &in, (const uint16_t[]){0177777, 2, 3},
	    3) == LM_DELIVERY_DONE);
	LM_CHECK(peek(CSR) == 0100200 && peek(BIT_COUNT) == 057);
	LM_CHECK(peek(READ_BUF) == 0177777 && peek(READ_BUF) == 2 &&
	    peek(READ_BUF) == 3);
	LM_CHECK(refused(lm_mem_read(READ_BUF, &q)));
	/* Read out, the packet is still in the buffer until cleared. */
	LM_CHECK(peek(CSR) == 0100200 && peek(BIT_COUNT) == 057);
}

LM_TEST(dev_chaos_address_is_a_16_bit_nonzero_boot_parameter)
{
	setup_loaded();
	LM_CHECK(!lm_chaos_set_address(0) && !lm_chaos_set_address(0200000));
	LM_CHECK(lm_chaos_set_address(0177777));
	lm_devices_power_on();
	LM_CHECK(peek(MY_ADDR) == 0177777);
	/* A new attachment starts from the default. */
	LM_CHECK(lm_devices_attach(&vm) == LM_MEM_OK);
	lm_devices_power_on();
	LM_CHECK(peek(MY_ADDR) == 03050);
}

LM_TEST(dev_chaos_without_a_device_record_only_a_reset_write_is_taken)
{
	lm_q_t q = 0;

	setup_loaded();
	LM_CHECK(lm_chaos_set_address(03060));
	LM_CHECK(refused(lm_mem_read(CSR, &q)));
	LM_CHECK(strstr(lm_devices_refusal(), "device record") != NULL);
	LM_CHECK(refused(lm_mem_read(MY_ADDR, &q)));
	LM_CHECK(refused(lm_mem_write(MY_ADDR, 1)));
	LM_CHECK(refused(lm_mem_write(CSR, 060)));
	LM_CHECK(refused(lm_mem_write(CSR, 020000 | 1)));
	LM_CHECK(!lm_chaos_request(&vm));
	LM_CHECK(lm_chaos_receive(&vm, &in, (const uint16_t[]){1}, 1) ==
	    LM_DELIVERY_STOPPED && vm.state.stop.reason == LM_STOP_UNIMPLEMENTED &&
	    strstr(vm.state.stop.what, "device record") != NULL);
	poke(CSR, 020060);
	LM_CHECK(peek(CSR) == 0260 && peek(MY_ADDR) == 03060 &&
	    lm_chaos_request(&vm));
}

/* --- The `chaos` event (13.6) ---------------------------------------------- */

LM_TEST(dev_chaos_event_waits_while_the_buffer_is_full)
{
	setup();
	LM_CHECK(lm_chaos_receive(&vm, &in, (const uint16_t[]){1}, 1) ==
	    LM_DELIVERY_DONE && vm.state.events_delivered == 1);
	LM_CHECK(lm_chaos_receive(&vm, &in, (const uint16_t[]){2}, 1) ==
	    LM_DELIVERY_WAITS && vm.state.events_delivered == 1 &&
	    peek(READ_BUF) == 1);
}

LM_TEST(dev_chaos_event_of_0_or_256_words_stops)
{
	static uint16_t words[256];

	setup();
	LM_CHECK(lm_chaos_receive(&vm, &in, words, 0) == LM_DELIVERY_STOPPED &&
	    vm.state.stop.reason == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(lm_chaos_receive(&vm, &in, words, 256) == LM_DELIVERY_STOPPED);
	LM_CHECK(peek(CSR) == 0200 && vm.state.events_delivered == 0);
	words[254] = 7;
	LM_CHECK(lm_chaos_receive(&vm, &in, words, 255) == LM_DELIVERY_DONE &&
	    peek(BIT_COUNT) == 16u * 255u - 1u);
}

/* --- The interrupt service (13.4) and the worked examples (13.7) ----------- */

/* Example 1: after the reset and enable, the service exits with 220. */
LM_TEST(dev_chaos_example_1_reset_enable_and_first_service)
{
	setup();
	thread(FREE_LIST, BUF_A, NIL_WORD, 0);
	LM_CHECK(peek(MY_ADDR) == 03050);
	reset_and_enable();
	LM_CHECK(peek(CSR) == 0260 && lm_chaos_request(&vm));
	LM_CHECK(lm_chaos_service(&vm, &in));
	LM_CHECK(peek(CSR) == 0220 && !lm_chaos_request(&vm));
	LM_CHECK(vm.a_memory[A_RETRY] == 0);
}

/*
 * Example 2: an RFC of 11 (decimal) halfwords on the transmit list is
 * started at one service and completed, onto the free list, at the next.
 */
LM_TEST(dev_chaos_example_2_transmit_then_complete)
{
	static const uint32_t rfc[6] = {
		04u << 16 | 0400u, 0u << 16 | 03060u, 02207u << 16 | 03050u,
		0u, 042515u << 16 | 044524u, 03060u};

	setup();
	thread(FREE_LIST, BUF_B, NIL_WORD, 0);
	reset_and_enable();
	LM_CHECK(lm_chaos_service(&vm, &in) && peek(CSR) == 0220);
	for (uint32_t k = 0; k < 6; k++)
		poke(BUF_A + 1 + k, rfc[k]);
	thread(TRANSMIT_LIST, BUF_A, NIL_WORD, 013);
	LM_CHECK(run_misc(M_CHAOS_WAKEUP, D_IGNORE) == LM_STOP_BUDGET);
	/* The wake-up wrote 260; its boundary's service started the packet. */
	LM_CHECK(vm.a_memory[A_RETRY] == 3 && peek(CSR) == 0260 &&
	    peek(TRANSMIT_LIST) == buf(BUF_A) && lm_chaos_request(&vm));
	/* The next service completes it. */
	LM_CHECK(lm_chaos_service(&vm, &in));
	LM_CHECK(vm.a_memory[A_RETRY] == 0 && peek(TRANSMIT_LIST) == NIL_WORD &&
	    peek(FREE_LIST) == buf(BUF_A) && peek(BUF_A - 3) == buf(BUF_B) &&
	    peek(CSR) == 0220 && !lm_chaos_request(&vm));
}

/* Example 3: an ANS of 13 (decimal) words into the free list's head. */
LM_TEST(dev_chaos_example_3_receive_an_answer)
{
	static const uint16_t ans[13] = {02400, 4, 03050, 02207, 03060, 0, 0,
	    0, 0111020, 0121575, 03050, 03060, 0};
	static const uint32_t data[7] = {
		4u << 16 | 02400u, 02207u << 16 | 03050u, 0u << 16 | 03060u, 0,
		0121575u << 16 | 0111020u, 03060u << 16 | 03050u, 0};

	setup();
	thread(FREE_LIST, BUF_B, NIL_WORD, 0);
	thread(FREE_LIST, BUF_A, buf(BUF_B), 0);
	poke(BUF_A + 7, 0xffffffffu);
	reset_and_enable();
	LM_CHECK(lm_chaos_service(&vm, &in) && peek(CSR) == 0220);
	LM_CHECK(lm_chaos_receive(&vm, &in, ans, 13) == LM_DELIVERY_DONE);
	LM_CHECK(peek(CSR) == 0100220 && peek(BIT_COUNT) == 0317 &&
	    lm_chaos_request(&vm));
	LM_CHECK(lm_chaos_service(&vm, &in));
	LM_CHECK(peek(BUF_A - 4) == 01200100220u &&
	    peek(BUF_A - 6) == 01200000320u && peek(BUF_A - 2) == 01200000015u &&
	    peek(BUF_A - 5) == 01200100220u);
	for (uint32_t k = 0; k < 7; k++)
		LM_CHECK(peek(BUF_A + 1 + k) == data[k]);
	LM_CHECK(peek(RECEIVE_LIST) == buf(BUF_A) && peek(BUF_A - 3) == NIL_WORD &&
	    peek(FREE_LIST) == buf(BUF_B));
	LM_CHECK(peek(CSR) == 0220 && !lm_chaos_request(&vm) &&
	    !vm.state.sb_request);
}

LM_TEST(dev_chaos_received_packet_waits_while_the_free_list_is_nil)
{
	setup();
	reset_and_enable();
	LM_CHECK(lm_chaos_service(&vm, &in) && peek(CSR) == 0200);
	LM_CHECK(lm_chaos_receive(&vm, &in, (const uint16_t[]){1}, 1) ==
	    LM_DELIVERY_DONE);
	/* Receive interrupts are off: no request until a buffer is free. */
	LM_CHECK(!lm_chaos_request(&vm));
	thread(FREE_LIST, BUF_A, NIL_WORD, 0);
	poke(CSR, 020);
	LM_CHECK(lm_chaos_request(&vm) && lm_chaos_service(&vm, &in));
	LM_CHECK(peek(RECEIVE_LIST) == buf(BUF_A) && peek(BUF_A + 1) == 1 &&
	    peek(CSR) == 0200);
}

/*
 * The service reads n words whatever the guest read before it: a word
 * already read makes its last read run past the packet, which stops.
 */
LM_TEST(dev_chaos_service_reads_n_words_and_stops_past_the_packet)
{
	setup();
	thread(FREE_LIST, BUF_A, NIL_WORD, 0);
	poke(CSR, 020);
	LM_CHECK(lm_chaos_receive(&vm, &in, (const uint16_t[]){1, 2}, 2) ==
	    LM_DELIVERY_DONE && peek(READ_BUF) == 1);
	LM_CHECK(!lm_chaos_service(&vm, &in) &&
	    vm.state.stop.reason == LM_STOP_UNIMPLEMENTED &&
	    strstr(vm.state.stop.what, "read-buffer") != NULL);
}

/* Receive step 8: a received packet ends the service before transmit. */
LM_TEST(dev_chaos_received_packet_goes_to_the_exit_with_a_transmission_waiting)
{
	setup();
	thread(FREE_LIST, BUF_A, NIL_WORD, 0);
	thread(TRANSMIT_LIST, BUF_B, NIL_WORD, 1);
	poke(CSR, 060);
	LM_CHECK(lm_chaos_receive(&vm, &in, (const uint16_t[]){1}, 1) ==
	    LM_DELIVERY_DONE);
	LM_CHECK(lm_chaos_service(&vm, &in));
	LM_CHECK(peek(RECEIVE_LIST) == buf(BUF_A) && vm.a_memory[A_RETRY] == 0 &&
	    peek(CSR) == 0240 && lm_chaos_request(&vm));
	/* The next service starts the transmission. */
	LM_CHECK(lm_chaos_service(&vm, &in) && vm.a_memory[A_RETRY] == 3);
}

/* Receive step 1: with no free buffer the service goes on to transmit. */
LM_TEST(dev_chaos_packet_without_a_free_buffer_falls_through_to_transmit)
{
	setup();
	thread(TRANSMIT_LIST, BUF_B, NIL_WORD, 1);
	poke(CSR, 060);
	LM_CHECK(lm_chaos_receive(&vm, &in, (const uint16_t[]){1}, 1) ==
	    LM_DELIVERY_DONE);
	LM_CHECK(lm_chaos_service(&vm, &in));
	LM_CHECK(vm.a_memory[A_RETRY] == 3 && peek(RECEIVE_LIST) == NIL_WORD &&
	    peek(CSR) == 0100240);
}

LM_TEST(dev_chaos_service_requests_a_break_when_the_chaos_source_is_enabled)
{
	setup();
	thread(FREE_LIST, BUF_A, NIL_WORD, 0);
	poke(CSR, 020);
	vm.a_memory[M_SBS] = 4;
	LM_CHECK(lm_chaos_receive(&vm, &in, (const uint16_t[]){1}, 1) ==
	    LM_DELIVERY_DONE);
	LM_CHECK(lm_chaos_service(&vm, &in) && vm.state.sb_request);
}

/*
 * A packet pushed on the transmit list between a start and its
 * completion is moved to the free list unsent, and the earlier packet is
 * started again: System 100's behaviour, reproduced by following the lists.
 */
LM_TEST(dev_chaos_packet_queued_during_a_transmission_is_freed_unsent)
{
	setup();
	reset_and_enable();
	thread(TRANSMIT_LIST, BUF_A, NIL_WORD, 1);
	LM_CHECK(lm_chaos_service(&vm, &in) && vm.a_memory[A_RETRY] == 3);
	thread(TRANSMIT_LIST, BUF_B, buf(BUF_A), 1);
	LM_CHECK(lm_chaos_service(&vm, &in));
	LM_CHECK(peek(FREE_LIST) == buf(BUF_B) && peek(BUF_B - 3) == NIL_WORD &&
	    peek(TRANSMIT_LIST) == buf(BUF_A) && vm.a_memory[A_RETRY] == 3 &&
	    peek(CSR) == 0260);
}

LM_TEST(dev_chaos_transmit_of_0_to_253_halfwords_starts_and_254_stops)
{
	setup();
	reset_and_enable();
	thread(TRANSMIT_LIST, BUF_A, NIL_WORD, 0);
	LM_CHECK(lm_chaos_service(&vm, &in) && vm.a_memory[A_RETRY] == 3);
	LM_CHECK(lm_chaos_service(&vm, &in) && vm.a_memory[A_RETRY] == 0);
	thread(TRANSMIT_LIST, BUF_A, NIL_WORD, 253);
	LM_CHECK(lm_chaos_service(&vm, &in) && vm.a_memory[A_RETRY] == 3);
	LM_CHECK(lm_chaos_service(&vm, &in) && vm.a_memory[A_RETRY] == 0);
	thread(TRANSMIT_LIST, BUF_A, NIL_WORD, 254);
	LM_CHECK(!lm_chaos_service(&vm, &in) &&
	    vm.state.stop.reason == LM_STOP_UNIMPLEMENTED &&
	    vm.state.stop.address == BUF_A &&
	    vm.state.stop.noperands == 1 &&
	    vm.state.stop.operands[0] == fix(254));
}

LM_TEST(dev_chaos_service_stops_on_a_buffer_in_a_window_or_on_disk)
{
	setup();
	reset_and_enable();
	poke(TRANSMIT_LIST, buf(CSR));
	LM_CHECK(!lm_chaos_service(&vm, &in) &&
	    vm.state.stop.reason == LM_STOP_FAULT &&
	    vm.state.stop.address == CSR - 2);
	LM_CHECK(peek(CSR) == 0260);
	/* A page the table does not hold would be read from disk. */
	poke(TRANSMIT_LIST, buf(0400010));
	LM_CHECK(!lm_chaos_service(&vm, &in) &&
	    vm.state.stop.reason == LM_STOP_FAULT &&
	    vm.state.stop.address == 0400006 &&
	    strstr(vm.state.stop.what, "disk transfer") != NULL);
}

LM_TEST(dev_chaos_abort_words_outside_0_and_3_stop_the_service_and_wakeup)
{
	setup();
	reset_and_enable();
	LM_CHECK(lm_chaos_a_memory_valid(vm.a_memory));
	vm.a_memory[A_ABORT] = 1;
	LM_CHECK(!lm_chaos_a_memory_valid(vm.a_memory));
	LM_CHECK(!lm_chaos_service(&vm, &in) &&
	    vm.state.stop.reason == LM_STOP_UNIMPLEMENTED);
	vm.a_memory[A_ABORT] = 0;
	vm.a_memory[A_RETRY] = 2;
	LM_CHECK(!lm_chaos_a_memory_valid(vm.a_memory));
	LM_CHECK(run_misc(M_CHAOS_WAKEUP, D_IGNORE) == LM_STOP_UNIMPLEMENTED);
	vm.a_memory[A_RETRY] = 3;
	LM_CHECK(lm_chaos_a_memory_valid(vm.a_memory));
}

/* --- %CHAOS-WAKEUP (13.5) -------------------------------------------------- */

LM_TEST(dev_chaos_wakeup_sets_the_enables_from_the_lists_and_pushes_nil)
{
	setup();
	poke(CSR, 020000);
	vm.state.next_tick = 0;  /* the service runs without deterministic time */
	LM_CHECK(run_misc(M_CHAOS_WAKEUP, D_PDL) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.sp == SP + 1 &&
	    typed_pointer(peek(SP + 1)) == NIL_WORD && vm.state.t == NIL_WORD &&
	    peek(CSR) == 0200);
	thread(FREE_LIST, BUF_A, NIL_WORD, 0);
	LM_CHECK(run_misc(M_CHAOS_WAKEUP, D_IGNORE) == LM_STOP_BUDGET &&
	    peek(CSR) == 0220);
	thread(TRANSMIT_LIST, BUF_B, NIL_WORD, 1);
	LM_CHECK(run_misc(M_CHAOS_WAKEUP, D_IGNORE) == LM_STOP_BUDGET &&
	    vm.a_memory[A_RETRY] == 3 && peek(CSR) == 0260);
}

LM_TEST(dev_chaos_wakeup_without_a_device_record_stops)
{
	setup_loaded();
	LM_CHECK(run_misc(M_CHAOS_WAKEUP, D_IGNORE) == LM_STOP_UNIMPLEMENTED &&
	    strstr(vm.state.stop.what, "device record") != NULL);
}

/* --- The run loop (section 4, 13.4) ---------------------------------------- */

static const uint16_t packet[3] = {1, 2, 3};
static uint64_t event_count;

static bool
chaos_source(void *ctx, uint64_t index, lm_event_t *ev)
{
	(void)ctx;
	*ev = (lm_event_t){.count = 1, .kind = LM_EVENT_CHAOS,
	    .words = packet, .nwords = 3};
	return index < event_count;
}

static const lm_events_t packets = {.next = chaos_source};

/*
 * A packet due at a boundary is delivered and serviced there; the second,
 * due at the same boundary, waits for the buffer and is serviced at the
 * next. A run resumed at a boundary services nothing there.
 */
LM_TEST(dev_chaos_run_loop_delivers_and_services_once_per_boundary)
{
	setup();
	thread(FREE_LIST, BUF_B, NIL_WORD, 0);
	thread(FREE_LIST, BUF_A, buf(BUF_B), 0);
	poke(CSR, 020);
	event_count = 2;
	vm.events = &packets;
	LM_CHECK(run_misc(M_CHAOS_WAKEUP, D_IGNORE) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.events_delivered == 1 &&
	    peek(RECEIVE_LIST) == buf(BUF_A) && peek(BUF_A + 1) == (2u << 16 | 1u) &&
	    peek(FREE_LIST) == buf(BUF_B) && peek(CSR) == 0220);
	/* The second waited at boundary 1; boundary 2 takes and services it. */
	LM_CHECK(run_misc(M_CHAOS_WAKEUP, D_IGNORE) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.events_delivered == 2 &&
	    peek(RECEIVE_LIST) == buf(BUF_B) && peek(FREE_LIST) == NIL_WORD &&
	    peek(CSR) == 0200);
	/*
	 * Resumed at a boundary where the request holds: no service there.
	 * MISC 500 has no handler, so the run stops before the next boundary.
	 */
	thread(TRANSMIT_LIST, BUF_C, NIL_WORD, 1);
	poke(CSR, 040);
	LM_CHECK(lm_chaos_request(&vm));
	LM_CHECK(run_misc(500, D_IGNORE) == LM_STOP_UNIMPLEMENTED &&
	    vm.a_memory[A_RETRY] == 0 && peek(TRANSMIT_LIST) == buf(BUF_C));
	LM_CHECK(run_misc(M_CHAOS_WAKEUP, D_IGNORE) == LM_STOP_BUDGET &&
	    vm.a_memory[A_RETRY] == 3);
}

/* An event no device takes, due behind a delivered packet, stops there. */
static bool
mixed_source(void *ctx, uint64_t index, lm_event_t *ev)
{
	(void)ctx;
	*ev = index == 0 ? (lm_event_t){.count = 1, .kind = LM_EVENT_CHAOS,
	    .words = packet, .nwords = 3} :
	    (lm_event_t){.count = 1, .kind = LM_EVENT_OTHER, .what = "other"};
	return index < 2;
}

static const lm_events_t mixed = {.next = mixed_source};

LM_TEST(dev_chaos_run_loop_continues_past_a_packet_to_the_next_due_event)
{
	setup();
	vm.events = &mixed;
	LM_CHECK(run_misc(M_CHAOS_WAKEUP, D_IGNORE) == LM_STOP_UNIMPLEMENTED &&
	    vm.state.events_delivered == 1 && peek(CSR) == 0100200 &&
	    strcmp(vm.state.stop.what, "other") == 0);
}

/* Mixed sources: each yields kinds[index], all due at boundary 1. */
static const lm_event_kind_t *kinds;
static uint64_t kind_count;

static bool
kind_source(void *ctx, uint64_t index, lm_event_t *ev)
{
	(void)ctx;
	if (index >= kind_count)
		return false;
	*ev = (lm_event_t){.count = 1, .kind = kinds[index], .code = 015,
	    .words = packet, .nwords = 3};
	return true;
}

static const lm_events_t kind_events = {.next = kind_source};

/* The keyboard channel of section 3.1, its buffer at 200-400. */
static void
keyboard_channel(void)
{
	LM_CHECK(test_pht_map(2, 8, LM_XLATE_READ_WRITE, 0));
	poke(0400 + 10, 01000);
	poke(01000 + 1, 0);
	poke(01000 + 2, 0260);
	poke(01000 + 3, 077772045);
	poke(01000 + 4, 040);
	poke(01000 + 5, 077772040);
	poke(01000 + 6, 0200);
	poke(01000 + 7, 0400);
	poke(01000 + 8, 0200);
	poke(01000 + 9, 0200);
	poke(UB(0764112), 4);
}

static uint64_t
delivered_at_boundary_1(const lm_event_kind_t *k, uint64_t n)
{
	setup();
	keyboard_channel();
	kinds = k;
	kind_count = n;
	vm.events = &kind_events;
	LM_CHECK(run_misc(M_CHAOS_WAKEUP, D_IGNORE) == LM_STOP_BUDGET);
	return vm.state.events_delivered;
}

/*
 * Section 4: a packet and a key are both delivered at one boundary in
 * either order; a second key, or a packet behind a full receive buffer,
 * ends the delivery, and later events wait.
 */
LM_TEST(dev_chaos_run_loop_delivers_a_key_and_a_packet_at_one_boundary)
{
	static const lm_event_kind_t chaos_key_key[] = {LM_EVENT_CHAOS,
	    LM_EVENT_KEY, LM_EVENT_KEY};
	static const lm_event_kind_t key_chaos_chaos[] = {LM_EVENT_KEY,
	    LM_EVENT_CHAOS, LM_EVENT_CHAOS};

	LM_CHECK(delivered_at_boundary_1(chaos_key_key, 3) == 2 &&
	    peek(0200) == 015 && (peek(CSR) & 0100000) != 0);
	LM_CHECK(delivered_at_boundary_1(key_chaos_chaos, 3) == 2 &&
	    peek(0200) == 015 && (peek(CSR) & 0100000) != 0);
}

/* A key that waits holds back a packet due behind it. */
LM_TEST(dev_chaos_run_loop_packet_waits_behind_a_waiting_key)
{
	static const lm_event_kind_t key_chaos[] = {LM_EVENT_KEY,
	    LM_EVENT_CHAOS};

	setup();
	kinds = key_chaos;
	kind_count = 2;
	vm.events = &kind_events;
	/* No keyboard channel: the key waits. */
	LM_CHECK(run_misc(M_CHAOS_WAKEUP, D_IGNORE) == LM_STOP_BUDGET &&
	    vm.state.events_delivered == 0 && peek(CSR) == 0200);
}
