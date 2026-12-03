/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The disk layer, the controller transfer and %DISK-OP
 * (docs/device-contract.md section 2; lm/devices.h). Numbers octal unless
 * marked decimal. Every guest-supplied disk address, CCW and physical
 * address is checked against the geometry and the store before use.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../core/interp_internal.h"
#include "lm/devices.h"
#include "lm/interp_layout.h"
#include "lm/pager.h"

/*
 * A block's slot: SLOT_BASE for the base image's block, SLOT_ABSENT for a
 * block a partial disk does not hold, else 1 + its overlay index.
 */
#define SLOT_BASE   0u
#define SLOT_ABSENT UINT32_MAX

/* Command bits 0-3 (2.3). */
#define CMD_OP_MASK 017u
#define CMD_READ    0u
#define CMD_COMPARE 010u
#define CMD_WRITE   011u

/* Disk address fields (2.3): sector, head, cylinder, unit. */
#define DA_SECTOR(a)   ((a) & 0377u)
#define DA_HEAD(a)     (((a) >> 8) & 0377u)
#define DA_CYLINDER(a) (((a) >> 16) & 07777u)
#define DA_UNIT(a)     (((a) >> 28) & 7u)

/* A CCW (2.3): the page's physical address and the chain bit. */
#define CCW_PAGE  077777400u
#define CCW_CHAIN 1u

/* A list longer than this many CCWs stops (2.4): the offset is 16 bits. */
#define MAX_CCWS 0200000u

/* Result status (2.4): ready, interrupt request, read-compare difference. */
#define STATUS_DONE 011u
#define STATUS_COMPARE_DIFFERENCE (1u << 22)

/* %DISK-OP's completion word (2.5 step 6). */
#define DONE_WORD 037777700000u

_Static_assert(LM_DISK_BLOCK_WORDS == LM_PAGE_SIZE,
    "a disk block holds one page");

static struct disk {
	bool attached;
	uint32_t heads;
	uint32_t blocks_per_track;
	uint32_t blocks_per_cylinder;
	uint32_t cylinders;
	uint32_t blocks;
	const lm_disk_t *base;
	uint32_t *slots;
	uint8_t (*overlay)[LM_DISK_BLOCK_BYTES];
	uint32_t capacity;
	uint32_t used;
	uint64_t write_generation;
} disk;

static void
copy_block(uint8_t *dst, const uint8_t *src)
{
	for (size_t i = 0; i < LM_DISK_BLOCK_BYTES; i++)
		dst[i] = src[i];
}

/* --- The layer -------------------------------------------------------------- */

bool
lm_disk_attach(const lm_disk_config_t *c)
{
	const lm_disk_label_t *l = c->label;
	const lm_pager_disk_t *page = lm_pager_partition();

	lm_disk_detach();
	if (l == NULL || c->slots == NULL ||
	    (c->capacity > 0 && c->overlay == NULL) ||
	    l->heads == 0 || l->blocks_per_track == 0 || l->cylinders == 0 ||
	    l->cylinders > 010000u || l->heads > 0400u ||
	    l->blocks_per_track > 0400u ||
	    (uint64_t)l->heads * l->blocks_per_track != l->blocks_per_cylinder ||
	    (uint64_t)l->cylinders * l->blocks_per_cylinder != l->blocks ||
	    l->blocks > LM_DISK_MAX_BLOCKS ||
	    (c->base != NULL && c->base->blocks > l->blocks) ||
	    (page != NULL && (uint64_t)page->offset + page->pages > l->blocks))
		return false;
	disk = (struct disk){
		.attached = true, .heads = l->heads,
		.blocks_per_track = l->blocks_per_track,
		.blocks_per_cylinder = l->blocks_per_cylinder,
		.cylinders = l->cylinders, .blocks = l->blocks, .base = c->base,
		.slots = c->slots, .overlay = c->overlay, .capacity = c->capacity,
		.write_generation = c->write_generation,
	};
	for (uint32_t b = 0; b < disk.blocks; b++)
		disk.slots[b] = c->partial ? SLOT_ABSENT : SLOT_BASE;
	return true;
}

void
lm_disk_detach(void)
{
	disk = (struct disk){0};
}

