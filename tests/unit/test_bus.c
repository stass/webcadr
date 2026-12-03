/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The bus rows %XBUS-READ, %XBUS-WRITE, %UNIBUS-READ and %UNIBUS-WRITE
 * (docs/instruction-contract.md sections 21.2 and 21.4) on the device
 * models of docs/device-contract.md, powered on. The tests named after a
 * worked example (21.13) check it.
 *
 * Memory: test_numbers.c's frame (ap = 700000, sp = 700010) and
 * allocator tables, so an X-bus word outside the fixnum range is consed
 * as a bignum in region 055 at 4000000; bignum operands are built at
 * 3000000. NIL is SYMBOL 400000, T SYMBOL 400005. Numbers octal.
 */

#include <stddef.h>
#include <string.h>

#include "lm/a_memory.h"
#include "lm/devices.h"
#include "lm/fef_layout.h"
#include "lm/interp.h"
#include "lm_test.h"
#include "test_pht.h"

#include "../../src/core/interp_internal.h"

#define FRAMES 64u

#define FEF_AT    0200000u
#define FEF_WORDS 040u
#define CODE_PC   060u
#define AP        0700000u
#define SP        0700010u
#define OPS       03000000u /* where bignum operands are built */
#define NUM       04000000u /* where numbers are consed */
#define XPDL      0132400u  /* the extra PDL region */

#define XBUS     0177000000u
#define UNIBUS   0177400000u
#define UB(addr) (UNIBUS + (addr) / 2u)
#define TV_CONTROL 0377760u
#define IOB_CSR    0764112u
#define CLOCK_LOW  0764120u

#define NIL_WORD   lm_q_make(0, LM_DTP_SYMBOL, 0400000u)
#define T_WORD     lm_q_make(0, LM_DTP_SYMBOL, 0400005u)
#define T_AT_START fix(1)
#define SYM        lm_q_make(0, LM_DTP_SYMBOL, 0400000u)

enum { D_IGNORE, D_PDL };
enum { M_XBUS_READ = 415, M_XBUS_WRITE = 416, M_UNIBUS_READ = 365,
    M_UNIBUS_WRITE = 366 };
enum { CONS_AREA = 040, NUM_AREA = 056, EXTRA = 024 };

static lm_t vm;
static uint32_t next_frame;

static lm_q_t
fix(int64_t n)
{
	return lm_q_make(0, LM_DTP_FIX, (uint32_t)n & LM_Q_POINTER_MASK);
}

static lm_q_t
next(lm_q_t q)
{
	return lm_q_with_cdr_code(q, LM_CDR_NEXT);
}

