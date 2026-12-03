/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Nonlocal exits and multiple values (docs/nonlocal-contract.md, plan
 * S3.6). Section numbers below are the contract's.
 *
 * Open blocks at a return (8.1). A return sets the three A-CATCH- words
 * as for a throw of the tag FIX 0 and runs the unwind loop (9.3): every
 * open block is skipped, innermost first, except an unwind-protect, whose
 * cleanup the loop resumes (9.5); when ap reaches ipmark the return goes
 * on (9.4 step 1).
 *
 * Multiple values. A call that wants several values has ADI below its
 * call block (3): a receiver pair whose info word says how the values are
 * stored. The openers (4.3) push it; an instruction that returns values
 * finds the receiver of the current frame (6.1) and offers it values one
 * at a time (6.2), and the return itself offers the last (8.2) and then
 * flushes the ADI (3.3). A block receiver (6.3) stores each value in the
 * next of the slots its opener pushed; an indirect receiver (6.5) links to
 * another frame's receiver, which is how a frame forwards the values of a
 * call to its own caller (4.5, count T). A make-list receiver (6.4) conses
 * each value onto the end of a list whose head its opener's slot holds
 * (4.2, 4.4); RETURN-LIST and RETURN-SPREAD-KEEP-CONTROL offer the
 * elements of a list (7.4, 7.6).
 *
 * Catches (4.1, 4.2, 5). A catch opener pushes the special PDL's level and
 * the restart PC as ADI pairs, any receiver pair, and a block whose
 * function word is the *CATCH microcode entry. The body's value activates
 * the block; the entry runs *CATCH (misc 466) as a function, which returns
 * the value, so the block's ADI receives it (8.2) and the frame that
 * opened the catch goes on at the restart PC.
 *
 * Bounds (12). Every frame and ADI word is read and written raw within
 * the PDL bound of lm_t0_pdl_address, pdl_origin to sp; a value stored in
 * a receiver's slot goes through the GC write test (6.3). Every walk moves
 * strictly down the PDL and stops at its origin: ipmark (each skip is
 * POPPDL's close of an open block, instruction contract 12.12), the
 * receiver chain's call state (6.1), the ADI word of an offer (6.2, 6.5)
 * and of a flush (3.3). The value loops run over words between ap and sp.
 */

#include <stdbool.h>
#include <stdint.h>

#include "lm/interp.h"
#include "lm/interp_layout.h"
#include "lm/mem.h"
#include "lm/state_layout.h"
#include "lm/word.h"

#include "interp_internal.h"

/*
 * The function word of a catch block: DTP-U-ENTRY pointer 0, microcode
 * entry number 0, *CATCH-U-CODE-ENTRY-# (nonlocal contract section 1). A
 * block is a catch block when the
 * typed pointer of its function word is this word.
 */
#define CATCH_WORD lm_q_make(0, LM_DTP_U_ENTRY, 0)

/* The tag a return throws (8.1): FIX 0. */
#define RETURN_TAG lm_q_make(0, LM_DTP_FIX, 0)

/* Bit 30 of an ADI word: another word of the ADI lies below (3.1). */
#define ADI_FLAG LM_ADI_PREVIOUS_ADI_FLAG_MASK

/* The largest count a block receiver takes (4.5, NU4): 77 octal. */
#define COUNT_MAX 077u

/*
 * The list slot a make-list opener pushes (4.2, 4.4): DTP-SYMBOL pointer
 * 0, CDR-NEXT, as given whatever NIL is (NU6).
 */
#define LIST_SLOT lm_q_make(LM_CDR_NEXT, LM_DTP_SYMBOL, 0)

/*
 * The micro-stack level a restart pair records (4.1 step 3, NU1). The
 * runtime keeps no micro-stack and never reads it back (9.5 step 2);
 * provisional value 0, a misc run from the instruction loop.
 */
#define MICRO_STACK_LEVEL 0u

/* An ADI info word (3.1): FIX, bit 30, %%ADI-TYPE `type`. */
static lm_q_t
adi_info(uint32_t type)
{
	return lm_q_make(1, LM_DTP_FIX, type << LM_ADI_TYPE_POS);
}

/* A return-info word (3.2) with storing option `option`. */
static lm_q_t
return_info(uint32_t option)
{
	return adi_info(LM_ADI_RETURN_INFO) |
	    (option << LM_ADI_RET_STORING_OPTION_POS);
}

/* The info word w with %%ADI-TYPE 7: the pair has taken its values. */
static lm_q_t
used_up(lm_q_t w)
{
	return (w & ~LM_ADI_TYPE_MASK) |
	    ((uint32_t)LM_ADI_USED_UP_RETURN_INFO << LM_ADI_TYPE_POS);
}

/*
 * 12.1, NU10: a trap after an offer has changed a receiver cannot be
 * proceeded by running the instruction again, and no continuation is
 * defined, so its report becomes a stop. The report keeps the trap's name;
 * any other stop is left as it is.
 */
static bool
no_restart(lm_t *vm)
{
	if (vm->state.stop.trap != NULL)
		vm->state.stop.what =
		    "a trap after a multiple-value offer changed the receiver has no restart (nonlocal contract 12.1, NU10)";
	return false;
}

/*
 * 9.3 step 2: whether the loop, throwing `catch_tag`, resumes a catch
 * block whose tag is `g`. An unwind-protect (tag T) always; nothing else
 * for a return (FIX 0) or a throw of T; a catch-all (NIL) or a catch of
 * the thrown tag otherwise. All are typed pointers.
 */
static bool
resumes(const lm_t *vm, lm_q_t g, lm_q_t catch_tag)
{
	lm_q_t t = truth(vm, true);

	if (g == t)
		return true;
	if (catch_tag == RETURN_TAG || catch_tag == t)
		return false;
	return g == nil(vm) || g == catch_tag;
}

/*
 * 9.3 step 2: whether the open block at ipmark is a catch block the loop
 * resumes. A catch block's tag, its first argument, must lie at or below
 * sp (NU11: the CADR compares the stale word above the stack).
 */
static bool
open_block_resumes(lm_t *vm, const insn_t *in, lm_q_t catch_tag,
    bool *resume)
{
	lm_vaddr_t i = vm->state.ipmark;
	lm_q_t fn, g;

	*resume = false;
	if (!lm_t0_pdl_read(vm, in, i, 0, &fn))
		return false;
	if (typed_pointer(fn) != CATCH_WORD)
		return true;
	if (i + 1 > vm->state.sp)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a catch block's tag lies above sp (nonlocal contract 12, NU11)",
		    NULL, i);
	if (!lm_t0_pdl_read(vm, in, i, 1, &g))
		return false;
	*resume = resumes(vm, typed_pointer(g), catch_tag);
	return true;
}

