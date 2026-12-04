/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Guest memory (design.md section 4): the physical store, the translation
 * table xlate, the device handler table and the access funnel, which is
 * the only way to read or write guest memory.
 *
 * Addresses. lm_vaddr_of() turns a word's pointer field into a virtual
 * address. The funnel routes a virtual address before any table lookup,
 * with the layout generated from profiles/100/layout.json and io.json into
 * lm/address_layout.h (design.md 4.3):
 *
 *   [0, LM_PAGED_LIMIT)               paged: xlate[va >> LM_PAGE_BITS]
 *   a window's 24-bit form            that window (LM_WINDOW_ALIASES)
 *   the rest of [LM_PAGED_LIMIT, LM_WINDOW_BASE)
 *                                     the gap: LM_MEM_GAP
 *   [LM_WINDOW_BASE, LM_VADDR_LIMIT)  a window: its device handler slot,
 *                                     but for the first LM_M_MEMORY_WORDS
 *                                     of the A-memory window, which are
 *                                     the M-memory's slot
 *   LM_VADDR_LIMIT and above          LM_MEM_BAD_VADDR
 *
 * A handler is called with the window's own (25-bit) address, whichever
 * form the access named. The paged space lies below bit LM_MAPPED_BITS,
 * so xlate never sees it.
 *
 * Single writer. The store's words are private to src/core/mem.c, and
 * apart from the reset of lm_mem_init() and lm_mem_init_partial() one
 * routine there writes them: every raw, typed and physical write that
 * reaches the store ends in it, lm_mem_load_frame()'s too. It
 * bounds-checks the physical address and stops on an absent frame itself,
 * and drops the xlate entry
 * built from a page hash table entry it writes. A write to a device goes to
 * its handler, which reaches the store, if at all, through
 * lm_mem_write_phys(). lm_mem_store_count() counts the words written.
 *
 * Results. Every access returns an lm_mem_status_t. Anything but LM_MEM_OK
 * is a defined stop: the access had no effect (but LM_MEM_BARRIER, which
 * follows a completed store), and lm_mem_report() describes it. A miss the
 * funnel cannot fill (below) is LM_MEM_PAGE_FAULT, the pager's case (section
 * 8.2); no access ever reads or writes host memory outside the store.
 *
 * Resident pages (design.md 4.3, 8.2). An access that misses in xlate on
 * a paged page first fills the entry from the guest's tables, without
 * disk traffic, and goes on. A page below the wired size is in the frame
 * of the same number, read/write, with neither flag (the boot's wired map
 * has both meta bits set, layout.json map_loads `wired`). Any other page
 * is looked up in the declared page hash table (lm/pht.h lm_pht_search(),
 * hashed with the declared mask); the entry it finds is used when its swap
 * status is normal or wired and its map status is read-only or
 * read/write-first (read-only) or read/write or PDL-buffer (read/write,
 * docs/state-contract.md 4 at tag macro-interpreter). The frame is the entry's,
 * and the oldspace and extra-PDL flags are set when the entry's map meta bits
 * LM_MAP_OLDSPACE_META_BIT and LM_MAP_EXTRA_PDL_META_BIT are clear: the
 * microcode's reload copies the entry's second word into the map whole
 * (map_loads `reload`). Where that reload halts, map status 0, 1 or 7
 * (LM_PHT_MAP_HALTING), the access is LM_MEM_HALT (detail: the page). The other
 * swap statuses (flushable, prepaged, age trap) change the entry at the first
 * access, and the remaining map status (6) needs the fault path; both, and a
 * page the table lacks, are LM_MEM_PAGE_FAULT, the pager's (see "The pager"
 * below). The read/write-first update at the first write (state contract 4 at
 * tag macro-interpreter) is the pager's too: such a page is filled read-only,
 * so its first write is LM_MEM_WRITE_FAULT. A lookup that ends at neither an
 * entry nor a hole is LM_MEM_BAD_TABLE, and an entry or wired page whose frame
 * lies outside the store LM_MEM_BAD_PADDR (detail: the frame's first store
 * index). A filled entry obeys the invariant of lm_mem_set_page_table().
 *
 * Absent frames (docs/state-contract.md 2.2). A store configured by
 * lm_mem_init() has every frame present. One configured by
 * lm_mem_init_partial(), for a partial state image, starts with every
 * frame absent, and lm_mem_load_frame() makes a frame present with all
 * its words; nothing makes a frame absent again but a new configuration.
 * An absent frame has no contents: every access that reaches one, read
 * or write, raw, typed, code fetch or physical (a device handler's or the
 * pager's included), stops with LM_MEM_ABSENT naming the frame. A device
 * handler that refuses after such a stop passes it on, so the report
 * names the frame rather than the device. The page hash table may lie
 * partly in absent frames (a fixture records only the table frames its
 * lookups read, docs/fixtures.md 3): a resident-page lookup that reads a
 * table word in an absent frame stops LM_MEM_ABSENT naming it, and
 * lm_xlate_set() takes no entry from an absent frame.
 *
 * Typed accesses (design.md 4.5, 8.1). A typed read names one of the
 * microcode's access kinds (lm/transport_table.h, generated from
 * profiles/100/transport.json) and runs the kind's outcome for each word
 * it reads: lm_transport_actions[kind][data type * 2 + map bit], where the
 * map bit is the kind's map meta bit of the page the word points to. Map
 * bit 19 is set unless that page's xlate entry has LM_XLATE_OLDSPACE, map
 * bit 18 unless it has LM_XLATE_EXTRA_PDL. The funnel reads the map bit
 * only when the two entries for the word's data type differ in outcome;
 * then a pointer into the paged space whose page is a miss the fill
 * cannot fill takes the bit from the pager's map_bits (its region's,
 * docs/microcode-notes/pager-contract.md 13), or without a pager stops with
 * LM_MEM_PAGE_FAULT on that page. A pointer whose 24-bit form is at or above
 * LM_PAGED_LIMIT, the lowest direct address (a window, either form, or the
 * 24-bit A-memory alias), has map bit LM_DIRECT_MAP_BIT (transport.json
 * `direct_addresses`); a gap pointer at or above 2^LM_MAPPED_BITS, whose map
 * entry on the CADR is its ordinary twin's, stops with LM_MEM_UNSUPPORTED. The
 * outcomes:
 *
 *   return            the word, and the access ends
 *   forward           the next address, by the table's forward_addresses
 *                     rule: an external-value-cell, one-Q or header
 *                     forward's pointer; for a body forward, its pointer
 *                     names its object's old header, which must hold a
 *                     header-forward (else LM_MEM_HALT, the microcode's
 *                     ILLOP, on the header word), and the address is that
 *                     header-forward's pointer plus the word's offset from
 *                     the old header, modulo 2^LM_POINTER_BITS. The word
 *                     there is dispatched again, at most
 *                     LM_MEM_MAX_FORWARDS times
 *   transport         LM_MEM_NEEDS_TRANSPORT: the word points to old space
 *                     and no collector exists to copy or snap it
 *   trap              LM_MEM_TRAP, naming the error-table entry
 *   illegal           LM_MEM_HALT: the microcode halts (ILLOP)
 *   self_reference, extra_pdl_check, stack_closure_check
 *                     LM_MEM_UNIMPLEMENTED: the outcome depends on state
 *                     the tables do not describe (and is UNVERIFIED)
 *
 * A typed write follows the destination by the kind its caller names,
 * runs the write test (LM_KIND_GC_WRITE_TEST) on the word to be stored,
 * and stores it, with the destination's CDR code, where the destination
 * led, through the store routine like every other write.
 *
 * The extra-PDL barrier (docs/microcode-notes/allocator-contract.md section 7).
 * The write test's extra_pdl_check outcome is rule 1 and the first half of rule
 * 2: the word is an extended number, locative or array pointer into a page
 * whose extra-PDL flag is set. The funnel decides the rest of rule 2 itself: a
 * destination page with the flag set (or a device) needs nothing. Otherwise a
 * tested write given a barrier stores the word, then calls the barrier with the
 * stored word and the address it went to; the barrier runs rules 3-7, which may
 * copy the object and rewrite that address. Given no barrier (NULL), such a
 * write stops LM_MEM_UNIMPLEMENTED before writing.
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
#include "lm/transport_table.h"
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

