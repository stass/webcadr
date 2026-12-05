/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The one interface between the step (src/cadr/step.c) and the memory
 * side of the machine (docs/machine-contract.md section 8 and 10.4-10.5):
 * memory cycles, the map, the bus access, the bus reset and the interrupt
 * request. The step makes a request where the contract has it made and
 * owns everything else; the memory side owns these and nothing else.
 *
 * Who writes what:
 *
 * - A READ answers with the word read (0 when refused, 8.3); the step
 *   puts it in flight and delivers it (8.4, 2.1 step 5). The memory side
 *   never touches the pending group.
 * - The memory side writes the page-fault flag (8.5), the map, physical
 *   memory, A memory through the alias pages 35774-35777 (8.6), the bus
 *   interface's registers and the devices, and of the fetch source only
 *   the mode register, through lm_cadr_fetch_write_mode() (8.8). VMA and
 *   MD are loaded by the step before it asks.
 * - The step keeps the H18 map mark (8.11): it knows which requests use
 *   the map.
 */

#ifndef LM_CADR_BUS_H
#define LM_CADR_BUS_H

#include <stdbool.h>
#include <stdint.h>

typedef struct lm_cadr lm_cadr_t;

typedef enum lm_cadr_request {
	LM_CADR_REQUEST_NONE,
	LM_CADR_REQUEST_READ,        /* 8.3: start a read at VMA; *value = the word */
	LM_CADR_REQUEST_WRITE,       /* 8.3: start a write of MD at VMA */
	LM_CADR_REQUEST_MAP_WRITE,   /* 8.9: write the map from VMA and MD */
	LM_CADR_REQUEST_BUS_RESET,   /* 10.5: reset the busses */
	LM_CADR_REQUEST_MAP_DATA,    /* 8.10: *value = source 9 for MD */
	LM_CADR_REQUEST_MAP_LEVEL_2, /* 8.2: *value = the level-2 entry of MD (7.4) */
	/* 10.4: *value = the interrupt request, 0 or 1; it changes nothing */
	LM_CADR_REQUEST_INTERRUPT
} lm_cadr_request_t;

typedef enum lm_cadr_bus_result {
	LM_CADR_BUS_OK,
	/*
	 * 8.12: an access T0 does not model. It did nothing; *access names
	 * it. The step goes on to its end and then stops UNIMPLEMENTED.
	 */
	LM_CADR_BUS_UNIMPLEMENTED,
	/* The machine is no longer whole (engine 10): the step ends at once. */
	LM_CADR_BUS_FAULT
} lm_cadr_bus_result_t;

/* The access a stop names (8.12). */
typedef struct lm_cadr_access {
	uint32_t address;         /* physical address */
	uint32_t write;           /* 1 for a write, else 0 */
	uint32_t detail;          /* the device contract's detail, else 0 */
} lm_cadr_access_t;

/*
 * The step calls `call` once per request with *value 0 and *access
 * zeroed. *value is used only when the result is LM_CADR_BUS_OK, *access
 * only when it is not. work, when not NULL, is the count of host work
 * units the bus side's devices have done inside its calls; the run loop
 * charges each step what the step added to it (engine 9.3). NULL is a
 * bus whose calls do no such work.
 */
typedef struct lm_cadr_bus {
	lm_cadr_bus_result_t (*call)(void *context, lm_cadr_t *m, lm_cadr_request_t request,
	                             uint32_t *value, lm_cadr_access_t *access);
	void *context;
	const uint64_t *work;
} lm_cadr_bus_t;

/* The bus side's device work so far; 0 for a bus without any. */
static inline uint64_t
lm_cadr_bus_work(const lm_cadr_bus_t *bus)
{
	return bus->work != NULL ? *bus->work : 0;
}

#endif