/*
 * 8.1: a return of t from a frame with call blocks open. The A-CATCH-
 * words take the tag FIX 0 (A 437, a temporary), the action NIL and the
 * count NIL (catch_action and catch_count, section 1), CDR code 0. The
 * loop (9.3) then skips each open block that is not an
 * unwind-protect; at ap = ipmark the return goes on (9.4 step 1).
 */
bool
lm_t0_return_open(lm_t *vm, const insn_t *in)
{
	lm_state_t *s = &vm->state;
	bool resume;

	if (!nil_t_known(vm, in))
		return false;
	vm->a_memory[LM_AM_A_CATCH_TAG] = RETURN_TAG;
	s->catch_action = nil(vm);
	s->catch_count = nil(vm);
	while (s->ap != s->ipmark) {
		if (!open_block_resumes(vm, in, RETURN_TAG, &resume))
			return false;
		if (resume)
			return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "a return through an unwind-protect: resuming its cleanup is S3.6's (nonlocal contract 9.5)",
			    NULL, s->ipmark);
		if (!lm_t0_close_open_block(vm, in)) /* 9.3 step 3 */
			return false;
	}
	return true;
}

/* A raw write of the PDL word `index` words from `base` (section 12). */
static bool
pdl_write(lm_t *vm, const insn_t *in, lm_vaddr_t base, int64_t index,
    lm_q_t q)
{
	lm_vaddr_t va;
	lm_mem_status_t status;

	if (!lm_t0_pdl_address(vm, in, base, index, &va))
		return false;
	if ((status = lm_mem_write(va, q)) != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status, "an ADI write stopped");
	return true;
}

/*
 * 3.3: flush the ADI of the block whose function word is at f. j walks
 * the data from f - 5 down, two words a pass; sp drops below each, and
 * the walk ends at the datum without bit 30, the lowest. Value slots an
 * opener pushed before its ADI stay on the stack.
 */
static bool
flush_adi(lm_t *vm, const insn_t *in, lm_vaddr_t f)
{
	int64_t j = (int64_t)f - 5;
	lm_q_t d;

	for (;;) {
		if (j - 1 < (int64_t)vm->pdl_origin)
			return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "an ADI flush runs below the regular PDL's origin (nonlocal contract 3.3)",
			    NULL, f);
		if (!lm_t0_pdl_read(vm, in, (lm_vaddr_t)j, 0, &d))
			return false;
		vm->state.sp = (lm_vaddr_t)(j - 1);
		if (!(d & ADI_FLAG))
			return true;
		j -= 2;
	}
}

/*
 * 6.1: the receiver of the values of the block whose call state is at k:
 * the first call state up the chain of D-RETURN blocks, each reached by
 * its delta to the active block. *rv is its address and *wants whether it
 * has ADI-PRESENT.
 */