/*
 * The most forwarding words one typed access follows: a resource limit of
 * the runtime, not a guest fact. The microcode follows a loop forever;
 * the funnel stops with LM_MEM_FORWARD_LIMIT instead.
 */
#define LM_MEM_MAX_FORWARDS 32u

/*
 * Device handler slots. Window w uses slot LM_WINDOW_w; the M-memory, the
 * first LM_M_MEMORY_WORDS words of the A-memory window, uses slot
 * LM_DEVICE_M_MEMORY for reads and writes alike (the CADR writes them to
 * M-memory and keeps the copy in A-memory that a read sees).
 */
#define LM_DEVICE_SLOTS 16u

#define LM_WINDOW_SLOT(name, lowest, limit) LM_WINDOW_##name,
enum { LM_WINDOWS(LM_WINDOW_SLOT) LM_DEVICE_M_MEMORY };
#undef LM_WINDOW_SLOT

typedef enum lm_mem_status {
	LM_MEM_OK = 0,
	LM_MEM_PAGE_FAULT,      /* the page's xlate entry is a miss */
	LM_MEM_WRITE_FAULT,     /* a write to a page mapped read-only */
	LM_MEM_GAP,             /* between the paged space and the windows */
	LM_MEM_BAD_VADDR,       /* at or above LM_VADDR_LIMIT */
	LM_MEM_BAD_PADDR,       /* outside the configured store */
	LM_MEM_ABSENT,          /* in a frame a partial store does not hold */
	LM_MEM_NO_DEVICE,       /* a device page or window with no handler */
	LM_MEM_DEVICE_ERROR,    /* the device handler refused the access */
	LM_MEM_CODE_BOUND,      /* a code fetch at or past the FEF's bound */
	LM_MEM_NEEDS_TRANSPORT, /* a typed access met a pointer to old space */
	LM_MEM_TRAP,            /* the access kind traps on the word */
	LM_MEM_HALT,            /* the microcode halts: the access kind on the
	                           word, or the map reload on the entry */
	LM_MEM_FORWARD_LIMIT,   /* more than LM_MEM_MAX_FORWARDS forwarding words */
	LM_MEM_UNIMPLEMENTED,   /* the word's outcome needs state the tables lack */
	LM_MEM_UNSUPPORTED,     /* an access the funnel's contract does not define */
	LM_MEM_BAD_ARGUMENT,    /* a setup call's argument is out of range */
	LM_MEM_BAD_TABLE,       /* a page hash table lookup does not end
	                           (detail: the page) */
	LM_MEM_RUNNING_WORD,    /* a store into the guarded code word
	                           (lm_mem_guard_fetched_word; detail: the
	                           physical address) */
	LM_MEM_BARRIER          /* the extra-PDL barrier stopped after the
	                           store; its report is the barrier owner's */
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
	LM_MEM_SETUP,
	LM_MEM_PAGER            /* a stop of the pager (lm_mem_stop_pager) */
} lm_mem_access_t;

