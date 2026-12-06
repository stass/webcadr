/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Reading a band object by object, from the objects table
 * (profiles/100/strata/objects.dl, generated as lm/objects_table.h): an area's
 * regions from the region lists, the extent of the object starting at an
 * address of a region, and a symbol's print name.
 *
 * Every word comes through an lm_word_reader_t (lm/fef.h), so the same
 * code reads a decoded band in a tool and guest memory in the core. The
 * memory is untrusted: each function bounds every index and address,
 * stops a chain after as many steps as there are regions, and returns a
 * precise error instead of guessing at a word the table does not size.
 * None of them allocates, faults or changes memory.
 */

#ifndef LM_OBJECTS_H
#define LM_OBJECTS_H

#include <stdint.h>

#include "lm/fef.h"
#include "lm/word.h"

typedef enum lm_obj_error {
	LM_OBJ_OK,
	LM_OBJ_EREAD,           /* the reader failed on a word that was needed */
	LM_OBJ_EREGION,         /* a region number at or past the region count */
	LM_OBJ_EREGION_EXTENT,  /* a region's used words exceed its length or
	                           leave the address space */
	LM_OBJ_EAREA,           /* an area number past the area table */
	LM_OBJ_ECHAIN_LOOP,     /* an area's chain is longer than the region
	                           count */
	LM_OBJ_ECHAIN_END,      /* a chain ends with another area's number */
	LM_OBJ_EREPRESENTATION, /* a representation type the table marks
	                           illegal */
	LM_OBJ_EADDRESS,        /* the address is not in the region's used
	                           words */
	LM_OBJ_EFIRST_WORD,     /* the first word's data type starts no object */
	LM_OBJ_EHEADER_TYPE,    /* a header type the table marks illegal */
	LM_OBJ_EARRAY_TYPE,     /* an array type the table marks illegal */
	LM_OBJ_EDIMENSIONS,     /* an array header of no dimension */
	LM_OBJ_ELEADER,         /* a leader of no words, or one not followed by
	                           an array header */
	LM_OBJ_EFORWARD,        /* a body-forward that does not point at a
	                           header-forward above it in the region */
	LM_OBJ_EEMPTY,          /* a size of no words, or too few to hold the
	                           word the size was read from */
	LM_OBJ_EEXTENT,         /* the object runs past the region's free
	                           pointer */
	LM_OBJ_ENOT_SYMBOL,     /* the word is not a DTP-SYMBOL */
	LM_OBJ_ENAME,           /* the symbol's print name is not a
	                           one-dimensional ART-STRING */
	LM_OBJ_ESTOPPED,        /* a callback stopped the walk */
	LM_OBJ_ERROR_COUNT
} lm_obj_error_t;

/* Where the region tables are: REGION-ORIGIN's address and the number of
 * regions, as lm_band_decode reports them (lm_band_info_t). */
typedef struct lm_obj_tables {
	lm_word_reader_t reader;
	uint32_t origin_table;
	uint32_t regions;
} lm_obj_tables_t;

/* A region's entries in the region tables. */
typedef struct lm_obj_region {
	uint32_t number;
	uint32_t origin;         /* REGION-ORIGIN's pointer field */
	uint32_t length;         /* REGION-LENGTH's, in words */
	uint32_t used;           /* REGION-FREE-POINTER's: words used from the
	                            origin, at most length */
	uint32_t space_type;     /* REGION-BITS' %%REGION-SPACE-TYPE */
	uint32_t representation; /* REGION-BITS' %%REGION-REPRESENTATION-TYPE */
} lm_obj_region_t;

/* Reads region `number`'s table entries. */
lm_obj_error_t lm_obj_region(const lm_obj_tables_t *tables, uint32_t number,
    lm_obj_region_t *out);

/* Receives one region of an area's chain; nonzero stops the walk. */
typedef int (*lm_obj_region_visit_t)(void *ctx, const lm_obj_region_t *region);

/*
 * Calls `visit` for each region of area `area`, in the order
 * AREA-REGION-LIST and REGION-LIST-THREAD chain them. An area with no
 * region visits nothing. A chain must end with the end bit and the
 * area's own number within as many steps as there are regions.
 */
lm_obj_error_t lm_obj_area_regions(const lm_obj_tables_t *tables,
    uint32_t area, lm_obj_region_visit_t visit, void *ctx);

/*
 * The size in words of the object starting at `addr`, which must lie in
 * `region`'s used words: in a structure region the object whose first
 * word is at `addr`, in a list region the CDR-coded run starting there.
 * The object must end at or before the region's free pointer.
 */
lm_obj_error_t lm_obj_size(lm_word_reader_t reader,
    const lm_obj_region_t *region, uint32_t addr, uint32_t *size);

/*
 * Copies the print name of the symbol `symbol` (a DTP-SYMBOL word) into
 * `buf`: its first min(length, cap) bytes, one character a byte, and
 * the full length into *length. A read that fails ends the decode: no
 * read follows it, and LM_OBJ_EREAD is returned.
 */
lm_obj_error_t lm_obj_print_name(lm_word_reader_t reader, lm_q_t symbol,
    uint8_t *buf, uint32_t cap, uint32_t *length);

const char *lm_obj_strerror(lm_obj_error_t error);

#endif