static bool
find_receiver(lm_t *vm, const insn_t *in, lm_vaddr_t k, lm_vaddr_t *rv,
    bool *wants)
{
	lm_q_t cs;
	uint32_t da;

	for (;;) {
		if (!lm_t0_pdl_read(vm, in, k, 0, &cs))
			return false;
		if (LM_FIELD_GET(cs, LP_CLS_DESTINATION) != DEST_RETURN)
			break;
		da = LM_FIELD_GET(cs, LP_CLS_DELTA_TO_ACTIVE_BLOCK);
		if (da == 0)
			return lm_t0_stop_at(vm, in, LM_STOP_HALT,
			    "a D-RETURN call state with no delta to the active block: the microcode halts (ILLOP, nonlocal contract 6.1)",
			    NULL, k);
		if (da > k - vm->pdl_origin)
			return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "a D-RETURN call state's delta leads below the regular PDL (nonlocal contract 6.1, 12)",
			    NULL, k);
		k -= da;
	}
	*rv = k;
	*wants = (cs & LM_LP_CLS_ADI_PRESENT_MASK) != 0;
	return true;
}

/* 6.2: how a value is offered (the contract's lm_mv_mode_t, M-S). */
typedef enum { MV_NEXT, MV_NONE, MV_LAST } mv_mode_t;

/*
 * 6.3: store x into the block receiver whose info word w is at k: the
 * slot its datum at k - 1 locates, then the datum moves to the next slot
 * and the count of values expected drops; at 0 the pair is used up (type
 * 7). *more: the receiver takes another value.
 */
static bool
store_block(lm_t *vm, const insn_t *in, lm_vaddr_t k, lm_q_t w, lm_q_t x,
    bool *more)
{
	uint32_t m = LM_FIELD_GET(w, ADI_RET_NUM_VALS_EXPECTING);
	lm_q_t p, slot;
	lm_vaddr_t at;

	if (m == 0)
		return lm_t0_stop_at(vm, in, LM_STOP_HALT,
		    "a block receiver offered a value it has no slot for: the microcode halts (nonlocal contract 6.3 step 1)",
		    NULL, k);
	m--;
	w = (w & ~LM_ADI_RET_NUM_VALS_EXPECTING_MASK) |
	    (m << LM_ADI_RET_NUM_VALS_EXPECTING_POS);
	if (m == 0)
		w = used_up(w);
	if (!pdl_write(vm, in, k, 0, w) ||
	    !lm_t0_pdl_read(vm, in, k, -1, &p))
		return false;
	at = lm_q_pointer(p);
	if (lm_q_data_type(p) != LM_DTP_LOCATIVE || at < vm->pdl_origin ||
	    at > vm->state.sp)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a block receiver's datum is not a locative into the regular PDL (nonlocal contract 6.3 step 3, NU11)",
		    NULL, k - 1);
	if (!pdl_write(vm, in, k, -1, p + 1) ||
	    !lm_t0_pdl_read(vm, in, at, 0, &slot) ||
	    !lm_t0_write_tested(vm, in, at,
	    (slot & LM_Q_CDR_CODE_MASK) | typed_pointer(x),
	    "a multiple-value store stopped"))
		return false;
	*more = m > 0;
	return true;
}

/*
 * 6.4: the make-list receiver whose info word w is at k. Its datum at
 * k - 1 locates where the next value goes: a locative to the list slot
 * before the first value, then the list's last cons. A value is consed
 * (cdr NIL), the datum moves to the new cons, and the RPLACD of the old
 * datum links it in; for a locative that stores it into the slot, whose
 * CDR code stays. An offer of no values (mode none) only marks the pair
 * used up. The receiver always takes more. Its traps have no restart
 * (mv_offer). The cons comes first and the datum's check after it, in
 * the contract's order, so a bad datum stops with the cons made.
 */
static bool
store_list(lm_t *vm, const insn_t *in, lm_vaddr_t k, lm_q_t w, lm_q_t x,
    mv_mode_t mode, bool *more)
{
	lm_vaddr_t at;
	lm_q_t c, d;

	*more = true;
	if (mode == MV_NONE)
		return pdl_write(vm, in, k, 0, used_up(w));
	if (!lm_t0_ncons(vm, in, x, &c) ||
	    !lm_t0_pdl_address(vm, in, k, -1, &at) ||
	    !lm_t0_read_typed(vm, in, at, LM_KIND_TRANSPORT, vm->state.t, &d,
	    NULL))
		return false;
	if (lm_q_data_type(d) != LM_DTP_LOCATIVE &&
	    lm_q_data_type(d) != LM_DTP_LIST)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a make-list receiver's datum is neither a locative nor a list: the openers build only these (nonlocal contract 6.4, 13)",
		    NULL, at);
	return pdl_write(vm, in, at, 0, (d & LM_Q_CDR_CODE_MASK) |
	    typed_pointer(c)) && lm_t0_rplacd(vm, in, typed_pointer(d), c);
}

