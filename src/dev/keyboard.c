/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Keyboard delivery (docs/device-contract.md 3.2): the effect of the
 * Unibus interrupt microcode on System 100's keyboard channel, performed
 * at a boundary with raw virtual accesses of whole words. Numbers octal
 * unless marked decimal.
 */

#include <stdbool.h>
#include <stdint.h>

#include "../core/interp_internal.h"
#include "dev_internal.h"
#include "lm/devices.h"
#include "lm/disk_layout.h"
#include "lm/interp_layout.h"

/*
 * %SYS-COM-UNIBUS-INTERRUPT-LIST, word 10 decimal of the system
 * communication area (profiles/100/layout.json system_communication).
 */
#define SYS_COM_UNIBUS_INTERRUPT_LIST \
	(LM_BAND_SYSTEM_COMMUNICATION_ADDRESS + 10u)

/* UNIBUS-CHANNEL-QS offsets, decimal (profiles/100/io.json channel_words). */
enum {
	CH_LINK = 1,
	CH_VECTOR_ADDRESS = 2,
	CH_CSR_ADDRESS = 3,
	CH_CSR_BITS = 4,
	CH_DATA_ADDRESS = 5,
	CH_BUFFER_START = 6,
	CH_BUFFER_END = 7,
	CH_BUFFER_IN_PTR = 8,
	CH_BUFFER_OUT_PTR = 9
};

/* The keyboard channel as System 100 sets it up (3.1, 3.2 step 2). */
#define KBD_VECTOR    0260u
#define KBD_CSR_VADDR 077772045u   /* Unibus 764112 */
#define KBD_DATA_VADDR 077772040u  /* Unibus 764100 */
#define CSR_BITS_READY (1u << 5)
#define CSR_BITS_REFUSED ((1u << 16) | (1u << 20) | (1u << 21))
#define BUFFER_END_SB_ENABLE (1u << 19)  /* %%UNIBUS-CSR-SB-ENABLE */
#define SBS_UNIBUS (1u << 1)             /* M-SBS-UNIBUS */

/* A bound on the channel walk over untrusted memory (step 1). */
#define MAX_CHANNELS 0100u

static bool
read_word(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t *q)
{
	lm_mem_status_t st = lm_mem_read(va & LM_Q_POINTER_MASK, q);

	return st == LM_MEM_OK || lm_t0_mem_stop(vm, in, st,
	    "the keyboard delivery's read stopped");
}

static bool
write_word(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t q)
{
	lm_mem_status_t st = lm_mem_write(va & LM_Q_POINTER_MASK, q);

	return st == LM_MEM_OK || lm_t0_mem_stop(vm, in, st,
	    "the keyboard delivery's write stopped");
}

/* Steps 1 and 2: the keyboard channel's address into *ch. */
static bool
find_channel(lm_t *vm, const insn_t *in, lm_q_t head, lm_vaddr_t *ch)
{
	lm_vaddr_t at = lm_q_pointer(head);
	lm_q_t q, csr, bits, data;

	for (uint32_t n = 0;; n++) {
		if (at == 0)
			return lm_t0_stop_at(vm, in, LM_STOP_HALT,
			    "the Unibus channel list ends before the keyboard's "
			    "vector (ILLOP)", NULL, 0);
		if (n == MAX_CHANNELS)
			return lm_t0_stop_at(vm, in, LM_STOP_FAULT,
			    "the Unibus channel list is longer than 100 channels",
			    NULL, at);
		if (!read_word(vm, in, at + CH_VECTOR_ADDRESS, &q))
			return false;
		if (lm_q_pointer(q) == KBD_VECTOR)
			break;
		if (!read_word(vm, in, at + CH_LINK, &q))
			return false;
		at = lm_q_pointer(q);
	}
	if (!read_word(vm, in, at + CH_CSR_ADDRESS, &csr) ||
	    !read_word(vm, in, at + CH_CSR_BITS, &bits) ||
	    !read_word(vm, in, at + CH_DATA_ADDRESS, &data))
		return false;
	if (lm_q_pointer(csr) != KBD_CSR_VADDR)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "the keyboard channel's CSR address is not System 100's",
		    NULL, at + CH_CSR_ADDRESS);
	if (lm_q_pointer(data) != KBD_DATA_VADDR)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "the keyboard channel's data address is not System 100's",
		    NULL, at + CH_DATA_ADDRESS);
	if ((bits & CSR_BITS_READY) == 0 || (bits & CSR_BITS_REFUSED) != 0)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "the keyboard channel's CSR bits are not System 100's",
		    NULL, at + CH_CSR_BITS);
	*ch = at;
	return true;
}

/* Steps 3-7 on the channel at ch. */
static bool
store_code(lm_t *vm, const insn_t *in, lm_vaddr_t ch, uint32_t code)
{
	lm_q_t i, e, start, out, enable;
	uint32_t next, end;
	bool masked;

	if (!read_word(vm, in, ch + CH_BUFFER_IN_PTR, &i) ||
	    !write_word(vm, in, lm_q_pointer(i), code) ||
	    !read_word(vm, in, ch + CH_BUFFER_END, &e))
		return false;
	next = i + 1u;
	masked = false;
	if ((e & BUFFER_END_SB_ENABLE) != 0) {
		if (!read_word(vm, in, LM_MVAR_SEQUENCE_BREAK_SOURCE_ENABLE,
		    &enable))
			return false;
		masked = (enable & SBS_UNIBUS) != 0;
	}
	if (masked)
		vm->state.sb_request = true;
	end = masked ? lm_q_pointer(e) : e;
	if (!((int32_t)end > (int32_t)next)) {
		if (!read_word(vm, in, ch + CH_BUFFER_START, &start))
			return false;
		next = start;
	}
	if (!read_word(vm, in, ch + CH_BUFFER_OUT_PTR, &out))
		return false;
	/* A full buffer loses the code, as the microcode does. */
	if (next != out && !write_word(vm, in, ch + CH_BUFFER_IN_PTR, next))
		return false;
	vm->state.events_delivered++;
	return true;
}

lm_delivery_t
lm_kbd_deliver(lm_t *vm, const insn_t *in, uint32_t code)
{
	lm_q_t head;
	lm_vaddr_t ch;

	switch (lm_dev_keyboard_csr()) {
	case LM_DEV_CSR_UNKNOWN:
		lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a keyboard event is due and the state has no device record "
		    "for the IOB CSR (device contract 8)", NULL, code);
		return LM_DELIVERY_STOPPED;
	case LM_DEV_CSR_DISABLED:
		return LM_DELIVERY_WAITS;
	case LM_DEV_CSR_ENABLED:
		break;
	}
	if (!read_word(vm, in, SYS_COM_UNIBUS_INTERRUPT_LIST, &head))
		return LM_DELIVERY_STOPPED;
	if (head == 0)
		return LM_DELIVERY_WAITS;
	if (!find_channel(vm, in, head, &ch) || !store_code(vm, in, ch, code))
		return LM_DELIVERY_STOPPED;
	return LM_DELIVERY_DONE;
}
