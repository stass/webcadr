/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The TV rows %DRAW-CHAR and %DRAW-RECTANGLE (docs/instruction-contract.md
 * sections 21.6-21.8). The memory image is synthetic; the tests named
 * after a worked example (21.13) check it. Every drawing test compares the
 * whole TV memory against a hand-computed copy, so a word written that
 * should not be is caught too.
 *
 * The frame is test_plist.c's: ap = 5000, sp = 5010, t is FIX 1, NIL is
 * SYMBOL 400000 and T SYMBOL 400005, the running FEF at 200000 with its
 * code from PC 60. The sheet is an instance at 10000 whose instance
 * variable 1 is a rank-2 ART-1B screen array at 10100, displaced to the
 * TV memory with the 768 by 963 screen's length; variable 2 (LPL) is 30
 * (24 decimal) and variable 16 (WIDTH) 1400 (768). The font is an array
 * at 20020 whose leader elements 5-8 are at 20011-20006 and whose data
 * begin at 20021. The key A-TV-CURRENT-SHEET starts as NIL, so the first
 * row loads the sheet.
 */

#include <stddef.h>
#include <string.h>

#include "lm/a_memory.h"
#include "lm/devices.h"
#include "lm/fef_layout.h"
#include "lm/interp.h"
#include "lm/interp_layout.h"
#include "lm/state_layout.h"
#include "lm_test.h"
#include "test_pht.h"

#define FRAMES 8u

#define FEF_AT    0200000u
#define FEF_WORDS 040u
#define CODE_PC   060u
#define AP        05000u
#define SP        05010u

#define SHEET   010000u
#define SCREEN  (SHEET + 0100)
#define FONT    020020u

#define TV        0177000000u
#define TV_END    0177055110u
#define LPL       030u
#define TV_PIXELS (055110u * 32u)

#define NIL_WORD   w(0, LM_DTP_SYMBOL, 0400000u)
#define T_WORD     w(0, LM_DTP_SYMBOL, 0400005u)
#define T_AT_START fix(1)

enum { D_IGNORE };
enum { M_DRAW_CHAR = 448, M_DRAW_RECTANGLE = 449 };
enum { ALU_ANDCA = 2, ALU_SETA = 5, ALU_XOR = 6, ALU_IOR = 7 };

static lm_t vm;
static lm_q_t expect[LM_TV_MEMORY_WORDS];
/* The sheet words of an unloaded cache: the key NIL, the rest zero. */
static lm_q_t unloaded[7];

static lm_q_t
w(uint32_t cdr, uint32_t type, uint32_t pointer)
{
	return lm_q_make(cdr, type, pointer);
}

static lm_q_t
fix(int32_t n)
{
	return w(0, LM_DTP_FIX, (uint32_t)n & LM_Q_POINTER_MASK);
}

