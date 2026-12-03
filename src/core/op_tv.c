/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The TV rows %DRAW-CHAR and %DRAW-RECTANGLE of
 * docs/instruction-contract.md sections 21.6-21.8, with the ALU function
 * and the drawing limit of 21.2. Section numbers below are the
 * contract's.
 *
 * Both rows select a sheet (SELECT-SHEET), whose parameters are cached in
 * A-memory under the key A-TV-CURRENT-SHEET, turn x and y into a word
 * address and a bit (TVXYADR), then combine a pattern with the words of
 * the sheet by one of the 16 ALU functions. Every word is read and
 * written through the memory funnel, raw (21.2), so a TV word reaches the
 * TV memory's device (src/dev/devices.c) and any other address stays
 * inside guest memory or stops as the funnel says.
 *
 * Sums are taken modulo 2^32 and compared as 32-bit two's-complement
 * values, as on the CADR (21.2); a sum becomes an address only when it
 * fits the 25-bit pointer, else the run stops (section 1).
 *
 * Outcomes. A trap leaves the state the contract gives at the trap (21.9)
 * and stops, the error handler (S3) not existing yet; the live registers
 * it lists are host locals here, as in the other row files (TODO.md).
 * Every other stop and halt (21.10) leaves the state as at the
 * instruction's start, pc past it: sp, t, the six argument words (the
 * word %DRAW-RECTANGLE pushes overwrites one) and the sheet parameters
 * are written back. TV words a row wrote before a funnel stop stay
 * written.
 */

#include <stdbool.h>
#include <stdint.h>

#include "lm/interp.h"
#include "lm/mem.h"
#include "lm/state_layout.h"
#include "lm/word.h"
#include "lm/word_table.h"

#include "interp_internal.h"

#define NARGS 6u

/*
 * The key and the cached sheet parameters (21.6), the A-memory words a
 * stop restores.
 */
static const unsigned SHEET_WORDS[] = {
	LM_AM_A_TV_CURRENT_SHEET,
	LM_AM_A_TV_SCREEN_BUFFER_ADDRESS,
	LM_AM_A_TV_SCREEN_BUFFER_END_ADDRESS,
	LM_AM_A_TV_SCREEN_LOCATIONS_PER_LINE,
	LM_AM_A_TV_SCREEN_BUFFER_BIT_OFFSET,
	LM_AM_A_TV_SCREEN_BUFFER_PIXEL_SIZE_MROT,
	LM_AM_A_TV_SCREEN_WIDTH,
};
#define SHEET_COUNT (sizeof(SHEET_WORDS) / sizeof(SHEET_WORDS[0]))

/* The instance variables SELECT-SHEET reads (21.6 step 1.3). */
#define IV_SCREEN_ARRAY        1u
#define IV_LOCATIONS_PER_LINE  2u
#define IV_WIDTH               016u

/* The font leader's elements (21.7 step 4), at L - 2 - element. */
#define FONT_WORDS_PER_CHAR    012u /* element 8 */
#define FONT_RASTER_WIDTH      010u /* element 6 */
#define FONT_ROWS_PER_WORD     011u /* element 7 */
#define FONT_RASTER_HEIGHT     07u  /* element 5 */

/*
 * The largest pixel size a screen array may give, log2 of 32 bits per
 * pixel (21.6 step 1.5), and the bound on a cached one: a shift count.
 */
#define P_MAX   5u
#define P_LIMIT 32u

/* The drawing limit (21.2): rows, or column words, per instruction. */
#define DRAW_LIMIT (UINT32_C(1) << 24)

#define BITS_20 0xfffffu
#define BITS_12 0xfffu

/* A row's run: what it found at the instruction's start, for 21.10. */
typedef struct run {
	lm_vaddr_t sp;
	lm_q_t     t;
	lm_q_t     args[NARGS]; /* the argument words, args[0] the deepest */
	lm_q_t     sheet[SHEET_COUNT];
} run_t;

/* The cached parameters a row draws with (21.6). */
typedef struct sheet {
	uint32_t address; /* the first word of the buffer */
	uint32_t end;     /* the first word past it */
	uint32_t lpl;     /* words per line */
	uint32_t bitoff;
	uint32_t p;       /* log2 of the bits per pixel */
} sheet_t;