/*
 * 6.2: offer x to the ADI of the block whose call state is at cs, which
 * has ADI-PRESENT. The walk goes down the pairs from the highest info
 * word at cs - 1 to the first return-info pair, whose storing option
 * takes the value; an indirect pair (6.5) moves the walk to the info word
 * its datum locates, lower on the PDL. *more: the receiver takes another
 * value. x is not changed. Callers use mv_offer.
 */
static bool
offer_walk(lm_t *vm, const insn_t *in, lm_vaddr_t cs, lm_q_t x,
    mv_mode_t mode, bool *more)
{
	lm_vaddr_t k;
	lm_q_t w, d;

	*more = false;
	if (lm_q_data_type(x) == LM_DTP_STACK_CLOSURE)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a stack closure offered as a value is copied out of its frame: S3.5 (nonlocal contract 6.2 step 1)",
		    NULL, cs);
	if (!lm_t0_pdl_address(vm, in, cs, -1, &k))
		return false;
	for (;;) {
		if (!lm_t0_pdl_read(vm, in, k, 0, &w))
			return false;
		if (lm_q_data_type(w) != LM_DTP_FIX)
			return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "an ADI info word is not a fixnum: the CADR traps DATA-TYPE-SCREWUP ADI with no proceed (nonlocal contract 6.2 step 3, NU5)",
			    NULL, k);
		if (LM_FIELD_GET(w, ADI_TYPE) == LM_ADI_RETURN_INFO) {
			switch (LM_FIELD_GET(w, ADI_RET_STORING_OPTION)) {
			case LM_ADI_ST_BLOCK:
				return store_block(vm, in, k, w, x, more);
			case LM_ADI_ST_MAKE_LIST:
				return store_list(vm, in, k, w, x, mode, more);
			case LM_ADI_ST_INDIRECT:
				/*
				 * 6.5: the return's own value is not forwarded;
				 * otherwise the walk goes on at the info word the
				 * datum locates, or ends at a link of pointer 0.
				 */
				if (mode == MV_LAST)
					return true;
				if (!lm_t0_pdl_read(vm, in, k, -1, &d))
					return false;
				if (lm_q_pointer(d) == 0)
					return true;
				if (lm_q_pointer(d) >= k ||
				    lm_q_pointer(d) < vm->pdl_origin)
					return lm_t0_stop_at(vm, in,
					    LM_STOP_UNIMPLEMENTED,
					    "an indirect receiver's link does not lead down the regular PDL (nonlocal contract 6.5)",
					    NULL, k - 1);
				k = lm_q_pointer(d);
				continue;
			default:
				return lm_t0_stop_at(vm, in, LM_STOP_HALT,
				    "a return-info pair with storing option 0, 2 or 5-7: the microcode halts (nonlocal contract 6.2 step 3)",
				    NULL, k);
			}
		}
		/* 6.2 step 4: the next pair down, if any. */
		if (!(w & ADI_FLAG))
			return lm_t0_stop_at(vm, in, LM_STOP_HALT,
			    "an ADI info word without bit 30: the microcode halts (ILLOP, nonlocal contract 6.2 step 4)",
			    NULL, k);
		if (!lm_t0_pdl_read(vm, in, k, -1, &d))
			return false;
		if (!(d & ADI_FLAG))
			return true;
		if (!lm_t0_pdl_address(vm, in, k, -2, &k))
			return false;
	}
}

/*
 * 6.2, the contract's lm_mv_offer: the walk, with any trap inside it made
 * a stop (no_restart). Every trap inside an offer comes during or after
 * the change it makes to a receiver, whichever receiver it reaches.
 */
static bool
mv_offer(lm_t *vm, const insn_t *in, lm_vaddr_t cs, lm_q_t x, mv_mode_t mode,
    bool *more)
{
	return offer_walk(vm, in, cs, x, mode, more) || no_restart(vm);
}

/*
 * 8.2, the contract's lm_return_adi: 14.8 step 6 for a call state with
 * ADI-PRESENT. While the offer runs sp is ap; t, the value returned, goes
 * to the returning block's own ADI with mode last (the answer is not
 * read). The flush then leaves sp below the ADI.
 */
bool
lm_t0_return_adi(lm_t *vm, const insn_t *in)
{
	lm_state_t *s = &vm->state;
	lm_vaddr_t cs;
	bool more;

	s->sp = s->ap;
	return lm_t0_pdl_address(vm, in, s->ap, -3, &cs) &&
	    mv_offer(vm, in, cs, s->t, MV_LAST, &more) &&
	    flush_adi(vm, in, s->ap);
}

/* 7: the receiver of the current frame's values (6.1 from ap - 3). */
static bool
frame_receiver(lm_t *vm, const insn_t *in, lm_vaddr_t *rv, bool *wants)
{
	lm_vaddr_t cs;

	return lm_t0_pdl_address(vm, in, vm->state.ap, -3, &cs) &&
	    find_receiver(vm, in, cs, rv, wants);
}