static lm_q_t
ext(uint32_t p)
{
	return lm_q_make(0, LM_DTP_EXTENDED_NUMBER, p);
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
same(const char *a, const char *b)
{
	return a != NULL && b != NULL && strcmp(a, b) == 0;
}

static lm_q_t
big_header(bool neg, uint32_t n)
{
	return lm_q_make(0, LM_DTP_HEADER,
	    (LM_HEADER_TYPE_BIGNUM << LM_HEADER_TYPE_FIELD_POS) |
	    (neg ? 1u << 18 : 0) | n);
}

/* The bignum with digits d[0..n-1] (least significant first) at va. */
static lm_q_t
big_at(lm_vaddr_t va, bool neg, uint32_t n, const uint32_t *d)
{
	poke(va, big_header(neg, n));
	for (uint32_t i = 0; i < n; i++)
		poke(va + 1 + i, d[i]);
	return ext(va);
}

static void
map(uint32_t page, uint32_t flags)
{
	LM_CHECK(test_pht_map(page, next_frame++, LM_XLATE_READ_WRITE, flags));
}

static lm_q_t
bits(uint32_t space, uint32_t rep, bool extra_pdl)
{
	return fix((space << LM_REGION_SPACE_TYPE_POS) |
	    (rep << LM_REGION_REPRESENTATION_TYPE_POS) |
	    (1u << LM_REGION_OLDSPACE_META_BIT_POS) |
	    (extra_pdl ? 0 : 1u << LM_REGION_EXTRA_PDL_META_BIT_POS));
}

static void
region(uint32_t r, uint32_t origin, uint32_t length, lm_q_t b, uint32_t fp,
    lm_q_t thread)
{
	poke(LM_AREA_ORIGIN_REGION_ORIGIN + r, fix(origin));
	poke(LM_AREA_ORIGIN_REGION_LENGTH + r, fix(length));
	poke(LM_AREA_ORIGIN_REGION_BITS + r, b);
	poke(LM_AREA_ORIGIN_REGION_FREE_POINTER + r, fix(fp));
	poke(LM_AREA_ORIGIN_REGION_LIST_THREAD + r, thread);
}

static void
setup(void)
{
	static const uint32_t pages[] = {
		0400, LM_AREA_ORIGIN_REGION_ORIGIN, LM_AREA_ORIGIN_REGION_LENGTH,
		LM_AREA_ORIGIN_REGION_BITS, LM_AREA_ORIGIN_REGION_FREE_POINTER,
		LM_AREA_ORIGIN_ADDRESS_SPACE_MAP,
		LM_AREA_ORIGIN_REGION_GC_POINTER,
		LM_AREA_ORIGIN_REGION_LIST_THREAD,
		LM_AREA_ORIGIN_AREA_REGION_LIST, LM_AREA_ORIGIN_AREA_REGION_BITS,
		LM_AREA_ORIGIN_AREA_REGION_SIZE,
		LM_AREA_ORIGIN_AREA_MAXIMUM_SIZE, FEF_AT, AP - 0400, AP, OPS,
		NUM, 04746400, 01100000,
	};

	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(test_pht_declare(FRAMES - 1));
	next_frame = 0;
	for (size_t i = 0; i < sizeof(pages) / sizeof(pages[0]); i++)
		map(pages[i] >> LM_PAGE_BITS, 0);
	map(XPDL >> LM_PAGE_BITS, LM_XLATE_EXTRA_PDL);

	poke(FEF_AT + LM_FEFHI_IPC, lm_q_make(0, LM_DTP_HEADER,
	    (LM_HEADER_TYPE_FEF << LM_HEADER_TYPE_FIELD_POS) |
	    LM_FEFH_NO_ADL_MASK | (CODE_PC << LM_FEF_START_PC_POS)));
	poke(FEF_AT + LM_FEFHI_STORAGE_LENGTH, fix(FEF_WORDS));
	poke(FEF_AT + LM_FEFHI_FCTN_NAME, NIL_WORD);
	poke(FEF_AT + LM_FEFHI_FAST_ARG_OPT, fix(0));
	poke(FEF_AT + LM_FEFHI_SV_BITMAP, fix(0));
	poke(FEF_AT + LM_FEFHI_MISC, fix(0));
	poke(FEF_AT + FEF_WORDS - 1, 0xffffffffu);
	poke(AP - 1, fix(3));
	poke(AP, lm_q_make(0, LM_DTP_FEF_POINTER, FEF_AT));

	poke(LM_AREA_ORIGIN_AREA_REGION_LIST + EXTRA, fix(EXTRA));
	region(EXTRA, XPDL, 045400, bits(LM_REGION_SPACE_EXTRA_PDL, 1, true),
	    037234, fix(LM_Q_BOXED_SIGN_BIT_MASK | EXTRA));
	poke(LM_AREA_ORIGIN_AREA_REGION_LIST + NUM_AREA, fix(055));
	region(055, NUM, 0400000, bits(LM_REGION_SPACE_NEW, 1, false), 0,
	    fix(056));
	region(056, 04740000, 01000000, bits(LM_REGION_SPACE_COPY, 1, false),
	    06455, fix(LM_Q_BOXED_SIGN_BIT_MASK | NUM_AREA));
	poke(LM_AREA_ORIGIN_ADDRESS_SPACE_MAP + 020, 055);
	poke(LM_AREA_ORIGIN_ADDRESS_SPACE_MAP + 031, 056u << 24);

	vm = (lm_t){
		.state = {
			.fef = lm_q_make(0, LM_DTP_FEF_POINTER, FEF_AT),
			.pc = CODE_PC, .ap = AP, .ipmark = AP, .sp = SP,
			.t = T_AT_START, .vtime = 01000, .next_tick = 16667u,
		},
		.pdl_origin = AP - 0100, .pdl_limit = AP + 0377,
		.special_pdl_origin = 1, .special_pdl_limit = 1, .special_pdl_end = 1,
		.localp_known = true, .nil_known = true, .nil = NIL_WORD,
		.true_known = true, .true_value = T_WORD, .band = "LOD9",
	};
	vm.a_memory[042] = fix(CONS_AREA);
	vm.a_memory[043] = fix(NUM_AREA);  /* A-NUM-CNSADF */
	vm.a_memory[064] = T_WORD;
	vm.a_memory[0133] = fix(NUM_AREA);
	vm.a_memory[LM_A_MEM_LOWEST_DIRECT_VIRTUAL_ADDRESS] = fix(077000000);
	LM_CHECK(lm_a_memory_attach(&vm) == LM_MEM_OK);
	LM_CHECK(lm_devices_attach(&vm) == LM_MEM_OK);
	lm_devices_power_on();
}

static uint16_t
misc(unsigned number, unsigned dest)
{
	return (uint16_t)((dest << 14) | ((number >> 9) << 13) | (13u << 9) |
	    (number & 0777u));
}

/* Runs one misc instruction on n operands, the last at sp, CDR-NEXT. */
static lm_run_t
run(unsigned number, unsigned dest, const lm_q_t *args, size_t n)
{
	for (size_t i = 0; i < n; i++)
		poke(SP - (lm_vaddr_t)(n - 1 - i), next(args[i]));
	vm.state.pc = CODE_PC;
	vm.state.icount = 0;
	vm.state.sp = SP;
	vm.state.t = T_AT_START;
	poke(FEF_AT + CODE_PC / 2, misc(number, dest));
	return lm_run(&vm, 1);
}

/* Virtual time v, the next 60 Hz tick a tick's period away. */
static void
clock_at(uint64_t v)
{
	vm.state.vtime = v;
	vm.state.next_tick = v + 16667u;
}

static lm_run_t
run1(unsigned number, unsigned dest, lm_q_t arg)
{
	return run(number, dest, &arg, 1);
}

static bool
completed(void)
{
	return vm.state.icount == 1 && vm.state.pc == CODE_PC + 1 &&
	    vm.state.stop.reason == LM_STOP_BUDGET;
}

static bool
trapped(const char *name)
{
	const lm_stop_t *s = &vm.state.stop;

	return s->reason == LM_STOP_UNIMPLEMENTED && same(s->trap, name) &&
	    vm.state.icount == 0 && vm.state.pc == CODE_PC + 1;
}

/* A stop, not a trap, with sp, t and the word at sp as at the start. */
static bool
stopped_at_start(lm_run_t reason, lm_q_t top)
{
	const lm_stop_t *s = &vm.state.stop;

	return s->reason == reason && s->trap == NULL && vm.state.icount == 0 &&
	    vm.state.sp == SP && vm.state.t == T_AT_START &&
	    peek(SP) == next(top);
}

/* --- %XBUS-READ and %UNIBUS-READ ------------------------------------------- */

/* 21.13: offset 377760 is the TV control register, its bits 0-3. */
LM_TEST(bus_xbus_read_of_the_tv_control_register_as_the_worked_example)
{
	setup();
	poke(XBUS + TV_CONTROL, 5);
	LM_CHECK(run1(M_XBUS_READ, D_PDL, fix(TV_CONTROL)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP);
	LM_CHECK(vm.state.t == fix(5) && peek(SP) == next(fix(5)));
	/* TRAP-UNLESS-FIXNUM passes a character too (13.3). */
	LM_CHECK(run1(M_XBUS_READ, D_IGNORE,
	    lm_q_make(0, LM_DTP_CHARACTER, TV_CONTROL)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == fix(5) && vm.state.sp == SP - 1);
}

/*
 * 21.13: a TV word as a 32-bit integer: -1 is a fixnum, 2^24 the
 * one-digit bignum, -2^31 the two-digit one (numbers contract 5.7).
 */
LM_TEST(bus_xbus_read_gives_a_fixnum_or_the_overflow_bignum)
{
	setup();
	poke(XBUS, 0xffffffffu);
	poke(XBUS + 1, 0x01000000u);
	poke(XBUS + 2, 0x80000000u);
	poke(XBUS + 3, 0x00ffffffu);
	LM_CHECK(run1(M_XBUS_READ, D_IGNORE, fix(0)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == fix(-1));
	LM_CHECK(lm_q_pointer(vm.state.t) == 0177777777u);
	LM_CHECK(run1(M_XBUS_READ, D_IGNORE, fix(3)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == fix(0x00ffffff));

	LM_CHECK(run1(M_XBUS_READ, D_PDL, fix(1)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == ext(NUM) && vm.state.sp == SP);
	LM_CHECK(peek(NUM) == big_header(false, 1));
	LM_CHECK(peek(NUM + 1) == 0x01000000u);
	LM_CHECK(peek(SP) == next(ext(NUM)));

	LM_CHECK(run1(M_XBUS_READ, D_IGNORE, fix(2)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == ext(NUM + 2));
	LM_CHECK(peek(NUM + 2) == big_header(true, 2));
	LM_CHECK(peek(NUM + 3) == 0 && peek(NUM + 4) == 1);
}

/* 21.4 step 2: an offset whose sum passes 25 bits stops; so does -1. */
LM_TEST(bus_xbus_read_out_of_the_window_stops_as_at_the_start)
{
	setup();
	LM_CHECK(run1(M_XBUS_READ, D_PDL, fix(01000000)) == LM_STOP_FAULT);
	LM_CHECK(stopped_at_start(LM_STOP_FAULT, fix(01000000)));
	LM_CHECK(run1(M_XBUS_READ, D_PDL, fix(-1)) == LM_STOP_FAULT);
	LM_CHECK(stopped_at_start(LM_STOP_FAULT, fix(-1)));
	/* An offset in the Unibus half reaches the Unibus window. */
	clock_at(0x123456789ull);
	LM_CHECK(run1(M_XBUS_READ, D_IGNORE,
	    fix(0400000 + CLOCK_LOW / 2)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == fix(0x6789));
}

/* 21.10: an unlisted register stops LM_MEM_DEVICE_ERROR, nothing popped. */
LM_TEST(bus_read_of_an_unlisted_register_stops_as_at_the_start)
{
	setup();
	LM_CHECK(run1(M_XBUS_READ, D_PDL, fix(0377761)) != LM_STOP_BUDGET);
	LM_CHECK(stopped_at_start(vm.state.stop.reason, fix(0377761)));
	LM_CHECK(vm.state.stop.has_mem &&
	    vm.state.stop.mem.status == LM_MEM_DEVICE_ERROR);
	LM_CHECK(run1(M_UNIBUS_READ, D_PDL, fix(IOB_CSR)) != LM_STOP_BUDGET);
	LM_CHECK(stopped_at_start(vm.state.stop.reason, fix(IOB_CSR)));
	LM_CHECK(vm.state.stop.mem.status == LM_MEM_DEVICE_ERROR);
}

/*
 * 21.10: a stop entering the overflow bignum (here NIL and T unknown),
 * after the argument is popped, rewinds to the start.
 */
LM_TEST(bus_xbus_read_stop_in_the_overflow_bignum_rewinds)
{
	setup();
	poke(XBUS, 0x01000000u);
	vm.nil_known = false;
	LM_CHECK(run1(M_XBUS_READ, D_PDL, fix(0)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start(LM_STOP_UNIMPLEMENTED, fix(0)));
	LM_CHECK(peek(NUM) == 0);
}

/* 21.4: traps 51 and 56 on a non-fixnum, nothing popped. */
LM_TEST(bus_reads_trap_a_non_fixnum_with_nothing_popped)
{
	setup();
	LM_CHECK(run1(M_XBUS_READ, D_IGNORE, SYM) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("51 ARGTYP FIXNUM PP 0") && vm.state.sp == SP);
	LM_CHECK(vm.state.stop.address == SYM);
	LM_CHECK(run1(M_UNIBUS_READ, D_IGNORE, ext(OPS)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("56 ARGTYP FIXNUM PP 0") && vm.state.sp == SP);
}

/*
 * 21.13: %UNIBUS-READ 764120, the microsecond clock's low half: bits
 * 1-17 of the byte address, so 764121 reads the same register.
 */
LM_TEST(bus_unibus_read_of_the_clock_as_the_worked_example)
{
	setup();
	clock_at(0x123456789ull);
	LM_CHECK(run1(M_UNIBUS_READ, D_PDL, fix(CLOCK_LOW)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == fix(0x6789));
	LM_CHECK(peek(SP) == next(fix(0x6789)));
	clock_at(0x123450000ull);
	LM_CHECK(run1(M_UNIBUS_READ, D_IGNORE, fix(CLOCK_LOW + 1)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == fix(0));
	/* The sign and the high bits of the word are ignored. */
	clock_at(0x123450007ull);
	LM_CHECK(run1(M_UNIBUS_READ, D_IGNORE,
	    lm_q_make(LM_CDR_NIL, LM_DTP_FIX, 01000000u | CLOCK_LOW)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == fix(7));
}

/* --- %XBUS-WRITE ------------------------------------------------------------- */

/* 21.13: %XBUS-WRITE 0, FIX -1; t is the offset plus 177000000. */
LM_TEST(bus_xbus_write_of_a_fixnum_as_the_worked_example)
{
	const lm_q_t args[] = {fix(0), fix(-1)};

	setup();
	LM_CHECK(run(M_XBUS_WRITE, D_IGNORE, args, 2) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP - 2);
	LM_CHECK(peek(XBUS) == 0xffffffffu);
	LM_CHECK(vm.state.t == next(fix(0177000000)));

	LM_CHECK(run(M_XBUS_WRITE, D_PDL, args, 2) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP - 1);
	LM_CHECK(peek(SP - 1) == next(fix(0177000000)));
}

/* 21.2: a bignum's low 32 bits, negated for a negative one. */
LM_TEST(bus_xbus_write_of_a_bignum_writes_its_low_32_bits)
{
	static const uint32_t one[] = {0x01000000u};
	static const uint32_t two[] = {0, 1};
	static const uint32_t five[] = {5};
	static const uint32_t wide[] = {0x7ffffffeu, 0x7ffffffeu, 3};
	const lm_q_t a1[] = {fix(1), ext(OPS)};
	const lm_q_t a2[] = {fix(2), ext(OPS + 010)};
	const lm_q_t a3[] = {fix(3), ext(OPS + 020)};
	const lm_q_t a4[] = {fix(4), ext(OPS + 030)};

	setup();
	big_at(OPS, false, 1, one);
	big_at(OPS + 010, false, 2, two);
	big_at(OPS + 020, true, 1, five);
	big_at(OPS + 030, false, 3, wide);
	LM_CHECK(run(M_XBUS_WRITE, D_IGNORE, a1, 2) == LM_STOP_BUDGET);
	LM_CHECK(completed() && peek(XBUS + 1) == 0x01000000u);
	LM_CHECK(run(M_XBUS_WRITE, D_IGNORE, a2, 2) == LM_STOP_BUDGET);
	LM_CHECK(completed() && peek(XBUS + 2) == 0x80000000u);
	LM_CHECK(run(M_XBUS_WRITE, D_IGNORE, a3, 2) == LM_STOP_BUDGET);
	LM_CHECK(completed() && peek(XBUS + 3) == 0xfffffffbu);
	/* Only bit 0 of the second digit is taken. */
	LM_CHECK(run(M_XBUS_WRITE, D_IGNORE, a4, 2) == LM_STOP_BUDGET);
	LM_CHECK(completed() && peek(XBUS + 4) == 0x7ffffffeu);
}

/* 21.4: the word's traps pop it; the offset's trap 101 follows. */
LM_TEST(bus_xbus_write_traps_on_the_word_then_the_offset)
{
	const lm_q_t sym_word[] = {fix(0), SYM};
	const lm_q_t flonum[] = {fix(0), ext(OPS)};
	const lm_q_t sym_offset[] = {SYM, fix(7)};

	setup();
	poke(OPS, lm_q_make(0, LM_DTP_HEADER,
	    LM_HEADER_TYPE_FLONUM << LM_HEADER_TYPE_FIELD_POS));
	LM_CHECK(run(M_XBUS_WRITE, D_IGNORE, sym_word, 2) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("13273 ARGTYP (FIXNUM BIGNUM) M-I NIL"));
	LM_CHECK(vm.state.sp == SP - 1 && vm.state.stop.address == SYM);
	LM_CHECK(run(M_XBUS_WRITE, D_IGNORE, flonum, 2) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("13301 ARGTYP (FIXNUM BIGNUM) M-I NIL"));
	/* 21.9: M-I at 13301 is the transported address L, not the word. */
	LM_CHECK(vm.state.sp == SP - 1 && vm.state.stop.address == OPS);
	LM_CHECK(run(M_XBUS_WRITE, D_IGNORE, sym_offset, 2) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("101 ARGTYP FIXNUM PP 0") && vm.state.sp == SP - 1);
	LM_CHECK(peek(XBUS) == 0);
}

/*
 * 21.4: the offset check is TRAP-UNLESS-FIXNUM, so a character offset
 * passes and t keeps its data type; GET-32-BITS step 1 takes DTP-FIX
 * alone, so a character word traps 13273.
 */
LM_TEST(bus_xbus_write_takes_a_character_offset_but_not_a_character_word)
{
	const lm_q_t ch_offset[] = {lm_q_make(0, LM_DTP_CHARACTER, 0), fix(-1)};
	const lm_q_t ch_word[] = {fix(0), lm_q_make(0, LM_DTP_CHARACTER, 5)};

	setup();
	LM_CHECK(run(M_XBUS_WRITE, D_IGNORE, ch_offset, 2) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP - 2);
	LM_CHECK(peek(XBUS) == 0xffffffffu);
	LM_CHECK(vm.state.t ==
	    next(lm_q_make(0, LM_DTP_CHARACTER, 0177000000)));
	setup();
	LM_CHECK(run(M_XBUS_WRITE, D_IGNORE, ch_word, 2) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("13273 ARGTYP (FIXNUM BIGNUM) M-I NIL"));
	LM_CHECK(peek(XBUS) == 0);
}

/*
 * 21.9: a TRANS-TRAP on the bignum's header read runs 4.1's protocol
 * with the word popped: its two words pushed from the word's slot.
 */
LM_TEST(bus_xbus_write_runs_the_transport_trap_protocol_on_the_header)
{
	const lm_q_t args[] = {fix(0), ext(OPS)};

	setup();
	poke(OPS, lm_q_make(0, LM_DTP_NULL, OPS));
	LM_CHECK(run(M_XBUS_WRITE, D_IGNORE, args, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("TRANS-TRAP") && vm.state.t == T_AT_START);
	LM_CHECK(vm.state.sp == SP + 1 && peek(SP) == fix(OPS));
	LM_CHECK(peek(SP + 1) == fix(LM_DTP_NULL) && peek(XBUS) == 0);
}

/* 21.10: an offset out of the window stops; nothing is written. */
LM_TEST(bus_xbus_write_out_of_the_window_stops_as_at_the_start)
{
	const lm_q_t args[] = {fix(01000000), fix(9)};

	setup();
	LM_CHECK(run(M_XBUS_WRITE, D_IGNORE, args, 2) == LM_STOP_FAULT);
	LM_CHECK(stopped_at_start(LM_STOP_FAULT, fix(9)));
	LM_CHECK(peek(SP - 1) == next(fix(01000000)));
}

/* --- %UNIBUS-WRITE ----------------------------------------------------------- */

/* 21.4: the word written raw at the Unibus word; t := the word. */
LM_TEST(bus_unibus_write_writes_the_register_and_delivers_the_word)
{
	const lm_q_t args[] = {fix(IOB_CSR), fix(5)};
	const lm_q_t refused[] = {fix(IOB_CSR), fix(6)};

	setup();
	LM_CHECK(run(M_UNIBUS_WRITE, D_PDL, args, 2) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP - 1);
	LM_CHECK(vm.state.t == fix(5) && peek(SP - 1) == next(fix(5)));
	/* The IOB CSR refuses 6: a device stop, as at the start. */
	LM_CHECK(run(M_UNIBUS_WRITE, D_PDL, refused, 2) != LM_STOP_BUDGET);
	LM_CHECK(stopped_at_start(vm.state.stop.reason, fix(6)));
	LM_CHECK(vm.state.stop.mem.status == LM_MEM_DEVICE_ERROR);
	LM_CHECK(peek(SP - 1) == next(fix(IOB_CSR)));
}

/* 21.4: trap 106 with nothing popped; trap 110 with the word in t. */
LM_TEST(bus_unibus_write_traps_on_the_word_then_the_address)
{
	const lm_q_t sym_word[] = {fix(IOB_CSR), SYM};
	const lm_q_t sym_address[] = {SYM, fix(5)};

	setup();
	LM_CHECK(run(M_UNIBUS_WRITE, D_IGNORE, sym_word, 2) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("106 ARGTYP FIXNUM PP 1") && vm.state.sp == SP);
	LM_CHECK(vm.state.t == T_AT_START);
	LM_CHECK(run(M_UNIBUS_WRITE, D_IGNORE, sym_address, 2) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("110 ARGTYP FIXNUM PP 0") && vm.state.sp == SP - 1);
	LM_CHECK(vm.state.t == fix(5));
}

/* 21.4: traps 106 and 110 are TRAP-UNLESS-FIXNUM; characters pass. */
LM_TEST(bus_unibus_write_takes_a_character_word_and_address)
{
	const lm_q_t args[] = {lm_q_make(0, LM_DTP_CHARACTER, IOB_CSR),
	    lm_q_make(0, LM_DTP_CHARACTER, 5)};

	setup();
	LM_CHECK(run(M_UNIBUS_WRITE, D_PDL, args, 2) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP - 1);
	LM_CHECK(vm.state.t == lm_q_make(0, LM_DTP_CHARACTER, 5));
	LM_CHECK(peek(SP - 1) == next(lm_q_make(0, LM_DTP_CHARACTER, 5)));
}
