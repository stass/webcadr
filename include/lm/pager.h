/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The pager (docs/pager-contract.md; design.md 8.2): the page-fault path
 * the runtime runs in place of the microcode's. It edits the guest's page
 * hash table (the one declared to the funnel, lm_mem_page_table()), the
 * physical-page data (PHYSICAL-PAGE-DATA, one word per frame), the CCW
 * lists in the system communication area, the meters and the scan
 * pointers vm->state.findcore_scan and aging_scan, in the contract's
 * order.
 *
 * Every entry point returns LM_MEM_OK when it completed, or a stop the
 * funnel's report describes (lm_mem_report()): the contract's H stops are
 * LM_MEM_HALT, its U stops LM_MEM_UNIMPLEMENTED, each with access
 * LM_MEM_PAGER and the condition, prefixed by its row ("H5: ..."), in
 * the report's name; a stop of a nested access is that access's report.
 * WRITE-IN-READ-ONLY is LM_MEM_TRAP naming it. A state the runtime
 * itself guarantees and finds broken (a table that does not fit the
 * store) is LM_MEM_BAD_TABLE.
 *
 * Words are read and written as the contract says: the page hash table
 * physically, by its declared store index; every other table (PPD, CCW
 * lists, region tables, the CPU run light) raw through the funnel, at
 * its virtual address. Those tables lie in wired pages in a System 100
 * world; a fault of one of those accesses stops, as the funnel never
 * reenters the pager.
 *
 * The pager keeps no state between calls but the paging device that
 * lm_pager_attach() declares; like the funnel it is one per process.
 * That declaration is the one home of the paging partition: the
 * allocator, the disk layer's attach and lm_save read it through
 * lm_pager_partition().
 */

#ifndef LM_PAGER_H
#define LM_PAGER_H

#include <stdbool.h>
#include <stdint.h>

#include "lm/interp.h"
#include "lm/mem.h"

/*
 * A transfer of the pages a CCW list names (docs/device-contract.md 2.4,
 * `lm_disk_transfer`): controller command `command`, CCW list at
 * physical word `clp`, disk address `da` (cylinder, head and sector, as
 * the controller takes it). Returns LM_MEM_OK, or a stop it recorded
 * through lm_mem_stop_pager() or a nested access.
 */
typedef lm_mem_status_t (*lm_pager_transfer_fn_t)(lm_t *vm, uint32_t command,
    uint32_t clp, uint32_t da);

/*
 * The paging partition (A-DISK-OFFSET and A-DISK-MAXIMUM, from the disk
 * label or a state image's loader words; docs/pager-contract.md section
 * 19) and the transfer that reaches it. A size of 0 declares none.
 */
typedef struct lm_pager_disk {
	uint32_t offset;   /* the partition's first block */
	uint32_t pages;    /* its size in pages (one block each) */
	lm_pager_transfer_fn_t transfer;
} lm_pager_disk_t;

/*
 * The transfer of the disk primitive (S3.9, src/core/pager_disk.c), the
 * one the boot declares.
 */
lm_mem_status_t lm_pager_disk_transfer(lm_t *vm, uint32_t command,
    uint32_t clp, uint32_t da);

/*
 * Installs the pager for vm as the funnel's (lm_mem_set_pager), with the
 * paging partition `disk` (copied), or none (NULL, or a size of 0): then
 * a fault that needs a transfer stops LM_MEM_UNIMPLEMENTED, and so does
 * the creation of a region (docs/allocator-contract.md section 4). A
 * NULL transfer is lm_pager_disk_transfer. vm must stay where it is
 * while the pager is installed; lm_mem_init removes the funnel's hook
 * but not the partition, which lm_pager_detach() clears.
 */
void lm_pager_attach(lm_t *vm, const lm_pager_disk_t *disk);

/* Removes the pager from the funnel and forgets the paging partition. */
void lm_pager_detach(void);

