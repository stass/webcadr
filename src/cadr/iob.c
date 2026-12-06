/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The I/O board (docs/device-contract.md section 7; lm/cadr_iob.h). The
 * registers decode by their Unibus byte address; the host's inputs and
 * the time reach the board through the functions at the end.
 *
 * Who changes the IOBD fields:
 *
 * - csr bits 3-0: the guest's write of 764112; bit 4: mouse input sets it,
 *   a read of 764104 clears it; bit 5: a keyboard word taken sets it, a
 *   read of 764100 clears it;
 * - keyboard_word: a keyboard word taken; mouse_y, mouse_x: mouse input;
 * - microsecond_latch: a read of 764120; line_clock: the 60 Hz tick;
 * - every field: power-on, to 0. The bus reset changes nothing.
 */

#include "lm/cadr_iob.h"

/* Register addresses (devices.dl iob registers; device contract 7.1). */
#define REG_KEYBOARD_LOW 0764100u
#define REG_KEYBOARD_HIGH 0764102u
#define REG_MOUSE_Y 0764104u
#define REG_MOUSE_X 0764106u
#define REG_BEEPER 0764110u
#define REG_CSR 0764112u
#define REG_CLOCK_LOW 0764120u
#define REG_CLOCK_HIGH 0764122u
#define REG_INTERVAL_TIMER 0764124u
#define REG_GPIO 0764126u
#define SERIAL_FIRST 0764160u
#define SERIAL_LAST 0764166u
#define UNASSIGNED_HIGH_FIRST 0764170u

#define CSR_ENABLES UINT32_C(017) /* bits 3-0, the guest's */
#define CSR_READY (LM_CADR_IOB_CSR_MOUSE_READY | LM_CADR_IOB_CSR_KEYBOARD_READY)

#define KEYBOARD_WORD_MASK UINT32_C(077777777) /* 24 bits */
#define MOUSE_COUNTER_MASK UINT32_C(07777)     /* 12 bits */
#define MOUSE_SWITCHES (LM_CADR_IOB_MOUSE_TAIL | LM_CADR_IOB_MOUSE_MIDDLE | LM_CADR_IOB_MOUSE_HEAD)
#define MOUSE_SWITCH_SHIFT 12u
#define LOW_16 UINT32_C(0177777)

/* The interval timer counts in units of 16 microseconds (interval_timer). */
#define TIMER_UNIT_US 16u

_Static_assert(LM_CADR_UNIBUS_IOB_FIRST == 0764000u && LM_CADR_UNIBUS_IOB_LAST == 0764176u,
               "the I/O board answers Unibus 764000-764176");

static void
click(const lm_cadr_iob_t *iob)
{
	if (iob->host.click != NULL)
		iob->host.click(iob->host.context, iob->m->counts.vtime);
}

/* A read of 764120: latch the time, then, under deterministic time, advance it (clock_time). */
static uint32_t
read_clock(lm_cadr_iob_t *iob)
{
	iob->state.microsecond_latch = (uint32_t)iob->m->counts.vtime;
	if (iob->m->deterministic)
		iob->m->counts.vtime++;
	return iob->state.microsecond_latch & LOW_16;
}

/*
 * A read of a register that answers one: sets *value and makes the read's
 * side effect. False for an address with no read, which stops.
 */
static bool
read_register(lm_cadr_iob_t *iob, uint32_t address, uint32_t *value)
{
	lm_cadr_iobd_t *s = &iob->state;
	uint32_t mouse[2];

	switch (address) {
	case REG_KEYBOARD_LOW:
		*value = s->keyboard_word & LOW_16;
		s->csr &= ~LM_CADR_IOB_CSR_KEYBOARD_READY;
		return true;
	case REG_KEYBOARD_HIGH:
		*value = s->keyboard_word >> 16;
		return true;
	case REG_MOUSE_Y:
		lm_cadr_iob_mouse_words(iob, mouse);
		*value = mouse[0];
		s->csr &= ~LM_CADR_IOB_CSR_MOUSE_READY;
		return true;
	case REG_MOUSE_X:
		lm_cadr_iob_mouse_words(iob, mouse);
		*value = mouse[1];
		return true;
	case REG_BEEPER:
		*value = 0;
		click(iob);
		return true;
	case REG_CSR:
		*value = s->csr;
		return true;
	case REG_CLOCK_LOW:
		*value = read_clock(iob);
		return true;
	case REG_CLOCK_HIGH:
		*value = s->microsecond_latch >> 16;
		return true;
	case REG_INTERVAL_TIMER:
		*value = s->line_clock;
		return true;
	case REG_GPIO:
		*value = 0;
		return true;
	default:
		break;
	}
	if ((address >= SERIAL_FIRST && address <= SERIAL_LAST) || address >= UNASSIGNED_HIGH_FIRST) {
		*value = 0;
		return true;
	}
	return false;
}

