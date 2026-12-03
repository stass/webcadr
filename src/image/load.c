/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * lm_load: a state image into a machine (lm/load.h, docs/lockstep.md 2).
 */

#include "lm/load.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/a_memory.h"
#include "lm/address_layout.h"
#include "lm/devices.h"
#include "lm/disk_layout.h"
#include "lm/interp_layout.h"
#include "lm/mem.h"
#include "lm/pager.h"
#include "lm/state_image.h"
#include "lm/state_layout.h"
#include "lm/wired.h"
#include "lm/word.h"

/*
 * M-AP, the current frame as a PDL-buffer index, is an M-memory word
 * (docs/state-contract.md 1.1), which the image records as the A-memory
 * word of the same number (lm/state_image.h). PDL-buffer indexes wrap at
 * the buffer's words (docs/reference.md, State and digest).
 */
_Static_assert(LM_M_MEM_AP < LM_M_MEMORY_WORDS, "M-AP is an M-memory word");
_Static_assert(LM_STATE_A_WORDS == LM_A_MEMORY_WORDS,
    "AMEM is the machine's A-memory");
_Static_assert(LM_A_MEM_V_PAGE_TABLE_AREA < LM_STATE_A_WORDS &&
    LM_A_MEM_PHT_INDEX_MASK < LM_STATE_A_WORDS &&
    LM_A_MEM_PHT_INDEX_LIMIT < LM_STATE_A_WORDS &&
    LM_A_MEM_QLPDLO < LM_STATE_A_WORDS && LM_A_MEM_QLPDLH < LM_STATE_A_WORDS &&
    LM_A_MEM_QLBNDO < LM_STATE_A_WORDS && LM_A_MEM_QLBNDH < LM_STATE_A_WORDS &&
    LM_A_MEM_V_CONSTANTS_AREA < LM_STATE_A_WORDS &&
    LM_A_MEM_V_NIL < LM_STATE_A_WORDS && LM_A_MEM_V_TRUE < LM_STATE_A_WORDS &&
    LM_A_MEM_LOCALP < LM_STATE_A_WORDS &&
    LM_A_MEM_LOWEST_DIRECT_VIRTUAL_ADDRESS < LM_STATE_A_WORDS,
    "the registers lm_load reads are in the image's A-memory");
_Static_assert(LM_BAND_SYSTEM_COMMUNICATION_ADDRESS % LM_PAGE_SIZE == 0 &&
    LM_SYS_COM_WIRED_SIZE < LM_PAGE_SIZE,
    "the wired size word is in the system communication area's first page");

/*
 * Refuses the image: an LM_STOP_FAULT report, with the funnel's if set,
 * and neither the A-memory window's device nor the device models left
 * holding vm.
 */
static void
detach(void)
{
	lm_a_memory_detach();
	lm_devices_detach();
	lm_disk_detach();
}

static bool
refuse(lm_t *vm, const char *what, uint32_t address, bool has_mem)
{
	detach();
	vm->state.stop = (lm_stop_t){
		.reason = LM_STOP_FAULT, .what = what, .address = address,
		.has_mem = has_mem,
	};
	if (has_mem)
		vm->state.stop.mem = *lm_mem_report();
	return false;
}

/*
 * Declares the image's page hash table and wired size to the funnel. The
 * table lies in wired memory, where a virtual address is the physical one,
 * so A-V-PAGE-TABLE-AREA is its store index; lm_mem_set_page_table bounds
 * the table and the wired size against the store and the paged space, and
 * checks that the mask selects whole entries. A mask past twice the limit
 * passes, and the first lookup stops LM_MEM_BAD_TABLE (lm/pht.h).
 */
static bool
declare_page_table(lm_t *vm, const lm_q_t *a)
{
	uint32_t first = lm_q_pointer(a[LM_A_MEM_V_PAGE_TABLE_AREA]);
	uint32_t mask = lm_q_pointer(a[LM_A_MEM_PHT_INDEX_MASK]);
	uint32_t limit = lm_q_pointer(a[LM_A_MEM_PHT_INDEX_LIMIT]);
	uint32_t wired_pages;
	lm_q_t q;

	if (limit == 0 || limit % LM_PHT_ENTRY_WORDS != 0)
		return refuse(vm, "A-PHT-INDEX-LIMIT is not a whole number of "
		    "page hash table entries", LM_A_MEM_PHT_INDEX_LIMIT, false);
	if (lm_mem_read_phys(LM_WIRED_SIZE_ADDRESS, &q) != LM_MEM_OK)
		return refuse(vm, "the wired size in the system communication "
		    "area cannot be read", 0, true);
	if (!lm_wired_pages(q, &wired_pages))
		return refuse(vm, "the wired size is not a whole number of pages "
		    "inside the paged space", lm_q_pointer(q), false);
	if (lm_mem_set_page_table(first, limit / LM_PHT_ENTRY_WORDS, mask,
	    wired_pages) != LM_MEM_OK)
		return refuse(vm, "the page hash table registers or the wired "
		    "size do not fit the store", 0, true);
	return true;
}

/*
 * The machine's A-memory: the image's words of the compared set
 * (lm_state_compared_a), the window set among them; every other index
 * stays zero, its state held elsewhere or not at all (lm/interp.h).
 */
static void
load_a_memory(lm_t *vm, const lm_q_t *a)
{
	for (size_t r = 0; r < LM_STATE_COMPARED_A_RANGES; r++)
		for (uint32_t i = lm_state_compared_a[r].first;
		    i <= lm_state_compared_a[r].last && i < LM_A_MEMORY_WORDS; i++)
			vm->a_memory[i] = a[i];
}

