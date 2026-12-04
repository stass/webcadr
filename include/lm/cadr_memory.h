/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The memory side of the CADR as T0 holds it (docs/machine-contract.md
 * section 8, 10.4-10.5): the map, the memory cycle, physical memory, the
 * bus access with its routing to the devices, and the diagnostic
 * interface. The step reaches all of it through the one callback of
 * lm/cadr_bus.h, which lm_cadr_memory_bus() binds.
 *
 * Data flow. A READ or WRITE request starts a cycle at VMA: the map turns
 * VMA into a page and a permission, the page-fault flag records the
 * outcome, and a granted cycle reaches the A-memory alias, the TV page or
 * the bus access (lm_cadr_memory_read(), lm_cadr_memory_write()). A read
 * answers with its word; the step puts it in flight (8.4). The bus access
 * is the only path from a guest address to host memory: it reads and
 * writes physical memory through lm_cadr_physical_load() and
 * lm_cadr_physical_store(), answers nonexistent and unclaimed addresses
 * itself, and hands every device address to the device attached to its
 * range. A disk transfer reaches physical memory through the same load
 * and store and never through the bus access.
 *
 * Bounds. Physical memory is storage the host allocates and hands to
 * lm_cadr_memory_init() with its configured frame count; every load and
 * store compares its address with that count before indexing. Physical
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
 * (docs/state-contract.md 3.6; cadr.json bus_address_space xbus_io).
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
 * on them. Only lm_cadr_physical_store() writes a word.
 */
typedef struct lm_cadr_physical {
	uint32_t *words;
	uint32_t frames;
} lm_cadr_physical_t;

/*
 * The word at a 22-bit physical address, or false, with *word unset, when
 * the address is at or above the configured memory.
 */
bool lm_cadr_physical_load(const lm_cadr_physical_t *memory, uint32_t address, uint32_t *word);

/*
 * The one writer of physical memory: stores word at a 22-bit physical
 * address, or returns false, with nothing changed, when the address is at
 * or above the configured memory.
 */
bool lm_cadr_physical_store(lm_cadr_physical_t *memory, uint32_t address, uint32_t word);

/*
 * The devices of profiles/100/devices.json, by the cadr.json address
 * ranges each one names (8.7). The I/O board and the Chaosnet interface
 * share the Unibus range iob, so one model answers it.
 */
typedef enum lm_cadr_device {
	LM_CADR_DEVICE_TV,            /* Xbus TV memory and control registers */
	LM_CADR_DEVICE_DISK,          /* Xbus disk controller */
	LM_CADR_DEVICE_IOB,           /* Unibus 764000-764176: I/O board and Chaosnet interface */
	LM_CADR_DEVICE_BUS_INTERFACE, /* Unibus 766040-766136 */
	LM_CADR_DEVICE_COUNT
} lm_cadr_device_t;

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
 * register). Unless it answers OK the device changes nothing: it decides
 * every stop before any change, and sets *detail where the device
 * contract names one (the disk controller's command word).
 */
typedef lm_cadr_device_result_t (*lm_cadr_device_fn_t)(void *context, uint32_t address,
                                                        lm_cadr_cycle_t kind, uint32_t *value,
                                                        uint32_t *detail);

typedef struct lm_cadr_device_slot {
	lm_cadr_device_fn_t access;
	void *context;
} lm_cadr_device_slot_t;

/*
 * The memory side: physical memory, the bus interface's two registers
 * (device contract 3), which the bus access, the bus reset and the
 * interrupt request reach and the bus interface model reads and writes,
 * and the device attached to each range.
 */
typedef struct lm_cadr_memory {
	lm_cadr_physical_t physical;
	uint32_t interrupt_status;
	uint32_t error_status;
	lm_cadr_device_slot_t devices[LM_CADR_DEVICE_COUNT];
} lm_cadr_memory_t;

/*
 * Powers on memory over words, the host's storage for frames frames, and
 * zeroes it. Every device is the placeholder, which answers
 * LM_CADR_DEVICE_UNIMPLEMENTED at each access. Returns false, with
 * nothing changed, when words is NULL, frames is 0 or above
 * LM_CADR_FRAMES_MAX, or count is below frames * 256.
 */
bool lm_cadr_memory_init(lm_cadr_memory_t *memory, uint32_t *words, size_t count, uint32_t frames);

/* Attaches a device model to its ranges; false for an unknown device or a null access. */
bool lm_cadr_memory_attach(lm_cadr_memory_t *memory, lm_cadr_device_t device,
                           lm_cadr_device_fn_t access, void *context);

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
