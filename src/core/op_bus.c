/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The bus rows %XBUS-READ, %XBUS-WRITE, %UNIBUS-READ and %UNIBUS-WRITE
 * (docs/instruction-contract.md sections 21.2 and 21.4; section numbers
 * below are the contract's). Each forms an address in the X-bus I/O or
 * Unibus window from its fixnum argument and reaches the register through
 * the memory funnel (lm_mem_read, lm_mem_write) only, which routes it to
 * the device models of docs/device-contract.md section 1: no argument
 * forms a host address, an offset whose sum does not fit 25 bits stops
 * (section 1), and an unlisted register stops LM_MEM_DEVICE_ERROR. A word
 * read becomes an integer by 21.2, an overflow bignum by numbers.c; a
 * word written as 32 bits comes from a fixnum or a bignum (GET-32-BITS).
 *
 * Every trap names no restart (21.9). A stop before the delivery leaves
 * the state as at the instruction's start (21.10): sp and t restored, and
 * the word at that sp written back, which a transport trap's pushes or the
 * overflow bignum's entry may have overwritten. A stop in the delivery is
 * the delivery's, as for every row.
 */

#include <stdbool.h>
#include <stdint.h>

#include "lm/address_layout.h"
#include "lm/interp.h"
#include "lm/mem.h"
#include "lm/objects_table.h"
#include "lm/word.h"

#include "interp_internal.h"

/*
 * The first words of the X-bus I/O and Unibus windows,
 * LOWEST-IO-SPACE-VIRTUAL-ADDRESS (177000000) and
 * LOWEST-UNIBUS-VIRTUAL-ADDRESS (177400000), from the generated window
 * list (21.2).
 */
#define WINDOW_LOWEST(name, lowest, limit) WINDOW_##name = (lowest),
enum { LM_WINDOWS(WINDOW_LOWEST) };
#undef WINDOW_LOWEST

/* A Unibus byte address's word within the window: bits 1-17 (21.4). */
#define UNIBUS_WORD_MASK 0377777u

/* A bignum header's sign and length (numbers contract 2). */
#define BIG_SIGN   (1u << LM_OBJ_NUM_BIGNUM_HEADER_SIGN_POS)
#define BIG_LENGTH ((1u << LM_OBJ_NUM_BIGNUM_HEADER_LENGTH_SIZE) - 1u)

/* GET-32-BITS's entries (21.2): the data type, then the header type. */
static const char GET_32_ARGTYP[] = "13273 ARGTYP (FIXNUM BIGNUM) M-I NIL";
static const char GET_32_HEADER[] = "13301 ARGTYP (FIXNUM BIGNUM) M-I NIL";

static const char XBUS_READ_ARGTYP[] = "51 ARGTYP FIXNUM PP 0";
static const char UNIBUS_READ_ARGTYP[] = "56 ARGTYP FIXNUM PP 0";
static const char XBUS_WRITE_ARGTYP[] = "101 ARGTYP FIXNUM PP 0";
static const char UNIBUS_WRITE_WORD_ARGTYP[] = "106 ARGTYP FIXNUM PP 1";
static const char UNIBUS_WRITE_ADDRESS_ARGTYP[] = "110 ARGTYP FIXNUM PP 0";

/* The state a stop restores (21.10). */
typedef struct bus_start {
	lm_vaddr_t sp;
	lm_q_t t;
	lm_q_t top; /* the word at sp */
} bus_start_t;

/* After a failure: a stop (no trap named) rewinds to the start. */
static bool
failed(lm_t *vm, const insn_t *in, const bus_start_t *s)
{
	if (vm->state.stop.trap == NULL)
		lm_t0_rewind(vm, in, s->sp, s->t, s->top);
	return false;
}

/* TRAP-UNLESS-FIXNUM (13.3): a fixnum or a character passes. */
static bool
fixnum_class(lm_q_t q)
{
	return lm_q_data_type(q) == LM_DTP_FIX ||
	    lm_q_data_type(q) == LM_DTP_CHARACTER;
}

/* GET-32-BITS step 1 (21.2) compares with DTP-FIX alone: no character. */
static bool
is_fix(lm_q_t q)
{
	return lm_q_data_type(q) == LM_DTP_FIX;
}

/* A raw read through the funnel; a status stops (section 1). */
static bool
raw_read(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t *q)
{
	lm_mem_status_t status = lm_mem_read(va, q);

	return status == LM_MEM_OK ||
	    lm_t0_mem_stop(vm, in, status, "a bus row's read stopped");
}

/* A raw write through the funnel, with no write test (21.2). */
static bool
raw_write(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t q)
{
	lm_mem_status_t status = lm_mem_write(va, q);

	return status == LM_MEM_OK ||
	    lm_t0_mem_stop(vm, in, status, "a bus row's write stopped");
}

/* The X-bus address of offset word o: its pointer plus the window's
 * first word; a sum past 25 bits stops (21.4). */
static bool
xbus_address(lm_t *vm, const insn_t *in, lm_q_t o, lm_vaddr_t *va)
{
	return lm_t0_form_address(vm, in, (uint32_t)WINDOW_IO_SPACE,
	    lm_q_pointer(o), va);
}

/*
 * The Unibus word of the whole argument word a, a byte address: bits 1-17
 * of it, so every argument reaches the window (21.4).
 */
static bool
unibus_address(lm_t *vm, const insn_t *in, lm_q_t a, lm_vaddr_t *va)
{
	(void)vm;
	(void)in;
	*va = (uint32_t)WINDOW_UNIBUS + ((a >> 1) & UNIBUS_WORD_MASK);
	return true;
}

/* How a bus row forms its address from its argument word. */
typedef bool bus_address_t(lm_t *vm, const insn_t *in, lm_q_t arg,
    lm_vaddr_t *va);

/*
 * Integer to 32 bits (GET-32-BITS, 21.2) on the word at sp, which it
 * pops: a fixnum's value sign-extended from 25 bits, or a bignum's low 32
 * bits, negated modulo 2^32 for a negative one.
 */
static bool
get_32_bits(lm_t *vm, const insn_t *in, uint32_t *u)
{
	lm_q_t v, h, w;
	num_t n;
	lm_vaddr_t va;

	if (!lm_t0_pop(vm, in, &v))
		return false;
	if (is_fix(v)) {
		*u = (uint32_t)lm_q_fixnum_value(v);
		return true;
	}
	if (lm_q_data_type(v) != LM_DTP_EXTENDED_NUMBER)
		return lm_t0_trap(vm, in, GET_32_ARGTYP, typed_pointer(v));
	/* TRANSPORT-HEADER at pointer(v): n.header at n.ref's address L. */
	if (!lm_t0_num_classify(vm, in, v, vm->state.t, &n))
		return false;
	h = n.header;
	/* M-I at 13301 is the transported address L (21.9). */
	if (LM_FIELD_GET(h, HEADER_TYPE_FIELD) != LM_HEADER_TYPE_BIGNUM)
		return lm_t0_trap(vm, in, GET_32_HEADER, lm_q_pointer(n.ref));
	if (!lm_t0_form_address(vm, in, lm_q_pointer(n.ref), 1, &va) ||
	    !raw_read(vm, in, va, &w))
		return false;
	*u = w;
	if (((h >> LM_OBJ_NUM_BIGNUM_HEADER_LENGTH_POS) & BIG_LENGTH) >= 2) {
		if (!lm_t0_form_address(vm, in, lm_q_pointer(n.ref), 2, &va) ||
		    !raw_read(vm, in, va, &w))
			return false;
		*u = (*u & ~(1u << 31)) | (w & 1u) << 31;
	}
	if (h & BIG_SIGN)
		*u = 0u - *u;
	return true;
}

/*
 * 32 bits to an integer (21.2): r as a two's-complement value, a fixnum
 * in -2^24 to 2^24 - 1, else the overflow bignum of numbers contract 5.7,
 * entered with the argument at `slot` popped.
 */
static bool
to_integer(lm_t *vm, const insn_t *in, lm_vaddr_t slot, uint32_t r,
    lm_q_t *out)
{
	const int64_t v = r & (1u << 31) ?
	    (int64_t)r - (INT64_C(1) << 32) : (int64_t)r;
	const num_entry_t e = {.slot = slot, .push = false, .t = vm->state.t};

	if (lm_fixnum_in_range(v)) {
		*out = lm_q_make(0, LM_DTP_FIX, r & LM_Q_POINTER_MASK);
		return true;
	}
	return lm_t0_num_overflow(vm, in, &e, v, out);
}

/*
 * %XBUS-READ and %UNIBUS-READ (21.4): the argument at sp passes
 * TRAP-UNLESS-FIXNUM or `argtyp` traps, nothing popped; the register's
 * word, read raw, becomes t as an integer. The read comes before the pop,
 * which writes nothing, so a stop at the address or the read finds the
 * state as at the start.
 */
static bool
bus_read(lm_t *vm, const insn_t *in, bus_address_t *address,
    const char *argtyp)
{
	bus_start_t s = {.sp = vm->state.sp, .t = vm->state.t};
	lm_vaddr_t va;
	lm_q_t r;

	if (!lm_t0_pdl_read(vm, in, s.sp, 0, &s.top))
		return false;
	if (!fixnum_class(s.top))
		return lm_t0_trap(vm, in, argtyp, typed_pointer(s.top));
	if (!address(vm, in, s.top, &va) || !raw_read(vm, in, va, &r))
		return false;
	vm->state.sp = s.sp - 1u;
	if (!to_integer(vm, in, s.sp, r, &vm->state.t))
		return failed(vm, in, &s);
	return lm_t0_deliver(vm, in);
}

/* %XBUS-READ, MISC 415 (21.4). */
bool
lm_t0_op_xbus_read(lm_t *vm, const insn_t *in)
{
	return bus_read(vm, in, xbus_address, XBUS_READ_ARGTYP);
}

/* %UNIBUS-READ, MISC 365 (21.4): every argument addresses a Unibus word. */
bool
lm_t0_op_unibus_read(lm_t *vm, const insn_t *in)
{
	return bus_read(vm, in, unibus_address, UNIBUS_READ_ARGTYP);
}

/*
 * %XBUS-WRITE, MISC 416 (21.4): the word at sp as 32 bits, popped; the
 * offset below it must pass TRAP-UNLESS-FIXNUM; the raw write at its
 * X-bus address; t := the offset word plus the window's first word, CDR
 * code and all, modulo 2^32.
 */
bool
lm_t0_op_xbus_write(lm_t *vm, const insn_t *in)
{
	bus_start_t s = {.sp = vm->state.sp, .t = vm->state.t};
	lm_vaddr_t va;
	lm_q_t o;
	uint32_t u;

	if (!lm_t0_pdl_read(vm, in, s.sp, 0, &s.top))
		return false;
	if (!get_32_bits(vm, in, &u) ||
	    !lm_t0_pdl_read(vm, in, vm->state.sp, 0, &o))
		return failed(vm, in, &s);
	if (!fixnum_class(o))
		return lm_t0_trap(vm, in, XBUS_WRITE_ARGTYP, typed_pointer(o));
	if (!xbus_address(vm, in, o, &va) || !raw_write(vm, in, va, u))
		return failed(vm, in, &s);
	vm->state.sp--;
	vm->state.t = o + (uint32_t)WINDOW_IO_SPACE;
	return lm_t0_deliver(vm, in);
}

/*
 * %UNIBUS-WRITE, MISC 366 (21.4): the word at sp must pass
 * TRAP-UNLESS-FIXNUM, else trap 106 with nothing popped; popped into t;
 * the address word below it must pass it too, else trap 110 with the word
 * in t; the raw write of t at its Unibus word, which takes bits 0-15.
 */
bool
lm_t0_op_unibus_write(lm_t *vm, const insn_t *in)
{
	bus_start_t s = {.sp = vm->state.sp, .t = vm->state.t};
	lm_vaddr_t va;
	lm_q_t a;

	if (!lm_t0_pdl_read(vm, in, s.sp, 0, &s.top))
		return false;
	if (!fixnum_class(s.top))
		return lm_t0_trap(vm, in, UNIBUS_WRITE_WORD_ARGTYP,
		    typed_pointer(s.top));
	vm->state.sp--;
	vm->state.t = typed_pointer(s.top);
	if (!lm_t0_pdl_read(vm, in, vm->state.sp, 0, &a))
		return failed(vm, in, &s);
	if (!fixnum_class(a))
		return lm_t0_trap(vm, in, UNIBUS_WRITE_ADDRESS_ARGTYP,
		    typed_pointer(a));
	if (!unibus_address(vm, in, a, &va) ||
	    !raw_write(vm, in, va, vm->state.t))
		return failed(vm, in, &s);
	vm->state.sp--;
	return lm_t0_deliver(vm, in);
}