static void
load_state(lm_state_t *s, const lm_state_mach_t *m)
{
	*s = (lm_state_t){
		.icount = m->icount, .vtime = m->vtime, .next_tick = m->next_tick,
		.timer_due = m->timer_due, .events_delivered = m->events_delivered,
		.fef = m->fef, .pc = m->pc, .ap = m->ap, .ipmark = m->ipmark,
		.sp = m->sp, .sb = m->sb, .t = m->t,
		.trap_ap_level = m->trap_ap_level,
		.sb_request = (m->processor_flags &
		    LM_STATE_PROCESSOR_SB_REQUEST) != 0,
		.findcore_scan = m->findcore_scan, .aging_scan = m->aging_scan,
		.tv_clock_counter = m->tv_clock_counter,
		.stop = {.reason = LM_STOP_BUDGET},
	};
	for (size_t i = 0; i < LM_STATE_CONS_CACHE_WORDS; i++) {
		s->scons_cache[i] = m->scons_cache[i];
		s->lcons_cache[i] = m->lcons_cache[i];
	}
	for (size_t i = 0; i < LM_STATE_SCAV_WORDS; i++)
		s->scav[i] = m->scav[i];
}

_Static_assert(sizeof ((lm_state_t *)0)->scons_cache ==
    sizeof ((lm_state_mach_t *)0)->scons_cache &&
    sizeof ((lm_state_t *)0)->lcons_cache ==
    sizeof ((lm_state_mach_t *)0)->lcons_cache &&
    sizeof ((lm_state_t *)0)->scav == sizeof ((lm_state_mach_t *)0)->scav,
    "MACH's word groups are the state's");

/*
 * Whether A-LOCALP is the local block of the frame at ap: M-AP plus the
 * frame's local block origin, as PDL-buffer indexes (state contract 1.2,
 * A 433). The entry state is peeked, so a frame whose page is not
 * resident leaves it unknown and changes nothing.
 */
static bool
localp_derived(const lm_t *vm, const lm_q_t *a)
{
	lm_q_t entry;
	uint32_t offset = (a[LM_A_MEM_LOCALP] - a[LM_M_MEM_AP]) %
	    LM_PDL_BUFFER_WORDS;

	if (lm_mem_peek(vm->state.ap + (uint32_t)(int32_t)LM_LP_ENTRY_STATE,
	    &entry) != LM_MEM_OK)
		return false;
	return offset == LM_FIELD_GET(entry, LP_ENS_MACRO_LOCAL_BLOCK_ORIGIN);
}

bool
lm_load(lm_t *vm, const uint8_t *bytes, size_t size, lm_state_image_t *image)
{
	const lm_q_t *a = image->a_memory;
	lm_state_error_t e;

	detach();
	*vm = (lm_t){.state.stop = {.reason = LM_STOP_BUDGET}};
	if ((e = lm_state_image_read(bytes, size, image,
	    &lm_state_store_sink)) != LM_STATE_OK)
		return refuse(vm, lm_state_strerror(e), 0, e == LM_STATE_ESINK);
	if (lm_q_pointer(a[LM_A_MEM_LOWEST_DIRECT_VIRTUAL_ADDRESS]) !=
	    LM_PAGED_LIMIT)
		return refuse(vm, "A-LOWEST-DIRECT-VIRTUAL-ADDRESS is not the paged "
		    "space's end, LM_PAGED_LIMIT (design.md 4.3)",
		    LM_A_MEM_LOWEST_DIRECT_VIRTUAL_ADDRESS, false);
	if (!lm_chaos_a_memory_valid(a))
		return refuse(vm, "A-CHAOS-TRANSMIT-ABORTED is not 0 or "
		    "A-CHAOS-TRANSMIT-RETRY-COUNT neither 0 nor 3 (device "
		    "contract 13.8)", a[0260] != 0 ? 0260 : 0257, false);
	if (!declare_page_table(vm, a))
		return false;
	load_a_memory(vm, a);
	if (lm_a_memory_attach(vm) != LM_MEM_OK)
		return refuse(vm, "the A-memory window's device cannot be "
		    "installed", 0, true);
	if (lm_devices_attach(vm) != LM_MEM_OK)
		return refuse(vm, "the device models cannot be installed", 0,
		    true);
	lm_pager_attach(vm, NULL);
	load_state(&vm->state, &image->mach);
	vm->pdl_origin = a[LM_A_MEM_QLPDLO];
	vm->pdl_limit = a[LM_A_MEM_QLPDLH];
	vm->special_pdl_origin = a[LM_A_MEM_QLBNDO];
	vm->special_pdl_limit = a[LM_A_MEM_QLBNDH];
	vm->constants_origin = lm_q_pointer(a[LM_A_MEM_V_CONSTANTS_AREA]);
	vm->constants_known = vm->constants_origin != 0;
	vm->nil = a[LM_A_MEM_V_NIL];
	vm->nil_known = vm->nil != 0;
	vm->true_value = a[LM_A_MEM_V_TRUE];
	vm->true_known = vm->true_value != 0;
	/* lm_run's entry check, with no instruction run, bounds the PDLs. */
	if (lm_run(vm, 0) != LM_STOP_BUDGET) {
		detach();
		return false;
	}
	vm->localp_known = localp_derived(vm, a);
	return true;
}