/* The pixel's word and bit (TVXYADR, 21.6). */
typedef struct position {
	uint32_t e;
	unsigned b;
} position_t;

static uint32_t
a_word(const lm_t *vm, unsigned a)
{
	return vm->a_memory[a];
}

/* Records the start of a row (21.10); NIL is its result. */
static bool
run_start(lm_t *vm, const insn_t *in, run_t *r)
{
	*r = (run_t){.sp = vm->state.sp, .t = vm->state.t};
	if (!nil_t_known(vm, in))
		return false;
	for (unsigned i = 0; i < NARGS; i++)
		if (!lm_t0_pdl_read(vm, in, r->sp, -(int64_t)(NARGS - 1 - i),
		    &r->args[i]))
			return false;
	for (unsigned i = 0; i < SHEET_COUNT; i++)
		r->sheet[i] = vm->a_memory[SHEET_WORDS[i]];
	return true;
}

/*
 * Ends a row: t := NIL and delivery when its steps completed; after a
 * stop or halt that is not a guest trap, the state as at the start
 * (21.10). The stop's report is kept unless a write back itself stops.
 */
static bool
run_end(lm_t *vm, const insn_t *in, const run_t *r, bool completed)
{
	lm_mem_status_t status;

	if (completed) {
		vm->state.t = nil(vm);
		return lm_t0_deliver(vm, in);
	}
	if (vm->state.stop.trap != NULL)
		return false;
	vm->state.sp = r->sp;
	vm->state.t = r->t;
	for (unsigned i = 0; i < SHEET_COUNT; i++)
		vm->a_memory[SHEET_WORDS[i]] = r->sheet[i];
	for (unsigned i = 0; i < NARGS; i++)
		if ((status = lm_mem_write(r->sp - (NARGS - 1 - i),
		    r->args[i])) != LM_MEM_OK)
			return lm_t0_mem_stop(vm, in, status,
			    "restoring the arguments at the instruction's start stopped");
	return false;
}

/* The 16 ALU functions of 21.2: f(m, a), m the old word, a the pattern. */
static uint32_t
alu(unsigned f, uint32_t m, uint32_t a)
{
	switch (f & 017u) {
	case 000: return 0;          /* SETZ */
	case 001: return m & a;      /* AND */
	case 002: return m & ~a;     /* ANDCA */
	case 003: return m;          /* SETM */
	case 004: return ~m & a;     /* ANDCM */
	case 005: return a;          /* SETA */
	case 006: return m ^ a;      /* XOR */
	case 007: return m | a;      /* IOR */
	case 010: return ~m & ~a;    /* ANDCB */
	case 011: return ~(m ^ a);   /* EQV */
	case 012: return ~a;         /* SETCA */
	case 013: return m | ~a;     /* ORCA */
	case 014: return ~m;         /* SETCM */
	case 015: return ~m | a;     /* ORCM */
	case 016: return ~m | ~a;    /* ORCB */
	default:  return 0xffffffffu; /* SETO */
	}
}

/* Bits 0-19 sign-extended from bit 19. */
static int32_t
sext20(uint32_t x)
{
	return (int32_t)((x & BITS_20) ^ 0x80000u) - 0x80000;
}

/*
 * MPY12 (21.6, 21.11 TQ5): a signed 20-bit multiplicand times the low 12
 * bits of the multiplier, exact in 32 bits, as a 32-bit word.
 */
static uint32_t
mpy12(int32_t multiplicand, uint32_t multiplier)
{
	return (uint32_t)(multiplicand * (int32_t)(multiplier & BITS_12));
}

/* Whether a <= c < end as 32-bit two's-complement values (21.2). */
static bool
in_buffer(uint32_t c, uint32_t address, uint32_t end)
{
	return (int32_t)c >= (int32_t)address && (int32_t)c < (int32_t)end;
}

