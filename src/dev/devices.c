/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The X-bus and Unibus windows, the 60 Hz tick and %BEEP
 * (docs/device-contract.md sections 1, 4-8; lm/devices.h). Addresses and
 * bit numbers are the contract's: numbers octal unless marked decimal.
 */

#include "lm/devices.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/interp.h"
#include "dev_internal.h"
#include "lm/address_layout.h"
#include "lm/interp_layout.h"

/* The windows' 25-bit first addresses (contract section 1). */
#define XBUS_FIRST   0177000000u
#define UNIBUS_FIRST 0177400000u

#define WINDOW_FIRST(name, lowest, limit) \
	_Static_assert(LM_WINDOW_##name != LM_WINDOW_IO_SPACE || \
	    (lowest) == XBUS_FIRST, "the X-bus window starts at 177000000"); \
	_Static_assert(LM_WINDOW_##name != LM_WINDOW_UNIBUS || \
	    (lowest) == UNIBUS_FIRST, "the Unibus window starts at 177400000");
LM_WINDOWS(WINDOW_FIRST)
#undef WINDOW_FIRST

/* X-bus offsets (1.1). */
#define XBUS_TV_CONTROL 0377760u

/* Unibus byte addresses (1.2). */
#define UB_MOUSE_1   0764104u
#define UB_MOUSE_2   0764106u
#define UB_BEEPER    0764110u
#define UB_IOB_CSR   0764112u
#define UB_CLOCK_LOW 0764120u
#define UB_CLOCK_HIGH 0764122u
#define UB_TIMER     0764124u
#define UB_CHAOS_FIRST 0764140u
#define UB_CHAOS_LAST  0764156u

/* The TV control register's stored bits (6.2). */
#define TV_CONTROL_BITS 017u

typedef enum csr_state {
	CSR_UNKNOWN,   /* a loaded machine without a device record */
	CSR_UNWRITTEN, /* booted, not written since */
	CSR_WRITTEN
} csr_state_t;

/*
 * The parts of section 8's table that a loaded machine without a device
 * record does not know, as bits of `known`; the IOB CSR's is CSR_UNKNOWN.
 * Once unknown, a part stays so until its "defined by" event.
 */
enum {
	KNOWN_TV_MEMORY  = 1u << 0, /* defined by nothing */
	KNOWN_TV_CONTROL = 1u << 1, /* defined by a write of 377760 */
	KNOWN_MOUSE      = 1u << 2, /* defined by nothing the runtime models */
	KNOWN_LATCH      = 1u << 3, /* defined by any clock read */
	KNOWN_ALL = KNOWN_TV_MEMORY | KNOWN_TV_CONTROL | KNOWN_MOUSE |
	    KNOWN_LATCH
};

/*
 * The device state (section 8) and the clock latch (5.1). A use of a part
 * whose bit is clear in `known` stops (section 8's table).
 */
static struct devices {
	lm_t *vm;
	unsigned known;
	lm_q_t tv[LM_TV_MEMORY_WORDS];
	uint32_t tv_control;
	csr_state_t csr_state;
	uint32_t iob_csr;
	uint32_t mouse[2];
	uint32_t clock_latch;
	const char *refusal;
} dev;

static bool
is_known(unsigned part)
{
	return (dev.known & part) != 0;
}

#define NO_RECORD(part) \
	part ": the state has no device record (device contract 8)"
#define NO_HOST_CLOCK "the microsecond clock without deterministic time " \
	"needs a host clock, and none is attached (device contract 5.1)"

static bool
refuse(const char *why)
{
	dev.refusal = why;
	return false;
}

/* Whether every part of the device state is known (section 8). */
static bool
every_part_known(void)
{
	return dev.known == KNOWN_ALL && dev.csr_state != CSR_UNKNOWN;
}

/* --- The X-bus window ------------------------------------------------------ */