/*
 * The last stopped access. `address` is the virtual address accessed (the
 * physical one for LM_MEM_PHYS_*, the FEF for a code fetch that stopped
 * before reading, the page for lm_xlate_set(), the first store index for
 * lm_mem_set_page_table(), else 0 for a setup call);
 * for a typed access, the address of the word that stopped it, which
 * after forwarding is not the one the caller named. `detail` depends on
 * the status: the virtual page for a fault or a map-status halt (for a
 * map bit, the page the word points to), the store index for
 * LM_MEM_BAD_PADDR, the frame for LM_MEM_ABSENT (whatever the access, setup
 * calls included), the slot for a device stop or a typed write to a device, the
 * data type for a stop on a typed word, the PC for a code fetch that stopped
 * before reading, and for a setup call or a typed access's bad kind the frame
 * count, frame, entry, entry count, wired size, slot or kind it was given.
 * `word` is the word that stopped a typed access on its outcome or map bit (the
 * word to be stored for the write test; for a body forward whose header is not
 * a header-forward, the header word), 0 when a typed access stopped while
 * reading, else the word to be written for a write, else 0.
 *
 * A stop the pager reports (lm_mem_stop_pager) has access LM_MEM_PAGER,
 * the address and page (detail) it names and its condition in `name`.
 *
 * Otherwise `name` is set only for a stop on a typed word's outcome: then
 * `kind` is the access kind that dispatched on it, and `name` is the
 * error-table entry for LM_MEM_TRAP, the dispatch's handler label for the other
 * table outcomes, or, for LM_MEM_UNSUPPORTED, what the funnel could not decide;
 * `unverified` is set when the table marks the outcome UNVERIFIED. Any stop of
 * the translation that reads a word's map bit sets `kind` and leaves `name`
 * NULL; the map bit of a gap address is an LM_MEM_UNSUPPORTED outcome, as
 * above. On every other stop kind is 0 (which is also LM_KIND_TRANSPORT: read
 * it only as the above say), name NULL and unverified false.
 */
