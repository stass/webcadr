/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The Chaosnet interface (docs/device-contract.md section 13): one CADR
 * interface on a cable of its own with no medium attached, so a
 * transmitted packet is dropped and only a `chaos` event fills the
 * receive buffer. Its registers (13.3), the interrupt service a boundary
 * runs in place of CHAOS-INTR (13.4), %CHAOS-WAKEUP (13.5) and the
 * delivery of a `chaos` event (13.6). Numbers octal unless marked decimal.
 *
 * State (13.2). The fields below are the interface; receive-done,
 * transmit-done and the interrupt request are derived from them and held
 * nowhere else. A loaded machine has no device record (13.8), so the
 * fields are unknown until a CSR write with the reset bit set makes every
 * one of them known.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../core/interp_internal.h"
#include "dev_internal.h"
#include "lm/address_layout.h"
#include "lm/devices.h"
#include "lm/disk_layout.h"
#include "lm/interp_layout.h"
#include "lm/pager.h"

/* Register byte offsets from the CSR, Unibus 764140 (13.3). */
enum {
	REG_CSR = 0,
	REG_MY_ADDRESS = 2,      /* read: my address; write: write buffer */
	REG_READ_BUFFER = 4,
	REG_BIT_COUNT = 6,
	REG_START_TRANSMIT = 012
};

/* CSR bits (13.2, 13.3). */
#define CSR_ENABLES        060u      /* 4 receive, 5 transmit */
#define CSR_RECEIVE_ENABLE 020u
#define CSR_TRANSMIT_ENABLE 040u
#define CSR_RECEIVER_CLEAR 010u      /* bit 3 */
#define CSR_TRANSMIT_DONE  0200u     /* bit 7 */
#define CSR_RESET          020000u   /* bit 13 */
#define CSR_RECEIVE_DONE   0100000u  /* bit 15 */
#define CSR_UNSUPPORTED    0407u     /* bits 0, 1, 2 and 8 */

#define RX_MAX_WORDS LM_CHAOS_RX_MAX_WORDS  /* 255 decimal */
#define TX_MAX_WORDS LM_CHAOS_TX_MAX_WORDS  /* 253 decimal; provisional (13.11) */
#define BIT_COUNT_EMPTY 07777u
#define DEFAULT_ADDRESS 03050u  /* MIT-LISPM-1 (13.1) */

_Static_assert(RX_MAX_WORDS == LM_EVENT_CHAOS_MAX_WORDS,
    "a chaos event fills at most the receive buffer");

/* The list heads, words 20-22 of the system communication area (13.4). */
#define FREE_LIST     (LM_BAND_SYSTEM_COMMUNICATION_ADDRESS + 020u)
#define TRANSMIT_LIST (LM_BAND_SYSTEM_COMMUNICATION_ADDRESS + 021u)
#define RECEIVE_LIST  (LM_BAND_SYSTEM_COMMUNICATION_ADDRESS + 022u)

/* Buffer leader words, as offsets below the header (13.4). */
enum {
	LEADER_WORD_COUNT = 2,
	LEADER_THREAD = 3,
	LEADER_CSR_1 = 4,
	LEADER_CSR_2 = 5,
	LEADER_BIT_COUNT = 6
};

/* The microcode's transmit words in A-memory (13.2). */
#define A_RETRY_COUNT 0257u  /* A-CHAOS-TRANSMIT-RETRY-COUNT */
#define A_ABORTED     0260u  /* A-CHAOS-TRANSMIT-ABORTED */
#define RETRIES       3u

/* Bit 2 (M-SBS-CHAOS) of %SEQUENCE-BREAK-SOURCE-ENABLE (13.4 step 7). */
#define M_SB_SOURCE_ENABLE \
	(LM_MVAR_SEQUENCE_BREAK_SOURCE_ENABLE - LM_WINDOW_BASE)
#define SBS_CHAOS (1u << 2)

#define NO_RECORD "the Chaosnet interface's state is unknown: the state " \
	"has no device record and no reset write has set it (device contract " \
	"13.8)"

static struct chaos {
	const lm_t *vm;  /* the machine the devices are attached to */
	bool known;
	uint32_t enables;
	uint32_t rx_len;
	uint32_t rx_next;
	uint16_t rx_words[RX_MAX_WORDS];
	uint32_t tx_len;
	uint16_t tx_words[TX_MAX_WORDS];
	uint32_t address;
	uint32_t configured_address;  /* the boot parameter (13.1) */
} chaos;

