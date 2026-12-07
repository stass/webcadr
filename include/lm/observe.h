/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The observation reader (docs/inside-view.md 3.1, 3.3, 3.4): the one
 * module that reads the processor, physical memory and the guest's
 * structures for tools and the page's Inside view. It is tool code: the
 * machine never calls it. It reads through const pointers, starts no
 * memory cycle, computes no digest and changes nothing; every guest word
 * it reads is untrusted and every walk is bounded.
 *
 * The record lm_observe() writes is little-endian, made of 32-bit words:
 *
 *   head     length (bytes of the record), present (parts), cut (parts),
 *            probes (page hash table probes the call spent)
 *   sections one for each present part, in the order of the part bits:
 *            part (its bit number), bytes (of the body), then the body
 *
 * The bodies are laid out in the table of docs/inside-view.md 3.3.
 * Frames and Areas, whose fields this header defines, are read only at a
 * boundary; Frames only when the page hash table passes its checks.
 */

#ifndef LM_OBSERVE_H
#define LM_OBSERVE_H

#include <stddef.h>
#include <stdint.h>

#include "lm/cadr.h"
#include "lm/cadr_memory.h"

/* The parts, as the bits of lm_observe()'s parts; other bits are ignored. */
#define LM_OBSERVE_FUNCTION            (UINT32_C(1) << 0)
#define LM_OBSERVE_COUNTS              (UINT32_C(1) << 1)
#define LM_OBSERVE_COLLECTOR           (UINT32_C(1) << 2)
#define LM_OBSERVE_MACRO_REGISTERS     (UINT32_C(1) << 3)
#define LM_OBSERVE_PROCESSOR_REGISTERS (UINT32_C(1) << 4)
#define LM_OBSERVE_FRAMES              (UINT32_C(1) << 5)
#define LM_OBSERVE_AREAS               (UINT32_C(1) << 6)
#define LM_OBSERVE_LISTING             (UINT32_C(1) << 7)
#define LM_OBSERVE_PART_COUNT          8u

#define LM_OBSERVE_HEAD_BYTES    16u
#define LM_OBSERVE_SECTION_BYTES 8u

/* The Function part's name: at most this many characters. */
#define LM_OBSERVE_NAME_BYTES 64u

/* What the Function and Areas parts say of a name. */
typedef enum lm_observe_name {
	LM_OBSERVE_NAME_ABSENT,       /* no name: a type without one, or a reading failed a check */
	LM_OBSERVE_NAME_TEXT,         /* the name, as text */
	LM_OBSERVE_NAME_NOT_RESIDENT  /* a word the name needs is in neither the map nor the page hash table */
} lm_observe_name_t;

/* The Function part's flags. */
#define LM_OBSERVE_FUNCTION_PC       (UINT32_C(1) << 0) /* pc holds the macro PC */
#define LM_OBSERVE_FUNCTION_NAME_CUT (UINT32_C(1) << 1) /* the name was cut at its bound */

/* The Collector part's flags. */
#define LM_OBSERVE_COLLECTOR_INHIBITED  (UINT32_C(1) << 0) /* A 64 is not NIL: scavenging is off */
#define LM_OBSERVE_COLLECTOR_FLIP_READY (UINT32_C(1) << 1) /* A 73 is not NIL */
#define LM_OBSERVE_COLLECTOR_GENERATION (UINT32_C(1) << 2) /* generation holds the flip count */

/*
 * A Frames row: the word 1 of the page hash table entry that names the
 * frame, its bits 23-8 (the virtual page; 177777 a free frame), 6 (valid,
 * so a row that is 0 is a frame no entry names) and 4-0 (age, swap
 * status), with bit 5 the frame's dirty mark: the entry's modified bit or
 * its map status 4 (note section 4).
 */
#define LM_OBSERVE_FRAME_LISTED (UINT32_C(1) << 6)
#define LM_OBSERVE_FRAME_DIRTY  (UINT32_C(1) << 5)

/* An Areas row for a region whose area could not be read; an area row's flag for a name cut at its bound. */
#define LM_OBSERVE_AREA_UNKNOWN  UINT32_MAX
#define LM_OBSERVE_AREA_NAME_CUT (UINT32_C(1) << 0)

/* The Listing part's flags. */
#define LM_OBSERVE_LISTING_NAME_CUT (UINT32_C(1) << 0) /* the name was cut at its bound */

/* How the Listing part's walk ended. */
typedef enum lm_observe_listing_end {
	LM_OBSERVE_LISTING_COMPLETE,  /* every instruction to the limit PC, or the rows that fit (the part is cut) */
	LM_OBSERVE_LISTING_NOT_READ,  /* a halfword could not be read: not in memory, or the budget is spent */
	LM_OBSERVE_LISTING_NOT_FEF,   /* the address is not a FEF that passes lm_fef_open's checks; no rows */
	LM_OBSERVE_LISTING_TRUNCATED  /* the last instruction's second halfword lies at the limit PC */
} lm_observe_listing_end_t;

/* Bounds (docs/inside-view.md 3.4). */
#define LM_OBSERVE_PROBE_BUDGET 32768u /* probes for one call; provisional (I6) */
#define LM_OBSERVE_PROBE_CAP    16384u /* probes for one search */
#define LM_OBSERVE_REGIONS      256u   /* the image's region tables */
#define LM_OBSERVE_LISTING_LINES 512u  /* the Listing part's rows (docs/inside-view.md 4.3) */
#define LM_OBSERVE_LISTING_NAME_PROBES 4096u /* probes for one listing's callee names (3.3); provisional (I6) */

/*
 * Fills out[0, capacity) with the snapshot of the parts asked for and
 * returns the record's length in bytes; 0, with nothing written, when out
 * is NULL or capacity is below LM_OBSERVE_HEAD_BYTES. Every byte of the
 * buffer is cleared first. A part asked for where it is not valid is
 * absent; one that does not fit is cut at a whole row, or absent if
 * none fits, and marked cut. `selected` is the virtual address of the FEF
 * the Listing part disassembles; the other parts ignore it.
 */
size_t lm_observe(const lm_cadr_t *m, const lm_cadr_physical_t *physical, uint32_t parts, uint32_t selected,
                  uint8_t *out, size_t capacity);

/*
 * The micro-PC of the next step (the low 14 bits of upc), with bit 14 set
 * while the PROM is the fetch source.
 */
uint32_t lm_observe_micro_pc(const lm_cadr_t *m);

#endif