static bool
xbus(void *ctx, lm_device_op_t op, lm_vaddr_t vaddr, lm_q_t *word)
{
	uint32_t offset = vaddr - XBUS_FIRST;

	(void)ctx;
	dev.refusal = NULL;
	if (offset < LM_TV_MEMORY_WORDS) {
		if (!is_known(KNOWN_TV_MEMORY))
			return refuse(NO_RECORD("TV memory"));
		if (op == LM_DEVICE_READ)
			*word = dev.tv[offset];
		else
			dev.tv[offset] = *word;
		return true;
	}
	if (offset == XBUS_TV_CONTROL) {
		if (op == LM_DEVICE_WRITE) {
			dev.tv_control = *word & TV_CONTROL_BITS;
			dev.known |= KNOWN_TV_CONTROL;
		} else if (!is_known(KNOWN_TV_CONTROL)) {
			return refuse(NO_RECORD("the TV control register"));
		} else {
			*word = dev.tv_control;
		}
		return true;
	}
	return refuse("an X-bus address no device model serves "
	    "(device contract 1.1)");
}

/* --- The Unibus window ----------------------------------------------------- */

bool
lm_clock_read_us(lm_t *vm, uint32_t *us)
{
	lm_state_t *s = &vm->state;

	if (s->next_tick == 0) {
		s->stop = (lm_stop_t){.reason = LM_STOP_UNIMPLEMENTED,
		    .what = NO_HOST_CLOCK, .band = vm->band};
		return false;
	}
	*us = (uint32_t)s->vtime;
	dev.clock_latch = *us;
	dev.known |= KNOWN_LATCH;
	s->vtime++;
	return true;
}

static bool
unibus_read(uint32_t u, lm_q_t *word)
{
	uint32_t us;

	switch (u) {
	case UB_MOUSE_1:
	case UB_MOUSE_2:
		if (!is_known(KNOWN_MOUSE))
			return refuse(NO_RECORD("a mouse register"));
		*word = dev.mouse[u == UB_MOUSE_2];
		return true;
	case UB_CLOCK_LOW:
		if (!lm_clock_read_us(dev.vm, &us))
			return refuse(NO_HOST_CLOCK);
		*word = us & 0xffffu;
		return true;
	case UB_CLOCK_HIGH:
		if (!is_known(KNOWN_LATCH))
			return refuse(NO_RECORD("the clock latch"));
		*word = dev.clock_latch >> 16;
		return true;
	case UB_TIMER:
		return refuse("a read of the 60-cycle counter (device contract "
		    "5.2)");
	default:
		return refuse("a Unibus read no device model serves (device "
		    "contract 1.2)");
	}
}

static bool
unibus_write(uint32_t u, uint32_t value)
{
	switch (u) {
	case UB_BEEPER:
		return true;    /* a click: no guest-visible effect (5.3) */
	case UB_IOB_CSR:
		if (value != 4u && value != 5u)
			return refuse("an IOB CSR write other than 4 or 5 (device "
			    "contract 3.1)");
		dev.iob_csr = value;
		dev.csr_state = CSR_WRITTEN;
		return true;
	case UB_TIMER:
		return refuse("a write of the interval timer (device contract "
		    "section 4)");
	default:
		return refuse("a Unibus write no device model serves (device "
		    "contract 1.2)");
	}
}

/* A register holds 16 bits: a write takes bits 0-15 (1.2). */
static bool
unibus(void *ctx, lm_device_op_t op, lm_vaddr_t vaddr, lm_q_t *word)
{
	uint32_t u = (vaddr - UNIBUS_FIRST) * 2u;

	(void)ctx;
	dev.refusal = NULL;
	if (u >= UB_CHAOS_FIRST && u <= UB_CHAOS_LAST) {
		const char *why = lm_dev_chaos_access(op, u - UB_CHAOS_FIRST, word);

		return why == NULL || refuse(why);
	}
	if (op == LM_DEVICE_READ)
		return unibus_read(u, word);
	return unibus_write(u, *word & 0xffffu);
}

/* --- Attachment ------------------------------------------------------------ */

/*
 * The device state of section 8 for vm: a booted machine's (all zero, the
 * CSR unwritten, the Chaosnet interface reset with its configured address)
 * or, for a loaded machine without a device record, every part unknown.
 */