bool
lm_disk_attached(void)
{
	return disk.attached;
}

uint64_t
lm_disk_write_generation(void)
{
	return disk.write_generation;
}

const uint8_t *
lm_disk_find_overlay(uint32_t block)
{
	if (!disk.attached || block >= disk.blocks ||
	    disk.slots[block] == SLOT_BASE || disk.slots[block] == SLOT_ABSENT)
		return NULL;
	return disk.overlay[disk.slots[block] - 1u];
}

/* The overlay copy of block, made when it has none; NULL when full. */
static uint8_t *
overlay_block(uint32_t block)
{
	uint32_t s = disk.slots[block];

	if (s != SLOT_BASE && s != SLOT_ABSENT)
		return disk.overlay[s - 1u];
	if (disk.used == disk.capacity)
		return NULL;
	disk.slots[block] = ++disk.used;
	return disk.overlay[disk.used - 1u];
}

bool
lm_disk_record(uint32_t block, const uint8_t bytes[LM_DISK_BLOCK_BYTES])
{
	uint8_t *dst;

	if (!disk.attached || block >= disk.blocks ||
	    lm_disk_find_overlay(block) != NULL ||
	    (dst = overlay_block(block)) == NULL)
		return false;
	copy_block(dst, bytes);
	return true;
}

bool
lm_disk_read_block(uint32_t block, uint8_t bytes[LM_DISK_BLOCK_BYTES])
{
	const uint8_t *copy;

	if (!disk.attached || block >= disk.blocks ||
	    disk.slots[block] == SLOT_ABSENT)
		return false;
	if ((copy = lm_disk_find_overlay(block)) != NULL) {
		copy_block(bytes, copy);
		return true;
	}
	return disk.base != NULL && block < disk.base->blocks &&
	    disk.base->read(disk.base->ctx, block, 1, bytes) == 0;
}

bool
lm_disk_write_block(uint32_t block, const uint8_t bytes[LM_DISK_BLOCK_BYTES])
{
	uint8_t *dst;

	if (!disk.attached || block >= disk.blocks ||
	    disk.slots[block] == SLOT_ABSENT ||
	    (dst = overlay_block(block)) == NULL)
		return false;
	copy_block(dst, bytes);
	disk.write_generation++;
	return true;
}

/* --- The transfer (2.4) ----------------------------------------------------- */

static bool
fault(lm_t *vm, const insn_t *in, const char *what, uint32_t address)
{
	return lm_t0_stop_at(vm, in, LM_STOP_FAULT, what, NULL, address);
}

static bool
unimplemented(lm_t *vm, const insn_t *in, const char *what, uint32_t address)
{
	return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED, what, NULL, address);
}

/* The block's bytes, as last written or from the base image, into buf. */
static bool
read_block(lm_t *vm, const insn_t *in, uint32_t b,
    uint8_t buf[LM_DISK_BLOCK_BYTES])
{
	const uint8_t *copy = lm_disk_find_overlay(b);

	if (copy != NULL) {
		copy_block(buf, copy);
		return true;
	}
	if (disk.base == NULL || b >= disk.base->blocks ||
	    disk.base->read(disk.base->ctx, b, 1, buf) != 0)
		return fault(vm, in, "the disk's block store cannot read a block",
		    b);
	return true;
}

