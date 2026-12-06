/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The I/O board (docs/device-contract.md section 7; profiles/100/strata/devices.dl
 * iob): the keyboard, the mouse, the beeper, the microsecond clock, the
 * 60 Hz line clock and the interval timer, at Unibus 764000-764176 apart
 * from the Chaosnet interface's registers 764140-764156, which the bus
 * routes to that interface's own slot (lm/cadr_chaos.h).
 *
 * Data flow. The guest reads and writes the registers through the bus
 * access, which hands every address of the range to lm_cadr_iob_t's slot.
 * The host reaches the board through the functions below: it offers
 * keyboard words (directly, or through the board's host queue), offers
 * mouse motion, presents the boot signal's word, and tells the board of
 * each 60 Hz tick and of each advance of the virtual time. The board raises
 * its Unibus interrupts through the funnel of lm/cadr_memory.h at the
 * event only and holds no request (iob_interrupts). The virtual time and
 * the interval timer's due time are the machine's counts (lm_cadr_t
 * counts.vtime and counts.timer_due), which the board reads and writes.
 *
 * Bounds. Every register is a fixed field; the record's masks hold after
 * every operation. Host input is checked at the interface: a keyboard word
 * wider than 24 bits and a mouse count outside -2048 to 2047 (decimal) are
 * refused with nothing changed.
 *
 * Stops. The addresses the contract stops at (764000-764076, 764114-764116,
 * 764130-764136, a write of 764126 or 764170-764176) stop UNIMPLEMENTED,
 * decided from the address and the direction before anything changes. The
 * board decodes none of the Chaosnet interface's registers, so one that
 * reached it would stop too.
 */

#ifndef LM_CADR_IOB_H
#define LM_CADR_IOB_H

#include <stdbool.h>
#include <stdint.h>

#include "lm/cadr.h"
#include "lm/cadr_memory.h"

/*
 * The IOBD block of the device record (device contract 2; devices.dl
 * iob devs_fields), in its order. Who changes what is in iob.c.
 */
typedef struct lm_cadr_iobd {
	uint32_t csr;               /* mask 77: the LM_CADR_IOB_CSR_ bits */
	uint32_t keyboard_word;     /* 24 bits */
	uint32_t mouse_y;           /* mask 77777: Y counter (11-0), switches (14-12) */
	uint32_t mouse_x;           /* mask 7777: X counter */
	uint32_t microsecond_latch; /* 32 bits */
	uint32_t line_clock;        /* 16 bits */
} lm_cadr_iobd_t;

/* The CSR's bits (device contract 7.1); bits 3-0 are the guest's to write. */
#define LM_CADR_IOB_CSR_REMOTE_MOUSE (UINT32_C(1) << 0)
#define LM_CADR_IOB_CSR_MOUSE_ENABLE (UINT32_C(1) << 1)
#define LM_CADR_IOB_CSR_KEYBOARD_ENABLE (UINT32_C(1) << 2)
#define LM_CADR_IOB_CSR_CLOCK_ENABLE (UINT32_C(1) << 3)
#define LM_CADR_IOB_CSR_MOUSE_READY (UINT32_C(1) << 4)
#define LM_CADR_IOB_CSR_KEYBOARD_READY (UINT32_C(1) << 5)

/* The board's Unibus interrupt vectors (iob_interrupts). */
#define LM_CADR_IOB_VECTOR_KEYBOARD 0260u
#define LM_CADR_IOB_VECTOR_MOUSE 0264u
#define LM_CADR_IOB_VECTOR_CLOCK 0274u

/* The mouse switches as the host offers them; mouse_y holds them in bits 14-12. */
#define LM_CADR_IOB_MOUSE_TAIL (UINT32_C(1) << 0)
#define LM_CADR_IOB_MOUSE_MIDDLE (UINT32_C(1) << 1)
#define LM_CADR_IOB_MOUSE_HEAD (UINT32_C(1) << 2)

/*
 * A mouse count's range (decimal): what one TRACK-MOUSE reading carries
 * as a 12-bit difference (device contract 7.3).
 */
#define LM_CADR_IOB_MOUSE_COUNT_MIN (-2048)
#define LM_CADR_IOB_MOUSE_COUNT_MAX 2047

/* Keyboard words the host queue holds (decimal). */
#define LM_CADR_IOB_QUEUE_WORDS 64u

/*
 * The host's services to the board (device contract 10). click, when not
 * NULL, receives each speaker click with the virtual time it happened at;
 * it runs inside a bus access, so it must not call back into the machine
 * or the board.
 * The time mode is the machine's (lm_cadr_t deterministic): under
 * deterministic time a clock read advances the virtual time by one
 * microsecond, and no mouse input is taken.
 */
typedef struct lm_cadr_iob_host {
	void (*click)(void *context, uint64_t vtime);
	void *context;
} lm_cadr_iob_host_t;

/*
 * The board: its device-record state, the machine whose counts it reads
 * and whose boot signal a boot word raises, the memory side it raises
 * interrupts on, the host's services, and the host's keyboard queue, which
 * is not machine state and which no reset changes.
 */
typedef struct lm_cadr_iob {
	lm_cadr_iobd_t state;
	lm_cadr_t *m;
	lm_cadr_memory_t *memory;
	lm_cadr_iob_host_t host;
	uint32_t queue[LM_CADR_IOB_QUEUE_WORDS];
	uint32_t queue_first; /* below LM_CADR_IOB_QUEUE_WORDS */
	uint32_t queue_count; /* at most LM_CADR_IOB_QUEUE_WORDS */
} lm_cadr_iob_t;

/*
 * Powers on the board (every register 0, the timer disarmed) and attaches
 * it to memory's I/O-board slot. False, with nothing attached, when an
 * argument is NULL. The host services are copied; iob, m and memory must
 * outlive the attachment.
 */
bool lm_cadr_iob_init(lm_cadr_iob_t *iob, lm_cadr_t *m, lm_cadr_memory_t *memory,
                      const lm_cadr_iob_host_t *host);

/* What happened to a keyboard word the host offered. */
typedef enum lm_cadr_iob_key {
	LM_CADR_IOB_KEY_TAKEN,   /* in keyboard_word, CSR bit 5 set */
	LM_CADR_IOB_KEY_BUSY,    /* CSR bit 5 set: offer it again later */
	LM_CADR_IOB_KEY_REFUSED  /* wider than 24 bits, or its boot signal was refused */
} lm_cadr_iob_key_t;

/*
 * Offers one keyboard word (device contract 7.2), taken only while CSR
 * bit 5 is clear. A boot word raises the boot signal first
 * (lm_cadr_boot_signal()). Taking w sets keyboard_word to w and CSR bit 5
 * and, with CSR bit 2 set, raises vector 260. On BUSY and REFUSED nothing
 * changed.
 */
lm_cadr_iob_key_t lm_cadr_iob_offer_key(lm_cadr_iob_t *iob, uint32_t word);

/*
 * The host's keyboard queue (device contract 7.2, 10). queue_key appends
 * a word; false, with nothing changed, when it is wider than 24 bits or
 * the queue is full. deliver_key offers the queue's first word once and
 * removes it when it is taken or refused; it returns what the offer gave,
 * or BUSY when the queue is empty.
 */
bool lm_cadr_iob_queue_key(lm_cadr_iob_t *iob, uint32_t word);
lm_cadr_iob_key_t lm_cadr_iob_deliver_key(lm_cadr_iob_t *iob);

/*
 * The boot signal with its keyboard word (lm_boot_signal; device contract
 * 7.2): lm_cadr_boot_signal() and then the kind's word taken at once,
 * whatever CSR bit 5 holds. False, with nothing changed, when the boot
 * signal is refused.
 */
bool lm_cadr_iob_boot(lm_cadr_iob_t *iob, lm_cadr_boot_t kind);

/*
 * A mouse event (mouse_input, device contract 7.3), under either time: dx
 * and dy are added to the 12-bit counters modulo 4096, switches (the
 * LM_CADR_IOB_MOUSE_ bits) replace mouse_y bits 14-12, CSR bit 4 sets and,
 * with CSR bit 1 set, vector 264 is raised; an event that changes no
 * counter or switch does all of this too. False, with nothing changed, for
 * a count outside LM_CADR_IOB_MOUSE_COUNT_MIN to _MAX or a switch bit
 * outside the three. The run loop delivers logged mouse events through it.
 */
bool lm_cadr_iob_take_mouse(lm_cadr_iob_t *iob, int32_t dx, int32_t dy, uint32_t switches);

/*
 * The host's mouse input under interactive time (device contract 7.3):
 * lm_cadr_iob_take_mouse(). False, with nothing changed, under
 * deterministic time, whose mouse events come only from the log.
 */
bool lm_cadr_iob_mouse(lm_cadr_iob_t *iob, int32_t dx, int32_t dy, uint32_t switches);

/*
 * The words a bus read of the mouse registers returns, without the read's
 * side effect (a read of 764104 clears CSR bit 4): out[0] the 764104 word,
 * the switches in bits 14-12 and the Y counter in 11-0; out[1] the 764106
 * word, the X counter in 11-0; every other bit 0. The bus read takes its
 * value from here, so the two always agree.
 */
void lm_cadr_iob_mouse_words(const lm_cadr_iob_t *iob, uint32_t out[2]);

/* One 60 Hz tick (line_clock): line_clock counts modulo 65536. */
void lm_cadr_iob_tick(lm_cadr_iob_t *iob);

/*
 * The interval timer's check (interval_timer), made at each boundary
 * under deterministic time and between slices under interactive time
 * (device contract 7.4), never after a clock read inside a
 * macroinstruction: an armed timer whose due time the virtual time has
 * reached disarms and raises vector 274, whatever CSR bit 3 holds.
 */
void lm_cadr_iob_timer(lm_cadr_iob_t *iob);

#endif