/* --- The interface (13.2, 13.3) -------------------------------------------- */

static uint32_t
csr_read(void)
{
	return (chaos.rx_len > 0 ? CSR_RECEIVE_DONE : 0) |
	    (chaos.tx_len == 0 ? CSR_TRANSMIT_DONE : 0) | chaos.enables;
}

/*
 * The CSR write of 13.3, steps 1-5: NULL, or the refusal of step 1 with
 * nothing changed. A reset write makes an unknown state known.
 */
static const char *
csr_write(uint32_t v)
{
	if ((v & CSR_UNSUPPORTED) != 0)
		return "a Chaosnet CSR write sets bit 0, 1 (loop-back), 2 "
		    "(receive-all) or 8 (device contract 13.3)";
	if (!chaos.known) {
		if ((v & CSR_RESET) == 0)
			return NO_RECORD;
		chaos.known = true;
		chaos.address = chaos.configured_address;
	}
	chaos.enables = v & CSR_ENABLES;
	if ((v & CSR_RESET) != 0)
		chaos.rx_len = chaos.rx_next = chaos.tx_len = 0;
	if ((v & CSR_RECEIVER_CLEAR) != 0)
		chaos.rx_len = chaos.rx_next = 0;
	return NULL;
}

/*
 * The start-transmit read: with no medium attached (13.1) the packet,
 * tx_words followed by the source word, is dropped, and the transmitter
 * is idle again.
 */
static const char *
start_transmit(lm_q_t *word)
{
	if (chaos.tx_len == 0)
		return "a Chaosnet start-transmit read with no word written "
		    "(device contract 13.3)";
	chaos.tx_len = 0;
	*word = chaos.address;
	return NULL;
}

static const char *
write_buffer(uint32_t v)
{
	if (chaos.tx_len >= TX_MAX_WORDS)
		return "a Chaosnet write-buffer write past 253 words (decimal; "
		    "device contract 13.3)";
	chaos.tx_words[chaos.tx_len++] = (uint16_t)v;
	return NULL;
}

static const char *
read_buffer(lm_q_t *word)
{
	if (chaos.rx_next >= chaos.rx_len)
		return "a Chaosnet read-buffer read past the received words "
		    "(device contract 13.3)";
	*word = chaos.rx_words[chaos.rx_next++];
	return NULL;
}

const char *
lm_dev_chaos_access(lm_device_op_t op, uint32_t offset, lm_q_t *word)
{
	bool read = op == LM_DEVICE_READ;

	if (!chaos.known && (read || offset != REG_CSR))
		return NO_RECORD;
	switch (offset) {
	case REG_CSR:
		if (!read)
			return csr_write(*word & 0xffffu);
		*word = csr_read();
		return NULL;
	case REG_MY_ADDRESS:
		if (!read)
			return write_buffer(*word & 0xffffu);
		*word = chaos.address;
		return NULL;
	case REG_READ_BUFFER:
		return read ? read_buffer(word) : "a Chaosnet read-buffer write "
		    "(device contract 13.3)";
	case REG_BIT_COUNT:
		if (!read)
			return "a Chaosnet bit-count write (device contract 13.3)";
		*word = chaos.rx_len > 0 ? 16u * chaos.rx_len - 1u :
		    BIT_COUNT_EMPTY;
		return NULL;
	case REG_START_TRANSMIT:
		return read ? start_transmit(word) : "a Chaosnet start-transmit "
		    "write (device contract 13.3)";
	default:
		return "a Chaosnet register address with no register (device "
		    "contract 13.3)";
	}
}

void
lm_dev_chaos_unknown(const lm_t *vm)
{
	chaos = (struct chaos){.vm = vm, .address = DEFAULT_ADDRESS,
	    .configured_address = DEFAULT_ADDRESS};
}

void
lm_dev_chaos_power_on(const lm_t *vm)
{
	uint32_t address = chaos.configured_address;

	chaos = (struct chaos){.vm = vm, .known = true, .address = address,
	    .configured_address = address};
}

void
lm_dev_chaos_restore(const lm_device_record_t *r)
{
	chaos = (struct chaos){.vm = chaos.vm, .known = true,
	    .enables = r->chaos_enables, .rx_len = r->rx_len,
	    .rx_next = r->rx_next, .tx_len = r->tx_len,
	    .address = r->chaos_address,
	    .configured_address = chaos.configured_address};
	for (uint32_t i = 0; i < r->rx_len && i < RX_MAX_WORDS; i++)
		chaos.rx_words[i] = r->rx_words[i];
	for (uint32_t i = 0; i < r->tx_len && i < TX_MAX_WORDS; i++)
		chaos.tx_words[i] = r->tx_words[i];
}