static lm_q_t
sheet(void)
{
	return w(0, LM_DTP_INSTANCE, SHEET);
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

/* A screen array header: rank, type and flags, at SCREEN. */
static void
screen_header(unsigned rank, unsigned type, uint32_t flags)
{
	poke(SCREEN, w(0, LM_DTP_ARRAY_HEADER,
	    ((uint32_t)type << LM_ARRAY_TYPE_FIELD_POS) |
	    ((uint32_t)rank << LM_ARRAY_NUMBER_DIMENSIONS_POS) | flags));
}

/* Fills TV memory and the expected copy with `fill`. */
static void
tv_fill(lm_q_t fill)
{
	for (uint32_t i = 0; i < LM_TV_MEMORY_WORDS; i++) {
		poke(TV + i, fill);
		expect[i] = fill;
	}
}

static bool
tv_as_expected(void)
{
	return memcmp(lm_tv_memory(), expect, sizeof(expect)) == 0;
}

/*
 * A font with raster width `width`, height `height`, `rows` rows per word
 * and `per_char` words per character.
 */
static void
font(uint32_t per_char, uint32_t width, uint32_t rows, uint32_t height)
{
	poke(FONT, w(0, LM_DTP_ARRAY_HEADER,
	    ((uint32_t)LM_ART_Q << LM_ARRAY_TYPE_FIELD_POS) |
	    (1u << LM_ARRAY_NUMBER_DIMENSIONS_POS) | LM_ARRAY_LEADER_BIT_MASK |
	    0400u));
	poke(FONT - 012, fix((int32_t)per_char));
	poke(FONT - 010, fix((int32_t)width));
	poke(FONT - 011, fix((int32_t)rows));
	poke(FONT - 07, fix((int32_t)height));
}

static lm_q_t
font_word(void)
{
	return w(0, LM_DTP_ARRAY_POINTER, FONT);
}

static void
setup(void)
{
	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(test_pht_declare(FRAMES - 1));
	LM_CHECK(test_pht_map((AP - 1) >> 8, 3, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(AP >> 8, 1, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(FEF_AT >> 8, 2, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(SHEET >> 8, 4, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(FONT >> 8, 5, LM_XLATE_READ_WRITE, 0));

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
			.ap = AP, .ipmark = AP, .sp = SP, .t = T_AT_START,
		},
		.pdl_origin = 04700, .pdl_limit = 05377,
		.special_pdl_origin = 1, .special_pdl_limit = 1, .special_pdl_end = 1,
		.localp_known = true, .nil_known = true, .nil = NIL_WORD,
		.true_known = true, .true_value = T_WORD, .band = "LOD9",
	};
	vm.a_memory[LM_AM_A_CURRENTLY_PREPARED_SHEET] = sheet();
	vm.a_memory[LM_AM_A_TV_CURRENT_SHEET] = NIL_WORD;
	unloaded[0] = NIL_WORD;
	LM_CHECK(lm_a_memory_attach(&vm) == LM_MEM_OK);
	LM_CHECK(lm_devices_attach(&vm) == LM_MEM_OK);
	lm_devices_power_on();
	tv_fill(0);

	poke(SHEET + 1, w(0, LM_DTP_ARRAY_POINTER, SCREEN));
	poke(SHEET + 2, fix(LPL));
	poke(SHEET + 016, fix(01400));
	screen_header(2, LM_ART_1B, LM_ARRAY_DISPLACED_BIT_MASK);
	poke(SCREEN + 1, fix(01400));
	poke(SCREEN + 2, fix((int32_t)TV));
	poke(SCREEN + 3, fix((int32_t)TV_PIXELS));
}

/*
 * The sheet's parameters cached as if loaded, with the given buffer, line
 * length and pixel size; the instance's own words are not read.
 */
static void
cached_sheet(uint32_t address, uint32_t end, uint32_t lpl, uint32_t p)
{
	vm.a_memory[LM_AM_A_TV_CURRENT_SHEET] = sheet();
	vm.a_memory[LM_AM_A_TV_SCREEN_BUFFER_ADDRESS] = address;
	vm.a_memory[LM_AM_A_TV_SCREEN_BUFFER_END_ADDRESS] = end;
	vm.a_memory[LM_AM_A_TV_SCREEN_LOCATIONS_PER_LINE] = lpl;
	vm.a_memory[LM_AM_A_TV_SCREEN_BUFFER_BIT_OFFSET] = 0;
	vm.a_memory[LM_AM_A_TV_SCREEN_BUFFER_PIXEL_SIZE_MROT] = p;
	vm.a_memory[LM_AM_A_TV_SCREEN_WIDTH] = 01400;
	poke(SHEET + 1, NIL_WORD);
}

static lm_q_t args[6];

/* Runs one TV row, D-IGNORE, on its six arguments (the sheet last). */
static lm_run_t
run_misc(unsigned number, lm_q_t a0, lm_q_t a1, lm_q_t x, lm_q_t y,
    unsigned f, lm_q_t s)
{
	const lm_q_t in[6] = {a0, a1, x, y, fix((int32_t)f), s};

	for (unsigned i = 0; i < 6; i++) {
		args[i] = lm_q_with_cdr_code(in[i], LM_CDR_NEXT);
		poke(SP - (5 - i), args[i]);
	}
	poke(FEF_AT + CODE_PC / 2, (uint16_t)((D_IGNORE << 14) |
	    ((number >> 9) << 13) | (13u << 9) | (number & 0777u)));
	return lm_run(&vm, 1);
}

static lm_run_t
rectangle(int32_t width, int32_t height, int32_t x, int32_t y, unsigned f)
{
	return run_misc(M_DRAW_RECTANGLE, fix(width), fix(height), fix(x),
	    fix(y), f, sheet());
}

static lm_run_t
draw_char(uint32_t code, int32_t x, int32_t y, unsigned f)
{
	return run_misc(M_DRAW_CHAR, font_word(), fix((int32_t)code), fix(x),
	    fix(y), f, sheet());
}

/* It completed with t = NIL and the six arguments popped. */
static bool
drew(void)
{
	return vm.state.icount == 1 && vm.state.pc == CODE_PC + 1 &&
	    vm.state.stop.reason == LM_STOP_BUDGET && vm.state.t == NIL_WORD &&
	    vm.state.sp == SP - 6;
}

/* It trapped at `name` with sp at `sp`. */
static bool
trapped(const char *name, lm_vaddr_t sp)
{
	const lm_stop_t *s = &vm.state.stop;

	return s->reason == LM_STOP_UNIMPLEMENTED && same(s->trap, name) &&
	    vm.state.icount == 0 && vm.state.pc == CODE_PC + 1 &&
	    vm.state.sp == sp;
}

/*
 * A stop of `reason` naming `section`, the state as at the start: sp, t,
 * the arguments and the sheet words `sheet_at_start`.
 */
static bool
stopped_at_start(lm_run_t reason, const char *section,
    const lm_q_t *sheet_at_start)
{
	const lm_stop_t *s = &vm.state.stop;
	static const unsigned words[] = {
		LM_AM_A_TV_CURRENT_SHEET, LM_AM_A_TV_SCREEN_BUFFER_ADDRESS,
		LM_AM_A_TV_SCREEN_BUFFER_END_ADDRESS,
		LM_AM_A_TV_SCREEN_LOCATIONS_PER_LINE,
		LM_AM_A_TV_SCREEN_BUFFER_BIT_OFFSET,
		LM_AM_A_TV_SCREEN_BUFFER_PIXEL_SIZE_MROT, LM_AM_A_TV_SCREEN_WIDTH,
	};

	if (s->reason != reason || s->trap != NULL || s->what == NULL ||
	    strstr(s->what, section) == NULL || vm.state.icount != 0 ||
	    vm.state.pc != CODE_PC + 1 || vm.state.sp != SP ||
	    vm.state.t != T_AT_START)
		return false;
	for (unsigned i = 0; i < 6; i++)
		if (peek(SP - (5 - i)) != args[i])
			return false;
	for (unsigned i = 0; i < 7; i++)
		if (vm.a_memory[words[i]] != sheet_at_start[i])
			return false;
	return true;
}


/* --- SELECT-SHEET and TVXYADR (21.6) ------------------------------------ */

/*
 * 21.13: the rectangle on the screen. The first row loads the sheet:
 * ADDRESS 177000000, END 177055110, LPL 30, P 0, BITOFF 0, WIDTH 1400.
 */
LM_TEST(tv_rectangle_draws_the_worked_example_and_loads_the_sheet)
{
	setup();
	expect[030] = 037777777400u;
	expect[060] = 037777777400u;
	expect[031] = 0377u;
	expect[061] = 0377u;
	LM_CHECK(rectangle(040, 2, 010, 1, ALU_IOR) == LM_STOP_BUDGET && drew());
	LM_CHECK(tv_as_expected());
	LM_CHECK(vm.a_memory[LM_AM_A_TV_CURRENT_SHEET] == sheet());
	LM_CHECK(vm.a_memory[LM_AM_A_TV_SCREEN_BUFFER_ADDRESS] == TV);
	LM_CHECK(vm.a_memory[LM_AM_A_TV_SCREEN_BUFFER_END_ADDRESS] == TV_END);
	LM_CHECK(vm.a_memory[LM_AM_A_TV_SCREEN_LOCATIONS_PER_LINE] == LPL);
	LM_CHECK(vm.a_memory[LM_AM_A_TV_SCREEN_BUFFER_BIT_OFFSET] == 0);
	LM_CHECK(vm.a_memory[LM_AM_A_TV_SCREEN_BUFFER_PIXEL_SIZE_MROT] == 0);
	LM_CHECK(vm.a_memory[LM_AM_A_TV_SCREEN_WIDTH] == 01400);

	/* With ANDCA the same bits are cleared. */
	setup();
	tv_fill(0xffffffffu);
	expect[030] = expect[060] = 0377u;
	expect[031] = expect[061] = 037777777400u;
	LM_CHECK(rectangle(040, 2, 010, 1, ALU_ANDCA) == LM_STOP_BUDGET && drew());
	LM_CHECK(tv_as_expected());
}

/* While the key names the sheet, the cached words are used, not its own. */
LM_TEST(tv_select_sheet_uses_the_cache_while_the_key_names_the_sheet)
{
	setup();
	cached_sheet(TV + 0100, TV + 0200, 4, 0);
	expect[0104] = 0x0000ff00u;
	LM_CHECK(rectangle(8, 1, 8, 1, ALU_IOR) == LM_STOP_BUDGET && drew());
	LM_CHECK(tv_as_expected());
	LM_CHECK(vm.a_memory[LM_AM_A_TV_SCREEN_BUFFER_ADDRESS] == TV + 0100);
}

/* An instance other than CURRENTLY-PREPARED-SHEET: TURD-ALERT. */
LM_TEST(tv_select_sheet_traps_on_an_unprepared_instance)
{
	setup();
	vm.a_memory[LM_AM_A_CURRENTLY_PREPARED_SHEET] = NIL_WORD;
	LM_CHECK(rectangle(8, 1, 0, 0, ALU_IOR) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("22237 TURD-ALERT M-C", SP - 1));
	LM_CHECK(vm.state.stop.address == sheet());
	LM_CHECK(tv_as_expected());
}

/*
 * Array type 7 makes P 6 (22261) and rank 1 traps 22262: LPL, WIDTH and P
 * are written, the key is not.
 */
LM_TEST(tv_select_sheet_traps_on_a_non_numeric_or_non_2d_screen_array)
{
	setup();
	screen_header(2, LM_ART_Q, LM_ARRAY_DISPLACED_BIT_MASK);
	LM_CHECK(rectangle(8, 1, 0, 0, ALU_IOR) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("22261 ARGTYP NUMERIC-ARRAY M-A", SP - 1));
	LM_CHECK(vm.a_memory[LM_AM_A_TV_SCREEN_BUFFER_PIXEL_SIZE_MROT] == 6);
	LM_CHECK(vm.a_memory[LM_AM_A_TV_SCREEN_LOCATIONS_PER_LINE] == LPL);
	LM_CHECK(vm.a_memory[LM_AM_A_TV_SCREEN_WIDTH] == 01400);
	LM_CHECK(vm.a_memory[LM_AM_A_TV_CURRENT_SHEET] == NIL_WORD);

	setup();
	screen_header(1, LM_ART_4B, LM_ARRAY_DISPLACED_BIT_MASK);
	LM_CHECK(rectangle(8, 1, 0, 0, ALU_IOR) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("22262 ARRAY-NUMBER-DIMENSIONS M-D 2 M-A", SP - 1));
	LM_CHECK(vm.a_memory[LM_AM_A_TV_SCREEN_BUFFER_PIXEL_SIZE_MROT] == 2);
	LM_CHECK(vm.a_memory[LM_AM_A_TV_CURRENT_SHEET] == NIL_WORD);
	LM_CHECK(tv_as_expected());
}

/* An array sheet, a fixnum sheet, an indirect array, array type 0. */
LM_TEST(tv_select_sheet_stops_on_the_unverified_cases_as_at_the_start)
{
	setup();
	LM_CHECK(run_misc(M_DRAW_RECTANGLE, fix(8), fix(1), fix(0), fix(0),
	    ALU_IOR, w(0, LM_DTP_ARRAY_POINTER, SCREEN)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start(LM_STOP_UNIMPLEMENTED, "TQ2", unloaded));
	setup();
	LM_CHECK(run_misc(M_DRAW_RECTANGLE, fix(8), fix(1), fix(0), fix(0),
	    ALU_IOR, fix(3)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start(LM_STOP_UNIMPLEMENTED, "TQ4", unloaded));
	/* Indirect: LPL and WIDTH were written, and are restored. */
	setup();
	poke(SCREEN + 2, w(0, LM_DTP_ARRAY_POINTER, SCREEN));
	LM_CHECK(rectangle(8, 1, 0, 0, ALU_IOR) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start(LM_STOP_UNIMPLEMENTED, "TQ2", unloaded));
	setup();
	screen_header(2, LM_ART_ERROR, LM_ARRAY_DISPLACED_BIT_MASK);
	LM_CHECK(rectangle(8, 1, 0, 0, ALU_IOR) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start(LM_STOP_UNIMPLEMENTED, "TQ3", unloaded));
	LM_CHECK(tv_as_expected());
}

/* A screen array that is not an array: GAHDR's trap 10767. */
LM_TEST(tv_select_sheet_traps_in_gahdr_on_a_non_array)
{
	setup();
	poke(SHEET + 1, fix(5));
	LM_CHECK(rectangle(8, 1, 0, 0, ALU_IOR) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("10767 ARGTYP ARRAY M-A NIL GAHDR", SP - 1));
}

/* y, then x, must be fixnums: 22455 with y on the stack, 22457 with x. */
LM_TEST(tv_position_traps_on_a_non_fixnum_coordinate)
{
	setup();
	LM_CHECK(run_misc(M_DRAW_RECTANGLE, fix(8), fix(1), fix(0), NIL_WORD,
	    ALU_IOR, sheet()) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("22455 ARGTYP FIXNUM PP NIL", SP - 2));
	setup();
	LM_CHECK(run_misc(M_DRAW_RECTANGLE, fix(8), fix(1),
	    w(0, LM_DTP_LOCATIVE, 0), fix(0), ALU_IOR, sheet()) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("22457 ARGTYP FIXNUM PP NIL", SP - 3));
	LM_CHECK(tv_as_expected());
}

/*
 * The coordinate checks are TRAP-UNLESS-FIXNUM (13.3): a character word
 * passes and its pointer is the coordinate. x 40, y 1 is word 5, bits 8-15.
 */
LM_TEST(tv_position_takes_a_character_coordinate_as_its_pointer)
{
	setup();
	cached_sheet(TV, TV + 0100, 4, 0);
	expect[5] = 0x0000ff00u;
	LM_CHECK(run_misc(M_DRAW_RECTANGLE, fix(8), fix(1),
	    w(0, LM_DTP_CHARACTER, 050), w(0, LM_DTP_CHARACTER, 1), ALU_IOR,
	    sheet()) == LM_STOP_BUDGET && drew());
	LM_CHECK(tv_as_expected());
}

/* P scales x and the width: 4-bit pixels, x 1, width 4 is bits 4-19. */
LM_TEST(tv_position_scales_x_and_the_width_by_the_pixel_size)
{
	setup();
	cached_sheet(TV, TV + 0100, 4, 2);
	expect[4] = 0x000ffff0u;
	LM_CHECK(rectangle(4, 1, 1, 1, ALU_IOR) == LM_STOP_BUDGET && drew());
	LM_CHECK(tv_as_expected());
}

/* --- %DRAW-RECTANGLE (21.8) ---------------------------------------------- */

/* Each of the 16 ALU codes on m = 0F0F0F0F with the mask 00FFFF00. */
LM_TEST(tv_rectangle_combines_by_each_alu_code)
{
	static const uint32_t result[16] = {
		0x00000000u, 0x000f0f00u, 0x0f00000fu, 0x0f0f0f0fu,
		0x00f0f000u, 0x00ffff00u, 0x0ff0f00fu, 0x0fffff0fu,
		0xf00000f0u, 0xf00f0ff0u, 0xff0000ffu, 0xff0f0fffu,
		0xf0f0f0f0u, 0xf0fffff0u, 0xfff0f0ffu, 0xffffffffu,
	};

	for (unsigned f = 0; f < 16; f++) {
		setup();
		tv_fill(0x0f0f0f0fu);
		expect[0] = result[f];
		LM_CHECK(rectangle(16, 1, 8, 0, f) == LM_STOP_BUDGET && drew());
		LM_CHECK(tv_as_expected());
	}
	/* Bits 4-31 of the ALU word are ignored. */
	setup();
	expect[0] = 0x00ffff00u;
	LM_CHECK(rectangle(16, 1, 8, 0, 0777760u | ALU_SETA) ==
	    LM_STOP_BUDGET && drew());
	LM_CHECK(tv_as_expected());
}

/* Columns: first from b, whole words, last to j - 1; or j = 0. */
LM_TEST(tv_rectangle_masks_its_first_middle_and_last_columns)
{
	setup();
	expect[1] = 0xfffffff0u;
	expect[2] = 0xffffffffu;
	expect[3] = 0x0000000fu;
	LM_CHECK(rectangle(64, 1, 32 + 4, 0, ALU_IOR) == LM_STOP_BUDGET &&
	    drew());
	LM_CHECK(tv_as_expected());
	/* b = 0, W = 64: C = 2, j = 0, two whole columns. */
	setup();
	expect[030] = expect[031] = 0xffffffffu;
	LM_CHECK(rectangle(64, 1, 0, 1, ALU_XOR) == LM_STOP_BUDGET && drew());
	LM_CHECK(tv_as_expected());
}

/* A height or width of 0 draws nothing. */
LM_TEST(tv_rectangle_of_zero_height_or_width_draws_nothing)
{
	setup();
	LM_CHECK(rectangle(8, 0, 0, 0, ALU_IOR) == LM_STOP_BUDGET && drew());
	setup();
	LM_CHECK(rectangle(0, 3, 0, 0, ALU_IOR) == LM_STOP_BUDGET && drew());
	LM_CHECK(tv_as_expected());
}

/*
 * TV-ERASE-OFF-SCREEN: a column above the buffer (22514), one past its
 * end (22515), a row past its end (22521). Words already written stay;
 * z is on the stack unless the column is the one after XTVERS3.
 */
LM_TEST(tv_rectangle_traps_off_screen_with_z_as_at_xtvers3)
{
	/* C = 0: z popped before the only column. */
	setup();
	LM_CHECK(rectangle(8, 1, 0, -1, ALU_IOR) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("22514 TV-ERASE-OFF-SCREEN", SP - 6));
	LM_CHECK(vm.state.stop.address == TV - LPL);
	/* C = 2, j = 0: the second column is past END, z still pushed. */
	setup();
	cached_sheet(TV, TV + 2, 1, 0);
	expect[1] = 0xffffffffu;
	LM_CHECK(rectangle(64, 1, 32, 0, ALU_IOR) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("22515 TV-ERASE-OFF-SCREEN", SP - 5));
	LM_CHECK(peek(SP - 5) == fix(64));
	LM_CHECK(tv_as_expected());
	/* Rows run past END: row 0 written, row 1 read and trapped. */
	setup();
	cached_sheet(TV, TV + 2, 1, 0);
	expect[1] = 0x000000ffu;
	LM_CHECK(rectangle(8, 3, 32, 0, ALU_IOR) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("22521 TV-ERASE-OFF-SCREEN", SP - 6));
	LM_CHECK(vm.state.stop.address == TV + 2);
	LM_CHECK(tv_as_expected());
}

/*
 * The read of the word below each column is not checked against END:
 * here it does not fit 25 bits, a stop after the column was written.
 */
LM_TEST(tv_rectangle_reads_the_word_below_each_column)
{
	setup();
	cached_sheet(TV, TV + 2, 1u << 25, 0);
	expect[0] = 0x000000ffu;
	LM_CHECK(rectangle(8, 1, 0, 0, ALU_IOR) == LM_STOP_FAULT);
	LM_CHECK(tv_as_expected());
	LM_CHECK(vm.state.sp == SP && vm.state.t == T_AT_START);
}

/*
 * The drawing limit (21.2): above 2^24 column words the row stops before
 * it writes, the state as at the start, the loaded sheet undone and the
 * width word that z overwrote written back.
 */
LM_TEST(tv_rectangle_stops_past_the_drawing_limit_as_at_the_start)
{
	setup();
	LM_CHECK(rectangle(64, (1 << 23) + 1, 0, 0, ALU_IOR) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start(LM_STOP_UNIMPLEMENTED, "21.2", unloaded));
	LM_CHECK(tv_as_expected());
	/* 2^24 words exactly is within the limit (no write: h = 2^24, END). */
	setup();
	cached_sheet(TV, TV, 1, 0);
	LM_CHECK(rectangle(8, 1 << 24, 0, 0, ALU_IOR) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("22515 TV-ERASE-OFF-SCREEN", SP - 6));
}

/* --- %DRAW-CHAR (21.7) --------------------------------------------------- */

/*
 * 21.13: width 6, height 2, 5 rows per word, 2 words per character; code
 * 101 reads the word at E_F + 202. Row 0 is bits 0-5 (45), row 1 bits
 * 6-11 (32).
 */
LM_TEST(tv_draw_char_draws_the_worked_example)
{
	setup();
	font(2, 6, 5, 2);
	poke(FONT + 1 + 0202, 03245u);
	expect[030] = 045u << 3;
	expect[060] = 032u << 3;
	LM_CHECK(draw_char(0101, 3, 1, ALU_IOR) == LM_STOP_BUDGET && drew());
	LM_CHECK(tv_as_expected());

	/* At b = 28 the rows cross into the next word. */
	setup();
	font(2, 6, 5, 2);
	poke(FONT + 1 + 0202, 03245u);
	expect[030] = 0x50000000u;
	expect[031] = 2;
	expect[060] = 0xa0000000u;
	expect[061] = 1;
	LM_CHECK(draw_char(0101, 28, 1, ALU_IOR) == LM_STOP_BUDGET && drew());
	LM_CHECK(tv_as_expected());
}

/* A new font word every R rows, at E_F + o + i / R. */
LM_TEST(tv_draw_char_reads_a_font_word_every_r_rows)
{
	setup();
	font(1, 8, 2, 3);
	poke(FONT + 1 + 3, 0x0000bbaau);
	poke(FONT + 1 + 4, 0x000000ccu);
	expect[0] = 0xaau;
	expect[030] = 0xbbu;
	expect[060] = 0xccu;
	LM_CHECK(draw_char(3, 0, 0, ALU_SETA) == LM_STOP_BUDGET && drew());
	LM_CHECK(tv_as_expected());
	/* R 0 is one row per word; H 0 still draws one row. */
	setup();
	font(1, 8, 0, 0);
	poke(FONT + 1 + 3, 0x0000bbaau);
	expect[0] = 0xaau;
	LM_CHECK(draw_char(3, 0, 0, ALU_XOR) == LM_STOP_BUDGET && drew());
	LM_CHECK(tv_as_expected());
	/* A 32-bit raster of one row is the whole word. */
	setup();
	font(1, 32, 1, 1);
	poke(FONT + 1, 0xdeadbeefu);
	expect[0] = 0xdeadbeefu;
	LM_CHECK(draw_char(0, 0, 0, ALU_IOR) == LM_STOP_BUDGET && drew());
	LM_CHECK(tv_as_expected());
}

/*
 * TQ5, the signed MPY12: at y = -1 with height 3 the first row is above
 * the buffer and skipped unread; rows 1 and 2 are drawn.
 */
LM_TEST(tv_draw_char_at_negative_y_skips_the_rows_above_the_sheet)
{
	setup();
	font(1, 6, 5, 3);
	poke(FONT + 1, 0716245u);
	expect[0] = 062u;
	expect[030] = 071u;
	LM_CHECK(draw_char(0, 0, -1, ALU_IOR) == LM_STOP_BUDGET && drew());
	LM_CHECK(tv_as_expected());
}

/* Words at or past END are skipped, a crossing row's second word too. */
LM_TEST(tv_draw_char_skips_words_past_the_end)
{
	setup();
	cached_sheet(TV, TV + 2, 1, 0);
	font(1, 8, 4, 3);
	poke(FONT + 1, 0x00332211u);
	expect[0] = 0x11u;
	expect[1] = 0x22u;
	LM_CHECK(draw_char(0, 0, 0, ALU_IOR) == LM_STOP_BUDGET && drew());
	LM_CHECK(tv_as_expected());
	setup();
	cached_sheet(TV, TV + 2, 1, 0);
	font(1, 8, 4, 1);
	poke(FONT + 1, 0xffu);
	expect[1] = 0xf0000000u;
	LM_CHECK(draw_char(0, 32 + 28, 0, ALU_IOR) == LM_STOP_BUDGET && drew());
	LM_CHECK(tv_as_expected());
}

/* Raster widths of 0, of 32 with two rows (TQ3) and above 32 (ILLOP). */
LM_TEST(tv_draw_char_stops_on_degenerate_raster_widths)
{
	setup();
	font(1, 0, 1, 1);
	LM_CHECK(draw_char(0, 0, 0, ALU_IOR) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start(LM_STOP_UNIMPLEMENTED, "TQ3", unloaded));
	setup();
	font(1, 32, 1, 2);
	LM_CHECK(draw_char(0, 0, 0, ALU_IOR) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start(LM_STOP_UNIMPLEMENTED, "TQ3", unloaded));
	setup();
	font(1, 33, 1, 1);
	LM_CHECK(draw_char(0, 0, 0, ALU_IOR) == LM_STOP_HALT);
	LM_CHECK(stopped_at_start(LM_STOP_HALT, "ILLOP", unloaded));
	LM_CHECK(tv_as_expected());
}

/* Above 2^24 rows: the drawing limit, before any write. */
LM_TEST(tv_draw_char_stops_past_the_drawing_limit)
{
	setup();
	font(1, 8, 1, (1u << 24) + 1);
	LM_CHECK(draw_char(0, 0, 0, ALU_IOR) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start(LM_STOP_UNIMPLEMENTED, "21.2", unloaded));
	LM_CHECK(tv_as_expected());
}

/* The font must be an array: GAHDR's trap 10767, four words popped. */
LM_TEST(tv_draw_char_traps_in_gahdr_on_a_non_array_font)
{
	setup();
	LM_CHECK(run_misc(M_DRAW_CHAR, fix(0), fix(0), fix(0), fix(0), ALU_IOR,
	    sheet()) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("10767 ARGTYP ARRAY M-A NIL GAHDR", SP - 6));
}

/* --- Further cases ------------------------------------------------------- */

/* TURD-ALERT comes before the key: a cached but unprepared sheet traps. */
LM_TEST(tv_select_sheet_checks_the_prepared_sheet_before_the_key)
{
	setup();
	cached_sheet(TV, TV + 0100, 4, 0);
	vm.a_memory[LM_AM_A_CURRENTLY_PREPARED_SHEET] = NIL_WORD;
	LM_CHECK(rectangle(8, 1, 0, 0, ALU_IOR) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("22237 TURD-ALERT M-C", SP - 1));
	LM_CHECK(tv_as_expected());
}

/*
 * Trap 22261 leaves P = 6 under an unchanged key. A later row on a sheet
 * the key names draws with it: x and the width scaled by 64.
 */
LM_TEST(tv_a_pixel_size_left_by_trap_22261_scales_by_64)
{
	setup();
	screen_header(2, LM_ART_Q, LM_ARRAY_DISPLACED_BIT_MASK);
	LM_CHECK(rectangle(8, 1, 0, 0, ALU_IOR) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("22261 ARGTYP NUMERIC-ARRAY M-A", SP - 1));
	LM_CHECK(vm.a_memory[LM_AM_A_TV_SCREEN_BUFFER_PIXEL_SIZE_MROT] == 6);
	/* The key names the sheet again, P as the trap left it. */
	cached_sheet(TV, TV + 0100, 4, 6);
	vm.state.sp = SP;
	vm.state.pc = CODE_PC;
	vm.state.icount = 0;
	vm.state.stop = (lm_stop_t){0};
	expect[2] = expect[3] = 0xffffffffu;
	LM_CHECK(rectangle(1, 1, 1, 0, ALU_IOR) == LM_STOP_BUDGET && drew());
	LM_CHECK(tv_as_expected());
}

/* BITOFF moves the first pixel: 4 bits here. */
LM_TEST(tv_position_adds_the_bit_offset)
{
	setup();
	cached_sheet(TV, TV + 0100, 4, 0);
	vm.a_memory[LM_AM_A_TV_SCREEN_BUFFER_BIT_OFFSET] = 4;
	expect[0] = 0x00000ff0u;
	LM_CHECK(rectangle(8, 1, 0, 0, ALU_IOR) == LM_STOP_BUDGET && drew());
	LM_CHECK(tv_as_expected());
}

/*
 * TVXYADR multiplies y by LPL mod 2^12; the rows step by the whole LPL.
 * LPL 10001 (4097): y = 1 is word 1, the next row 10001 further.
 */
LM_TEST(tv_position_uses_lpl_mod_2_12_and_the_rows_the_whole_lpl)
{
	setup();
	cached_sheet(TV, TV + 020000, 010001, 0);
	expect[1] = expect[010002] = 0x000000ffu;
	LM_CHECK(rectangle(8, 2, 0, 1, ALU_IOR) == LM_STOP_BUDGET && drew());
	LM_CHECK(tv_as_expected());
}

/* A crossing row whose first word is above the buffer draws its second. */
LM_TEST(tv_draw_char_crossing_row_draws_only_the_word_in_the_buffer)
{
	setup();
	cached_sheet(TV + 1, TV + 2, 1, 0);
	font(1, 8, 4, 1);
	poke(FONT + 1, 0xffu);
	expect[1] = 0x0000000fu;
	LM_CHECK(draw_char(0, 28, -1, ALU_IOR) == LM_STOP_BUDGET && drew());
	LM_CHECK(tv_as_expected());
}

/*
 * W + b carrying out of 25 bits (21.8 step 4, "A width that carries"):
 * C = 0 and j = W + b - 2^25. Width -1 at x 1 gives j = 0: nothing drawn.
 */
LM_TEST(tv_rectangle_whose_width_carries_to_j_0_draws_nothing)
{
	setup();
	cached_sheet(TV, TV + 0100, 4, 0);
	tv_fill(0xffffffffu);
	LM_CHECK(rectangle(-1, 2, 1, 0, ALU_SETA) == LM_STOP_BUDGET && drew());
	LM_CHECK(tv_as_expected());
}

/*
 * Width -1 at x 2 gives j = 1 <= b = 2: one column at e with an empty
 * mask, each of its h words rewritten with f(old, 0). SETA clears them,
 * IOR leaves them.
 */
LM_TEST(tv_rectangle_whose_width_carries_draws_one_column_with_no_bits)
{
	setup();
	cached_sheet(TV, TV + 0100, 4, 0);
	tv_fill(0xffffffffu);
	expect[0] = expect[4] = 0;
	LM_CHECK(rectangle(-1, 2, 2, 0, ALU_SETA) == LM_STOP_BUDGET && drew());
	LM_CHECK(tv_as_expected());
	setup();
	cached_sheet(TV, TV + 0100, 4, 0);
	tv_fill(0xffffffffu);
	LM_CHECK(rectangle(-1, 2, 2, 0, ALU_IOR) == LM_STOP_BUDGET && drew());
	LM_CHECK(tv_as_expected());
}

/* The carried column is checked like any other: z is already popped. */
LM_TEST(tv_rectangle_whose_width_carries_traps_off_screen_with_z_popped)
{
	setup();
	cached_sheet(TV + 4, TV + 0100, 4, 0);
	LM_CHECK(rectangle(-1, 1, 2, -1, ALU_SETA) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("22514 TV-ERASE-OFF-SCREEN", SP - 6));
	LM_CHECK(tv_as_expected());
}

/* A cached P of 32 or more comes only from a damaged image: a stop. */
LM_TEST(tv_a_cached_pixel_size_of_32_stops)
{
	setup();
	cached_sheet(TV, TV + 0100, 4, 32);
	LM_CHECK(rectangle(8, 1, 0, 0, ALU_IOR) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start(LM_STOP_UNIMPLEMENTED, "21.6",
	    (const lm_q_t[7]){sheet(), TV, TV + 0100, 4, 0, 32, 01400}));
	LM_CHECK(tv_as_expected());
}
