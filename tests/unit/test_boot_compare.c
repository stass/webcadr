/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The comparison `lm boot --compare` makes (docs/lockstep.md 5.5): a
 * machine booted from the synthetic disk of boot_disk.h against a
 * reference image of the same boot, under docs/boot-contract.md section
 * 8. The machine's own saved image is the entry the comparison holds
 * beside lm_t (tools/lm/checkpoint.h). The reference is the machine's own
 * image with one class of difference seeded: in the image for MACH,
 * A-memory and the disk, and in the store it is saved from for memory, so
 * that a seeded word lands in the frame and page the exclusions consult.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "lm/address_layout.h"
#include "lm/boot.h"
#include "lm/devices.h"
#include "lm/mem.h"
#include "lm/pager.h"
#include "lm/save.h"
#include "lm/state_image.h"
#include "lm/state_layout.h"
#include "../../tools/lm/checkpoint.h"
#include "../../tools/lm/state_records.h"
#include "boot_disk.h"
#include "lm_test.h"

#define CAPACITY 64u
#define MAX_SEEDS 8u

enum { X1, X2, X3, X4, X5, X6, X7, X8 };

static uint32_t slots[PACK_BLOCKS];
static uint8_t overlay[CAPACITY][LM_DISK_BLOCK_BYTES];
static lm_boot_info_t info;
static lm_t vm;
static lm_state_image_t described, ours, ref;
static lm_state_records_t our_records, ref_records;
static uint8_t our_bytes[1u << 21], ref_bytes[1u << 21];

/* Physical words the reference's store holds one more than the machine's. */
typedef struct store_seed {
	uint32_t count;
	lm_paddr_t pa[MAX_SEEDS];
} store_seed_t;

typedef void image_seed_t(lm_state_image_t *, lm_state_records_t *);

static bool
boot(void)
{
	lm_boot_config_t c = {
		.base = &boot_disk_base, .slots = slots, .slot_count = PACK_BLOCKS,
		.overlay = overlay, .capacity = CAPACITY, .frames = LM_BOOT_FRAMES,
		.deterministic = true,
	};

	boot_disk_build();
	return lm_boot(&vm, &c, &info);
}

/* Saves the machine into buf and reads it back into *image, *records. */
static bool
save_and_read(uint8_t *buf, size_t cap, lm_state_image_t *image,
    lm_state_records_t *records)
{
	lm_state_ident_t ident;
	lm_state_sink_t sink;
	size_t size;

	lm_state_records_free(records);
	*records = (lm_state_records_t){0};
	sink = lm_state_records_sink(records);
	return lm_save_ident(&vm, &boot_disk_base, &info, &ident) &&
	    lm_save_describe(&vm, &ident, &described) &&
	    lm_save_write(&described, buf, cap, &size) == LM_STATE_OK &&
	    lm_state_image_read(buf, size, image, &sink) == LM_STATE_OK;
}

/* Adds delta to each seeded word of the store. */
static void
bump_store(const store_seed_t *s, lm_q_t delta)
{
	for (uint32_t i = 0; s != NULL && i < s->count; i++) {
		lm_q_t q = 0;

		LM_CHECK(lm_mem_read_phys(s->pa[i], &q) == LM_MEM_OK);
		LM_CHECK(lm_mem_write_phys(s->pa[i], q + delta) == LM_MEM_OK);
	}
}

/*
 * Boots, saves the machine as ours, and compares it with a reference
 * saved from the store with `store` seeded, then edited by `image`.
 */
static lm_checkpoint_result_t
compare_seeded(const store_seed_t *store, image_seed_t *image)
{
	lm_checkpoint_result_t res = {0};

	LM_CHECK(boot());
	LM_CHECK(save_and_read(our_bytes, sizeof our_bytes, &ours,
	    &our_records));
	bump_store(store, 1u);
	LM_CHECK(save_and_read(ref_bytes, sizeof ref_bytes, &ref, &ref_records));
	bump_store(store, (lm_q_t)-1);
	if (image != NULL)
		image(&ref, &ref_records);
	lm_checkpoint_compare(&vm, &ours, &our_records, &ref, &ref_records,
	    &res);
	LM_CHECK(res.refused == NULL);
	return res;
}

static uint64_t
absorbed_total(const lm_checkpoint_result_t *r)
{
	uint64_t n = 0;

	for (unsigned i = 0; i < LM_EXCLUSIONS; i++)
		n += r->absorbed[i];
	return n;
}

/* Exactly one difference, nothing absorbed; the difference shown, or an
 * empty one when the check fails. */
static const lm_diff_t *
one_difference(const lm_checkpoint_result_t *r)
{
	static const lm_diff_t none = {.name = ""};

	LM_CHECK(r->differences == 1 && r->shown_count == 1 &&
	    absorbed_total(r) == 0);
	/* Callers test `where` before `name`, which MACH and disk set. */
	return r->shown_count == 0 ? &none : &r->shown[0];
}