/*
 * 7.1, 7.2 step 4, 7.5 step 4: offer the words first to first + n - 2 to
 * the receiver rv in turn (mode next), stopping at the first it answers
 * done for. *x is that word, else the word at first + n - 1, whole. n is
 * at least 1 (each caller's count check).
 */
static bool
offer_values(lm_t *vm, const insn_t *in, lm_vaddr_t rv, lm_vaddr_t first,
    uint32_t n, lm_q_t *x)
{
	bool more = true;

	for (uint32_t i = 0; more && i < n; i++) {
		if (!lm_t0_pdl_read(vm, in, first, i, x))
			return false;
		if (i + 1 < n && !mv_offer(vm, in, rv, *x, MV_NEXT, &more))
			return false;
	}
	return true;
}

/* 7: "return x", lm_return from 14.8 step 1 with t := x. */
static bool
return_value(lm_t *vm, const insn_t *in, lm_q_t x)
{
	vm->state.t = x;
	return lm_t0_return(vm, in);
}

/*
 * 7.1: the top n words are the values, the first lowest; nothing is
 * popped. A receiver that does not want gets the first.
 */
static bool
return_top(lm_t *vm, const insn_t *in, uint32_t n)
{
	lm_vaddr_t first, rv;
	bool wants;
	lm_q_t x;

	if (!lm_t0_pdl_address(vm, in, vm->state.sp, 1 - (int64_t)n, &first) ||
	    !frame_receiver(vm, in, &rv, &wants) ||
	    !offer_values(vm, in, rv, first, wants ? n : 1, &x))
		return false;
	return return_value(vm, in, x);
}

/* %RETURN-2, MISC 256 (7.1). */
bool
lm_t0_op_return_2(lm_t *vm, const insn_t *in)
{
	return return_top(vm, in, 2);
}

/* %RETURN-3, MISC 257 (7.1). */
bool
lm_t0_op_return_3(lm_t *vm, const insn_t *in)
{
	return return_top(vm, in, 3);
}

/*
 * 7.2 step 2, 7.5 step 1: the count n in the word c, of the values that
 * end at `last`: at least 1, and every value above ap (NU3).
 */
static bool
value_count(lm_t *vm, const insn_t *in, lm_q_t c, lm_vaddr_t last,
    uint32_t *n)
{
	*n = lm_q_pointer(c);
	if (*n == 0 || (int64_t)last - *n < (int64_t)vm->state.ap)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a value count of 0 or one reaching the frame at ap (nonlocal contract 7.2 step 2, NU3); the address is the count",
		    NULL, *n);
	return true;
}

/*
 * %RETURN-N, MISC 258 (7.2): pop the count n; the values are the n words
 * then on the top. A receiver that does not want gets the first, popped.
 */
bool
lm_t0_op_return_n(lm_t *vm, const insn_t *in)
{
	lm_state_t *s = &vm->state;
	lm_vaddr_t first, rv;
	uint32_t n;
	bool wants;
	lm_q_t c, x;

	if (!lm_t0_pdl_read(vm, in, s->sp, 0, &c))
		return false;
	if (lm_q_data_type(c) != LM_DTP_FIX)
		return lm_t0_trap(vm, in, "ARGTYP FIXNUM PP NIL", 0);
	if (!value_count(vm, in, c, s->sp - 1, &n) ||
	    !frame_receiver(vm, in, &rv, &wants) || !lm_t0_pop(vm, in, &c))
		return false;
	first = s->sp - n + 1;
	if (!wants) {
		s->sp = first;
		return lm_t0_pop(vm, in, &x) && return_value(vm, in, x);
	}
	return offer_values(vm, in, rv, first, n, &x) &&
	    return_value(vm, in, x);
}

/*
 * RETURN-NEXT-VALUE, MISC 259 (7.3): pop a value and offer it; while the
 * receiver takes more the frame keeps running with the value delivered,
 * otherwise it returns the value.
 */
bool
lm_t0_op_return_next_value(lm_t *vm, const insn_t *in)
{
	lm_vaddr_t rv;
	bool wants, more = false;
	lm_q_t x;

	if (!frame_receiver(vm, in, &rv, &wants) || !lm_t0_pop(vm, in, &x) ||
	    (wants && !mv_offer(vm, in, rv, x, MV_NEXT, &more)))
		return false;
	if (!more)
		return return_value(vm, in, x);
	vm->state.t = x;
	return lm_t0_deliver(vm, in);
}

/*
 * RETURN-N-KEEP-CONTROL, MISC 494 (7.5 with a := ap): the stack is
 * ..., v1, ..., vn, FIX n. The first n - 1 values go to the current
 * frame's receiver; the value it stops at, or vn, replaces them all on
 * the top. 7.5 gives no delivery, so only D-IGNORE (the compiler's) is
 * taken; another destination, like the receiver that does not want
 * (NU2), stops before anything changes.
 */