typedef struct lm_mem_report {
	lm_mem_status_t status;
	lm_mem_access_t access;
	uint32_t address;
	uint32_t detail;
	lm_q_t word;
	lm_access_kind_t kind;
	const char *name;
	bool unverified;
} lm_mem_report_t;

/* A short NUL-terminated description of a status. */
const char *lm_mem_strerror(lm_mem_status_t status);

/* The last stopped access; all zero after either initialization. */
const lm_mem_report_t *lm_mem_report(void);

/*
 * Configures a zero-filled store of `frames` frames, a power of two from 1
 * to LM_STORE_MAX_FRAMES, with every xlate entry a miss, every device slot
 * empty, no page hash table and a wired size of 0, so lm_xlate_set()
 * refuses every paged entry but a miss or a device entry until
 * lm_mem_set_page_table(). Anything else is LM_MEM_BAD_ARGUMENT and changes
 * nothing but the report.
 */
lm_mem_status_t lm_mem_init(uint32_t frames);

/*
 * Configures the store as lm_mem_init() does, but with every frame absent
 * (see "Absent frames" above) until lm_mem_load_frame() loads it.
 */
lm_mem_status_t lm_mem_init_partial(uint32_t frames);

/*
 * Makes `frame` present with exactly the LM_PAGE_SIZE `words`, written
 * through the store routine as physical writes would be. It loads a
 * state image's recorded frame into either kind of store. A frame outside
 * the store is LM_MEM_BAD_ARGUMENT (detail: the frame) and changes nothing
 * but the report.
 */
lm_mem_status_t lm_mem_load_frame(uint32_t frame,
    const lm_q_t words[LM_PAGE_SIZE]);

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
 * permission and the device, oldspace, extra-PDL and code flags
 * (design.md 4.3). A device entry's frame field holds the device handler
 * slot instead. The oldspace and extra-PDL flags are the clear map meta
 * bits 19 and 18 that the typed accesses dispatch on; the funnel keeps
 * the code flag for the compiler and does not act on it itself.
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
#define LM_XLATE_EXTRA_PDL   0x00200000u
#define LM_XLATE_FLAGS       (LM_XLATE_DEVICE | LM_XLATE_OLDSPACE | \
				      LM_XLATE_CODE | LM_XLATE_EXTRA_PDL)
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
 * The page hash table and the wired size (design.md 4.3). The table is
 * declared by its place in the store, `entries` entries of
 * LM_PHT_ENTRY_WORDS words from store index `first` (0 entries: none),
 * with the index mask lookups apply to the hash (A-PHT-INDEX-MASK, in
 * words, a multiple of LM_PHT_ENTRY_WORDS so lookups start at an entry)
 * and the wired size, in pages: the pages below `wired` are wired and have no
 * table entry. A paged page at or above the wired size whose xlate entry
 * is neither a miss nor a device entry is backed.
 *
 * Invariant: a backed page's xlate entry exists only while the table
 * entry it was set from names the page and has not been written since.
 * lm_xlate_set() establishes it by checking that table entry, and the
 * store routine keeps it: every write reaches it, whoever writes (Lisp,
 * the pager, a disk transfer), and before it changes any word of a table
 * entry it drops the xlate entry of the backed page that entry names
 * (its LM_PHT_VIRTUAL_PAGE field). So the pager writes a table entry
 * before it sets the xlate entry built from it.
 *
 * Declaring the table, even the same one, drops every xlate entry but
 * device entries; it is declared again whenever the guest moves or
 * resizes the table or changes the wired size. A table that does not fit
 * in the store, a mask that is not a multiple of LM_PHT_ENTRY_WORDS, or a
 * wired size past the paged space, or a table that does not start at a
 * multiple of LM_PHT_ENTRY_WORDS (so no entry spans two frames), is
 * LM_MEM_BAD_ARGUMENT and changes nothing but the report. The table's
 * frames need not be present (see "Absent frames").
 */
