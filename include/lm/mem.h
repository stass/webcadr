/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Guest memory (design.md section 4): the physical store, the translation
 * table xlate, the device handler table and the access funnel, which is
 * the only way to read or write guest memory.
 *
 * Addresses. lm_vaddr_of() turns a word's pointer field into a virtual
 * address. The funnel routes a virtual address before any table lookup,
 * with the layout generated from profiles/100/layout.json into
 * lm/address_layout.h:
 *
 *   [0, LM_PAGED_LIMIT)               paged: xlate[va >> LM_PAGE_BITS]
 *   [LM_PAGED_LIMIT, LM_WINDOW_BASE)  the gap: LM_MEM_GAP (provisional, E4)
 *   [LM_WINDOW_BASE, LM_VADDR_LIMIT)  a window: its device handler slot
 *   LM_VADDR_LIMIT and above          LM_MEM_BAD_VADDR
 *
 * The paged space lies below bit LM_MAPPED_BITS, so xlate never sees it.
 *
 * Single writer. The store's words are private to src/core/mem.c, and
 * apart from lm_mem_init()'s reset one routine there writes them: every
 * raw, typed and physical write that reaches the store ends in it, and it
 * bounds-checks the physical address itself. A write to a device goes to
 * its handler, which reaches the store, if at all, through
 * lm_mem_write_phys(). lm_mem_store_count() counts the words written.
 *
 * Results. Every access returns an lm_mem_status_t. Anything but LM_MEM_OK
 * is a defined stop: the access had no effect, and lm_mem_report()
 * describes it. A miss is LM_MEM_PAGE_FAULT, the pager's case (section
 * 8.2); no access ever reads or writes host memory outside the store.
 *
 * Typed accesses. The funnel's typed read and write (design.md 4.5) follow
 * forwarding, trap on unbound and trap markers and transport old-space
 * pointers. The word table (profiles/100/word.json) gives each data type
 * a name and a code but no transport class: which types forward, which
 * are trap markers and which are pointers the read barrier checks. The
 * only type whose meaning the tables define is DTP-FIX, an immediate
 * fixnum (word.json `fixnum`). So a typed access passes a word of type
 * DTP-FIX, stops with LM_MEM_NEEDS_TRANSPORT on any other defined type, and
 * stops with LM_MEM_BAD_DATA_TYPE on a code the table does not define.
 *
 * State. The memory is one per process (one per Wasm instance), held in
 * module state that lm_mem_init() resets. The functions are not reentrant
 * across threads.
 */

#ifndef LM_MEM_H
#define LM_MEM_H

#include <stdbool.h>
#include <stdint.h>

#include "lm/address_layout.h"
#include "lm/word.h"

typedef uint32_t lm_vaddr_t; /* virtual word address, below LM_VADDR_LIMIT */
typedef uint32_t lm_paddr_t; /* physical word address, an index into the store */
typedef uint32_t lm_xlate_t; /* an xlate entry; 0 is a miss */

/*
 * The largest store, in frames of LM_PAGE_SIZE words (4 Mi words, 16 MiB):
 * a resource limit of the runtime, not a guest fact. The store is a static
 * array of this size, so the Wasm module's linear memory always holds it;
 * lm_mem_init() sets how much of it is in use. The configured size comes
 * from E15; raise this if E15 needs more.
 */
#define LM_STORE_MAX_FRAMES (1u << 14)

/* Device handler slots. Window w uses slot LM_WINDOW_w. */
#define LM_DEVICE_SLOTS 16u

#define LM_WINDOW_SLOT(name, lowest, limit) LM_WINDOW_##name,
enum { LM_WINDOWS(LM_WINDOW_SLOT) };
#undef LM_WINDOW_SLOT

