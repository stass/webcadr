/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The Chaosnet interface (docs/device-contract.md section 9;
 * profiles/100/strata/devices.dl chaosnet) at Unibus 764140-764156, a slot of
 * its own inside the I/O board's range.
 *
 * Data flow. The guest reads and writes the registers through the bus
 * access. It fills the transmit buffer word by word and sends the packet
 * with a read of 764152; the interface hands the packet to the host's
 * transmit service, or receives it itself when it is looped back or
 * addressed to host_address. The host offers each received packet with
 * lm_cadr_chaos_offer(), which the interface takes only while
 * receive_empty is set; the guest then reads it word by word from 764144.
 *
 * Interrupts. The interface holds a request, vector 270, while CSR bits
 * 15 and 4 or bits 7 and 5 are set; the request is derived from the CSR
 * and stored nowhere else. The interrupt funnel of lm/cadr_memory.h asks
 * for it through the slot's request entry, and presents it after each CSR
 * write, reception and transmission and after each guest write of 766040
 * or 766042 (lm_cadr_interrupt_present()). Every path that can set CSR
 * bit 15, bit 7 or an enable is one of those three device events, which
 * present. A held request with interrupt-status bit 10 set therefore has
 * bit 15 set: only the guest's writes of 766040 and 766042 change bits 10
 * and 15, and both present.
 *
 * Bounds. Every buffer index is checked against its bound, never masked:
 * the transmit pointer stops at 7776 (4094 decimal), so the two words a
 * transmission appends stay inside the buffer; the receive pointer reads
 * only below receive_size; receive_size comes only from a packet of 1 to
 * 10000 (4096 decimal) words. Host input is checked at the interface: a
 * packet of another length, or with a word wider than 16 bits, is refused
 * with nothing changed.
 *
 * Stops. A write of 764154 or 764156 stops UNIMPLEMENTED, decided from the
 * address and the direction before anything changes.
 */

#ifndef LM_CADR_CHAOS_H
#define LM_CADR_CHAOS_H

#include <stdbool.h>
#include <stdint.h>

#include "lm/cadr_memory.h"
#include "lm/disk.h"
#include "lm/site.h"

/* The length of each buffer in 16-bit words (device contract 2.1; 4096 decimal). */
#define LM_CADR_CHAOS_BUFFER_WORDS 010000u

/* The transmit pointer's bound: room for the source and check words (7776 octal). */
#define LM_CADR_CHAOS_TRANSMIT_LIMIT (LM_CADR_CHAOS_BUFFER_WORDS - 2u)

/*
 * The CHAO block of the device record (device contract 2; devices.dl
 * chaosnet devs_fields), in its order. Who changes what is in chaos.c.
 */
typedef struct lm_cadr_chao {
	uint32_t csr;              /* mask 113767: the LM_CADR_CHAOS_CSR_ bits */
	uint32_t host_address;     /* 16 bits: the host's configuration */
	uint32_t receive_size;     /* at most LM_CADR_CHAOS_BUFFER_WORDS */
	uint32_t receive_pointer;  /* at most receive_size while that is nonzero */
	uint32_t transmit_pointer; /* at most LM_CADR_CHAOS_TRANSMIT_LIMIT */
	uint32_t flags;            /* mask 1: LM_CADR_CHAOS_RECEIVE_EMPTY */
	uint32_t receive_buffer[LM_CADR_CHAOS_BUFFER_WORDS];  /* 16 bits each */
	uint32_t transmit_buffer[LM_CADR_CHAOS_BUFFER_WORDS]; /* 16 bits each */
} lm_cadr_chao_t;

/* The CSR's bits (device contract 9.1). */
#define LM_CADR_CHAOS_CSR_TIMER_ENABLE (UINT32_C(1) << 0)
#define LM_CADR_CHAOS_CSR_LOOPBACK (UINT32_C(1) << 1)
#define LM_CADR_CHAOS_CSR_MATCH_ANY (UINT32_C(1) << 2)
#define LM_CADR_CHAOS_CSR_RECEIVER_CLEAR (UINT32_C(1) << 3)
#define LM_CADR_CHAOS_CSR_RECEIVE_ENABLE (UINT32_C(1) << 4)
#define LM_CADR_CHAOS_CSR_TRANSMIT_ENABLE (UINT32_C(1) << 5)
#define LM_CADR_CHAOS_CSR_TRANSMIT_ABORTED (UINT32_C(1) << 6)
#define LM_CADR_CHAOS_CSR_TRANSMIT_DONE (UINT32_C(1) << 7)
#define LM_CADR_CHAOS_CSR_TRANSMITTER_CLEAR (UINT32_C(1) << 8)
#define LM_CADR_CHAOS_CSR_RESET (UINT32_C(1) << 13)
#define LM_CADR_CHAOS_CSR_RECEIVE_DONE (UINT32_C(1) << 15)

/* flags bit 0: every word of the last packet was read, or none arrived. */
#define LM_CADR_CHAOS_RECEIVE_EMPTY UINT32_C(1)

/* The interface's Unibus interrupt vector (chaos_interrupt). */
#define LM_CADR_CHAOS_VECTOR 0270u

/*
 * The host's network service (device contract 9.4, 10). transmit, when not
 * NULL, receives each packet the guest sends that is neither looped back
 * nor addressed to host_address: count words (2 to 10000 octal), each
 * below 200000 (octal), valid only during the call. NULL drops every such
 * packet, the interface's behaviour without a network. It runs inside a
 * bus access, so it must not call back into the machine or the interface.
 */
typedef struct lm_cadr_chaos_host {
	void (*transmit)(void *context, const uint32_t *words, uint32_t count);
	void *context;
} lm_cadr_chaos_host_t;

/* The interface: its device-record state, the memory side it presents interrupts on, the host. */
typedef struct lm_cadr_chaos {
	lm_cadr_chao_t state;
	lm_cadr_memory_t *memory;
	lm_cadr_chaos_host_t host;
} lm_cadr_chaos_t;

/*
 * Powers on the interface and attaches it to memory's Chaosnet slot. The
 * interface's address is the host address of site, or with site NULL of
 * the site whose host name is label's pack name, or of MIT's when no site
 * has that name (docs/worlds.md 3.3): the pack name is compared, never
 * read as an address. This and a state image load are the only ways the
 * address is set. False, with nothing attached, when chaos, memory, label
 * or host is NULL. The host service is copied; chaos and memory must
 * outlive the attachment.
 */
bool lm_cadr_chaos_init(lm_cadr_chaos_t *chaos, lm_cadr_memory_t *memory, const lm_disk_label_t *label,
                        const lm_site_t *site, const lm_cadr_chaos_host_t *host);

/* What happened to a packet the host offered. */
typedef enum lm_cadr_chaos_offer {
	LM_CADR_CHAOS_TAKEN,  /* in the receive buffer, the request presented */
	LM_CADR_CHAOS_BUSY,   /* receive_empty is clear: offer it again later */
	LM_CADR_CHAOS_REFUSED /* count outside 1 to 10000 (octal) or a word wider than 16 bits */
} lm_cadr_chaos_offer_t;

/*
 * Offers one received packet of count words, its data followed by the
 * destination, source and CRC words, already filtered by the host
 * (device contract 9.2). It is taken only while receive_empty is set,
 * whatever the CSR holds. On BUSY and REFUSED nothing changed; the packet
 * is never truncated. The host calls it between steps, from the thread
 * that runs the machine.
 */
lm_cadr_chaos_offer_t lm_cadr_chaos_offer(lm_cadr_chaos_t *chaos, const uint32_t *words,
                                          uint32_t count);

#endif