/* The words past each length are zero in the record (state contract 6.3). */
bool
lm_dev_chaos_save(lm_device_record_t *r)
{
	if (!chaos.known)
		return false;
	r->chaos_address = chaos.address;
	r->chaos_enables = chaos.enables;
	r->rx_len = chaos.rx_len;
	r->rx_next = chaos.rx_next;
	r->tx_len = chaos.tx_len;
	for (uint32_t i = 0; i < LM_DEVICE_RECORD_BUFFER_SLOTS; i++) {
		r->rx_words[i] = i < chaos.rx_len ? chaos.rx_words[i] : 0;
		r->tx_words[i] = i < chaos.tx_len ? chaos.tx_words[i] : 0;
	}
	return true;
}

/* Whether vm's interface state is known: the devices are attached to vm. */
static bool
known_for(const lm_t *vm)
{
	return chaos.known && chaos.vm == vm;
}

bool
lm_chaos_set_address(uint32_t address)
{
	if (address == 0 || address > 0177777u)
		return false;
	chaos.configured_address = address;
	return true;
}

bool
lm_chaos_request(const lm_t *vm)
{
	return known_for(vm) &&
	    ((chaos.rx_len > 0 && (chaos.enables & CSR_RECEIVE_ENABLE) != 0) ||
	    (chaos.tx_len == 0 && (chaos.enables & CSR_TRANSMIT_ENABLE) != 0));
}

/* --- The `chaos` event (13.6) ---------------------------------------------- */

lm_delivery_t
lm_chaos_receive(lm_t *vm, const insn_t *in, const uint16_t *words, size_t n)
{
	if (n < 1 || n > RX_MAX_WORDS) {
		lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a chaos event of fewer than 1 or more than 255 (decimal) "
		    "words (device contract 13.6)", NULL, (uint32_t)n);
		return LM_DELIVERY_STOPPED;
	}
	if (!known_for(vm)) {
		lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a chaos event is due and " NO_RECORD, NULL, 0);
		return LM_DELIVERY_STOPPED;
	}
	if (chaos.rx_len != 0)
		return LM_DELIVERY_WAITS;
	for (size_t i = 0; i < n; i++)
		chaos.rx_words[i] = words[i];
	chaos.rx_len = (uint32_t)n;
	chaos.rx_next = 0;
	vm->state.events_delivered++;
	return LM_DELIVERY_DONE;
}

/* --- The interrupt service (13.4) and %CHAOS-WAKEUP (13.5) ----------------- */

static lm_q_t
fix(uint32_t x)
{
	return lm_q_make(0, LM_DTP_FIX, x & LM_Q_POINTER_MASK);
}

/* b + k, the pointer field of b plus k modulo 2^25 (decimal exponent). */
static lm_vaddr_t
at(lm_q_t b, int32_t k)
{
	return (lm_q_pointer(b) + (uint32_t)k) & LM_Q_POINTER_MASK;
}

/*
 * The service's raw accesses of whole words (13.4), as the interrupt
 * microcode makes them: it may not swap, so an address whose fault would
 * need a disk transfer stops FAULT before the access, and so does one
 * the funnel routes to a device window (or the gap), so the service never
 * re-enters a device. A fault the pager resolves without a transfer
 * continues.
 */
static bool
reachable(lm_t *vm, const insn_t *in, lm_vaddr_t va)
{
	if (va >= LM_PAGED_LIMIT)
		return lm_t0_stop_at(vm, in, LM_STOP_FAULT, "a Chaosnet list or "
		    "buffer word outside the paged space", NULL, va);
	if (lm_pager_fault_needs_disk(vm, va))
		return lm_t0_stop_at(vm, in, LM_STOP_FAULT, "a Chaosnet list or "
		    "buffer word needs a disk transfer, which the interrupt "
		    "service may not make", NULL, va);
	return true;
}

static bool
read_word(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t *q)
{
	lm_mem_status_t st;

	if (!reachable(vm, in, va))
		return false;
	st = lm_mem_read(va, q);
	return st == LM_MEM_OK || lm_t0_mem_stop(vm, in, st,
	    "the Chaosnet interrupt service's read stopped");
}