/* No difference; `n` absorbed, all by exclusion x. */
static bool
absorbed_only(const lm_checkpoint_result_t *r, int x, uint64_t n)
{
	return r->differences == 0 && r->absorbed[x] == n &&
	    absorbed_total(r) == n;
}

/* The physical word of virtual address va, which must be resident. */
static lm_paddr_t
resident_pa(lm_vaddr_t va)
{
	uint32_t page = va >> LM_PAGE_BITS;
	lm_xlate_t x;

	if (page < lm_mem_page_table().wired)
		return va;
	x = lm_xlate_get(page);
	LM_CHECK((x & LM_XLATE_ACCESS_MASK) != 0 && (x & LM_XLATE_DEVICE) == 0);
	return (x & LM_XLATE_FRAME_MASK) << LM_PAGE_BITS |
	    (va & (LM_PAGE_SIZE - 1u));
}

static void seed_sp(lm_state_image_t *c, lm_state_records_t *r)
{ (void)r; c->mach.sp++; }
static void seed_bus_status(lm_state_image_t *c, lm_state_records_t *r)
{ (void)r; c->mach.bus_status ^= 1u; }
/* A bit the reader would refuse, set after the read: not the partial
 * bit, which would change which frames the image holds. */
static void seed_flags(lm_state_image_t *c, lm_state_records_t *r)
{ (void)r; c->mach.flags ^= UINT32_C(1) << 31; }
static void seed_visible(lm_state_image_t *c, lm_state_records_t *r)
{ (void)r; c->a_memory[040]++; }
/* The catch fields are lm_state_t's, compared, not X5's. */
static void seed_catch(lm_state_image_t *c, lm_state_records_t *r)
{ (void)r; c->a_memory[LM_AM_A_CATCH_COUNT]++; }
/* The paging partition is the pager's declaration, compared, not X5's. */
static void seed_partition(lm_state_image_t *c, lm_state_records_t *r)
{ (void)r; c->a_memory[LM_AM_A_DISK_MAXIMUM]++; }
static void seed_partition_offset(lm_state_image_t *c, lm_state_records_t *r)
{ (void)r; c->a_memory[LM_AM_A_DISK_OFFSET]++; }
/* A booted machine's device state is known, so its image holds DEVS. */
static void seed_devs(lm_state_image_t *c, lm_state_records_t *r)
{ (void)r; LM_CHECK(c->has_devices); c->devices.tv[5]++; }
static void seed_x1(lm_state_image_t *c, lm_state_records_t *r)
{ (void)r; c->a_memory[LM_STATE_X1_WORD] ^= LM_STATE_X1_MASK; }
static void seed_x2(lm_state_image_t *c, lm_state_records_t *r)
{ (void)r; c->a_memory[lm_state_x2_words[0]]++; }
static void seed_x5(lm_state_image_t *c, lm_state_records_t *r)
{ (void)r; c->a_memory[0300]++; }
static void seed_generation(lm_state_image_t *c, lm_state_records_t *r)
{ (void)r; c->write_generation++; }
static void seed_overlay(lm_state_image_t *c, lm_state_records_t *r)
{ (void)r; c->overlay[0] ^= 1u; }
static void seed_block_contents(lm_state_image_t *c, lm_state_records_t *r)
{ (void)c; r->bytes[0] ^= 1u; }
static void seed_block_set(lm_state_image_t *c, lm_state_records_t *r)
{ (void)c; r->blocks--; }

LM_TEST(boot_compare_agrees_with_the_boots_own_image)
{
	lm_checkpoint_result_t res = compare_seeded(NULL, NULL);

	LM_CHECK(res.differences == 0 && absorbed_total(&res) == 0);
}

