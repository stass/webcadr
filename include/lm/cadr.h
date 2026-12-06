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
 * lm/cadr_table.h (profiles/100/strata/cadr.dl). Each internal memory is
 * indexed through a mask exactly as wide as the memory is long, so no
 * value of any register or field reaches outside its array.
 *
 * Where cadr.dl records a discrepancy between the documents and usim,
 * the behaviour here is the entry's `default` mark.
 */

#ifndef LM_CADR_H
#define LM_CADR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/cadr_bus.h"
#include "lm/cadr_table.h"
#include "lm/sha256.h"

#define LM_CADR_INDEX_MASK(bits) ((UINT32_C(1) << (bits)) - 1u)
#define LM_CADR_FIELD_MASK(size) LM_CADR_INDEX_MASK(size)
#define LM_CADR_WORD48_MASK ((UINT64_C(1) << LM_CADR_WORD_BITS) - 1u)
/* LC is 26 bits (cadr.dl instruction_stream lc). */
#define LM_CADR_LC_MASK LM_CADR_INDEX_MASK(26)

/*
 * Whether an operation completed or met something T0 does not implement;
 * a step can also halt the machine or find it no longer whole (FAULT).
 * Only the run loop returns BUDGET, its budget spent (engine 9.3), and
 * BOUNDARY, a boundary reached by a run asked to stop at one (engine 7.1).
 */
typedef enum lm_cadr_status {
	LM_CADR_OK,
	LM_CADR_UNIMPLEMENTED,
	LM_CADR_HALT,
	LM_CADR_FAULT,
	LM_CADR_BUDGET,
	LM_CADR_BOUNDARY
} lm_cadr_status_t;