lm_mem_status_t lm_mem_set_page_table(lm_paddr_t first, uint32_t entries,
    uint32_t mask, uint32_t wired);

/* The xlate entry of virtual page `page`; 0 (a miss) past the paged space. */
lm_xlate_t lm_xlate_get(uint32_t page);

/* lm_xlate_set()'s pht_entry for an entry set from no table entry. */
#define LM_XLATE_UNHASHED UINT32_MAX

/*
 * Sets the entry of virtual page `page`. A backed page's entry is set
 * from page hash table entry `pht_entry`, which must be a declared entry
 * naming the page at the call; any other entry (a miss, a device entry, a wired
 * page) from none, LM_XLATE_UNHASHED. pht_entry is checked, not kept.
 * LM_MEM_BAD_ARGUMENT, with nothing changed, unless the page lies in the
 * paged space, the entry is 0 or has an access permission, only known
 * bits, and a frame inside the store (a slot below LM_DEVICE_SLOTS for a
 * device entry), and pht_entry is as above.
 */
lm_mem_status_t lm_xlate_set(uint32_t page, lm_xlate_t entry,
    uint32_t pht_entry);

/*
 * A device handler. It reads the word at `vaddr` into *word
 * (LM_DEVICE_READ) or writes *word there (LM_DEVICE_WRITE), and returns
 * false to refuse the access (LM_MEM_DEVICE_ERROR, or LM_MEM_ABSENT with
 * the report naming the frame when the handler's last stopped physical
 * access met an absent frame). For a window, vaddr is
 * the window's 25-bit address even when the access named its 24-bit form;
 * for a device page, it is the address accessed. A handler reaches the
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
 * What a device's read does besides returning a word, as its installer
 * declares it. A typed write reads the destination before it decides to
 * write (design.md 4.5), so it reads only through a device whose reads
 * return a word and change nothing, such as the A-memory window's; at any
 * other device on its way it stops with LM_MEM_UNSUPPORTED before calling
 * it, as a device register's read may have side effects.
 */
typedef enum lm_device_reads {
	LM_DEVICE_READS_MAY_ACT, /* a read may have side effects; 0, the
	                          * default of an empty slot */
	LM_DEVICE_READS_PURE     /* a read only returns the word */
} lm_device_reads_t;

/*
 * Installs fn with ctx in `slot`, its reads as `reads` declares; a NULL
 * fn restores the default, which stops every access with
 * LM_MEM_NO_DEVICE, and keeps neither ctx nor reads. LM_MEM_BAD_ARGUMENT,
 * with nothing changed and the report's detail the slot, when slot is
 * not below LM_DEVICE_SLOTS or reads, whatever fn is, is not an
 * lm_device_reads_t.
 */
lm_mem_status_t lm_mem_set_device(uint32_t slot, lm_device_fn_t fn, void *ctx,
    lm_device_reads_t reads);

/*
 * The extra-PDL barrier a tested write calls (see above): fn(ctx, va, w)
 * for the word w just stored at va. It returns false when it stopped,
 * having recorded its own report; the write is then LM_MEM_BARRIER, the
 * word stored and the funnel's report naming va and w.
 */
typedef struct lm_mem_barrier {
	bool (*fn)(void *ctx, lm_vaddr_t va, lm_q_t word);
	void *ctx;
} lm_mem_barrier_t;