typedef enum lm_mem_status {
	LM_MEM_OK = 0,
	LM_MEM_PAGE_FAULT,      /* the page's xlate entry is a miss */
	LM_MEM_WRITE_FAULT,     /* a write to a page mapped read-only */
	LM_MEM_GAP,             /* between the paged space and the windows */
	LM_MEM_BAD_VADDR,       /* at or above LM_VADDR_LIMIT */
	LM_MEM_BAD_PADDR,       /* outside the configured store */
	LM_MEM_NO_DEVICE,       /* a device page or window with no handler */
	LM_MEM_DEVICE_ERROR,    /* the device handler refused the access */
	LM_MEM_CODE_BOUND,      /* a code fetch at or past the FEF's bound */
	LM_MEM_BAD_DATA_TYPE,   /* a typed access met an undefined data type */
	LM_MEM_NEEDS_TRANSPORT, /* a typed access met a word only transport may interpret */
	LM_MEM_UNSUPPORTED,     /* an access the funnel's contract does not define */
	LM_MEM_BAD_ARGUMENT     /* a setup call's argument is out of range */
} lm_mem_status_t;

/* Which funnel access, or setup call, a report is about. */
typedef enum lm_mem_access {
	LM_MEM_RAW_READ,
	LM_MEM_RAW_WRITE,
	LM_MEM_TYPED_READ,
	LM_MEM_TYPED_WRITE,
	LM_MEM_CODE_FETCH,
	LM_MEM_PHYS_READ,
	LM_MEM_PHYS_WRITE,
	LM_MEM_SETUP
} lm_mem_access_t;

/*
 * The last stopped access. `address` is the virtual address accessed (the
 * physical one for LM_MEM_PHYS_*, the FEF for a code fetch that stopped
 * before reading, the page for lm_xlate_set(), else 0 for a setup call).
 * `detail` depends on the status: the virtual page for a fault, the store
 * index for LM_MEM_BAD_PADDR, the slot for a device stop or a typed write
 * to a device, the data type for a typed stop, the PC for a code fetch
 * that stopped before reading, and for a setup call the frame count, the
 * entry or the slot it was given. `word` is the word whose type stopped a
 * typed access, else the word to be written for a write, else 0.
 */
typedef struct lm_mem_report {
	lm_mem_status_t status;
	lm_mem_access_t access;
	uint32_t address;
	uint32_t detail;
	lm_q_t word;
} lm_mem_report_t;

/* A short NUL-terminated description of a status. */
const char *lm_mem_strerror(lm_mem_status_t status);

/* The last stopped access; all zero after lm_mem_init(). */
const lm_mem_report_t *lm_mem_report(void);

/*
 * Configures a zero-filled store of `frames` frames, a power of two from 1
 * to LM_STORE_MAX_FRAMES, with every xlate entry a miss and every device
 * slot empty. Anything else is LM_MEM_BAD_ARGUMENT and changes nothing
 * but the report.
 */
lm_mem_status_t lm_mem_init(uint32_t frames);

/* The store's size in words, 0 before lm_mem_init(). */
uint32_t lm_mem_store_words(void);

/* The number of words the store routine has written since lm_mem_init(). */
uint64_t lm_mem_store_count(void);

/* The pointer field of q as a virtual address. */
static inline lm_vaddr_t
lm_vaddr_of(lm_q_t q)
{
	return lm_q_pointer(q);
}

/*
 * xlate entries. An entry is a miss (0) or holds a frame, an access
 * permission and the device, oldspace and code flags (design.md 4.3). A
 * device entry's frame field holds the device handler slot instead. The
 * funnel keeps the oldspace and code flags for transport and the
 * compiler and does not act on them itself.
 *
 * lm_xlate_entry() builds an entry; an argument that does not fit its
 * field gives LM_XLATE_INVALID, which lm_xlate_set() refuses, so a bad
 * frame is never truncated into another one.
 */
#define LM_XLATE_FRAME_MASK  0x0000ffffu
#define LM_XLATE_ACCESS_POS  16
#define LM_XLATE_ACCESS_MASK 0x00030000u
#define LM_XLATE_DEVICE      0x00040000u
#define LM_XLATE_OLDSPACE    0x00080000u
#define LM_XLATE_CODE        0x00100000u
#define LM_XLATE_FLAGS       (LM_XLATE_DEVICE | LM_XLATE_OLDSPACE | LM_XLATE_CODE)
#define LM_XLATE_INVALID     UINT32_MAX