LM_TEST(boot_compare_counts_a_difference_in_each_compared_class)
{
	lm_checkpoint_result_t res;
	const lm_diff_t *d;
	uint32_t last_taken;

	res = compare_seeded(NULL, seed_sp);
	d = one_difference(&res);
	LM_CHECK(d->where == LM_DIFF_MACH && strcmp(d->name, "sp") == 0);
	res = compare_seeded(NULL, seed_bus_status);
	d = one_difference(&res);
	LM_CHECK(d->where == LM_DIFF_MACH &&
	    strcmp(d->name, "bus_status") == 0);
	/* The MACH word taken from the saved image, not from lm_t. */
	res = compare_seeded(NULL, seed_flags);
	d = one_difference(&res);
	LM_CHECK(d->where == LM_DIFF_MACH && strcmp(d->name, "flags") == 0);
	res = compare_seeded(NULL, seed_visible);
	d = one_difference(&res);
	LM_CHECK(d->where == LM_DIFF_AMEM && d->address == 040);
	res = compare_seeded(NULL, seed_catch);
	d = one_difference(&res);
	LM_CHECK(d->where == LM_DIFF_AMEM && d->address == LM_AM_A_CATCH_COUNT &&
	    d->engine == vm.state.catch_count);
	res = compare_seeded(NULL, seed_partition);
	d = one_difference(&res);
	LM_CHECK(d->where == LM_DIFF_AMEM && d->address == LM_AM_A_DISK_MAXIMUM &&
	    lm_pager_partition() != NULL &&
	    d->engine == lm_pager_partition()->pages);
	res = compare_seeded(NULL, seed_partition_offset);
	d = one_difference(&res);
	LM_CHECK(d->where == LM_DIFF_AMEM && d->address == LM_AM_A_DISK_OFFSET &&
	    d->engine == lm_pager_partition()->offset);
	res = compare_seeded(NULL, seed_devs);
	d = one_difference(&res);
	LM_CHECK(d->where == LM_DIFF_DEVS && strcmp(d->name, "tv") == 0 &&
	    d->address == 5);
	/*
	 * Frame 1 around X3, the disk command lists among it (word 740 holds
	 * the last page-in's command), and the last frame the boot took.
	 */
	res = compare_seeded(&(store_seed_t){1, {LM_STATE_X3_FIRST - 1u}},
	    NULL);
	d = one_difference(&res);
	LM_CHECK(d->where == LM_DIFF_MEM &&
	    d->address == LM_STATE_X3_FIRST - 1u && d->ref == d->engine + 1u);
	res = compare_seeded(&(store_seed_t){3,
	    {LM_STATE_X3_LAST + 1u, 0740, 0777}}, NULL);
	LM_CHECK(res.differences == 3 && absorbed_total(&res) == 0);
	last_taken = ours.mach.findcore_scan - 1u;
	res = compare_seeded(&(store_seed_t){1,
	    {last_taken << LM_PAGE_BITS | 5u}}, NULL);
	d = one_difference(&res);
	LM_CHECK(d->where == LM_DIFF_MEM &&
	    d->address == (last_taken << LM_PAGE_BITS | 5u));
	res = compare_seeded(NULL, seed_generation);
	d = one_difference(&res);
	LM_CHECK(d->where == LM_DIFF_DISK &&
	    strcmp(d->name, "write generation") == 0);
	res = compare_seeded(NULL, seed_overlay);
	d = one_difference(&res);
	LM_CHECK(d->where == LM_DIFF_DISK && strcmp(d->name, "overlay") == 0);
	res = compare_seeded(NULL, seed_block_contents);
	d = one_difference(&res);
	LM_CHECK(d->where == LM_DIFF_DISK && strcmp(d->name, "block") == 0 &&
	    d->address == ref_records.block_numbers[0]);
	res = compare_seeded(NULL, seed_block_set);
	d = one_difference(&res);
	LM_CHECK(d->where == LM_DIFF_DISK &&
	    strcmp(d->name, "blocks recorded") == 0);
}

/*
 * X4 (stack groups not running) and X7 (budget, stop) have nothing to
 * absorb at boundary 1: a boot has one stack group and X7 is not
 * serialized.
 */
LM_TEST(boot_compare_absorbs_a_difference_in_each_excluded_class)
{
	lm_checkpoint_result_t res;
	uint32_t free_frame;
	lm_paddr_t above_sp;

	res = compare_seeded(NULL, seed_x1);
	LM_CHECK(absorbed_only(&res, X1, 1));
	res = compare_seeded(NULL, seed_x2);
	LM_CHECK(absorbed_only(&res, X2, 1));
	res = compare_seeded(&(store_seed_t){3,
	    {LM_STATE_X3_FIRST, 0446, LM_STATE_X3_LAST}}, NULL);
	LM_CHECK(absorbed_only(&res, X3, 3));
	res = compare_seeded(NULL, seed_x5);
	LM_CHECK(absorbed_only(&res, X5, 1));
	/* The first frame the boot did not take, and the last frame. */
	LM_CHECK(boot());
	free_frame = vm.state.findcore_scan;
	res = compare_seeded(&(store_seed_t){2,
	    {free_frame << LM_PAGE_BITS | 7u,
	    (LM_BOOT_FRAMES - 1u) << LM_PAGE_BITS}}, NULL);
	LM_CHECK(absorbed_only(&res, X6, 2));
	LM_CHECK(boot());
	LM_CHECK(((vm.state.sp + 1u) & (LM_PAGE_SIZE - 1u)) != 0);
	above_sp = resident_pa(vm.state.sp + 1u);
	res = compare_seeded(&(store_seed_t){1, {above_sp}}, NULL);
	LM_CHECK(absorbed_only(&res, X8, 1));
}
