/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The CADR processor as the microinstruction emulator T0 holds it
 * (docs/microcode-engine.md section 3): the machine structure, the fetch
 * source, the operations of one microinstruction (the ALU, the byte
 * extractor and the functional sources and destinations), and the step
 * (docs/machine-contract.md sections 1 to 7).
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

#include "lm/cadr_bus.h"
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

/*
 * Whether an operation completed or met something T0 does not implement;
 * a step can also halt the machine or find it no longer whole (FAULT).
 */
typedef enum lm_cadr_status {
	LM_CADR_OK,
	LM_CADR_UNIMPLEMENTED,
	LM_CADR_HALT,
	LM_CADR_FAULT
} lm_cadr_status_t;

/* The OPC registers (cadr.json opc registers; docs/state-contract.md 1.2). */
#define LM_CADR_OPC_REGISTERS 8u

/*
 * The fetch source (machine contract section 11; engine 3.6): the control
 * store, the PROM, the mode register and `due` (whether a PROM-disable
 * change is due). The storage is private to src/cadr/fetch.c; only the functions
 * below reach it. Every function that changes what an address fetches
 * increments the generation, which never decreases (11.5). The generation
 * belongs to this host's copy and is not machine state.
 *
 * Power-on, reset and lm_cadr_fetch_load_mode() are operations between
 * steps; nothing calls them from inside a step.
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

/* Power-on: every memory, the mode register and `due` 0. */
void lm_cadr_fetch_power_on(lm_cadr_fetch_t *fetch);

/*
 * Reset (12.2, 11.3 rule 2): `due` becomes the PROM-disable value the next
 * fetch would have used, then the mode register becomes 0, so every fetch
 * after the next uses the PROM. The next fetch is unchanged, so the
 * generation is too.
 */
void lm_cadr_fetch_reset(lm_cadr_fetch_t *fetch);

uint64_t lm_cadr_fetch_generation(const lm_cadr_fetch_t *fetch);

/*
 * The word at the low 14 bits of upc (11.2): with disabled = mode bit 5
 * XOR `due`, the control store if disabled, else the PROM (0 above its
 * last word).
 */
uint64_t lm_cadr_fetch_word(const lm_cadr_fetch_t *fetch, uint32_t upc);

/* Stores the low 48 bits of word at the low 14 bits of address. */
void lm_cadr_fetch_store(lm_cadr_fetch_t *fetch, uint32_t address, uint64_t word);

/*
 * Replaces the PROM with count words, the rest reading 0; false, with
 * nothing changed, when count exceeds LM_CADR_PROM_WORDS.
 */
bool lm_cadr_fetch_load_prom(lm_cadr_fetch_t *fetch, const uint64_t *words, size_t count);

/*
 * The mode register (12.1): bits 7-0 of value are stored. A write changes
 * nothing a fetch uses and does not touch `due`; step 9 does that.
 */
uint32_t lm_cadr_fetch_mode(const lm_cadr_fetch_t *fetch);
void lm_cadr_fetch_write_mode(lm_cadr_fetch_t *fetch, uint32_t value);

/* Whether a PROM-disable change is due (the state image's bit 6). */
bool lm_cadr_fetch_prom_disable_due(const lm_cadr_fetch_t *fetch);

/*
 * Step 9 of 2.1 (11.3 rule 1): `due` becomes whether mode bit 5 differs
 * from its value in mode_at_start, the mode register as the step began.
 * The generation is incremented when `due` was set, since the next fetch
 * then uses another source than this step's. Only the step calls it.
 */
void lm_cadr_fetch_end_step(lm_cadr_fetch_t *fetch, uint32_t mode_at_start);

/* Sets the mode register and the due flag as a state image holds them. */
void lm_cadr_fetch_load_mode(lm_cadr_fetch_t *fetch, uint32_t mode, bool prom_disable_due);


/*
 * What one step leaves for the next (machine contract 1;
 * docs/state-contract.md 1.3). Reset leaves it as it was. The
 * PROM-disable change due is held by the fetch source, beside the mode
 * register it is derived from. An absent item's fields are zero.
 */
