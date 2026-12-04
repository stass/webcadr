/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The CADR processor as the microinstruction emulator T0 holds it
 * (docs/microcode-engine.md section 3): the machine structure, the fetch
 * source, and the pure operations of one microinstruction (the ALU, the
 * byte extractor and the functional sources and destinations).
 *
 * Sizes, field positions and code numbers come from the generated
 * lm/cadr_table.h (profiles/100/cadr.json). Each internal memory is
 * indexed through a mask exactly as wide as the memory is long, so no
 * value of any register or field reaches outside its array.
 *
 * Where cadr.json records a discrepancy between the documents and usim,
 * the behaviour here is the entry's `default`.
 */

#ifndef LM_CADR_H
#define LM_CADR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/cadr_table.h"

/*
 * The PROM's size: usim's 512 words, every address above 511 reading 0
 * while the PROM is enabled (cadr.json reset_and_boot prom_geometry,
 * default). cadr.json `sizes` does not list the PROM.
 */
#define LM_CADR_PROM_WORDS 512u

#define LM_CADR_INDEX_MASK(bits) ((UINT32_C(1) << (bits)) - 1u)
#define LM_CADR_FIELD_MASK(size) LM_CADR_INDEX_MASK(size)
#define LM_CADR_WORD48_MASK ((UINT64_C(1) << LM_CADR_WORD_BITS) - 1u)

/* Whether an operation completed or meets a form T0 does not implement. */
typedef enum lm_cadr_status {
	LM_CADR_OK,
	LM_CADR_UNIMPLEMENTED
} lm_cadr_status_t;

/*
 * The fetch source (docs/microcode-engine.md 3.6): the control store,
 * the PROM, the mode register, and dispatch memory, whose one store
 * routine is here too. The storage is private to src/cadr/fetch.c; only
 * the functions below reach it. Every function that changes what an
 * address fetches increments the generation, which never decreases.
 * The generation belongs to this host's copy and is not machine state.
 */
typedef struct lm_cadr_fetch lm_cadr_fetch_t;

/* Bytes and alignment of the storage lm_cadr_fetch_init() needs. */
size_t lm_cadr_fetch_size(void);
size_t lm_cadr_fetch_align(void);

/*
 * Makes storage a powered-on fetch source, or returns NULL when it is
 * smaller than lm_cadr_fetch_size() or not aligned to
 * lm_cadr_fetch_align(). The generation starts afresh, so this is for
 * storage that holds no fetch source: a live one is powered on again with
 * lm_cadr_fetch_power_on(). The storage is never copied or restored
 * behind the module's back; a state image loads through its functions.
 */
lm_cadr_fetch_t *lm_cadr_fetch_init(void *storage, size_t size);

/* Power-on: every memory and the mode register 0. */
void lm_cadr_fetch_power_on(lm_cadr_fetch_t *fetch);

/* Reset (reset_and_boot): clears the mode register, enabling the PROM. */
void lm_cadr_fetch_reset(lm_cadr_fetch_t *fetch);

uint64_t lm_cadr_fetch_generation(const lm_cadr_fetch_t *fetch);

/* The word at the low 14 bits of upc, from the PROM or the control store. */
uint64_t lm_cadr_fetch_word(const lm_cadr_fetch_t *fetch, uint32_t upc);

/* Stores the low 48 bits of word at the low 14 bits of address. */
void lm_cadr_fetch_store(lm_cadr_fetch_t *fetch, uint32_t address, uint64_t word);

/*
 * Replaces the PROM with count words, the rest reading 0; false, with
 * nothing changed, when count exceeds LM_CADR_PROM_WORDS.
 */
bool lm_cadr_fetch_load_prom(lm_cadr_fetch_t *fetch, const uint64_t *words, size_t count);

/* The mode register: all eight bits stored, bit 5 PROM-disable. */
uint32_t lm_cadr_fetch_mode(const lm_cadr_fetch_t *fetch);
void lm_cadr_fetch_write_mode(lm_cadr_fetch_t *fetch, uint32_t value);

/*
 * Dispatch memory: 17 bits a word (target, N, P, R). A store keeps bits
 * 16-0 and discards the parity bit and above (cadr.json dispatch write).
 * Nothing is derived from it, so it has no generation.
 */
uint32_t lm_cadr_dispatch_read(const lm_cadr_fetch_t *fetch, uint32_t address);
void lm_cadr_dispatch_store(lm_cadr_fetch_t *fetch, uint32_t address, uint32_t value);

/*
 * What one step leaves for the next (docs/microcode-engine.md 3.1-3.2).
 * Reset leaves it as it was.
 */