static bool
write_word(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t q)
{
	lm_mem_status_t st;

	if (!reachable(vm, in, va))
		return false;
	st = lm_mem_write(va, q);
	return st == LM_MEM_OK || lm_t0_mem_stop(vm, in, st,
	    "the Chaosnet interrupt service's write stopped");
}

/* tp(word va) into *h. */
static bool
read_tp(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t *h)
{
	if (!read_word(vm, in, va, h))
		return false;
	*h = typed_pointer(*h);
	return true;
}

/* get(L): unthreads the head of list L into *h, or leaves the list NIL. */
static bool
get(lm_t *vm, const insn_t *in, lm_vaddr_t list, lm_q_t *h)
{
	lm_q_t next;

	if (!read_tp(vm, in, list, h))
		return false;
	if (*h == nil(vm))
		return true;
	return read_tp(vm, in, at(*h, -LEADER_THREAD), &next) &&
	    write_word(vm, in, list, next);
}

/* put(L, b): threads b onto the head of list L. */
static bool
put(lm_t *vm, const insn_t *in, lm_vaddr_t list, lm_q_t b)
{
	lm_q_t head;

	return read_tp(vm, in, list, &head) &&
	    write_word(vm, in, at(b, -LEADER_THREAD), head) &&
	    write_word(vm, in, list, b);
}

bool
lm_chaos_a_memory_valid(const lm_q_t *a_memory)
{
	uint32_t retries = a_memory[A_RETRY_COUNT];

	return a_memory[A_ABORTED] == 0 && (retries == 0 || retries == RETRIES);
}

/*
 * The same check where the service and %CHAOS-WAKEUP read the words: a
 * backstop, as only the service writes them and a load refuses others.
 */
static bool
hidden_words_valid(lm_t *vm, const insn_t *in)
{
	if (!lm_chaos_a_memory_valid(vm->a_memory))
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "A-CHAOS-TRANSMIT-ABORTED is not 0 or "
		    "A-CHAOS-TRANSMIT-RETRY-COUNT neither 0 nor 3: the transmit "
		    "abort handling (device contract 13.2)", NULL,
		    vm->a_memory[A_ABORTED] != 0 ? A_ABORTED : A_RETRY_COUNT);
	return true;
}

/*
 * The exit (CHAOS-INTR-EXIT), given the words at the heads of the free
 * and transmit lists: receive interrupts enabled while the free list is
 * not NIL, transmit interrupts while the transmit list is not
 * (A-CHAOS-TRANSMIT-ABORTED, held 0, is never negative). The CSR write
 * of the read value with bits 4-5 replaced changes only the enables.
 */
static void
set_enables(const lm_t *vm, lm_q_t free_head, lm_q_t transmit_head)
{
	uint32_t e = (typed_pointer(free_head) != nil(vm) ?
	    CSR_RECEIVE_ENABLE : 0) | (typed_pointer(transmit_head) != nil(vm) ?
	    CSR_TRANSMIT_ENABLE : 0);

	(void)csr_write((csr_read() & ~CSR_ENABLES) | e);
}

static bool
service_exit(lm_t *vm, const insn_t *in)
{
	lm_q_t free_head, transmit_head;

	if (!read_word(vm, in, FREE_LIST, &free_head) ||
	    !read_word(vm, in, TRANSMIT_LIST, &transmit_head))
		return false;
	set_enables(vm, free_head, transmit_head);
	return true;
}

/*
 * A register access the service makes as the microcode does: its refusal
 * (13.3) stops UNIMPLEMENTED there. System 100's lists and counts never
 * reach one.
 */
static bool
register_step(lm_t *vm, const insn_t *in, const char *why)
{
	return why == NULL || lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED, why,
	    NULL, 0);
}

/*
 * Receive steps 2-7 into buffer b, taken from the free list: n reads of
 * the read buffer, packed two halfwords to a word, low half first.
 */