typedef enum lm_xlate_access {
	LM_XLATE_NONE = 0,       /* a miss */
	LM_XLATE_READ_ONLY = 1,
	LM_XLATE_READ_WRITE = 2
} lm_xlate_access_t;

static inline lm_xlate_t
lm_xlate_entry(uint32_t frame, lm_xlate_access_t access, uint32_t flags)
{
	if (frame > LM_XLATE_FRAME_MASK || (uint32_t)access > LM_XLATE_READ_WRITE ||
	    (flags & ~LM_XLATE_FLAGS) != 0)
		return LM_XLATE_INVALID;
	return frame | ((uint32_t)access << LM_XLATE_ACCESS_POS) | flags;
}

/*
 * Sets the entry of virtual page `page`. LM_MEM_BAD_ARGUMENT, with nothing
 * changed, unless the page lies in the paged space and the entry is 0 or
 * has an access permission, only known bits, and a frame inside the store
 * (a slot below LM_DEVICE_SLOTS for a device entry).
 */
lm_mem_status_t lm_xlate_set(uint32_t page, lm_xlate_t entry);

/*
 * A device handler. It reads the word at `vaddr` into *word
 * (LM_DEVICE_READ) or writes *word there (LM_DEVICE_WRITE), and returns
 * false to refuse the access (LM_MEM_DEVICE_ERROR). A handler reaches the
 * store only through lm_mem_read_phys() and lm_mem_write_phys(); a
 * virtual access from inside a handler stops with LM_MEM_UNSUPPORTED, so
 * a handler can never recurse into a device.
 */
typedef enum lm_device_op {
	LM_DEVICE_READ,
	LM_DEVICE_WRITE
} lm_device_op_t;

typedef bool (*lm_device_fn_t)(void *ctx, lm_device_op_t op, lm_vaddr_t vaddr,
    lm_q_t *word);

/*
 * Installs fn with ctx in `slot`; a NULL fn restores the default, which
 * stops every access with LM_MEM_NO_DEVICE. LM_MEM_BAD_ARGUMENT when slot
 * is not below LM_DEVICE_SLOTS.
 */
lm_mem_status_t lm_mem_set_device(uint32_t slot, lm_device_fn_t fn, void *ctx);

/*
 * The five funnel accesses (design.md 4.5). On a stop *out is unchanged
 * unless the function says otherwise.
 */

/* Raw read and write: the exact word. */
lm_mem_status_t lm_mem_read(lm_vaddr_t va, lm_q_t *out);
lm_mem_status_t lm_mem_write(lm_vaddr_t va, lm_q_t word);

/*
 * Typed read: the word, when its type needs no transport (see above). On
 * LM_MEM_NEEDS_TRANSPORT and LM_MEM_BAD_DATA_TYPE *out holds the word read,
 * for the caller's report.
 */
lm_mem_status_t lm_mem_read_typed(lm_vaddr_t va, lm_q_t *out);

/*
 * Typed write: reads the destination, and when its type needs no transport
 * writes `word` with the destination's CDR code. A device destination is
 * LM_MEM_UNSUPPORTED: the read before the write could have side effects
 * the contract does not define.
 */
lm_mem_status_t lm_mem_write_typed(lm_vaddr_t va, lm_q_t word);

/*
 * Code fetch: the 16-bit halfword at `pc` of the FEF at `fef`, when pc is
 * below limit_pc (fef.json instruction_fetch). The caller derives limit_pc
 * from the FEF; LM_MEM_CODE_BOUND otherwise.
 */
lm_mem_status_t lm_mem_fetch_code(lm_vaddr_t fef, uint32_t pc,
    uint32_t limit_pc, uint16_t *out);

/* Physical read and write, by store index. */
lm_mem_status_t lm_mem_read_phys(lm_paddr_t pa, lm_q_t *out);
lm_mem_status_t lm_mem_write_phys(lm_paddr_t pa, lm_q_t word);

#endif