/* The declared paging partition, or NULL when none is. */
const lm_pager_disk_t *lm_pager_partition(void);

/* The fault modifiers (docs/pager-contract.md section 3). */
#define LM_PAGER_FRESH      0x1u  /* M-DONT-SWAP-IN: fill, do not read */
#define LM_PAGER_SCAVENGING 0x2u  /* M-SCAVENGE-FLAG: victim selection */

/*
 * Sections 3 and 4: resolves the fault f (as the funnel reports it) with
 * the modifiers, and a read-only write as forced when `forced`. On
 * LM_MEM_OK the access is repeated, unless *written: the pager wrote the
 * word itself (a forced or inhibited read-only write).
 */
lm_mem_status_t lm_pager_fault(lm_t *vm, const lm_mem_fault_t *f,
    uint32_t modifiers, bool forced, bool *written);

/*
 * Section 13: the xlate flags (LM_XLATE_OLDSPACE, LM_XLATE_EXTRA_PDL) of
 * a paged page the resident fill cannot fill, from its region's bits.
 */
lm_mem_status_t lm_pager_meta_bits(lm_t *vm, uint32_t page, uint32_t *flags);

/*
 * The allocator's touch, lm_pager_touch (src/core/interp_internal.h;
 * docs/allocator-contract.md section 13), is a raw read of the page
 * whose fault runs with LM_PAGER_FRESH when it creates the page.
 */

/*
 * Section 18 and the device contract's section 10: whether resolving a
 * fault on va now would run a transfer (a swap-in's read, or the
 * write-back of the victims the scan would take), computed without
 * changing anything. A table it cannot read answers true.
 */
bool lm_pager_fault_needs_disk(lm_t *vm, lm_vaddr_t va);

/* Sections 6 and 7: finds a frame, evicting its page (%FINDCORE). */
lm_mem_status_t lm_pager_findcore(lm_t *vm, bool scavenging, uint32_t *frame);

/*
 * Section 12.5: evicts the page in `frame` (%DELETE-PHYSICAL-PAGE);
 * *done false when the frame holds no hashed page.
 */
lm_mem_status_t lm_pager_evict(lm_t *vm, uint32_t frame, bool *done);

/*
 * Section 12.1 (%PAGE-STATUS): *found false when the table lacks the
 * page of address word a; else *status the result fixnum's bits 0-24.
 */
lm_mem_status_t lm_pager_page_status(lm_t *vm, lm_q_t a, bool *found,
    uint32_t *status);

/*
 * The representation type of the page holding va (instruction contract
 * 19.13): PHT2's meta bits 16-17, %%REGION-REPRESENTATION-TYPE (LIST 0,
 * STRUCTURE 1). A page the table lacks is LM_MEM_BAD_TABLE: the caller
 * has just read va, so its page is known.
 */
lm_mem_status_t lm_pager_representation(lm_t *vm, lm_vaddr_t va,
    uint32_t *rep);

/*
 * Section 12.2: for the page of address word a, PHT1's swap status :=
 * bits 0-2 of `swap` unless swap is NULL, then PHT2's bits 14-23 := bits
 * 0-9 of `bits` unless bits is NULL; `forget` first clears the modified
 * bit and names page 177777 (the collector only). *found false, and
 * nothing written, when the table lacks the page.
 */
lm_mem_status_t lm_pager_change_status(lm_t *vm, lm_q_t a,
    const uint32_t *swap, const uint32_t *bits, bool forget, bool *found);

/* Section 12.4 (%CREATE-PHYSICAL-PAGE) of physical address word pa. */
lm_mem_status_t lm_pager_create_frame(lm_t *vm, lm_q_t pa);

/*
 * Section 12.7 (%PAGE-IN): makes page bits 0-15 of `vpage` known in
 * frame bits 0-24 of `frame`; *done false when the table holds it.
 */
lm_mem_status_t lm_pager_page_in(lm_t *vm, lm_q_t frame, lm_q_t vpage,
    bool *done);

#endif