bool
lm_t0_op_return_n_keep_control(lm_t *vm, const insn_t *in)
{
	lm_state_t *s = &vm->state;
	lm_vaddr_t rv;
	uint32_t n;
	bool wants;
	lm_q_t c, x;

	if (in->op.dest != DEST_IGNORE)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "RETURN-N-KEEP-CONTROL with a destination other than D-IGNORE: 7.5 gives it no delivery (nonlocal contract 7.5)",
		    NULL, in->op.dest);
	if (!lm_t0_pdl_read(vm, in, s->sp, 0, &c) ||
	    !value_count(vm, in, c, s->sp - 1, &n) ||
	    !frame_receiver(vm, in, &rv, &wants))
		return false;
	if (!wants)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "RETURN-N-KEEP-CONTROL to a receiver that wants one value (nonlocal contract 7.5 step 5, NU2)",
		    NULL, rv);
	if (!lm_t0_pop(vm, in, &c) ||
	    !offer_values(vm, in, rv, s->sp - n + 1, n, &x))
		return false;
	s->sp -= n;
	s->t = x;
	return lm_t0_push(vm, in, x);
}

/*
 * 4.5 without its pushes: the receiver pair a count n (a typed pointer)
 * asks for, its datum *dk and info word *di, and *slots, the value slots
 * to push below it (0 for T). NIL, which searches for a catch (9.2), and
 * a count outside 1-77 (NU4) stop. Nothing is changed.
 */
static bool
plan_receiver(lm_t *vm, const insn_t *in, lm_q_t n, lm_q_t *dk, lm_q_t *di,
    uint32_t *slots)
{
	lm_vaddr_t m;
	bool wants;

	*slots = 0;
	if (n == nil(vm))
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a multiple-value count of NIL forwards to a catch found by the throw search: S3.6 part (c) (nonlocal contract 4.5, 9.2)",
		    NULL, 0);
	if (n == truth(vm, true)) {
		if (!frame_receiver(vm, in, &m, &wants))
			return false;
		*dk = wants ? lm_q_make(0, LM_DTP_LOCATIVE, m - 1) : nil(vm);
		*di = return_info(LM_ADI_ST_INDIRECT);
		return true;
	}
	if (lm_q_data_type(n) != LM_DTP_FIX || lm_q_pointer(n) == 0 ||
	    lm_q_pointer(n) > COUNT_MAX)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a multiple-value count that is not a fixnum from 1 to 77 (nonlocal contract 4.5, NU4); the address is its pointer",
		    NULL, lm_q_pointer(n));
	*slots = lm_q_pointer(n);
	/* The first slot: sp - 1 while the two operands are still pushed. */
	*dk = lm_q_make(0, LM_DTP_LOCATIVE, vm->state.sp - 1);
	*di = return_info(LM_ADI_ST_BLOCK) |
	    (*slots << LM_ADI_RET_NUM_VALS_TOTAL_POS) |
	    (*slots << LM_ADI_RET_NUM_VALS_EXPECTING_POS);
	return true;
}

/* 4.5: the n value slots of a block receiver, NIL/NEXT each. */
static bool
push_slots(lm_t *vm, const insn_t *in, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++)
		if (!lm_t0_push(vm, in, lm_q_with_cdr_code(nil(vm), LM_CDR_NEXT)))
			return false;
	return true;
}

/*
 * 4's open: the block for fn, its word whole, with the instruction's
 * destination as the block's; ADI-PRESENT set in its call state (the
 * deltas count from the function word, so the ADI below changes nothing);
 * t := fn.
 */
static bool
open_with_adi(lm_t *vm, const insn_t *in, lm_q_t fn)
{
	lm_state_t *s = &vm->state;
	lm_q_t cs;

	if (!lm_t0_call_open(vm, in, fn, in->op.dest) ||
	    !lm_t0_pdl_read(vm, in, s->sp, -3, &cs) ||
	    !pdl_write(vm, in, s->sp, -3, cs | LM_LP_CLS_ADI_PRESENT_MASK))
		return false;
	s->t = fn;
	return true;
}

/*
 * 4.3: %CALL-MULT-VALUE and %CALL0-MULT-VALUE. The stack holds the
 * function and the count (top). The count is decoded before either is
 * popped, so its stops change nothing. Then: the value slots, the
 * receiver pair (datum bit 30 clear), the block opened with the popped
 * function word.
 */
static bool
call_mult_value(lm_t *vm, const insn_t *in, bool activate)
{
	lm_state_t *s = &vm->state;
	lm_q_t n, fn, dk, di;
	uint32_t slots;

	if (!nil_t_known(vm, in) || !lm_t0_pdl_read(vm, in, s->sp, 0, &n) ||
	    !lm_t0_pdl_read(vm, in, s->sp, -1, &fn) ||
	    !plan_receiver(vm, in, typed_pointer(n), &dk, &di, &slots))
		return false;
	s->sp -= 2;
	if (!push_slots(vm, in, slots) || !lm_t0_push(vm, in, dk) ||
	    !lm_t0_push(vm, in, di) || !open_with_adi(vm, in, fn))
		return false;
	return !activate || lm_t0_call_activate(vm, in);
}