static bool
receive(lm_t *vm, const insn_t *in, lm_q_t b)
{
	uint32_t c1 = csr_read(), count = 16u * chaos.rx_len, n, c2;
	lm_q_t low, high;

	n = (count >> 4) & 0377u;
	if (!write_word(vm, in, at(b, -LEADER_CSR_1), fix(c1)) ||
	    !write_word(vm, in, at(b, -LEADER_BIT_COUNT), fix(count)) ||
	    !write_word(vm, in, at(b, -LEADER_WORD_COUNT), fix(n)))
		return false;
	for (uint32_t j = 0; j < n; j += 2) {
		high = 0;
		if (!register_step(vm, in, read_buffer(&low)) ||
		    (j + 1 < n && !register_step(vm, in, read_buffer(&high))) ||
		    !write_word(vm, in, at(b, 1 + (int32_t)(j / 2u)),
		    low | high << 16))
			return false;
	}
	c2 = csr_read();
	if (!write_word(vm, in, at(b, -LEADER_CSR_2), fix(c2)) ||
	    !register_step(vm, in, csr_write(c2 + CSR_RECEIVER_CLEAR)) ||
	    !put(vm, in, RECEIVE_LIST, b))
		return false;
	if ((vm->a_memory[M_SB_SOURCE_ENABLE] & SBS_CHAOS) != 0)
		vm->state.sb_request = true;
	return true;
}

/* Step 2's stop, naming h (the address) and its word count word. */
static bool
transmit_too_long(lm_t *vm, const insn_t *in, lm_q_t h, lm_q_t count)
{
	lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED, "a Chaosnet buffer to "
	    "transmit holds more than 253 (decimal) halfwords; its word count is "
	    "the operand (device contract 13.4)", NULL, lm_q_pointer(h));
	vm->state.stop.noperands = 1;
	vm->state.stop.operands[0] = count;
	return false;
}

/* Transmit steps 0-4 (CHAOS-XMT-INTR), with transmit-done set. */
static bool
transmit(lm_t *vm, const insn_t *in)
{
	lm_q_t h, q = 0, word;
	uint32_t n, m;

	if (vm->a_memory[A_RETRY_COUNT] != 0) {
		if (!get(vm, in, TRANSMIT_LIST, &h) ||
		    (h != nil(vm) && !put(vm, in, FREE_LIST, h)))
			return false;
		vm->a_memory[A_RETRY_COUNT] = 0;
	}
	vm->a_memory[A_ABORTED] = 0;
	if (!read_tp(vm, in, TRANSMIT_LIST, &h))
		return false;
	if (h == nil(vm))
		return true;
	if (!read_word(vm, in, at(h, -LEADER_WORD_COUNT), &q))
		return false;
	n = lm_q_pointer(q);
	if (n > TX_MAX_WORDS)
		return transmit_too_long(vm, in, h, q);
	vm->a_memory[A_RETRY_COUNT] = RETRIES;
	m = n >= 1 ? n : 2u;
	for (uint32_t j = 0; j < m; j++) {
		if ((j & 1u) == 0 &&
		    !read_word(vm, in, at(h, 1 + (int32_t)(j / 2u)), &q))
			return false;
		if (!register_step(vm, in,
		    write_buffer((j & 1u) == 0 ? q & 0xffffu : q >> 16)))
			return false;
	}
	return register_step(vm, in, start_transmit(&word));
}

bool
lm_chaos_service(lm_t *vm, const insn_t *in)
{
	lm_q_t b = 0;

	if (!vm->nil_known)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "the Chaosnet interrupt service needs NIL (A-V-NIL; S3.1)",
		    NULL, 0);
	if (!hidden_words_valid(vm, in))
		return false;
	if (chaos.rx_len > 0) {
		if (!get(vm, in, FREE_LIST, &b))
			return false;
		if (b != nil(vm))
			return receive(vm, in, b) && service_exit(vm, in);
	}
	if (chaos.tx_len == 0 && !transmit(vm, in))
		return false;
	return service_exit(vm, in);
}

/*
 * %CHAOS-WAKEUP, MISC 368 (13.5): the exit of 13.4, delivering NIL. Its
 * reads are an ordinary operation's, whose faults the pager resolves.
 */
bool
lm_t0_op_chaos_wakeup(lm_t *vm, const insn_t *in)
{
	lm_q_t free_head, transmit_head;
	lm_mem_status_t st;

	if (!known_for(vm))
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "%CHAOS-WAKEUP needs " NO_RECORD, NULL, 0);
	if (!nil_t_known(vm, in) || !hidden_words_valid(vm, in))
		return false;
	if ((st = lm_mem_read(FREE_LIST, &free_head)) != LM_MEM_OK ||
	    (st = lm_mem_read(TRANSMIT_LIST, &transmit_head)) != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, st, "%CHAOS-WAKEUP's read stopped");
	set_enables(vm, free_head, transmit_head);
	vm->state.t = nil(vm);
	return lm_t0_deliver(vm, in);
}