typedef struct lm_cadr_pending {
	uint32_t unpc;            /* 14 bits: the address fetched after upc */
	bool inhibit;             /* the next step has no effect */
	uint64_t oa;              /* ORed into the next word that executes */
	uint32_t md_due;          /* step starts until md_word replaces MD: 0-2 */
	uint32_t md_word;
	bool cs_write_due;        /* a control-store write in the next step */
	uint32_t cs_write_address;
	uint64_t cs_write_word;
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
	uint32_t dmem[LM_CADR_DISPATCH_MEMORY_WORDS]; /* bits 16-0: R, P, N, target */

	uint32_t q;
	uint32_t vma;
	uint32_t md;
	uint32_t lc;              /* 26 bits */
	bool need_fetch;
	uint32_t interrupt_control; /* bits 29-26 in place, the rest 0 */
	uint32_t dispatch_constant; /* 10 bits */
	bool page_fault;          /* the last started memory cycle was refused */
	uint32_t opc[LM_CADR_OPC_REGISTERS]; /* 14 bits; only slot 0 is used */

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
lm_cadr_dmem(lm_cadr_t *m, uint32_t i)
{
	return &m->dmem[i & LM_CADR_INDEX_MASK(LM_CADR_DISPATCH_MEMORY_INDEX_BITS)];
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
 * The conditional decode, alu_conditional set (machine contract 5.1,
 * 5.3): the multiply and divide steps over Q bit 0, otherwise
 * lm_cadr_alu().
 */
lm_cadr_alu_out_t lm_cadr_alu_conditional(uint32_t function, uint32_t c, uint32_t m, uint32_t a,
                                          uint32_t q);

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
 * An ALU word's output bus; *q becomes Q after the word's Q operation
 * (machine contract 5.6).
 */
uint32_t lm_cadr_alu_word(const lm_cadr_fields_t *f, uint32_t m, uint32_t a, uint32_t *q);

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
 * Source 6 reads OPC slot 0, which the step has set to the executing
 * instruction's address (cadr.json opc, default). The pop sources change
 * the machine. It returns LM_CADR_UNIMPLEMENTED, with nothing changed,
 * for a code cadr.json leaves undefined or marks a stop (4), and for the
 * map source (9), which the memory interface reads: the step asks the
 * bus for source 9 instead of calling here.
 *
 * lm_cadr_write_functional() writes value to destination code (the
 * dest_functional field, bits 23-19) and sets *request to the bus action
 * it starts; the caller performs it. It returns LM_CADR_UNIMPLEMENTED,
 * with nothing changed, for a code cadr.json leaves undefined. The step
 * applies dest_unused_24 (bit 24 with bit 25 clear drops the functional
 * destination, cadr.json default) before calling here.
 */
lm_cadr_status_t lm_cadr_read_functional(lm_cadr_t *m, uint32_t code, uint32_t *value);
lm_cadr_status_t lm_cadr_write_functional(lm_cadr_t *m, uint32_t code, uint32_t value,
                                          lm_cadr_request_t *request);

/*
 * T0's measurement structure (machine contract 2.4, 8.11; engine 6.1):
 * what the experiments count. No step's result reads it, no image holds it
 * and a load clears it. The marks are what the immediately preceding step
 * wrote: a PDL-buffer address, an SPC address, and whether it wrote the
 * map in a way the memo would delay (8.11).
 */
typedef struct lm_cadr_marks {
	bool pdl_marked;
	uint32_t pdl_mark;
	bool spc_marked;
	uint32_t spc_mark;
	bool map_marked;
} lm_cadr_marks_t;

typedef struct lm_cadr_measure {
	lm_cadr_marks_t marks;
	uint64_t h18;             /* steps the CADR would see a stale word or map */
} lm_cadr_measure_t;

/* What a stop names (machine contract 2.3, 8.12). */
typedef enum lm_cadr_cause {
	LM_CADR_CAUSE_NONE,
	LM_CADR_CAUSE_S1_STATISTICS,      /* the statistics bit */
	LM_CADR_CAUSE_S2_M_SOURCE,        /* functional source 4, 14-19, 23-31 */
	LM_CADR_CAUSE_S3_DEST_UNUSED_24,  /* an A destination with bit 24 */
	LM_CADR_CAUSE_S4_DEST_FUNCTIONAL, /* destination 3-7, 20-23, 28-31 */
	LM_CADR_CAUSE_S5_POP_AND_PUSH,    /* source 20 with destination 9 */
	LM_CADR_CAUSE_S6_JUMP_TEST,       /* JUMP condition 0 or 8-31 */
	LM_CADR_CAUSE_S7_POPJ,            /* POPJ where it is forbidden */
	LM_CADR_CAUSE_ACCESS,             /* `request` stopped at `access` */
	LM_CADR_CAUSE_INVARIANT,          /* the step's own tables disagree */
	LM_CADR_CAUSE_HALT                /* a JUMP with misc 1 */
} lm_cadr_cause_t;

/*
 * The report of a step. status is LM_CADR_OK when the step completed and
 * the machine runs on, and nothing else is set. Otherwise upc is `this`,
 * the address of the word that stopped, and word that word as OA modified
 * it.
 *
 * - UNIMPLEMENTED with a word form (S1-S7): the step has had no effect.
 * - UNIMPLEMENTED with ACCESS (8.12): the access did nothing, the step
 *   went on to its end (a halt included, which sets the halt flag), and
 *   request and access name the first access that stopped.
 * - HALT: the step is complete.
 * - FAULT: the step ended at once; the machine is not whole and is not
 *   run or saved again (engine 10). ACCESS names the request that failed,
 *   INVARIANT a disagreement between the step's stop check and the
 *   functional sources and destinations.
 */
typedef struct lm_cadr_stop {
	lm_cadr_status_t status;
	lm_cadr_cause_t cause;
	uint32_t upc;
	uint64_t word;
	lm_cadr_request_t request; /* ACCESS only */
	lm_cadr_access_t access;   /* ACCESS only */
} lm_cadr_stop_t;

/*
 * One microinstruction step (machine contract 2.1); returns stop->status.
 * Every pointer is non-NULL. The step keeps nothing outside m, its fetch
 * source and measure, and reaches the memory side only through bus.
 */
lm_cadr_status_t lm_step(lm_cadr_t *m, lm_cadr_measure_t *measure, const lm_cadr_bus_t *bus,
                         lm_cadr_stop_t *stop);

#endif