/* A raw read of the word at the 32-bit sum a (section 1's address rule). */
static bool
read_at(lm_t *vm, const insn_t *in, uint32_t a, lm_q_t *q)
{
	lm_vaddr_t va;
	lm_mem_status_t status;

	if (!lm_t0_form_address(vm, in, a, 0, &va))
		return false;
	if ((status = lm_mem_read(va, q)) != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status, "a TV row's read stopped");
	return true;
}

/* A raw write of q at the 32-bit sum a, with no write test (21.2). */
static bool
write_at(lm_t *vm, const insn_t *in, uint32_t a, lm_q_t q)
{
	lm_vaddr_t va;
	lm_mem_status_t status;

	if (!lm_t0_form_address(vm, in, a, 0, &va))
		return false;
	if ((status = lm_mem_write(va, q)) != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status, "a TV row's write stopped");
	return true;
}

/* The word at a := f(old, pattern). */
static bool
combine(lm_t *vm, const insn_t *in, uint32_t a, unsigned f, uint32_t pattern)
{
	lm_q_t old;

	return read_at(vm, in, a, &old) &&
	    write_at(vm, in, a, alu(f, old, pattern));
}

static bool
stop_unimplemented(lm_t *vm, const insn_t *in, const char *what,
    uint32_t address)
{
	return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED, what, NULL, address);
}

/*
 * Steps 1.3-1.6 of SELECT-SHEET (21.6) for the instance x: the sheet's
 * parameters from its instance variables and its screen array, then the
 * key.
 */
static bool
load_sheet(lm_t *vm, const insn_t *in, lm_q_t x)
{
	uint32_t ix = lm_q_pointer(x);
	array_header_t ar;
	lm_q_t lpl, width, a;
	unsigned y, p;
	lm_vaddr_t va;

	if (!read_at(vm, in, ix + IV_LOCATIONS_PER_LINE, &lpl))
		return false;
	vm->a_memory[LM_AM_A_TV_SCREEN_LOCATIONS_PER_LINE] = lm_q_pointer(lpl);
	if (!read_at(vm, in, ix + IV_WIDTH, &width))
		return false;
	vm->a_memory[LM_AM_A_TV_SCREEN_WIDTH] = lm_q_pointer(width);
	if (!lm_t0_form_address(vm, in, ix, IV_SCREEN_ARRAY, &va) ||
	    !lm_t0_read_typed(vm, in, va, LM_KIND_TRANSPORT, vm->state.t, &a,
	    NULL) ||
	    !lm_t0_gahdr(vm, in, a, true /* displaced setup */, &ar))
		return false;
	if (ar.indirect)
		return stop_unimplemented(vm, in,
		    "the sheet's screen array is indirect (instruction contract 21.6, 21.11 TQ2)",
		    ar.l);
	y = LM_FIELD_GET(ar.h, ARRAY_TYPE_FIELD);
	if (y == 0)
		return stop_unimplemented(vm, in,
		    "the sheet's screen array has array type 0 (instruction contract 21.6, 21.11 TQ3)",
		    ar.l);
	p = y - 1;
	vm->a_memory[LM_AM_A_TV_SCREEN_BUFFER_PIXEL_SIZE_MROT] = p;
	if (p > P_MAX)
		return lm_t0_trap(vm, in, "22261 ARGTYP NUMERIC-ARRAY M-A",
		    typed_pointer(a));
	if (LM_FIELD_GET(ar.h, ARRAY_NUMBER_DIMENSIONS) != 2)
		return lm_t0_trap(vm, in,
		    "22262 ARRAY-NUMBER-DIMENSIONS M-D 2 M-A", typed_pointer(a));
	vm->a_memory[LM_AM_A_TV_SCREEN_BUFFER_BIT_OFFSET] = 0;
	vm->a_memory[LM_AM_A_TV_SCREEN_BUFFER_ADDRESS] = ar.e;
	vm->a_memory[LM_AM_A_TV_SCREEN_BUFFER_END_ADDRESS] =
	    ar.e + ((ar.s >> (P_MAX - p)) & ((UINT32_C(1) << 27) - 1));
	vm->a_memory[LM_AM_A_TV_CURRENT_SHEET] = x;
	return true;
}

/*
 * SELECT-SHEET (21.6): pops the sheet and loads its parameters unless the
 * key names it; then reads the cache into *s.
 */
