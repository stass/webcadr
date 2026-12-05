/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The memory side of the CADR as T0 holds it (docs/machine-contract.md
 * section 8, 10.4-10.5): the map, the memory cycle, physical memory, the
 * bus access with its routing to the devices, the diagnostic interface,
 * the bus interface's registers (device contract 3) and the device slots
 * with their resets and interrupt funnel. The step reaches all of it through the one callback of
 * lm/cadr_bus.h, which lm_cadr_memory_bus() binds.
 *
 * Data flow. A READ or WRITE request starts a cycle at VMA: the map turns
 * VMA into a page and a permission, the page-fault flag records the
 * outcome, and a granted cycle reaches the A-memory alias, the TV page or
 * the bus access (lm_cadr_memory_read(), lm_cadr_memory_write()). A read
 * answers with its word; the step puts it in flight (8.4). The bus access
 * is the only path from a guest address to host memory: it reads and
 * writes physical memory through lm_cadr_physical_read() and
 * lm_cadr_physical_write(), answers nonexistent and unclaimed addresses
 * and the bus interface's range itself, stops FAULT at an absent frame,
 * and hands every other device address to the device attached to its
 * range. A disk transfer reaches physical memory through the same read
 * and write and never through the bus access.
 *
 * Bounds. Physical memory is storage the host allocates and hands to
 * lm_cadr_memory_init() with its configured frame count; every read and
 * write compares its address with that count before indexing. Physical
 * addresses are reduced to 22 bits at every entry, map indexes are fields
 * exactly as wide as the maps, and the A-memory alias goes through the
 * masked accessor of lm/cadr.h.
 *
 * Stops. An address T0 does not model (8.12) is decided before anything
 * changes: the request answers LM_CADR_BUS_UNIMPLEMENTED with the access
 * named, and the machine, physical memory, the bus interface's registers
 * and every device are as they were, apart from the page-fault flag,
 * which steps 1 to 3 of 8.3 have written.
 */

#ifndef LM_CADR_MEMORY_H
#define LM_CADR_MEMORY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/cadr.h"
#include "lm/cadr_bus.h"

/* Words in a page and in a frame of physical memory (8.2). */
#define LM_CADR_PAGE_WORDS 256u

/*
 * The largest configured memory, in frames: every page below Xbus I/O
 * (docs/state-contract.md 3.6; cadr.dl bus_address_space xbus_io).
 */
#define LM_CADR_FRAMES_MAX (LM_CADR_ADDR_XBUS_IO_FIRST / LM_CADR_PAGE_WORDS)

/* A cycle's or a bus access's physical address: 22 bits (map physical_address). */
#define LM_CADR_PHYSICAL_MASK LM_CADR_INDEX_MASK(LM_CADR_PHYSICAL_MEMORY_INDEX_BITS)

/* Bits of the bus interface's error status the bus access sets (device contract 3). */
#define LM_CADR_ERROR_XBUS_NXM (UINT32_C(1) << 0)
#define LM_CADR_ERROR_UNIBUS_NXM (UINT32_C(1) << 3)

/* The interrupt-status bits whose OR is the interrupt request (10.4). */
#define LM_CADR_INTERRUPT_XBUS (UINT32_C(1) << 14)
#define LM_CADR_INTERRUPT_UNIBUS (UINT32_C(1) << 15)

/* The direction of a device access. */
typedef enum lm_cadr_cycle {
	LM_CADR_CYCLE_READ,
	LM_CADR_CYCLE_WRITE
} lm_cadr_cycle_t;

/*
 * Physical memory: frames * 256 words of host storage. The words pointer
 * and the frame count are set by lm_cadr_memory_init(), which checks one
 * against the other, and are read-only after it: every bound below rests
 * on them.
 *
 * A frame below the count is present or absent. A frame is present unless
 * a load of a partial image left it absent (docs/state-contract.md 3.6):
 * an absent frame has no contents, its words hold 0, and every read and
 * write of it is refused, so whoever reaches it, the bus access or a disk
 * transfer, stops FAULT. A zeroed structure has every frame present.
 * lm_cadr_physical_write() and lm_cadr_physical_reset_frame() are the
 * only writers of a word.
 */
typedef struct lm_cadr_physical {
	uint32_t *words;
	uint32_t frames;
	uint8_t absent[LM_CADR_FRAMES_MAX / 8u]; /* bit f % 8 of byte f / 8: frame f is absent */
} lm_cadr_physical_t;