typedef struct lm_cadr_pending {
	uint32_t unpc;            /* the address fetched after upc */
	bool inhibit;             /* the next step has no effect */
	uint32_t oa_low;          /* ORed into word bits 25-0 */
	uint32_t oa_high;         /* ORed into word bits 47-26 */
	bool md_due;              /* a read's word is due in MD */
	uint32_t md_word;
	uint32_t md_steps;        /* in how many steps */
	bool cs_write_due;        /* a control-store write in the next step */
	uint32_t cs_write_address;
	uint64_t cs_write_word;
	bool mode_due;            /* a PROM-disable change after the next fetch */
	uint32_t mode_value;
	bool wrote_pdl;           /* the previous step's write marks */
	bool wrote_spc;
	bool wrote_map;
} lm_cadr_pending_t;

/* The counts of docs/microcode-engine.md sections 6 and 9. */
typedef struct lm_cadr_counts {
	uint64_t steps;
	uint64_t icount;
	uint64_t vtime;
	uint64_t next_tick;
	bool timer_due;
	uint64_t events_delivered;
} lm_cadr_counts_t;

/*
 * The machine (docs/microcode-engine.md 3.1). Physical memory and the
 * devices are reached through the bus access, not held here. Register
 * values keep only their architectural width; indexes are masked at every
 * use (the accessors below), so a malformed value cannot reach outside an
 * array.
 */
typedef struct lm_cadr {
	lm_cadr_fetch_t *fetch;

	uint32_t a_memory[LM_CADR_A_MEMORY_WORDS];
	uint32_t m_memory[LM_CADR_M_MEMORY_WORDS];
	uint32_t pdl[LM_CADR_PDL_BUFFER_WORDS];
	uint32_t pdl_pointer;     /* 10 bits */
	uint32_t pdl_index;       /* 10 bits */
	uint32_t spc[LM_CADR_SPC_STACK_WORDS];      /* 19 bits a word */
	uint32_t spc_pointer;     /* 5 bits */
	uint32_t map_1[LM_CADR_MAP_LEVEL_1_WORDS];  /* 5 bits an entry */
	uint32_t map_2[LM_CADR_MAP_LEVEL_2_WORDS];  /* 24 bits an entry */

	uint32_t q;
	uint32_t vma;
	uint32_t md;
	uint32_t lc;              /* 26 bits */
	bool need_fetch;
	uint32_t interrupt_control; /* bits 29-26 in place, the rest 0 */
	uint32_t dispatch_constant; /* 10 bits */
	bool fault_access;        /* the page-fault latches */
	bool fault_write;

	uint32_t upc;             /* the address of the instruction to execute */
	bool halted;
	lm_cadr_pending_t pending;
	lm_cadr_counts_t counts;
} lm_cadr_t;

/* Every register and memory 0, the fetch source attached. */
void lm_cadr_init(lm_cadr_t *m, lm_cadr_fetch_t *fetch);

/* Masked accessors, the one way code indexes the machine's memories. */
static inline uint32_t *
lm_cadr_a(lm_cadr_t *m, uint32_t i)
{
	return &m->a_memory[i & LM_CADR_INDEX_MASK(LM_CADR_A_MEMORY_INDEX_BITS)];
}

static inline uint32_t *
lm_cadr_m(lm_cadr_t *m, uint32_t i)
{
	return &m->m_memory[i & LM_CADR_INDEX_MASK(LM_CADR_M_MEMORY_INDEX_BITS)];
}

static inline uint32_t *
lm_cadr_pdl(lm_cadr_t *m, uint32_t i)
{
	return &m->pdl[i & LM_CADR_INDEX_MASK(LM_CADR_PDL_BUFFER_INDEX_BITS)];
}

static inline uint32_t *
lm_cadr_spc(lm_cadr_t *m, uint32_t i)
{
	return &m->spc[i & LM_CADR_INDEX_MASK(LM_CADR_SPC_STACK_INDEX_BITS)];
}

static inline uint32_t *
lm_cadr_map_1(lm_cadr_t *m, uint32_t i)
{
	return &m->map_1[i & LM_CADR_INDEX_MASK(LM_CADR_MAP_LEVEL_1_INDEX_BITS)];
}

static inline uint32_t *
lm_cadr_map_2(lm_cadr_t *m, uint32_t i)
{
	return &m->map_2[i & LM_CADR_INDEX_MASK(LM_CADR_MAP_LEVEL_2_INDEX_BITS)];
}