/* What a stop names (machine contract 2.3, 8.12). */
typedef enum lm_cadr_cause {
	LM_CADR_CAUSE_NONE,
	LM_CADR_CAUSE_S1_STATISTICS,      /* the statistics bit */
	LM_CADR_CAUSE_S2_M_SOURCE,        /* functional source 4, 14-19, 23-31 */
	LM_CADR_CAUSE_S3_DEST_UNUSED_24,  /* ALU or BYTE: bit 24 set, bit 25 clear */
	LM_CADR_CAUSE_S4_DEST_FUNCTIONAL, /* destination 3-7, 20-23, 28-31 */
	LM_CADR_CAUSE_S5_POP_AND_PUSH,    /* source 20 with destination 9 */
	LM_CADR_CAUSE_S6_JUMP_TEST,       /* JUMP condition 0 or 8-31 */
	LM_CADR_CAUSE_S7_POPJ,            /* POPJ where it is forbidden */
	LM_CADR_CAUSE_ACCESS,             /* `request` stopped at `access` */
	LM_CADR_CAUSE_INVARIANT,          /* the step's own tables disagree */
	LM_CADR_CAUSE_HALT,               /* a JUMP with misc 1 */
	LM_CADR_CAUSE_NO_MICROLOAD,       /* deterministic time, no record (engine 9.1) */
	LM_CADR_CAUSE_DUE_ADVANCE         /* an LC write or a cycle the due advance forbids (10.2) */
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
 *
 * The type has no padding, so a report the step or the run loop writes
 * is defined in every byte and can be copied out whole.
 */
typedef struct lm_cadr_stop {
	lm_cadr_status_t status;
	lm_cadr_cause_t cause;
	uint32_t upc;
	uint32_t reserved;         /* 0 */
	uint64_t word;
	lm_cadr_request_t request; /* ACCESS only */
	lm_cadr_access_t access;   /* ACCESS only */
} lm_cadr_stop_t;

_Static_assert(sizeof(lm_cadr_access_t) == 3 * sizeof(uint32_t), "an access has no padding");
_Static_assert(sizeof(lm_cadr_stop_t) == 4 * sizeof(uint32_t) + sizeof(uint64_t) +
                                         sizeof(lm_cadr_request_t) + sizeof(lm_cadr_access_t),
               "a stop report has no padding");

/* The OPC registers (cadr.dl opc registers; docs/state-contract.md 1.2). */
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

/* The control-store word at the low 14 bits of address, whatever the mode. */
uint64_t lm_cadr_fetch_control_word(const lm_cadr_fetch_t *fetch, uint32_t address);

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

/* Whether the next fetch reads the PROM rather than the control store (11.2). */
bool lm_cadr_fetch_from_prom(const lm_cadr_fetch_t *fetch);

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
 * The control-store digest (engine 3.6; docs/state-contract.md 3.9): the
 * SHA-256 of the 16,384 words, each 8 bytes little-endian. The module
 * keeps it with the generation it was computed at and computes it again
 * only when the generation has changed since. Returns whether this call
 * computed it, which the run loop charges 16,384 budget units (engine
 * 9.3).
 */
bool lm_cadr_fetch_digest(lm_cadr_fetch_t *fetch, uint8_t digest[LM_SHA256_BYTES]);

/*
 * The facts of one microload (engine 3.6, 7.1): where its macroinstruction
 * boundary is and which registers the boundary record reads, keyed by the
 * digest of the control store they hold for. The records are generated
 * from the microload records of profiles/100/strata/ucode.dl into a
 * table private to src/cadr/fetch.c, so they reach C only through
 * lm_cadr_fetch_lookup().
 */
typedef struct lm_cadr_microload {
	uint8_t digest[LM_SHA256_BYTES];
	uint32_t boundary;              /* the dispatch address of a boundary DISPATCH */
	uint32_t a_pdl_virtual_address; /* the A address of the PDL buffer's virtual address */
	uint32_t a_pdl_head;            /* the A address of the PDL buffer's head */
	uint32_t m_ap;                  /* the M address of M-AP */
	uint32_t m_inst_buffer;         /* the M address of M-INST-BUFFER */
} lm_cadr_microload_t;

/*
 * The one way to a microload's facts (engine 3.6): NULL while the next
 * fetch uses the PROM, with no digest computed; otherwise the record whose
 * digest equals the control store's, or NULL. *computed, when computed is
 * non-NULL, says whether the lookup computed the digest
 * (lm_cadr_fetch_digest()), which the run loop charges. The answer is kept
 * with the digest, so a lookup at an unchanged generation is one compare.
 */
const lm_cadr_microload_t *lm_cadr_fetch_lookup(lm_cadr_fetch_t *fetch, bool *computed);

/*
 * The lookup's answer as held, computing nothing (the observation reader,
 * docs/inside-view.md 3.1): NULL while the next fetch uses the PROM or the
 * digest held was not computed at the current generation; otherwise the
 * record the last lookup found for it, or NULL.
 */
const lm_cadr_microload_t *lm_cadr_fetch_held(const lm_cadr_fetch_t *fetch);

/*
 * T1's module (docs/design-ucode-compiler.md 3.3, 7). The entry is the
 * host's function: it calls the block of control-store address `address`
 * (below 16,384) with the step's working values (src/cadr/step.h) and
 * returns the block's status, an LM_T1_STATUS_ value of lm/t1_abi.h.
 */
struct lm_cadr_step;
typedef uint32_t lm_cadr_code_t(struct lm_cadr_step *working, uint32_t address);

/*
 * The claim (section 7 step 4): granted once in the life of the fetch
 * source, for the control-store digest of the module's key; false, with
 * nothing changed, for every later claim. The claim and the offer belong
 * to this host's copy, like the generation: power-on and a state load
 * leave them in place.
 */
bool lm_cadr_fetch_claim(lm_cadr_fetch_t *fetch, const uint8_t digest[LM_SHA256_BYTES]);

/*
 * The offer (section 7 step 6): puts the claimed digest in force with
 * enter, comparing it with the digest held now; false, with nothing
 * changed, when no claim was granted or enter is NULL.
 */
bool lm_cadr_fetch_offer(lm_cadr_fetch_t *fetch, lm_cadr_code_t *enter);

/*
 * The fetch source's answer (3.3): the offered entry when a module has
 * been offered, the digest held was computed at the current generation
 * and equals the offered one, and the mode register's PROM-disable bit is
 * set with no change due; NULL otherwise. Only the lookups compute the
 * digest, so after any change the answer is NULL until the next lookup.
 */
lm_cadr_code_t *lm_cadr_fetch_code(const lm_cadr_fetch_t *fetch);


/*
 * What one step leaves for the next (machine contract 1;
 * docs/state-contract.md 1.3). Reset leaves it as it was but for the
 * stream advance due, which it clears (12.2). The PROM-disable change
 * due is held by the fetch source, beside the mode register it is
 * derived from. An absent item's fields are zero.
 */
typedef struct lm_cadr_pending {
	uint32_t unpc;            /* 14 bits: the address fetched after upc */
	bool inhibit;             /* the next step has no effect */
	uint64_t oa;              /* ORed into the next word that executes */
	uint32_t md_due;          /* step starts until md_word replaces MD: 0-2 */
	uint32_t md_word;
	bool advance_due;         /* a stream advance at the end of the next step */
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
	uint64_t timer_due; /* the interval timer's due time; 0 not armed */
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

	/*
	 * Not machine state (engine 6.1): the stop record, the terminal stop
	 * (UNIMPLEMENTED or FAULT) a step or the run loop reported, or status OK. No
	 * image holds it; power-on, the boot signal and the load of an image
	 * clear it.
	 */
	lm_cadr_stop_t stopped;

	/*
	 * Not machine state either (docs/state-contract.md 6): the time mode,
	 * deterministic (engine 9.1) or interactive (9.2), set by the host
	 * after power-on and kept across boot signals. The run loop reads it
	 * at each boundary and the I/O board at each clock read and mouse
	 * offer; nothing else holds a copy.
	 */
	bool deterministic;

	/*
	 * Not machine state (docs/chaosnet-peer.md 3.1; state contract 1.4):
	 * the index in the run's log of the next logged event. Power-on sets
	 * it to 0 and lm_load_state() to the image's events_delivered; only
	 * the run loop's logged delivery advances it, and only
	 * lm_cadr_log_continue() sets it otherwise. A peer's packet counts in
	 * events_delivered but not here.
	 */
	uint64_t log_position;
} lm_cadr_t;

/* Every byte 0, the fetch source attached. */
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
 * The ALU (cadr.dl alu_functions, conditional_alu, output_bus,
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
 * The byte extractor (cadr.dl byte_modes, byte_mask): the mask of
 * length_minus_1 + 1 bits at the rotation count when mr is set, at 0
 * otherwise, empty when it would pass bit 31; and the BYTE output for a
 * mode (MR high, SR low).
 */
uint32_t lm_cadr_byte_mask(uint32_t mr, uint32_t rotation, uint32_t length_minus_1);
uint32_t lm_cadr_byte(uint32_t mode, uint32_t rotation, uint32_t length_minus_1, uint32_t m,
                      uint32_t a);

/*
 * The functional sources and destinations (cadr.dl m_sources,
 * functional_destinations).
 *
 * lm_cadr_read_functional() sets *value to what source code reads.
 * Source 6 reads OPC slot 0, which the step has set to the executing
 * instruction's address (cadr.dl opc, default). The pop sources change
 * the machine. It returns LM_CADR_UNIMPLEMENTED, with nothing changed,
 * for a code cadr.dl leaves undefined or marks a stop (4), and for the
 * map source (9), which the memory interface reads: the step asks the
 * bus for source 9 instead of calling here.
 *
 * lm_cadr_write_functional() writes value to destination code (the
 * dest_functional field, bits 23-19) and sets *request to the bus action
 * it starts; the caller performs it. It returns LM_CADR_UNIMPLEMENTED,
 * with nothing changed, for a code cadr.dl leaves undefined. A word
 * whose destination has bit 24 set and bit 25 clear stops (S3) before
 * the step calls here.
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

/*
 * The word forms the microload census finds in no loaded word of the PROM
 * or MCR1 (engine 4.5 H12; profiles/100/evidence/H12.md). A word with one
 * of them reaches a step only if a control-store write or OA modification
 * built it. The first seven are, or include, the stop forms of contract
 * 2.3: a word with a stop form stops instead of executing.
 */
typedef enum lm_cadr_form {
	LM_CADR_FORM_STATISTICS,        /* bit 46 (S1) */
	LM_CADR_FORM_M_SOURCE,          /* functional source 4, 14-19, 23-31 (S2) */
	LM_CADR_FORM_DEST_UNUSED_24,    /* ALU or BYTE with bit 24 (S3 if bit 25 is 0) */
	LM_CADR_FORM_DEST_FUNCTIONAL,   /* destination 3-7, 20-23, 28-31 (S4) */
	LM_CADR_FORM_POP_AND_PUSH,      /* S5 */
	LM_CADR_FORM_JUMP_TEST,         /* S6 */
	LM_CADR_FORM_POPJ,              /* S7 */
	LM_CADR_FORM_UNUSED_47,         /* bit 47 */
	LM_CADR_FORM_M_SOURCE_OPC,      /* functional source 6 */
	LM_CADR_FORM_BYTE_MODE_0,       /* BYTE with MR 0 and SR 0 */
	LM_CADR_FORM_JUMP_BIT_MISC_3,   /* misc 3 in a bit-testing JUMP */
	LM_CADR_FORM_MISC_1,            /* misc 1 outside JUMP */
	LM_CADR_FORM_DMEM_WRITE_LENGTH, /* a dispatch-memory write with a byte length */
	LM_CADR_FORM_OUTPUT_BUS_0,      /* ALU output bus 0, the word not all zero */
	LM_CADR_FORM_ALU_UNUSED_9,      /* ALU bit 9 */
	LM_CADR_FORM_DISPATCH_UNUSED_23, /* DISPATCH bit 23 */
	LM_CADR_FORMS
} lm_cadr_form_t;

/*
 * The classification of a control-store word as fetched, before OA
 * modification (a form that only OA modification builds is H12's counter).
 * forms has one LM_CADR_FORM bit for each census form the word has, and
 * stop is the first stop form S1-S7 among them or LM_CADR_CAUSE_NONE; the
 * step checks each word with the same functions. reserved_source is for
 * the census alone: the word reads functional source 13 or 22, which are
 * reserved and not a stop; lm_cadr_read_functional() reads them as 0
 * (contract 4.1).
 */
typedef struct lm_cadr_word_class {
	uint32_t forms;
	lm_cadr_cause_t stop;
	bool reserved_source;
} lm_cadr_word_class_t;

lm_cadr_word_class_t lm_cadr_word_class(uint64_t word);

/*
 * What the last step that completed executed, for the micro record
 * (docs/micro-record.md 3), which reads it with the machine's state after
 * the step; the address it executed is OPC slot 0. A step that stops with
 * no effect or with a FAULT leaves the previous step's.
 */
typedef struct lm_cadr_executed {
	uint64_t word;            /* the word as OA modified it; 0 when inhibited */
	bool prom;                /* the word was fetched from the PROM */
	bool inhibited;           /* the step had no effect */
	bool written;             /* an ALU or BYTE word wrote its destination */
	uint32_t dest;            /* its destination field, bits 25-14 */
	uint32_t out;             /* the value it wrote */
} lm_cadr_executed_t;

/*
 * A count by control-store address, in the space the executing word came
 * from, which the host may attach to the measurement structure (NULL: not
 * counted). A count goes to prom[i] for a word fetched from the PROM, to
 * control[i] for one from the control store. The address i is the
 * executing word's (`this`, any 14-bit address in either, a PROM-mode
 * address past the PROM's words included), or for H14's control-store
 * writes the address written.
 */
typedef struct lm_cadr_address_counts {
	uint64_t prom[LM_CADR_CONTROL_STORE_WORDS];
	uint64_t control[LM_CADR_CONTROL_STORE_WORDS];
} lm_cadr_address_counts_t;

/* A count by dispatch-memory address, by the writing word's space as above. */
typedef struct lm_cadr_dispatch_counts {
	uint64_t prom[LM_CADR_DISPATCH_MEMORY_WORDS];
	uint64_t control[LM_CADR_DISPATCH_MEMORY_WORDS];
} lm_cadr_dispatch_counts_t;

/* The writes the H14 log holds; more are counted, not logged. */
#define LM_CADR_H14_LOG_ENTRIES 4096u

typedef enum lm_cadr_h14_memory {
	LM_CADR_H14_CONTROL_STORE,
	LM_CADR_H14_DISPATCH_MEMORY,
} lm_cadr_h14_memory_t;

/* One write of the control store or dispatch memory by a control-store word. */
typedef struct lm_cadr_h14_write {
	uint64_t step;               /* the writing step, counted from power-on as counts.steps */
	lm_cadr_h14_memory_t memory;
	uint32_t address;            /* the location written */
	uint32_t pc;                 /* the writing word's address, `this` */
} lm_cadr_h14_write_t;

/*
 * H14 (engine 4.5): OA modification and the writes of the control store
 * and dispatch memory, counted over executed (not inhibited) steps. Each
 * count is in the space the executing word came from, so a write by a
 * PROM word is the PROM's load and one by a control-store word comes
 * after it. A control-store write is counted at the step that requests
 * it, a JUMP whose transfer is WRITE-I-MEM; the store lands a step later
 * (machine contract 2.1). The host clears the structure to start.
 */
typedef struct lm_cadr_h14 {
	uint64_t executed;                       /* the executed steps counted, the denominator of the rest */
	lm_cadr_address_counts_t oa_writes;      /* words that write OA-REG-LOW or OA-REG-HIGH, at their address */
	uint64_t oa_low;                         /* of those, the writes of OA-REG-LOW */
	uint64_t oa_high;                        /* and of OA-REG-HIGH */
	lm_cadr_address_counts_t oa_modified;    /* words executed with OA modification in effect (OA not 0) */
	lm_cadr_address_counts_t control_writes; /* control-store writes, at the address written */
	lm_cadr_dispatch_counts_t dispatch_writes; /* dispatch-memory writes, at the address written */
	uint64_t after_load;                     /* writes by control-store words; the first LM_CADR_H14_LOG_ENTRIES are in log */
	lm_cadr_h14_write_t log[LM_CADR_H14_LOG_ENTRIES];
} lm_cadr_h14_t;

typedef struct lm_cadr_measure {
	lm_cadr_marks_t marks;
	uint64_t h18;             /* steps the CADR would see a stale word or map */
	lm_cadr_address_counts_t *h18_by_address; /* the H18 count by address; sums to h18 since the host cleared both */
	/*
	 * H13: the steps by executing address, an inhibited step at the
	 * address it would have executed. A development measurement the host may
	 * attach; while it is NULL, a step only tests the pointer.
	 * Its slots sum to the steps counted since the host cleared it.
	 */
	lm_cadr_address_counts_t *steps_by_address;
	lm_cadr_h14_t *h14; /* H14, a development measurement like steps_by_address; NULL: not counted */
	/*
	 * H12: for each form, the executed words that have it only through
	 * OA modification: the word as modified has it, the fetched word not.
	 * A word that stops by its form (S1-S7) or against a due stream
	 * advance is not counted, its stop report naming it, and an
	 * inhibited step executes no word.
	 */
	uint64_t h12[LM_CADR_FORMS];
	lm_cadr_executed_t executed;
	/*
	 * The steps retired in T1's blocks (docs/design-ucode-compiler.md
	 * 3.2). Compiled code keeps none of the measurements above, so they
	 * are defined only for a core that has been offered no module.
	 */
	uint64_t compiled_steps;
} lm_cadr_measure_t;

/*
 * One microinstruction step (machine contract 2.1); returns stop->status.
 * Every pointer is non-NULL. The step keeps nothing outside m, its fetch
 * source and measure, and reaches the memory side only through bus. A
 * terminal stop (UNIMPLEMENTED, FAULT) also becomes the stop record,
 * whoever called the step; the step never reads the record: the run loop
 * is the one caller that honours it.
 */
lm_cadr_status_t lm_step(lm_cadr_t *m, lm_cadr_measure_t *measure, const lm_cadr_bus_t *bus,
                         lm_cadr_stop_t *stop);

/* Between steps: power-on, the boot signal and the run loop */

/*
 * Power-on (machine contract 12.5): the machine m, with fetch attached as
 * its fetch source, gets every element of section 1's machine state at
 * its power-on value (all 0 but next_tick, 16,667), the stop record and
 * measure are cleared, the PROM image of count words is installed (the
 * rest reading 0), and the boot signal is raised with no keyboard word.
 * The fetch source's generation is not reset; it only grows.
 *
 * The caller has checked the image against the profile's size and digest
 * (engine 8.3) and powers the devices on (step 2 of 12.5). Returns false,
 * with nothing changed, when count exceeds LM_CADR_PROM_WORDS or prom is
 * NULL with count nonzero.
 */
bool lm_cadr_power_on(lm_cadr_t *m, lm_cadr_fetch_t *fetch, lm_cadr_measure_t *measure,
                      const uint64_t *prom, size_t count);

/* The profile's PROM image, sys/ubin/promh.mcr, in bytes (sources.lock). */
#define LM_CADR_PROM_IMAGE_BYTES 20480u

/* The SHA-256 of the profile's PROM image (sources.lock). */
extern const uint8_t lm_cadr_prom_sha256[LM_SHA256_BYTES];

/*
 * The PROM image reader: true, with prom set (0 past the image's words)
 * and *count the words to install, when image is the profile's PROM image
 * by size and SHA-256 and its first section, type 1, fits the PROM
 * (cadr.dl microload prom_image, prom_load). Otherwise false, with
 * nothing written. The words for lm_cadr_power_on().
 */
bool lm_cadr_prom_read(const uint8_t *image, size_t size, uint64_t prom[LM_CADR_PROM_WORDS],
                       size_t *count);

/* The kinds of boot signal (engine 5.2). */
typedef enum lm_cadr_boot {
	LM_CADR_BOOT_COLD,
	LM_CADR_BOOT_WARM
} lm_cadr_boot_t;

/* 12.3: the keyboard words of a cold and a warm boot (device contract 7.2). */
#define LM_CADR_BOOT_WORD_COLD UINT32_C(077600046)
#define LM_CADR_BOOT_WORD_WARM UINT32_C(077600062)

/*
 * The boot signal (machine contract 12.3): reset (12.2), then unpc 0,
 * inhibit 1 and oa 0; nothing is pushed and nothing else changes. The
 * stop record is cleared, so the machine runs again after any stop but
 * FAULT.
 *
 * The processor's part is the same for both kinds. *keyboard_word is
 * set to the kind's keyboard word, 077600046 cold and 077600062 warm,
 * which the host presents to the I/O board before any step runs (device
 * contract 7.2). Returns false, with nothing changed and no word, for a
 * kind other than cold or warm and on a machine whose stop record is
 * FAULT (engine 10). Every pointer is non-NULL.
 */
bool lm_cadr_boot_signal(lm_cadr_t *m, lm_cadr_boot_t kind, uint32_t *keyboard_word);

struct lm_cadr_iob;
struct lm_cadr_tv;
struct lm_peer;

/*
 * One logged event (engine 9.1; device contract 7.2, 7.3, 9.2): offered at
 * the first boundary whose icount, the boundaries dispatched before it, is
 * at least count. A keyboard word is offered again at each boundary after
 * while the board is busy, and a packet while the Chaosnet interface's
 * receive_empty is clear; the counters take a mouse event at once.
 */
typedef enum lm_cadr_event_kind {
	LM_CADR_EVENT_KEY = 0, /* word, a keyboard word */
	LM_CADR_EVENT_MOUSE,   /* dx, dy and switches, a mouse event */
	LM_CADR_EVENT_CHAOS    /* words and nwords, a received Chaosnet packet */
} lm_cadr_event_kind_t;

typedef struct lm_cadr_event {
	uint64_t count;
	lm_cadr_event_kind_t kind;
	uint32_t word;          /* KEY: the keyboard word, within 24 bits */
	int16_t dx, dy;         /* MOUSE: the counts, -2048 to 2047 (decimal) */
	uint8_t switches;       /* MOUSE: the switches pressed, the LM_CADR_IOB_MOUSE_ bits */
	uint16_t nwords;        /* CHAOS: the packet's length, 1 to 10000 (octal) */
	const uint32_t *words;  /* CHAOS: its nwords words, each within 16 bits, held by
	                           the log's builder */
} lm_cadr_event_t;

/*
 * What a run reaches besides the machine and its bus (engine 7.1, 9.1).
 * iob, tv and chaos receive the deterministic deliveries; NULL is a device
 * not attached, which receives none, so a logged event for it holds back
 * the log. log holds log_count events in count order (NULL only when
 * log_count is 0); m->log_position numbers the next, so every call is
 * given the same log: the whole session's, or a continuation script
 * (lm_cadr_log_continue) from its start. With
 * stop_at_boundary set the run returns BOUNDARY at each boundary but one
 * its call starts on.
 *
 * The builder of a log checks it once: each event is of a kind above,
 * each word is within 24 bits and is not a boot word, each mouse event is
 * within its ranges, and each packet is 1 to 10000 (octal) words of 16
 * bits whose storage outlives the run. The run skips an event of another
 * kind, a wider word, a mouse event out of range and a packet the
 * interface refuses unreported, and a boot word would raise the boot
 * signal inside the boundary's work.
 *
 * peer, when not NULL, is the run's live packet source
 * (docs/chaosnet-peer.md 3.1): at each boundary, in either time, after
 * the logged input, the run loop lets it consume what the guest sent
 * (lm_peer_step) and, while chaos's receive_empty is set, offers its
 * oldest packet (lm_peer_next, lm_peer_taken). It needs chaos; its
 * caller refuses a log holding packets, since the peer is the only
 * source. delivered, when not NULL, is called with delivered_context
 * and each input as the boundary delivers it, logged or the peer's, its
 * count set to that boundary's icount and its words valid only during
 * the call; under deterministic time a log of these events replays the
 * run without the peer. A logged event the run skips is passed to
 * delivered too: a replay skips it again.
 *
 * Every input the boundary delivers, logged or the peer's, a skipped
 * event included, adds one to events_delivered, so the count is the
 * length of the run's record so far and a replay of the record ends with
 * the run's count (docs/chaosnet-peer.md 3.1). Only logged delivery
 * advances m->log_position.
 *
 * With one set the run returns BUDGET after its first step or T1 block
 * (docs/design-ucode-compiler.md 3.2), so a test sees the machine at
 * every exit of every block.
 */
typedef struct lm_cadr_run {
	struct lm_cadr_iob *iob;
	struct lm_cadr_tv *tv;
	struct lm_cadr_chaos *chaos;
	const lm_cadr_event_t *log;
	size_t log_count;
	bool stop_at_boundary;
	struct lm_peer *peer;
	void (*delivered)(void *context, const lm_cadr_event_t *event);
	void *delivered_context;
	bool one;
} lm_cadr_run_t;

/* The 60 Hz tick period in microseconds (docs/state-contract.md 1.4). */
#define LM_CADR_TICK_US UINT64_C(16667)

/* The budget units of a lookup that computes the digest (engine 9.3). */
#define LM_CADR_DIGEST_UNITS UINT64_C(16384)

/*
 * The run loop (engine 7.1, 9, 10): steps m until the budget is spent
 * (BUDGET), the machine halts (HALT), a step stops (UNIMPLEMENTED, FAULT)
 * or, with run->stop_at_boundary, a boundary is reached (BOUNDARY), and
 * returns stop->status. A step costs one budget unit, one more for each
 * unit of device work it adds to bus->work (a disk block moved or
 * compared), and a lookup that computes the control store's digest
 * LM_CADR_DIGEST_UNITS more. A step always completes, so a run may
 * overrun its budget by those units; it takes no step once they are spent.
 *
 * The next step is a boundary when it is not inhibited, its word is
 * fetched from the control store, and that word after OA modification is
 * a DISPATCH that does not write dispatch memory and whose dispatch
 * address is the boundary of the record the lookup returns. A boundary's
 * work, made just before its DISPATCH executes, adds one to icount and,
 * in deterministic time, first makes the deliveries of engine 9.1 in this
 * order: vtime advances by one unless icount is 0 (a microsecond per
 * macroinstruction completed); when it has reached next_tick the line
 * clock counts each period passed (lm_cadr_iob_tick), the TV ticks once
 * (lm_cadr_tv_tick) and next_tick moves to the next multiple of
 * LM_CADR_TICK_US above vtime; the interval timer is
 * checked (lm_cadr_iob_timer); the log's due events are offered in order
 * (lm_cadr_iob_offer_key, lm_cadr_iob_take_mouse, lm_cadr_chaos_offer)
 * until the head event's device cannot take it: it is not attached, the
 * board is busy with a keyboard word, or the Chaosnet interface's
 * receive_empty is clear. In either time the peer, when attached, then
 * takes its turn (lm_cadr_run_t).
 *
 * BOUNDARY is resumable and is decided before the budget and before any
 * of the boundary's work: stop->upc is the DISPATCH's address and
 * stop->word its OA-modified word, and the call that resumes makes the
 * work and executes the DISPATCH. It is never returned for the first step
 * of a call. A BUDGET or BOUNDARY report sets nothing else; any other is
 * the step's (lm_step).
 *
 * In deterministic time, with the PROM disabled, a control store whose
 * digest has no record stops UNIMPLEMENTED with cause NO_MICROLOAD before
 * the step (engine 9.1), naming the step's address and word; the digest
 * is lm_cadr_fetch_digest()'s.
 *
 * UNIMPLEMENTED and FAULT are terminal (machine contract 2.3): the stop
 * becomes the stop record, and while it is set the run executes no step
 * and returns the record again. A halted machine executes no step and
 * stops HALT (12.4), naming OPC slot 0, the halting word's address; only
 * the halting step's own report also carries the word.
 * Every pointer is non-NULL, and stop is not &m->stopped.
 */
lm_cadr_status_t lm_cadr_run(lm_cadr_t *m, lm_cadr_measure_t *measure, const lm_cadr_bus_t *bus,
                             const lm_cadr_run_t *run, uint64_t budget, lm_cadr_stop_t *stop);

/*
 * Interactive time between slices (engine 9.2): vtime becomes the host's
 * vtime, the machine's starting value plus the host's monotonic time since
 * power-on or load, and never moves backwards. When it has reached
 * next_tick, the line clock and the TV of run tick once
 * (lm_cadr_iob_tick, lm_cadr_tv_tick) and next_tick moves to the next
 * multiple of LM_CADR_TICK_US above vtime, so a slow host gives fewer
 * ticks, not a burst; then the interval timer is checked
 * (lm_cadr_iob_timer). Returns false, with nothing changed, under
 * deterministic time, whose run loop makes these deliveries itself.
 */
bool lm_cadr_advance_time(lm_cadr_t *m, const lm_cadr_run_t *run, uint64_t vtime);

/*
 * Whether log, of count events, belongs to the machine as its position
 * says (docs/chaosnet-peer.md 3.1): m->log_position is at most count and,
 * when it is not 0, the event before it is due no later than icount. A
 * host checks a log it runs from a loaded image this way and refuses one
 * that does not fit; from power-on every log fits.
 */
bool lm_cadr_log_fits(const lm_cadr_t *m, const lm_cadr_event_t *log, size_t count);

/*
 * Starts log, of count events, as a continuation script for a machine
 * that runs with a fresh peer (docs/chaosnet-peer.md 3.1): new input read
 * from its start, not the saving run's log. Returns count, with
 * m->log_position set to 0, when no event is due before icount; otherwise
 * the index of the first event that is, with nothing changed.
 */
size_t lm_cadr_log_continue(lm_cadr_t *m, const lm_cadr_event_t *log, size_t count);

/*
 * The boundary record (engine 7.1; docs/reference.md, State and digest),
 * in the adapter's fields: count is icount + 1, upc the DISPATCH's
 * address, pc LC minus 2 (26 bits), inst the halfword of M-INST-BUFFER
 * that pc bit 1 selects, sp and fp the PDL pointer and M-AP as virtual
 * addresses (24 bits), tos the PDL buffer word at the pointer.
 */
typedef struct lm_cadr_record {
	uint64_t count;
	uint32_t upc;
	uint32_t pc;
	uint32_t inst;
	uint32_t sp;
	uint32_t tos;
	uint32_t fp;
} lm_cadr_record_t;

typedef enum lm_cadr_take {
	LM_CADR_TAKE_RECORD,       /* *r holds the record */
	LM_CADR_TAKE_NOT_BOUNDARY, /* the next step is not a boundary */
	LM_CADR_TAKE_SHAPE         /* a boundary whose DISPATCH has not the adapter's shape */
} lm_cadr_take_t;

/*
 * Takes the record of the boundary m stands at, as at a BOUNDARY stop. It
 * changes nothing but the fetch source's kept digest. The trace takes a
 * record only from a DISPATCH of the adapter's shape (engine 7.1): the M
 * source is M memory at the record's M-INST-BUFFER address, the
 * miscellaneous function 3, word bit 4 set and interrupt-control bit 29
 * clear.
 */
lm_cadr_take_t lm_cadr_take_record(lm_cadr_t *m, lm_cadr_record_t *r);

/*
 * The boundary test as lm_cadr_take_record() makes it, with the held
 * lookup (lm_cadr_fetch_held()) in place of one that computes: the record
 * when the next step is a boundary and the digest held is current, else
 * NULL. It changes nothing.
 */
const lm_cadr_microload_t *lm_cadr_boundary_held(const lm_cadr_t *m);

/*
 * The record digest (docs/reference.md, State and digest): FNV-1a 64 from
 * LM_CADR_RECORD_DIGEST_BASIS over pc, sp, tos and fp of each record in
 * order, each 32-bit little-endian. The reference's trace and `lm dev trace`
 * write it in their D lines; lm_cadr_run_to keeps it for a run.
 */
#define LM_CADR_RECORD_DIGEST_BASIS UINT64_C(0xcbf29ce484222325)

/* `digest` with the record r folded in. */
uint64_t lm_cadr_record_digest_fold(uint64_t digest, const lm_cadr_record_t *r);

/* A run's record digest: the records folded, and how many. */
typedef struct lm_cadr_record_digest {
	uint64_t value;
	uint64_t records;
} lm_cadr_record_digest_t;

#define LM_CADR_RECORD_DIGEST_INIT ((lm_cadr_record_digest_t){.value = LM_CADR_RECORD_DIGEST_BASIS})

/*
 * Runs m until it has taken *left steps (BUDGET), it stands at boundary
 * `boundary` (BOUNDARY), or it stops; *left is what remains. A boundary
 * is numbered by its record count, icount + 1, as the reference's
 * stop_at counts; `boundary` 0 runs to no boundary. The run stops at
 * every boundary (run's stop_at_boundary is ignored) and folds its record
 * into *digest, so the digest covers every boundary the run passes but
 * the one it starts on, which an earlier run or a loaded image stood at;
 * the digest is the caller's, not machine state, so a state image does
 * not carry it. A host runs through this function to keep the digest
 * lm boot and the Wasm host print. A boundary whose DISPATCH has not the
 * adapter's shape (lm_cadr_take_record) is neither folded nor counted.
 * Stopping changes no state (engine 7.1), so the run leaves the state one
 * lm_cadr_run call would. Each call of the run loop is given the steps
 * left, and a step costs at least one budget unit, so no call oversteps;
 * a call that ends early, on device work's units or at an earlier
 * boundary, is followed by another.
 */
lm_cadr_status_t lm_cadr_run_to(lm_cadr_t *m, lm_cadr_measure_t *measure, const lm_cadr_bus_t *bus,
                                const lm_cadr_run_t *run, uint64_t boundary, uint64_t *left,
                                lm_cadr_record_digest_t *digest, lm_cadr_stop_t *stop);

#endif