/* %CALL-MULT-VALUE, MISC 254 (4.3). */
bool
lm_t0_op_call_mult_value(lm_t *vm, const insn_t *in)
{
	return call_mult_value(vm, in, false);
}

/* %CALL0-MULT-VALUE, MISC 255 (4.3 step 5): the block is activated. */
bool
lm_t0_op_call0_mult_value(lm_t *vm, const insn_t *in)
{
	return call_mult_value(vm, in, true);
}

/*
 * 4.4: %CALL-MULT-VALUE-LIST and %CALL0-MULT-VALUE-LIST. Pop the function
 * word; push the list slot and a make-list receiver pair locating it
 * (datum bit 30 clear), then open the block.
 */
static bool
call_mult_value_list(lm_t *vm, const insn_t *in, bool activate)
{
	lm_q_t fn;
	lm_vaddr_t slot;

	if (!lm_t0_pop(vm, in, &fn))
		return false;
	slot = vm->state.sp + 1;
	if (!lm_t0_push(vm, in, LIST_SLOT) ||
	    !lm_t0_push(vm, in, lm_q_make(0, LM_DTP_LOCATIVE, slot)) ||
	    !lm_t0_push(vm, in, return_info(LM_ADI_ST_MAKE_LIST)) ||
	    !open_with_adi(vm, in, fn))
		return false;
	return !activate || lm_t0_call_activate(vm, in);
}

/* %CALL-MULT-VALUE-LIST, MISC 355 (4.4). */
bool
lm_t0_op_call_mult_value_list(lm_t *vm, const insn_t *in)
{
	return call_mult_value_list(vm, in, false);
}

/* %CALL0-MULT-VALUE-LIST, MISC 356 (4.4): the block is activated. */
bool
lm_t0_op_call0_mult_value_list(lm_t *vm, const insn_t *in)
{
	return call_mult_value_list(vm, in, true);
}

/*
 * 4.1 steps 2 and 3: the bind-level pair, the special PDL's level sb - o
 * in the datum's 25-bit pointer (an empty special PDL, level -1, is
 * 177777777; 9.5 step 3 sign-extends it back), then the restart pair, the
 * restart PC r (a typed pointer) with bit 30.
 */
static bool
push_catch_pairs(lm_t *vm, const insn_t *in, lm_q_t r)
{
	uint32_t level = (vm->state.sb - vm->special_pdl_origin) &
	    LM_Q_POINTER_MASK;

	return lm_t0_push(vm, in, lm_q_make(0, LM_DTP_FIX, level)) &&
	    lm_t0_push(vm, in, adi_info(LM_ADI_BIND_STACK_LEVEL)) &&
	    lm_t0_push(vm, in, r | ADI_FLAG) &&
	    lm_t0_push(vm, in, adi_info(LM_ADI_RESTART_PC) | MICRO_STACK_LEVEL);
}

/* %CATCH-OPEN, MISC 302 (4.1): pop the restart PC, the pairs, the block. */
bool
lm_t0_op_catch_open(lm_t *vm, const insn_t *in)
{
	lm_q_t r;

	return lm_t0_pop(vm, in, &r) &&
	    push_catch_pairs(vm, in, typed_pointer(r)) &&
	    open_with_adi(vm, in, CATCH_WORD);
}

/*
 * %CATCH-OPEN-MV, MISC 303 (4.2): the stack holds the restart PC and the
 * count (top). As 4.3, the count is decoded before either is popped. The
 * value slots, the catch's two pairs, the receiver pair (datum bit 30
 * set: the restart pair lies below), the block.
 */
bool
lm_t0_op_catch_open_mv(lm_t *vm, const insn_t *in)
{
	lm_state_t *s = &vm->state;
	lm_q_t n, r, dk, di;
	uint32_t slots;

	if (!nil_t_known(vm, in) || !lm_t0_pdl_read(vm, in, s->sp, 0, &n) ||
	    !lm_t0_pdl_read(vm, in, s->sp, -1, &r) ||
	    !plan_receiver(vm, in, typed_pointer(n), &dk, &di, &slots))
		return false;
	s->sp -= 2;
	return push_slots(vm, in, slots) &&
	    push_catch_pairs(vm, in, typed_pointer(r)) &&
	    lm_t0_push(vm, in, dk | ADI_FLAG) && lm_t0_push(vm, in, di) &&
	    open_with_adi(vm, in, CATCH_WORD);
}

/*
 * %CATCH-OPEN-MV-LIST, MISC 309 (4.2): pop the restart PC; the list slot,
 * the catch's two pairs, a make-list receiver pair locating the slot
 * (datum bit 30 set), the block.
 */
