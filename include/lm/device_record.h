/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The device record: the device state that outlives an operation and has
 * no A-memory word (docs/device-contract.md 8, 13.2), as a state image's
 * DEVS section carries it (docs/state-contract.md 2.3, record version 1).
 * The state image reader (lm/state_image.h) decodes and validates it;
 * lm_devices_save() and lm_devices_restore() (lm/devices.h) move it out of
 * and into the device models. Numbers are octal unless marked decimal.
 */

#ifndef LM_DEVICE_RECORD_H
#define LM_DEVICE_RECORD_H

#include <stdbool.h>
#include <stdint.h>

#include "lm/word.h"

/* The TV memory's words (device contract 1.1, 6.1). */
#define LM_TV_MEMORY_WORDS 0100000u

#define LM_DEVICE_RECORD_VERSION 1u
/* The DEVS payload of record version 1, decimal. */
#define LM_DEVICE_RECORD_BYTES 132144u
/* Slots of each Chaosnet buffer in the record, decimal. */
#define LM_DEVICE_RECORD_BUFFER_SLOTS 256u
/* The interface's receive and transmit capacities, decimal (13.2). */
#define LM_CHAOS_RX_MAX_WORDS 255u
#define LM_CHAOS_TX_MAX_WORDS 253u

/*
 * One device state, every part known. Each field holds the values the
 * reader accepts (state contract 2.3): tv_control bits 0-3; iob_csr 0
 * while unwritten since the run's origin, else the stored 4 or 5; the
 * mouse registers bits 0-15; the Chaosnet address 1-177777, enables 0,
 * 20, 40 or 60, rx_next at most rx_len, and every buffer slot from its
 * length on zero, so that every device state has one encoding.
 */
typedef struct lm_device_record {
	uint32_t tv_control;
	uint32_t iob_csr;
	uint32_t mouse[2];
	uint32_t chaos_address;
	uint32_t chaos_enables;
	uint32_t rx_len;      /* at most LM_CHAOS_RX_MAX_WORDS */
	uint32_t rx_next;
	uint32_t tx_len;      /* at most LM_CHAOS_TX_MAX_WORDS */
	uint32_t clock_latch; /* the microsecond clock's latch (5.1) */
	uint16_t rx_words[LM_DEVICE_RECORD_BUFFER_SLOTS];
	uint16_t tx_words[LM_DEVICE_RECORD_BUFFER_SLOTS];
	lm_q_t tv[LM_TV_MEMORY_WORDS];  /* from X-bus address 0 */
} lm_device_record_t;

/*
 * Whether every field of *record is within the values above (state
 * contract 6.3). The TV memory and the clock latch take any value.
 */
bool lm_device_record_valid(const lm_device_record_t *record);

#endif