/*
 * The ALU (cadr.json alu_functions, conditional_alu, output_bus,
 * q_control). Every function is pure.
 *
 * value is the ALU output; sign is the operation's true sign, 0 or 1:
 * bit 32 of the exact result of an arithmetic function over the
 * sign-extended operands, bit 31 of a logical one. The right-shifted
 * output bus shifts it in.
 */
typedef struct lm_cadr_alu_out {
	uint32_t value;
	uint32_t sign;
} lm_cadr_alu_out_t;

/* One of the 32 functions (low five bits of function); c is the carry-in. */
lm_cadr_alu_out_t lm_cadr_alu(uint32_t function, uint32_t c, uint32_t m, uint32_t a);

/*
 * The conditional decode, alu_conditional set: the multiply and divide
 * steps over Q bit 0, otherwise lm_cadr_alu(). Returns
 * LM_CADR_UNIMPLEMENTED, with *out unset, for a divide step with both the
 * first-step and correction bits, which cadr.json does not define.
 */
lm_cadr_status_t lm_cadr_alu_conditional(uint32_t function, uint32_t c, uint32_t m, uint32_t a,
                                         uint32_t q, lm_cadr_alu_out_t *out);

/*
 * The output bus of an ALU word: the ALU output selected by selector
 * (output_bus); rotation is instruction bits 4-0, which selector 0 rotates
 * M by; q is Q before this instruction's Q operation.
 */
uint32_t lm_cadr_output_bus(uint32_t selector, lm_cadr_alu_out_t alu, uint32_t m,
                            uint32_t rotation, uint32_t q);

/* Q after the Q operation control (q_control) over the ALU output. */
uint32_t lm_cadr_q_next(uint32_t control, uint32_t q, uint32_t alu_value);

/*
 * An ALU word's result: *bus gets its output bus and *q becomes Q after
 * the word's Q operation. On LM_CADR_UNIMPLEMENTED (a conditional form
 * cadr.json does not define) neither changes.
 */
lm_cadr_status_t lm_cadr_alu_word(const lm_cadr_fields_t *f, uint32_t m, uint32_t a, uint32_t *q,
                                  uint32_t *bus);

/* M rotated left by the low five bits of count. */
uint32_t lm_cadr_rotate(uint32_t m, uint32_t count);

/*
 * The byte extractor (cadr.json byte_modes, byte_mask): the mask of
 * length_minus_1 + 1 bits at the rotation count when mr is set, at 0
 * otherwise, empty when it would pass bit 31; and the BYTE output for a
 * mode (MR high, SR low).
 */
uint32_t lm_cadr_byte_mask(uint32_t mr, uint32_t rotation, uint32_t length_minus_1);
uint32_t lm_cadr_byte(uint32_t mode, uint32_t rotation, uint32_t length_minus_1, uint32_t m,
                      uint32_t a);

/*
 * The functional sources and destinations (cadr.json m_sources,
 * functional_destinations).
 *
 * lm_cadr_read_functional() sets *value to what source code reads.
 * this_pc is the executing instruction's address, which source 6 (OPC)
 * returns (cadr.json opc, default). The pop sources change the machine.
 * It returns LM_CADR_UNIMPLEMENTED, with nothing changed, for a code
 * cadr.json leaves undefined or marks a stop (4), and for the map source
 * (9), which the memory interface reads: the step reads source 9 itself
 * before calling here.
 *
 * lm_cadr_write_functional() writes value to destination code (the
 * dest_functional field, bits 23-19) and sets *request to the bus action
 * it starts; the caller performs it. It returns LM_CADR_UNIMPLEMENTED,
 * with nothing changed, for a code cadr.json leaves undefined. The step
 * applies dest_unused_24 (bit 24 with bit 25 clear drops the functional
 * destination, cadr.json default) before calling here.
 */
typedef enum lm_cadr_request {
	LM_CADR_REQUEST_NONE,
	LM_CADR_REQUEST_READ,      /* start a read at VMA */
	LM_CADR_REQUEST_WRITE,     /* start a write of MD at VMA */
	LM_CADR_REQUEST_MAP_WRITE, /* write the map (map_write_fields) */
	LM_CADR_REQUEST_BUS_RESET  /* reset the bus interface and devices */
} lm_cadr_request_t;

lm_cadr_status_t lm_cadr_read_functional(lm_cadr_t *m, uint32_t code, uint32_t this_pc,
                                         uint32_t *value);
lm_cadr_status_t lm_cadr_write_functional(lm_cadr_t *m, uint32_t code, uint32_t value,
                                          lm_cadr_request_t *request);

#endif