bool
lm_t0_op_catch_open_mv_list(lm_t *vm, const insn_t *in)
{
	lm_q_t r;
	lm_vaddr_t slot;

	if (!lm_t0_pop(vm, in, &r))
		return false;
	slot = vm->state.sp + 1;
	return lm_t0_push(vm, in, LIST_SLOT) &&
	    push_catch_pairs(vm, in, typed_pointer(r)) &&
	    lm_t0_push(vm, in, lm_q_make(0, LM_DTP_LOCATIVE, slot) | ADI_FLAG) &&
	    lm_t0_push(vm, in, return_info(LM_ADI_ST_MAKE_LIST)) &&
	    open_with_adi(vm, in, CATCH_WORD);
}

/*
 * *CATCH, MISC 310 (5), the contract's lm_catch_entry: t := the popped
 * value; the tag below it is popped and discarded; t is delivered. Run as
 * the *CATCH microcode entry (lm_t0_misc_apply with D-RETURN) the
 * delivery is the catch block's return, whose ADI receives t (8.2).
 */
bool
lm_t0_op_catch(lm_t *vm, const insn_t *in)
{
	lm_q_t value, tag;

	if (!lm_t0_pop(vm, in, &value) || !lm_t0_pop(vm, in, &tag))
		return false;
	vm->state.t = typed_pointer(value);
	return lm_t0_deliver(vm, in);
}

/*
 * The loop of 7.4 and 7.6 on the non-empty list in t: offer each element
 * but the last to the receiver rv (mode next) until it answers done; t :=
 * the element it stops at, or the last. A CAR-and-CDR trap before the
 * first offer is the step's own, the list still in t (12.3's continuation);
 * after it there is no restart (12.1, NU10). The funnel's work budget
 * bounds the loop (instruction contract 3.2). `a` is not read after an
 * offer that may allocate: a make-list receiver never answers done.
 */
static bool
spread(lm_t *vm, const insn_t *in, lm_vaddr_t rv)
{
	bool more = true, offered = false;
	lm_q_t a;

	for (;;) {
		if (!lm_t0_car_and_cdr_step(vm, in, &a))
			return offered ? no_restart(vm) : false;
		if (is_nil(vm, vm->state.t))
			break;
		if (!mv_offer(vm, in, rv, a, MV_NEXT, &more))
			return false;
		offered = true;
		if (!more)
			break;
	}
	vm->state.t = a;
	return true;
}

/*
 * RETURN-LIST, MISC 260 (7.4): pop a list and give its elements to the
 * current frame's receiver, delivering (the compiler's D-RETURN returns)
 * the one it stops at. NIL offers no values (mode none) and delivers NIL;
 * a receiver that does not want gets the first element.
 */
bool
lm_t0_op_return_list(lm_t *vm, const insn_t *in)
{
	lm_state_t *s = &vm->state;
	lm_vaddr_t rv;
	bool wants, more;
	lm_q_t l;

	if (!nil_t_known(vm, in) || !frame_receiver(vm, in, &rv, &wants) ||
	    !lm_t0_pop(vm, in, &l))
		return false;
	s->t = typed_pointer(l);
	if (is_nil(vm, s->t)) {
		if (wants && !mv_offer(vm, in, rv, s->t, MV_NONE, &more))
			return false;
	} else if (!(wants ? spread(vm, in, rv) : lm_t0_car_step(vm, in)))
		return false;
	return lm_t0_deliver(vm, in);
}

/*
 * RETURN-SPREAD-KEEP-CONTROL, MISC 495 (7.6 with a := ap): as RETURN-LIST,
 * but the value it stops at is pushed (CDR code 0) for the return that
 * follows, not delivered, and its tests run in 7.6's order, which differs
 * from 7.4's: a receiver that does not want gets the CAR step even of
 * NIL (which can trap by the CAR-of-symbol mode, where RETURN-LIST takes
 * NIL without a step). Then, as every keep-control row, t is delivered to
 * the instruction's destination (section 2; the compiler's D-IGNORE
 * delivers nothing).
 */
bool
lm_t0_op_return_spread_keep_control(lm_t *vm, const insn_t *in)
{
	lm_state_t *s = &vm->state;
	lm_vaddr_t rv;
	bool wants, more;
	lm_q_t l;

	if (!nil_t_known(vm, in) || !frame_receiver(vm, in, &rv, &wants) ||
	    !lm_t0_pop(vm, in, &l))
		return false;
	s->t = typed_pointer(l);
	if (!wants) {
		if (!lm_t0_car_step(vm, in))
			return false;
	} else if (is_nil(vm, s->t)) {
		if (!mv_offer(vm, in, rv, s->t, MV_NONE, &more))
			return false;
	} else if (!spread(vm, in, rv))
		return false;
	return lm_t0_push(vm, in, typed_pointer(s->t)) &&
	    lm_t0_deliver(vm, in);
}