static void
reset(lm_t *vm, bool booted)
{
	dev.vm = vm;
	dev.known = booted ? KNOWN_ALL : 0;
	for (size_t i = 0; i < LM_TV_MEMORY_WORDS; i++)
		dev.tv[i] = 0;
	dev.tv_control = 0;
	dev.csr_state = booted ? CSR_UNWRITTEN : CSR_UNKNOWN;
	dev.iob_csr = 0;
	dev.mouse[0] = dev.mouse[1] = 0;
	dev.clock_latch = 0;
	dev.refusal = NULL;
	if (booted)
		lm_dev_chaos_power_on(vm);
	else
		lm_dev_chaos_unknown(vm);
}

lm_mem_status_t
lm_devices_attach(lm_t *vm)
{
	lm_mem_status_t st;

	reset(vm, false);
	if ((st = lm_mem_set_device(LM_WINDOW_IO_SPACE, xbus, NULL,
	    LM_DEVICE_READS_PURE)) != LM_MEM_OK ||
	    (st = lm_mem_set_device(LM_WINDOW_UNIBUS, unibus, NULL,
	    LM_DEVICE_READS_MAY_ACT)) != LM_MEM_OK) {
		lm_devices_detach();
		return st;
	}
	return LM_MEM_OK;
}

void
lm_devices_detach(void)
{
	(void)lm_mem_set_device(LM_WINDOW_IO_SPACE, NULL, NULL,
	    LM_DEVICE_READS_MAY_ACT);
	(void)lm_mem_set_device(LM_WINDOW_UNIBUS, NULL, NULL,
	    LM_DEVICE_READS_MAY_ACT);
	reset(NULL, false);
}

void
lm_devices_power_on(void)
{
	reset(dev.vm, true);
}

static bool
buffer_tail_zero(const uint16_t *words, uint32_t len)
{
	for (uint32_t i = len; i < LM_DEVICE_RECORD_BUFFER_SLOTS; i++)
		if (words[i] != 0)
			return false;
	return true;
}

bool
lm_device_record_valid(const lm_device_record_t *r)
{
	uint32_t en = r->chaos_enables;

	return r->tv_control <= TV_CONTROL_BITS &&
	    (r->iob_csr == 0 || r->iob_csr == 4u || r->iob_csr == 5u) &&
	    r->mouse[0] <= 0177777u && r->mouse[1] <= 0177777u &&
	    r->chaos_address != 0 && r->chaos_address <= 0177777u &&
	    (en == 0 || en == 020u || en == 040u || en == 060u) &&
	    r->rx_len <= LM_CHAOS_RX_MAX_WORDS && r->rx_next <= r->rx_len &&
	    r->tx_len <= LM_CHAOS_TX_MAX_WORDS &&
	    buffer_tail_zero(r->rx_words, r->rx_len) &&
	    buffer_tail_zero(r->tx_words, r->tx_len);
}

bool
lm_devices_restore(const lm_device_record_t *r)
{
	if (!lm_device_record_valid(r))
		return false;
	dev.known = KNOWN_ALL;
	for (size_t i = 0; i < LM_TV_MEMORY_WORDS; i++)
		dev.tv[i] = r->tv[i];
	dev.tv_control = r->tv_control & TV_CONTROL_BITS;
	/* A write stores only 4 or 5 (3.1), so 0 is the unwritten mark. */
	dev.csr_state = r->iob_csr == 0 ? CSR_UNWRITTEN : CSR_WRITTEN;
	dev.iob_csr = r->iob_csr;
	dev.mouse[0] = r->mouse[0];
	dev.mouse[1] = r->mouse[1];
	dev.clock_latch = r->clock_latch;
	lm_dev_chaos_restore(r);
	return true;
}

bool
lm_devices_save(lm_device_record_t *r)
{
	if (!every_part_known() || !lm_dev_chaos_save(r))
		return false;
	for (size_t i = 0; i < LM_TV_MEMORY_WORDS; i++)
		r->tv[i] = dev.tv[i];
	r->tv_control = dev.tv_control;
	r->iob_csr = dev.csr_state == CSR_WRITTEN ? dev.iob_csr : 0;
	r->mouse[0] = dev.mouse[0];
	r->mouse[1] = dev.mouse[1];
	r->clock_latch = dev.clock_latch;
	return true;
}

const char *
lm_devices_refusal(void)
{
	return dev.refusal;
}

const lm_q_t *
lm_tv_memory(void)
{
	return is_known(KNOWN_TV_MEMORY) ? dev.tv : NULL;
}