_Static_assert(LM_CADR_FRAMES_MAX % 8u == 0, "the absent set has a bit for every frame");

/* What an address of physical memory is, for a read or a write of its word. */
typedef enum lm_cadr_physical_result {
	LM_CADR_PHYSICAL_OK,          /* in a present frame: the word was read or written */
	LM_CADR_PHYSICAL_NONEXISTENT, /* at or above the configured memory: nothing done */
	LM_CADR_PHYSICAL_ABSENT       /* in an absent frame: nothing done; the access stops FAULT */
} lm_cadr_physical_result_t;

/* Reads the word at a 22-bit physical address into *word; *word is unset unless OK. */
lm_cadr_physical_result_t lm_cadr_physical_read(const lm_cadr_physical_t *memory, uint32_t address,
                                                uint32_t *word);

/* Writes word at a 22-bit physical address; nothing changes unless OK. */
lm_cadr_physical_result_t lm_cadr_physical_write(lm_cadr_physical_t *memory, uint32_t address, uint32_t word);

/*
 * What every word of the page holding a 22-bit physical address is: a
 * read or write of any of them answers this.
 */
lm_cadr_physical_result_t lm_cadr_physical_page(const lm_cadr_physical_t *memory, uint32_t address);

/*
 * For a load: frame's words become 0 and the frame present or absent.
 * Does nothing for a frame at or above the configured memory.
 */
void lm_cadr_physical_reset_frame(lm_cadr_physical_t *memory, uint32_t frame, bool present);

/*
 * The devices of profiles/100/strata/devices.dl a host attaches, by the
 * cadr.dl address ranges each one names (8.7). The Chaosnet interface's
 * registers lie inside the Unibus range iob (device contract 1); its slot
 * answers them and the I/O board's the rest of the range. The bus
 * interface (Unibus 766040-766136) is not a slot: the memory side holds
 * its registers and answers its range itself.
 */
typedef enum lm_cadr_device {
	LM_CADR_DEVICE_TV,    /* Xbus TV memory and control registers */
	LM_CADR_DEVICE_DISK,  /* Xbus disk controller */
	LM_CADR_DEVICE_IOB,   /* Unibus 764000-764176 apart from the Chaosnet interface's */
	LM_CADR_DEVICE_CHAOS, /* Unibus 764140-764156: the Chaosnet interface */
	LM_CADR_DEVICE_COUNT
} lm_cadr_device_t;

/*
 * The Chaosnet interface's registers (device contract 1, 9.1; devices.dl
 * chaosnet registers 764140-764154, and 764156, which usim also decodes).
 * cadr.dl has no address range of their own; they lie inside iob.
 */
#define LM_CADR_UNIBUS_CHAOS_FIRST 0764140u
#define LM_CADR_UNIBUS_CHAOS_LAST 0764156u

typedef enum lm_cadr_device_result {
	LM_CADR_DEVICE_OK,
	/*
	 * An address in the device's range it does not decode: the bus
	 * answers as for an unclaimed address (read 0, write dropped, the
	 * bus's NXM bit set), so the bus access is the one writer of the NXM
	 * bits.
	 */
	LM_CADR_DEVICE_UNDECODED,
	LM_CADR_DEVICE_UNIMPLEMENTED, /* an access the model does not model (8.12) */
	LM_CADR_DEVICE_FAULT          /* a host failure inside the device */
} lm_cadr_device_result_t;

/*
 * One device access. address is the Xbus physical address for an Xbus
 * device and the Unibus byte address for a Unibus device. For a write,
 * *value holds the data (Unibus: bits 15-0, the rest 0); for a read it
 * holds 0 and the device sets it (the bus keeps bits 15-0 of a Unibus
 * register). A device decides every stop before any change: on
 * UNDECODED or UNIMPLEMENTED it has changed nothing. On FAULT the machine
 * is no longer whole (engine 10) and what the device did before the
 * failure stays done. *access arrives naming this access, its physical
 * address and direction, with detail 0, and is used only on a stop. The
 * device sets access->detail where the device contract names one: the
 * disk controller's command word, or the block a FAULT names. A FAULT at
 * a partial image's absent frame names that frame instead: the device
 * sets the address and direction to those of its own access to the
 * frame (docs/state-contract.md 3.6).
 */