/*
 * The five funnel accesses (design.md 4.5). On a stop *out is unchanged
 * unless the function says otherwise.
 */

/* Raw read and write: the exact word. */
lm_mem_status_t lm_mem_read(lm_vaddr_t va, lm_q_t *out);
lm_mem_status_t lm_mem_write(lm_vaddr_t va, lm_q_t word);

/*
 * Raw write after the write test: runs the write test
 * (LM_KIND_GC_WRITE_TEST) on `word` as a typed write does, then writes
 * the exact word at va as lm_mem_write does. It is the raw write the
 * microcode follows with GC-WRITE-TEST, such as the special PDL's
 * (docs/microcode-notes/instruction-contract.md 15.2). The extra-PDL check runs
 * `barrier` after the write, as the typed write's does.
 */
lm_mem_status_t lm_mem_write_tested(lm_vaddr_t va, lm_q_t word,
    const lm_mem_barrier_t *barrier);

/*
 * The write test alone, storing nothing: whether `word`, stored at va,
 * needs the extra-PDL barrier (*check), decided as a tested write decides
 * it. Another outcome that is not a plain return stops as the write's
 * does; translating va may stop as a read of va does.
 */
lm_mem_status_t lm_mem_write_test(lm_vaddr_t va, lm_q_t word, bool *check);

/*
 * Typed read by access kind `kind` (see "Typed accesses" above): the word
 * the kind returns, after any forwarding, in *out, and, when `where` is
 * not NULL, its location in *where: the address the word was read from,
 * which after a forward is the last forward's address, not va (the
 * microcode's VMA; docs/microcode-notes/instruction-contract.md 12.2). A stop
 * leaves both unchanged. A write-test kind, or a kind that is not one, is
 * LM_MEM_BAD_ARGUMENT.
 */
lm_mem_status_t lm_mem_read_typed(lm_vaddr_t va, lm_access_kind_t kind,
    lm_q_t *out, lm_vaddr_t *where);

/*
 * Typed write: follows the destination as a typed read by `kind` does
 * (LM_KIND_TRANSPORT_WRITE for a plain store), runs the write test on
 * `word`, and writes it with the destination's CDR code where the
 * destination led. A device on the way whose reads are not declared
 * LM_DEVICE_READS_PURE is LM_MEM_UNSUPPORTED, before the device is
 * called: reading it could have side effects the contract does not
 * define (an empty slot is LM_MEM_NO_DEVICE). A write-test kind, or a
 * kind that is not one, is LM_MEM_BAD_ARGUMENT. The order of
 * the checks (destination, write test, write permission) decides which
 * stop is reported when several apply; it is the funnel's, provisional
 * until the lockstep differential (design.md 13.1) compares it.
 */
lm_mem_status_t lm_mem_write_typed(lm_vaddr_t va, lm_access_kind_t kind,
    lm_q_t word, const lm_mem_barrier_t *barrier);

/*
 * Code fetch: the 16-bit halfword at `pc` of the FEF at `fef`, when pc is
 * below limit_pc (fef.json instruction_fetch). The caller derives limit_pc
 * from the FEF; LM_MEM_CODE_BOUND otherwise. lm_run's fetch before a
 * boundary passes UINT32_MAX, as the CADR's fetch checks no bound
 * (lm/interp.h, lm_run).
 */
lm_mem_status_t lm_mem_fetch_code(lm_vaddr_t fef, uint32_t pc,
    uint32_t limit_pc, uint16_t *out);

/*
 * The running-word guard (docs/state-contract.md 1.1, M-INST-BUFFER). The
 * CADR runs a word's second halfword from the word it fetched for the
 * first, so a store into that word by the first halfword's instruction
 * would run the old halfword there and the new one here. With `on`, the
 * physical word the last successful code fetch read is guarded: every
 * store into it, by any access and any virtual alias, stops with
 * LM_MEM_RUNNING_WORD before writing. With `on` false, or when the last
 * fetch read no store word, nothing is guarded. The interpreter arms it
 * for an instruction in a word's first halfword, right after its fetch,
 * and disarms it when the instruction ends; lm_mem_init and lm_mem_init_partial
 * disarm it.
 */