/*
 * A write of a register that takes one; the read-only registers and the
 * serial interface drop it (read_only_writes). False for an address with
 * no write, which stops.
 */
static bool
write_register(lm_cadr_iob_t *iob, uint32_t address, uint32_t value)
{
	lm_cadr_iobd_t *s = &iob->state;

	switch (address) {
	case REG_KEYBOARD_LOW:
	case REG_KEYBOARD_HIGH:
	case REG_MOUSE_Y:
	case REG_MOUSE_X:
	case REG_CLOCK_LOW:
	case REG_CLOCK_HIGH:
		return true;
	case REG_BEEPER:
		click(iob);
		return true;
	case REG_CSR:
		/* Setting an enable while its ready bit is set raises nothing (iob_interrupts). */
		s->csr = (s->csr & CSR_READY) | (value & CSR_ENABLES);
		return true;
	case REG_INTERVAL_TIMER:
		iob->m->counts.timer_due = iob->m->counts.vtime + TIMER_UNIT_US * (value & LOW_16);
		return true;
	default:
		break;
	}
	return address >= SERIAL_FIRST && address <= SERIAL_LAST;
}

static lm_cadr_device_result_t
iob_access(void *context, uint32_t address, lm_cadr_cycle_t kind, uint32_t *value,
           lm_cadr_access_t *access)
{
	lm_cadr_iob_t *iob = context;
	bool answered;

	(void)access;
	if (address < LM_CADR_UNIBUS_IOB_FIRST || address > LM_CADR_UNIBUS_IOB_LAST)
		return LM_CADR_DEVICE_UNDECODED;
	if (kind == LM_CADR_CYCLE_READ)
		answered = read_register(iob, address, value);
	else
		answered = write_register(iob, address, *value);
	return answered ? LM_CADR_DEVICE_OK : LM_CADR_DEVICE_UNIMPLEMENTED;
}

/* Power-on clears every register and disarms the timer (power_on); the bus reset changes nothing. */
static void
iob_reset(void *context, lm_cadr_reset_t kind)
{
	lm_cadr_iob_t *iob = context;

	if (kind == LM_CADR_RESET_POWER_ON) {
		iob->state = (lm_cadr_iobd_t){0};
		iob->m->counts.timer_due = 0;
	}
}

bool
lm_cadr_iob_init(lm_cadr_iob_t *iob, lm_cadr_t *m, lm_cadr_memory_t *memory,
                 const lm_cadr_iob_host_t *host)
{
	if (iob == NULL || m == NULL || memory == NULL || host == NULL)
		return false;
	*iob = (lm_cadr_iob_t){.m = m, .memory = memory, .host = *host};
	iob_reset(iob, LM_CADR_RESET_POWER_ON);
	return lm_cadr_memory_attach(memory, LM_CADR_DEVICE_IOB, iob_access, iob_reset, NULL, NULL,
	                             iob);
}

/* Taking a keyboard word (keyboard_input); the boot signal, if any, has been raised. */
static void
take_key(lm_cadr_iob_t *iob, uint32_t word)
{
	iob->state.keyboard_word = word;
	iob->state.csr |= LM_CADR_IOB_CSR_KEYBOARD_READY;
	if (iob->state.csr & LM_CADR_IOB_CSR_KEYBOARD_ENABLE)
		(void)lm_cadr_interrupt_raise_unibus(iob->memory, LM_CADR_IOB_VECTOR_KEYBOARD);
}

/*
 * A keyboard word's boot signal (boot_word): raised for a boot word, and
 * false only when the machine refuses it; any other word raises nothing.
 */
static bool
boot_for_word(lm_cadr_iob_t *iob, uint32_t word)
{
	uint32_t ignored;

	if (word == LM_CADR_BOOT_WORD_COLD)
		return lm_cadr_boot_signal(iob->m, LM_CADR_BOOT_COLD, &ignored);
	if (word == LM_CADR_BOOT_WORD_WARM)
		return lm_cadr_boot_signal(iob->m, LM_CADR_BOOT_WARM, &ignored);
	return true;
}