static bool
select_sheet(lm_t *vm, const insn_t *in, sheet_t *s)
{
	lm_q_t x;

	if (!lm_t0_pop(vm, in, &x))
		return false;
	x = typed_pointer(x);
	switch (lm_q_data_type(x)) {
	case LM_DTP_INSTANCE:
		if (x != a_word(vm, LM_AM_A_CURRENTLY_PREPARED_SHEET))
			return lm_t0_trap(vm, in, "22237 TURD-ALERT M-C", x);
		if (x != a_word(vm, LM_AM_A_TV_CURRENT_SHEET) &&
		    !load_sheet(vm, in, x))
			return false;
		break;
	case LM_DTP_ARRAY_POINTER:
		return stop_unimplemented(vm, in,
		    "an array sheet (SELECT-SHEET-ARRAY; instruction contract 21.6, 21.11 TQ2)",
		    x);
	default:
		return stop_unimplemented(vm, in,
		    "a sheet that is neither an instance nor an array (instruction contract 21.6, 21.11 TQ4)",
		    x);
	}
	*s = (sheet_t){
		.address = a_word(vm, LM_AM_A_TV_SCREEN_BUFFER_ADDRESS),
		.end = a_word(vm, LM_AM_A_TV_SCREEN_BUFFER_END_ADDRESS),
		.lpl = a_word(vm, LM_AM_A_TV_SCREEN_LOCATIONS_PER_LINE),
		.bitoff = a_word(vm, LM_AM_A_TV_SCREEN_BUFFER_BIT_OFFSET),
		.p = a_word(vm, LM_AM_A_TV_SCREEN_BUFFER_PIXEL_SIZE_MROT),
	};
	/*
	 * SELECT-SHEET writes P up to 30 (an array type of 31, written
	 * before trap 22261 leaves the key unchanged), which the rows use as
	 * any other P. A value of 32 or more comes only from a damaged state
	 * image, and would shift a 32-bit word by its width.
	 */
	if (s->p >= P_LIMIT)
		return stop_unimplemented(vm, in,
		    "the cached pixel size A-TV-SCREEN-BUFFER-PIXEL-SIZE-MROT is 32 or more (instruction contract 21.6)",
		    s->p);
	return true;
}

/* Pops the ALU function: bits 0-3 of the word, unchecked (21.2). */
static bool
pop_alu(lm_t *vm, const insn_t *in, unsigned *f)
{
	lm_q_t q;

	if (!lm_t0_pop(vm, in, &q))
		return false;
	*f = q & 017u;
	return true;
}

/* A fixnum at sp, else `entry` traps with nothing popped; then the pop. */
static bool
pop_fixnum(lm_t *vm, const insn_t *in, const char *entry, lm_q_t *q)
{
	if (!lm_t0_pdl_read(vm, in, vm->state.sp, 0, q))
		return false;
	if (lm_q_data_type(*q) != LM_DTP_FIX)
		return lm_t0_trap(vm, in, entry, typed_pointer(*q));
	vm->state.sp--;
	return true;
}

/* TVXYADR (21.6): pops y and x; the pixel's word and bit into *pos. */
static bool
tv_position(lm_t *vm, const insn_t *in, const sheet_t *s, position_t *pos)
{
	lm_q_t y, x;
	uint32_t v;

	if (!pop_fixnum(vm, in, "22455 ARGTYP FIXNUM PP NIL", &y) ||
	    !pop_fixnum(vm, in, "22457 ARGTYP FIXNUM PP NIL", &x))
		return false;
	v = (lm_q_pointer(x) << s->p) + s->bitoff;
	pos->e = s->address + mpy12(sext20(lm_q_pointer(y)), s->lpl) +
	    (uint32_t)sext20(v >> 5);
	pos->b = v & 037u;
	return true;
}

/* The low w bits, 1 <= w <= 32. */
static uint32_t
low_bits(unsigned w)
{
	return w == 32 ? 0xffffffffu : (UINT32_C(1) << w) - 1;
}