void lm_mem_guard_fetched_word(bool on);

/*
 * A read that changes nothing (docs/microcode-notes/instruction-contract.md):
 * the word at paged address va, through its xlate entry or, on a miss, the entry the
 * resident-page fill would make, with no fill, no report and no device
 * call. A page the fill leaves to the pager is LM_MEM_PAGE_FAULT, an
 * entry whose map status halts the reload LM_MEM_HALT, a broken
 * table LM_MEM_BAD_TABLE, a frame outside the store LM_MEM_BAD_PADDR, an
 * absent frame LM_MEM_ABSENT, a device page or window LM_MEM_UNSUPPORTED,
 * the gap LM_MEM_GAP and an address past the pointer field
 * LM_MEM_BAD_VADDR; on all of them *out is unchanged. For the lockstep
 * record and reports only: nothing that executes guest code uses it.
 */
lm_mem_status_t lm_mem_peek(lm_vaddr_t va, lm_q_t *out);

/* Physical read and write, by store index. */
lm_mem_status_t lm_mem_read_phys(lm_paddr_t pa, lm_q_t *out);
lm_mem_status_t lm_mem_write_phys(lm_paddr_t pa, lm_q_t word);

/*
 * The pager (docs/microcode-notes/pager-contract.md section 3). Without one
 * installed, a miss the resident-page fill cannot fill stops LM_MEM_PAGE_FAULT
 * and a write to a page mapped read-only LM_MEM_WRITE_FAULT, as above. With
 * one, either result calls `fault` and the translation of the word is repeated,
 * as the CADR restarts the memory cycle: at most LM_MEM_PAGER_CALLS calls for
 * one word, and a further fault is LM_MEM_BAD_TABLE. `fault` returns LM_MEM_OK
 * when it changed the tables (*written set when it wrote the word itself and
 * the write is complete, which happens only for a read-only fault), or a stop
 * it has recorded through lm_mem_stop_pager() or a nested access recorded. A
 * typed access that needs the map meta bit of a page the fill cannot fill calls
 * `map_bits` instead, which gives the page's xlate flags (LM_XLATE_OLDSPACE,
 * LM_XLATE_EXTRA_PDL) and changes no table. While either runs, a fault of a
 * nested access stops as without a pager, so the pager is never reentered.
 * lm_mem_init and lm_mem_init_partial remove the pager.
 */
#define LM_MEM_PAGER_CALLS 2u

typedef struct lm_mem_fault {
	uint32_t   page;      /* the virtual page */
	lm_vaddr_t vaddr;     /* the address accessed */
	bool       write;     /* a write access (else a read or code fetch) */
	bool       read_only; /* LM_MEM_WRITE_FAULT, else LM_MEM_PAGE_FAULT */
	lm_paddr_t paddr;     /* read_only: the store index of the word */
	lm_q_t     word;      /* read_only: the word to be written there */
} lm_mem_fault_t;

typedef struct lm_mem_pager {
	lm_mem_status_t (*fault)(void *ctx, const lm_mem_fault_t *f,
	    bool *written);
	lm_mem_status_t (*map_bits)(void *ctx, uint32_t page, uint32_t *flags);
	void *ctx;
} lm_mem_pager_t;

/* Installs `pager` (copied); NULL removes it. */
void lm_mem_set_pager(const lm_mem_pager_t *pager);

/*
 * Records a stop of the pager as the last stopped access (access
 * LM_MEM_PAGER) and returns `status`.
 */
lm_mem_status_t lm_mem_stop_pager(lm_mem_status_t status, uint32_t address,
    uint32_t page, const char *name);

/* The declared page hash table (lm_mem_set_page_table), for the pager. */
typedef struct lm_mem_page_table {
	lm_paddr_t first;  /* store index of word 0 */
	uint32_t   words;  /* A-PHT-INDEX-LIMIT; 0: no table */
	uint32_t   mask;   /* A-PHT-INDEX-MASK */
	uint32_t   wired;  /* wired size, in pages */
} lm_mem_page_table_t;

lm_mem_page_table_t lm_mem_page_table(void);

#endif
