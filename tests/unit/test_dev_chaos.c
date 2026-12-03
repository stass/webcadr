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

#include "lm/devices.h"
#include "lm/fef_layout.h"
#include "lm/interp.h"
#include "lm/interp_layout.h"
#include "lm_test.h"
#include "test_pht.h"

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

/* --- The `chaos` event (13.6) ---------------------------------------------- */

/* --- The interrupt service (13.4) and the worked examples (13.7) ----------- */

/* --- %CHAOS-WAKEUP (13.5) -------------------------------------------------- */

/* --- The run loop (section 4, 13.4) ---------------------------------------- */