typedef lm_cadr_device_result_t (*lm_cadr_device_fn_t)(void *context, uint32_t address,
                                                        lm_cadr_cycle_t kind, uint32_t *value,
                                                        lm_cadr_access_t *access);

/* The two resets a device sees (device contract 5; 10.5). */
typedef enum lm_cadr_reset {
	LM_CADR_RESET_POWER_ON, /* every register takes its power-on value */
	LM_CADR_RESET_BUS       /* the bus reset: the device's own effect, often none */
} lm_cadr_reset_t;

typedef void (*lm_cadr_device_reset_fn_t)(void *context, lm_cadr_reset_t kind);

/*
 * A device's held Unibus request (device contract 4): true, with *vector
 * set, while the device holds one. The device derives it from its own
 * registers, so the funnel keeps no copy that could disagree with them.
 */
typedef bool (*lm_cadr_device_request_fn_t)(const void *context, uint32_t *vector);

/*
 * A device's Xbus request (device contract 4): true while the device
 * requests on the Xbus, a level it derives from its own registers. The
 * bus interface ORs every slot's level into interrupt-status bit 14 where
 * the bit is read, so no copy of the line exists to go stale.
 */
typedef bool (*lm_cadr_device_xbus_fn_t)(const void *context);

typedef struct lm_cadr_device_slot {
	lm_cadr_device_fn_t access;
	lm_cadr_device_reset_fn_t reset;
	lm_cadr_device_request_fn_t request; /* NULL: the device holds no request */
	lm_cadr_device_xbus_fn_t xbus;       /* NULL: the device never requests on the Xbus */
	void *context;
} lm_cadr_device_slot_t;

/*
 * The bus interface's registers, the BUSI block of the device record
 * (device contract 2, 3). Bits 1 and 14 of the interrupt status are not
 * stored: a read sets bit 1 and derives bit 14, the Xbus line, from the
 * devices (lm_cadr_interrupt_status). Who changes what:
 *
 * - bit 15 and the vector in bits 9-2: the funnel sets them, the guest's
 *   write of 766042 sets or clears them, power-on clears them;
 * - bits 0 and 10-13: the guest's write of 766040, power-on;
 * - the error status: the bus access sets its NXM bits, the guest's write
 *   of 766044, the bus reset and power-on clear it.
 */
typedef struct lm_cadr_busi {
	uint32_t interrupt_status; /* mask 137775 */
	uint32_t error_status;     /* mask 11 */
} lm_cadr_busi_t;

/*
 * The H19 measurement (engine 4.5): how often each bus address outside
 * main memory was reached, by direction, stops included. Slot i counts
 * physical address LM_CADR_ADDR_XBUS_IO_FIRST + i, so every 22-bit address
 * at or above Xbus I/O has a slot. Not machine state: no step reads it.
 */
#define LM_CADR_BUS_HISTOGRAM_SLOTS (LM_CADR_ADDR_UNIBUS_LAST + 1u - LM_CADR_ADDR_XBUS_IO_FIRST)

typedef struct lm_cadr_bus_count {
	uint64_t reads;
	uint64_t writes;
} lm_cadr_bus_count_t;

typedef struct lm_cadr_bus_histogram {
	lm_cadr_bus_count_t slot[LM_CADR_BUS_HISTOGRAM_SLOTS];
} lm_cadr_bus_histogram_t;

/*
 * The memory side: physical memory, the bus interface's registers, which
 * the bus access, the resets, the interrupt funnel and the bus interface
 * reach, the device attached to each range, and the H19 histogram the
 * host may set (NULL: not measured). No field points into the structure
 * itself, but attached devices and the bus binding name the structure
 * they were given, so it must stay where it is while it runs.
 *
 * work counts the host work units the attached devices have done inside
 * bus accesses: one for each block a disk transfer moves or compares
 * (device contract 6.10). The bus binding names it, so the run loop
 * charges each step what the step added (engine 9.3). It only grows; no
 * reset changes it and it is not machine state.
 */
typedef struct lm_cadr_memory {
	lm_cadr_physical_t physical;
	lm_cadr_busi_t busi;
	lm_cadr_device_slot_t devices[LM_CADR_DEVICE_COUNT];
	lm_cadr_bus_histogram_t *histogram;
	uint64_t work;
} lm_cadr_memory_t;