/* Moves one page between physical memory at pa and block b. */
static bool
move_page(lm_t *vm, const insn_t *in, uint32_t op, lm_paddr_t pa, uint32_t b,
    bool *differs)
{
	uint8_t buf[LM_DISK_BLOCK_BYTES];
	uint8_t *dst;
	lm_mem_status_t st;
	lm_q_t q;

	if (op != CMD_WRITE && !read_block(vm, in, b, buf))
		return false;
	for (uint32_t w = 0; w < LM_PAGE_SIZE; w++) {
		uint8_t *p = buf + 4u * w;
		uint32_t word = (uint32_t)p[0] | (uint32_t)p[1] << 8 |
		    (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;

		if (op == CMD_READ) {
			st = lm_mem_write_phys(pa + w, word);
		} else if ((st = lm_mem_read_phys(pa + w, &q)) == LM_MEM_OK) {
			if (op == CMD_COMPARE) {
				*differs = *differs || q != word;
			} else {
				p[0] = (uint8_t)q;
				p[1] = (uint8_t)(q >> 8);
				p[2] = (uint8_t)(q >> 16);
				p[3] = (uint8_t)(q >> 24);
			}
		}
		if (st != LM_MEM_OK)
			return lm_t0_mem_stop(vm, in, st,
			    "the disk transfer's physical access stopped");
	}
	if (op != CMD_WRITE)
		return true;
	if ((dst = overlay_block(b)) == NULL)
		return fault(vm, in, "the disk's write overlay is full", b);
	copy_block(dst, buf);
	disk.write_generation++;
	return true;
}

/* Checks 0-3 of 2.4: the command's operation and the start block. */
static bool
check_start(lm_t *vm, const insn_t *in, uint32_t c, uint32_t a, uint64_t *b0)
{
	uint32_t op = c & CMD_OP_MASK;

	if (!disk.attached)
		return fault(vm, in, "%DISK-OP needs a disk, and none is attached",
		    a);
	if (op != CMD_READ && op != CMD_COMPARE && op != CMD_WRITE)
		return unimplemented(vm, in, "a disk command other than read, "
		    "read-compare or write (device contract 2.3)", c);
	if (DA_UNIT(a) != 0)
		return unimplemented(vm, in, "a disk unit other than 0 (device "
		    "contract 2.4)", a);
	if (DA_CYLINDER(a) >= disk.cylinders || DA_HEAD(a) >= disk.heads ||
	    DA_SECTOR(a) >= disk.blocks_per_track)
		return unimplemented(vm, in, "a disk address outside the drive's "
		    "geometry: a seek error (device contract 2.4)", a);
	*b0 = ((uint64_t)DA_CYLINDER(a) * disk.heads + DA_HEAD(a)) *
	    disk.blocks_per_track + DA_SECTOR(a);
	return true;
}

/* Checks before CCW i (2.4) and its move. */
static bool
transfer_one(lm_t *vm, const insn_t *in, uint32_t op, uint64_t pa,
    uint64_t b, lm_q_t *ccw, bool *differs)
{
	uint64_t words = lm_mem_store_words();
	lm_mem_status_t st;

	if (pa >= words)
		return fault(vm, in, "a CCW lies outside the configured store",
		    (uint32_t)pa);
	if ((st = lm_mem_read_phys((lm_paddr_t)pa, ccw)) != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, st, "the disk transfer's CCW read "
		    "stopped");
	if ((uint64_t)(*ccw & CCW_PAGE) + LM_PAGE_SIZE > words)
		return fault(vm, in, "a CCW's page lies outside the configured "
		    "store", *ccw & CCW_PAGE);
	if (b >= disk.blocks)
		return unimplemented(vm, in, "a disk transfer runs past the "
		    "drive's last block (device contract 2.4)", (uint32_t)b);
	if (disk.slots[b] == SLOT_ABSENT)
		return fault(vm, in, "a disk transfer touches a block the partial "
		    "image does not hold", (uint32_t)b);
	lm_devices_charge(vm, 1);
	return move_page(vm, in, op, *ccw & CCW_PAGE, (uint32_t)b, differs);
}

bool
lm_disk_transfer(lm_t *vm, const insn_t *in, uint32_t c, uint32_t p,
    uint32_t a, lm_disk_result_t *out)
{
	uint32_t op = c & CMD_OP_MASK;
	uint64_t b0, last;
	lm_q_t ccw = 0;
	bool differs = false;
	uint32_t i = 0;

	if (!check_start(vm, in, c, a, &b0))
		return false;
	for (;; i++) {
		if (i == MAX_CCWS)
			return unimplemented(vm, in, "a CCW list longer than 177777 "
			    "CCWs (device contract 2.4)", p);
		if (!transfer_one(vm, in, op, (uint64_t)p + i, b0 + i, &ccw,
		    &differs))
			return false;
		if ((ccw & CCW_CHAIN) == 0)
			break;
	}
	last = b0 + i;
	*out = (lm_disk_result_t){
		.status = STATUS_DONE | (differs ? STATUS_COMPARE_DIFFERENCE : 0),
		.memory_address = (ccw & CCW_PAGE) + (LM_PAGE_SIZE - 1u),
		.final_address = (uint32_t)(last / disk.blocks_per_cylinder) << 16 |
		    (uint32_t)(last % disk.blocks_per_cylinder /
		    disk.blocks_per_track) << 8 |
		    (uint32_t)(last % disk.blocks_per_track),
		.ecc = 0,
	};
	return true;
}

/* --- %DISK-OP (2.5) --------------------------------------------------------- */

static bool
raw_read(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t *q)
{
	lm_mem_status_t st = lm_mem_read(va & LM_Q_POINTER_MASK, q);

	return st == LM_MEM_OK ||
	    lm_t0_mem_stop(vm, in, st, "a %DISK-OP read stopped");
}

static bool
raw_write(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t q)
{
	lm_mem_status_t st = lm_mem_write(va & LM_Q_POINTER_MASK, q);

	return st == LM_MEM_OK ||
	    lm_t0_mem_stop(vm, in, st, "a %DISK-OP write stopped");
}

/* Step 1: the request block's data origin, as GAHDR finds it (2.2). */
static bool
rqb_origin(lm_t *vm, const insn_t *in, lm_q_t rqb, lm_vaddr_t *origin)
{
	uint32_t type = lm_q_data_type(rqb), dims;
	lm_q_t header, length;
	lm_vaddr_t at;
	uint64_t o;

	if (type != LM_DTP_ARRAY_POINTER && type != LM_DTP_STACK_GROUP)
		return lm_t0_trap(vm, in, "ARGTYP", rqb);
	if (!lm_t0_read_typed(vm, in, lm_q_pointer(rqb),
	    LM_KIND_TRANSPORT_HEADER, vm->state.t, &header, &at))
		return false;
	if (lm_q_data_type(header) != LM_DTP_ARRAY_HEADER)
		return lm_t0_stop_at(vm, in, LM_STOP_HALT, "the %DISK-OP request "
		    "block's header is not an array header (ILLOP)", NULL, at);
	dims = LM_FIELD_GET(header, ARRAY_NUMBER_DIMENSIONS);
	o = (uint64_t)at + (dims == 0 ? 1u : dims);
	if (LM_FIELD_GET(header, ARRAY_LONG_LENGTH_FLAG) != 0) {
		/* The microcode reads the long length word, after the header. */
		if (!raw_read(vm, in, at + 1u, &length))
			return false;
		o++;
	}
	/* The request's 8 words must fit the 25-bit pointer. */
	if (o + 7u > LM_Q_POINTER_MASK)
		return lm_t0_stop_at(vm, in, LM_STOP_FAULT, "the %DISK-OP request "
		    "block runs past the address space", NULL, at);
	*origin = (lm_vaddr_t)o;
	return true;
}

/*
 * %DISK-OP, MISC 438 (2.5). A page fault on a request word stops for the
 * pager, which says whether resolving it needs a disk transfer.
 */
bool
lm_t0_op_disk_op(lm_t *vm, const insn_t *in)
{
	lm_q_t rqb, c, p, a, light;
	lm_vaddr_t o;
	lm_disk_result_t r;

	if (!nil_t_known(vm, in) || !lm_t0_pop(vm, in, &rqb) ||
	    !rqb_origin(vm, in, rqb, &o) ||
	    !raw_read(vm, in, o + 1u, &c) || !raw_read(vm, in, o + 2u, &p) ||
	    !raw_read(vm, in, o + 3u, &a) ||
	    !lm_disk_transfer(vm, in, c, p, a, &r) ||
	    !raw_read(vm, in, LM_AVAR_DISK_RUN_LIGHT, &light) ||
	    !raw_write(vm, in, lm_q_pointer(light), 0) ||
	    !raw_write(vm, in, o + 4u, r.status) ||
	    !raw_write(vm, in, o + 5u, r.memory_address) ||
	    !raw_write(vm, in, o + 6u, r.final_address) ||
	    !raw_write(vm, in, o + 7u, r.ecc) ||
	    !raw_write(vm, in, o, DONE_WORD))
		return false;
	vm->state.t = nil(vm);
	return lm_t0_deliver(vm, in);
}