lm_cadr_iob_key_t
lm_cadr_iob_offer_key(lm_cadr_iob_t *iob, uint32_t word)
{
	if (word > KEYBOARD_WORD_MASK)
		return LM_CADR_IOB_KEY_REFUSED;
	if (iob->state.csr & LM_CADR_IOB_CSR_KEYBOARD_READY)
		return LM_CADR_IOB_KEY_BUSY;
	if (!boot_for_word(iob, word))
		return LM_CADR_IOB_KEY_REFUSED;
	take_key(iob, word);
	return LM_CADR_IOB_KEY_TAKEN;
}

bool
lm_cadr_iob_queue_key(lm_cadr_iob_t *iob, uint32_t word)
{
	if (word > KEYBOARD_WORD_MASK || iob->queue_count == LM_CADR_IOB_QUEUE_WORDS)
		return false;
	iob->queue[(iob->queue_first + iob->queue_count) % LM_CADR_IOB_QUEUE_WORDS] = word;
	iob->queue_count++;
	return true;
}

lm_cadr_iob_key_t
lm_cadr_iob_deliver_key(lm_cadr_iob_t *iob)
{
	lm_cadr_iob_key_t result;

	if (iob->queue_count == 0)
		return LM_CADR_IOB_KEY_BUSY;
	result = lm_cadr_iob_offer_key(iob, iob->queue[iob->queue_first]);
	if (result != LM_CADR_IOB_KEY_BUSY) {
		iob->queue_first = (iob->queue_first + 1u) % LM_CADR_IOB_QUEUE_WORDS;
		iob->queue_count--;
	}
	return result;
}

bool
lm_cadr_iob_boot(lm_cadr_iob_t *iob, lm_cadr_boot_t kind)
{
	uint32_t word;

	if (!lm_cadr_boot_signal(iob->m, kind, &word))
		return false;
	take_key(iob, word);
	return true;
}

static bool
mouse_count_valid(int32_t count)
{
	return count >= LM_CADR_IOB_MOUSE_COUNT_MIN && count <= LM_CADR_IOB_MOUSE_COUNT_MAX;
}

/* A 12-bit counter plus a count in -2048 to 2047, modulo 4096. */
static uint32_t
counter_add(uint32_t counter, int32_t count)
{
	return (counter + (uint32_t)count) & MOUSE_COUNTER_MASK;
}

bool
lm_cadr_iob_take_mouse(lm_cadr_iob_t *iob, int32_t dx, int32_t dy, uint32_t switches)
{
	lm_cadr_iobd_t *s = &iob->state;

	if (!mouse_count_valid(dx) || !mouse_count_valid(dy) || (switches & ~MOUSE_SWITCHES) != 0)
		return false;
	s->mouse_x = counter_add(s->mouse_x, dx);
	s->mouse_y = counter_add(s->mouse_y, dy) | switches << MOUSE_SWITCH_SHIFT;
	s->csr |= LM_CADR_IOB_CSR_MOUSE_READY;
	if (s->csr & LM_CADR_IOB_CSR_MOUSE_ENABLE)
		(void)lm_cadr_interrupt_raise_unibus(iob->memory, LM_CADR_IOB_VECTOR_MOUSE);
	return true;
}

bool
lm_cadr_iob_mouse(lm_cadr_iob_t *iob, int32_t dx, int32_t dy, uint32_t switches)
{
	return !iob->m->deterministic && lm_cadr_iob_take_mouse(iob, dx, dy, switches);
}

void
lm_cadr_iob_mouse_words(const lm_cadr_iob_t *iob, uint32_t out[2])
{
	out[0] = iob->state.mouse_y;
	out[1] = iob->state.mouse_x;
}

void
lm_cadr_iob_tick(lm_cadr_iob_t *iob)
{
	iob->state.line_clock = (iob->state.line_clock + 1u) & LOW_16;
}

void
lm_cadr_iob_timer(lm_cadr_iob_t *iob)
{
	lm_cadr_counts_t *counts = &iob->m->counts;

	if (counts->timer_due != 0 && counts->vtime >= counts->timer_due) {
		counts->timer_due = 0;
		(void)lm_cadr_interrupt_raise_unibus(iob->memory, LM_CADR_IOB_VECTOR_CLOCK);
	}
}