/* A raw read at L - back, a font leader element (21.7 step 4). */
static bool
leader_read(lm_t *vm, const insn_t *in, lm_vaddr_t l, uint32_t back,
    lm_q_t *q)
{
	return read_at(vm, in, l - back, q);
}

/*
 * One raster row r, w bits wide, at bit b of the word c (21.7 step 7):
 * the words outside [ADDRESS, END) are skipped.
 */
static bool
draw_row(lm_t *vm, const insn_t *in, const sheet_t *s, unsigned f,
    uint32_t c, unsigned b, unsigned w, uint32_t r)
{
	if (b + w <= 32)
		return !in_buffer(c, s->address, s->end) ||
		    combine(vm, in, c, f, r << b);
	if (in_buffer(c, s->address, s->end) &&
	    !combine(vm, in, c, f, (uint32_t)((uint64_t)r << b)))
		return false;
	return !in_buffer(c + 1, s->address, s->end) ||
	    combine(vm, in, c + 1, f, r >> (32 - b));
}

/* %DRAW-CHAR's steps after the sheet and the position (21.7 steps 2-7). */
static bool
draw_char(lm_t *vm, const insn_t *in, const sheet_t *s, unsigned f,
    const position_t *pos)
{
	lm_q_t k, font, per_char, width, rows_per_word, height, m = 0;
	array_header_t fa;
	uint32_t o, w, rpw, n;

	if (!lm_t0_pop(vm, in, &k) || !lm_t0_pop(vm, in, &font) ||
	    !lm_t0_gahdr(vm, in, font, false /* E_F as GAHDR gives */, &fa) ||
	    !leader_read(vm, in, fa.l, FONT_WORDS_PER_CHAR, &per_char) ||
	    !leader_read(vm, in, fa.l, FONT_RASTER_WIDTH, &width) ||
	    !leader_read(vm, in, fa.l, FONT_ROWS_PER_WORD, &rows_per_word) ||
	    !leader_read(vm, in, fa.l, FONT_RASTER_HEIGHT, &height))
		return false;
	o = mpy12(sext20(per_char), lm_q_pointer(k));
	w = lm_q_pointer(width);
	rpw = lm_q_pointer(rows_per_word) == 0 ? 1 : lm_q_pointer(rows_per_word);
	n = lm_q_pointer(height) <= 1 ? 1 : lm_q_pointer(height);
	if (w > 32)
		return lm_t0_stop_at(vm, in, LM_STOP_HALT,
		    "the font's raster width is above 32: the CADR halts (ILLOP; instruction contract 21.7)",
		    NULL, w);
	if (w == 0 || (w == 32 && n > 1))
		return stop_unimplemented(vm, in,
		    "the font's raster width is 0, or 32 with more than one row (instruction contract 21.7, 21.11 TQ3)",
		    w);
	if (n > DRAW_LIMIT)
		return stop_unimplemented(vm, in,
		    "%DRAW-CHAR's rows exceed the drawing limit of 2^24 (instruction contract 21.2)",
		    n);
	for (uint32_t i = 0; i < n; i++) {
		if (i % rpw == 0) {
			if (!read_at(vm, in, fa.e + o + i / rpw, &m))
				return false;
		} else {
			m >>= w;
		}
		if (!draw_row(vm, in, s, f, pos->e + i * s->lpl, pos->b, w,
		    m & low_bits(w)))
			return false;
	}
	return true;
}

/* %DRAW-CHAR, MISC 448 (21.7). */
bool
lm_t0_op_draw_char(lm_t *vm, const insn_t *in)
{
	run_t r;
	sheet_t s;
	position_t pos;
	unsigned f;

	if (!run_start(vm, in, &r))
		return false;
	return run_end(vm, in, &r, select_sheet(vm, in, &s) &&
	    pop_alu(vm, in, &f) && tv_position(vm, in, &s, &pos) &&
	    draw_char(vm, in, &s, f, &pos));
}

/*
 * One column of a rectangle (21.8 step 6): the word ek and the h words
 * below it, at LPL apart, combined with the mask a; then the read of the
 * word below the column.
 */