/*
 * Powers on memory over words, the host's storage for frames frames, and
 * zeroes it. The bus interface's registers take their power-on values;
 * every device slot is the placeholder, which answers
 * LM_CADR_DEVICE_UNIMPLEMENTED at each access. No histogram is set.
 * Returns false, with nothing changed, when words is NULL, frames is 0 or
 * above LM_CADR_FRAMES_MAX, or count is below frames * 256.
 */
bool lm_cadr_memory_init(lm_cadr_memory_t *memory, uint32_t *words, size_t count, uint32_t frames);

/*
 * Attaches a device model to its ranges, with the reset entry the resets
 * call; for a device that holds its Unibus request, the request entry
 * the funnel asks (NULL for one that raises its interrupts at the event
 * only); and for an Xbus device that can request, its level entry (NULL
 * for every other). False for an unknown device or a null access or
 * reset entry.
 */
bool lm_cadr_memory_attach(lm_cadr_memory_t *memory, lm_cadr_device_t device,
                           lm_cadr_device_fn_t access, lm_cadr_device_reset_fn_t reset,
                           lm_cadr_device_request_fn_t request, lm_cadr_device_xbus_fn_t xbus,
                           void *context);

/*
 * Resets the bus interface and then calls every slot's reset entry with
 * kind, in slot order: the devices' power-on, or the bus reset of 10.5,
 * which the BUS_RESET request makes. Neither reaches physical memory or
 * the processor.
 */
void lm_cadr_memory_reset(lm_cadr_memory_t *memory, lm_cadr_reset_t kind);

/*
 * The interrupt status as 766040 reads it (device contract 3, 4): the
 * stored register with bit 1 set and bit 14 the Xbus line, the OR of
 * every attached slot's xbus entry. The processor's interrupt request
 * (10.4) is bits 14 and 15 of this value.
 */
uint32_t lm_cadr_interrupt_status(const lm_cadr_memory_t *memory);

/*
 * The Unibus interrupt funnel (device contract 4; 10.4): the one way a
 * device changes interrupt-status bit 15. Bit 14 is never stored: each
 * Xbus device's level entry gives its part. raise_unibus offers a
 * Unibus interrupt with vector: with interrupt-status bit 10 set it is
 * accepted, bits 9-2 take the vector's bits 9-2 and bit 15 is set,
 * replacing any vector pending, and the result is true; with bit 10 clear
 * nothing changes and the result is false. Bit 15 is cleared only by the
 * guest's write of 766042 and by power-on.
 *
 * present offers the request device holds, if its request entry reports
 * one, and only while bit 15 is clear, so it never replaces a pending
 * vector (device contract 4, 9.5); accepted as raise_unibus accepts. The
 * device calls it at its own events; the bus interface calls it for every
 * slot, in slot order, after each guest write of 766040 or 766042, so a
 * request refused earlier is presented again without the device
 * remembering the refusal.
 */
bool lm_cadr_interrupt_raise_unibus(lm_cadr_memory_t *memory, uint32_t vector);
void lm_cadr_interrupt_present(lm_cadr_memory_t *memory, lm_cadr_device_t device);

/* The step's interface to memory (lm/cadr_bus.h); memory must outlive it. */
lm_cadr_bus_t lm_cadr_memory_bus(lm_cadr_memory_t *memory);

/*
 * The bus access (8.7, 8.8) at the low 22 bits of physical, with no cycle
 * and no map. A read sets *value; a write sends value. m is the machine
 * whose diagnostic interface answers 766000-766036. On a result other
 * than OK, *access names the access (8.12).
 */
lm_cadr_bus_result_t lm_cadr_memory_read(lm_cadr_t *m, lm_cadr_memory_t *memory, uint32_t physical,
                                         uint32_t *value, lm_cadr_access_t *access);
lm_cadr_bus_result_t lm_cadr_memory_write(lm_cadr_t *m, lm_cadr_memory_t *memory,
                                          uint32_t physical, uint32_t value,
                                          lm_cadr_access_t *access);

/* The map at the low 24 bits of an address (8.2). */
typedef struct lm_cadr_map_entry {
	uint32_t l1; /* 5 bits */
	uint32_t l2; /* 24 bits */
} lm_cadr_map_entry_t;

lm_cadr_map_entry_t lm_cadr_map_lookup(lm_cadr_t *m, uint32_t address);

#endif