static bool
draw_column(lm_t *vm, const insn_t *in, const sheet_t *s, unsigned f,
    uint32_t ek, uint32_t h, uint32_t a)
{
	lm_q_t below;

	if ((int32_t)ek < (int32_t)s->address)
		return lm_t0_trap(vm, in, "22514 TV-ERASE-OFF-SCREEN", ek);
	if ((int32_t)ek >= (int32_t)s->end)
		return lm_t0_trap(vm, in, "22515 TV-ERASE-OFF-SCREEN", ek);
	for (uint32_t i = 0; i < h; i++) {
		uint32_t c = ek + i * s->lpl;
		lm_q_t old;

		if (!read_at(vm, in, c, &old))
			return false;
		if ((int32_t)c >= (int32_t)s->end)
			return lm_t0_trap(vm, in, "22521 TV-ERASE-OFF-SCREEN", c);
		if (!write_at(vm, in, c, alu(f, old, a)))
			return false;
	}
	return read_at(vm, in, ek + h * s->lpl, &below);
}

/*
 * The mask of column k (21.8 step 4): with C = 0 the only column, bits b
 * to j - 1; otherwise bits b to 31 first, then whole words, and bits 0 to
 * j - 1 at column C.
 */
static uint32_t
column_mask(uint32_t k, uint32_t cols, unsigned j, unsigned b)
{
	uint32_t from_b = 0xffffffffu << b;

	if (cols == 0)
		return from_b & low_bits(j);
	if (k == 0)
		return from_b;
	return k < cols ? 0xffffffffu : low_bits(j);
}

/* %DRAW-RECTANGLE's steps after the sheet and the position (21.8 2-6). */
static bool
draw_rectangle(lm_t *vm, const insn_t *in, const sheet_t *s, unsigned f,
    const position_t *pos)
{
	lm_q_t hq, wq, z;
	uint32_t h, width, c, columns;
	unsigned j;
	bool pushed;

	if (!lm_t0_pop(vm, in, &hq) || !lm_t0_pop(vm, in, &wq))
		return false;
	h = lm_q_pointer(hq);
	width = (lm_q_pointer(wq) << s->p) & LM_Q_POINTER_MASK;
	if (h == 0 || width == 0)
		return true;
	/* A carry out of the 25-bit W + b goes into the data type. */
	z = lm_q_make(0, LM_DTP_FIX, width) + pos->b;
	c = (z & LM_Q_POINTER_MASK) >> 5;
	j = z & 037u;
	/*
	 * Only that carry leaves C = 0 with j <= b: a single column of no
	 * bits, which 21.8 does not define (TODO.md). Stop rather than guess.
	 */
	if (c == 0 && j <= pos->b)
		return stop_unimplemented(vm, in,
		    "%DRAW-RECTANGLE's width wraps the 25-bit field into an empty column (instruction contract 21.8)",
		    width);
	columns = c == 0 ? 1 : c + (j > 0);
	if (!lm_t0_push(vm, in, z))
		return false;
	pushed = true;
	if ((uint64_t)h * columns > DRAW_LIMIT)
		return stop_unimplemented(vm, in,
		    "%DRAW-RECTANGLE's column words exceed the drawing limit of 2^24 (instruction contract 21.2)",
		    h);
	for (uint32_t k = 0; k < columns; k++) {
		/* XTVERS3: z comes off before the column drawn from there. */
		if (k == c) {
			if (!lm_t0_pop(vm, in, &z))
				return false;
			pushed = false;
		}
		if (!draw_column(vm, in, s, f, pos->e + k, h,
		    column_mask(k, c, j, pos->b)))
			return false;
	}
	return !pushed || lm_t0_pop(vm, in, &z);
}

/* %DRAW-RECTANGLE, MISC 449 (21.8). */
bool
lm_t0_op_draw_rectangle(lm_t *vm, const insn_t *in)
{
	run_t r;
	sheet_t s;
	position_t pos;
	unsigned f;

	if (!run_start(vm, in, &r))
		return false;
	return run_end(vm, in, &r, select_sheet(vm, in, &s) &&
	    pop_alu(vm, in, &f) && tv_position(vm, in, &s, &pos) &&
	    draw_rectangle(vm, in, &s, f, &pos));
}
