/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Physical memory, the bus access and the diagnostic interface
 * (docs/machine-contract.md 8.7, 8.8, 8.12). Each routing table lists its
 * ranges in the contract's order, and the first range that holds the
 * address decides; an address in none is unclaimed.
 */

#include "lm/cadr_memory.h"

/* What a range of the Xbus I/O space or the Unibus reaches. */
typedef enum route_kind {
	ROUTE_DEVICE,     /* the device attached to the range */
	ROUTE_DIAGNOSTIC, /* the processor's diagnostic interface (8.8) */
	ROUTE_STOP        /* an address T0 does not model (8.12) */
} route_kind_t;

typedef struct route {
	uint32_t first;
	uint32_t last;
	route_kind_t kind;
	lm_cadr_device_t device; /* read for ROUTE_DEVICE only */
} route_t;

#define DEVICE(first, last, device) {first, last, ROUTE_DEVICE, device}
#define OTHER(first, last, kind) {first, last, kind, LM_CADR_DEVICE_COUNT}

/* Xbus I/O by physical address (8.7; cadr.json xbus_io_devices). */
static const route_t xbus_routes[] = {
    DEVICE(LM_CADR_XBUS_TV_MEMORY_FIRST, LM_CADR_XBUS_TV_MEMORY_LAST, LM_CADR_DEVICE_TV),
    DEVICE(LM_CADR_XBUS_TV_CONTROL_FIRST, LM_CADR_XBUS_TV_CONTROL_LAST, LM_CADR_DEVICE_TV),
    DEVICE(LM_CADR_XBUS_DISK_CONTROLLER_FIRST, LM_CADR_XBUS_DISK_CONTROLLER_LAST,
           LM_CADR_DEVICE_DISK),
};

/* The Unibus by Unibus byte address (8.7; cadr.json unibus_addresses). */
static const route_t unibus_routes[] = {
    OTHER(LM_CADR_UNIBUS_UNIBUS_MAP_WINDOW_FIRST, LM_CADR_UNIBUS_UNIBUS_MAP_WINDOW_LAST,
          ROUTE_STOP),
    DEVICE(LM_CADR_UNIBUS_IOB_FIRST, LM_CADR_UNIBUS_IOB_LAST, LM_CADR_DEVICE_IOB),
    OTHER(LM_CADR_UNIBUS_DIAGNOSTIC_INTERFACE_FIRST, LM_CADR_UNIBUS_DIAGNOSTIC_INTERFACE_LAST,
          ROUTE_DIAGNOSTIC),
    DEVICE(LM_CADR_UNIBUS_BUS_INTERFACE_FIRST, LM_CADR_UNIBUS_BUS_INTERFACE_LAST,
           LM_CADR_DEVICE_BUS_INTERFACE),
    OTHER(LM_CADR_UNIBUS_UNIBUS_MAP_REGISTERS_FIRST, LM_CADR_UNIBUS_UNIBUS_MAP_REGISTERS_LAST,
          ROUTE_STOP),
    OTHER(LM_CADR_UNIBUS_TAPE_CONTROLLER_FIRST, LM_CADR_UNIBUS_TAPE_CONTROLLER_LAST, ROUTE_STOP),
};

/* The diagnostic interface's registers (8.8; cadr.json spy_registers). */
#define SPY_CLOCK_CONTROL 0766006u
#define SPY_MODE 0766012u
#define SPY_FLAG_1 0766020u
#define SPY_FLAG_2 0766022u
#define SPY_FLAG_1_VALUE 0174377u
#define SPY_FLAG_2_NO_PAGE_FAULT 010u
#define SPY_CLOCK_CONTROL_ACCEPTED 1u
#define MODE_MASK 0377u

/* A Unibus register is 16 bits; the Unibus address of word n is 2n (8.7). */
#define UNIBUS_REGISTER_MASK 0177777u

/* What a read of nonexistent memory returns (8.7; bus_access nonexistent_memory). */
#define NONEXISTENT_WORD UINT32_C(0xffffffff)

_Static_assert(LM_CADR_FRAMES_MAX * LM_CADR_PAGE_WORDS <= LM_CADR_PHYSICAL_MEMORY_WORDS,
               "the largest memory lies inside the 22-bit physical address space");
_Static_assert(LM_CADR_ADDR_UNIBUS_LAST == LM_CADR_PHYSICAL_MASK,
               "the Unibus ends the physical address space");

bool
lm_cadr_physical_load(const lm_cadr_physical_t *memory, uint32_t address, uint32_t *word)
{
	address &= LM_CADR_PHYSICAL_MASK;
	if (address >= memory->frames * LM_CADR_PAGE_WORDS)
		return false;
	*word = memory->words[address];
	return true;
}

bool
lm_cadr_physical_store(lm_cadr_physical_t *memory, uint32_t address, uint32_t word)
{
	address &= LM_CADR_PHYSICAL_MASK;
	if (address >= memory->frames * LM_CADR_PAGE_WORDS)
		return false;
	memory->words[address] = word;
	return true;
}

/* The device every range has until a model is attached: it stops at each access. */
static lm_cadr_device_result_t
placeholder_device(void *context, uint32_t address, lm_cadr_cycle_t kind, uint32_t *value,
                   uint32_t *detail)
{
	(void)context;
	(void)address;
	(void)kind;
	(void)value;
	(void)detail;
	return LM_CADR_DEVICE_UNIMPLEMENTED;
}

bool
lm_cadr_memory_init(lm_cadr_memory_t *memory, uint32_t *words, size_t count, uint32_t frames)
{
	if (words == NULL || frames == 0 || frames > LM_CADR_FRAMES_MAX ||
	    count < (size_t)frames * LM_CADR_PAGE_WORDS)
		return false;
	for (size_t i = 0; i < (size_t)frames * LM_CADR_PAGE_WORDS; i++)
		words[i] = 0;
	*memory = (lm_cadr_memory_t){.physical = {.words = words, .frames = frames}};
	for (size_t i = 0; i < LM_CADR_DEVICE_COUNT; i++)
		memory->devices[i] = (lm_cadr_device_slot_t){.access = placeholder_device};
	return true;
}

bool
lm_cadr_memory_attach(lm_cadr_memory_t *memory, lm_cadr_device_t device,
                      lm_cadr_device_fn_t access, void *context)
{
	if ((unsigned)device >= LM_CADR_DEVICE_COUNT || access == NULL)
		return false;
	memory->devices[device] = (lm_cadr_device_slot_t){.access = access, .context = context};
	return true;
}

static const route_t *
find_route(const route_t *routes, size_t count, uint32_t address)
{
	for (size_t i = 0; i < count; i++) {
		if (address >= routes[i].first && address <= routes[i].last)
			return &routes[i];
	}
	return NULL;
}

/*
 * The diagnostic interface (8.8): four accesses answered, every other one
 * a stop. A read of 766022 reports the page-fault flag complemented in
 * bit 3; the granted cycle that makes the read has just cleared the flag.
 */
static lm_cadr_bus_result_t
diagnostic_access(lm_cadr_t *m, uint32_t address, lm_cadr_cycle_t kind, uint32_t *value)
{
	if (kind == LM_CADR_CYCLE_READ) {
		if (address == SPY_FLAG_1) {
			*value = SPY_FLAG_1_VALUE;
			return LM_CADR_BUS_OK;
		}
		if (address == SPY_FLAG_2) {
			*value = m->page_fault ? 0 : SPY_FLAG_2_NO_PAGE_FAULT;
			return LM_CADR_BUS_OK;
		}
		return LM_CADR_BUS_UNIMPLEMENTED;
	}
	if (address == SPY_MODE) {
		lm_cadr_fetch_write_mode(m->fetch, *value & MODE_MASK);
		return LM_CADR_BUS_OK;
	}
	if (address == SPY_CLOCK_CONTROL && *value == SPY_CLOCK_CONTROL_ACCEPTED)
		return LM_CADR_BUS_OK;
	return LM_CADR_BUS_UNIMPLEMENTED;
}

/*
 * One access of the Xbus I/O space or the Unibus at address, by the first
 * route that holds it. An address no route claims, or one its device
 * leaves undecoded, reads 0, drops a write and sets nxm in the error
 * status.
 */
static lm_cadr_bus_result_t
routed_access(lm_cadr_t *m, lm_cadr_memory_t *memory, const route_t *route, uint32_t address,
              lm_cadr_cycle_t kind, uint32_t *value, lm_cadr_access_t *access, uint32_t nxm)
{
	lm_cadr_device_result_t result = LM_CADR_DEVICE_UNDECODED;

	if (route != NULL) {
		switch (route->kind) {
		case ROUTE_DIAGNOSTIC:
			return diagnostic_access(m, address, kind, value);
		case ROUTE_STOP:
			return LM_CADR_BUS_UNIMPLEMENTED;
		case ROUTE_DEVICE: {
			const lm_cadr_device_slot_t *slot = &memory->devices[route->device];

			result = slot->access(slot->context, address, kind, value, &access->detail);
			break;
		}
		}
	}
	switch (result) {
	case LM_CADR_DEVICE_OK:
		return LM_CADR_BUS_OK;
	case LM_CADR_DEVICE_UNDECODED:
		*value = 0;
		memory->error_status |= nxm;
		return LM_CADR_BUS_OK;
	case LM_CADR_DEVICE_UNIMPLEMENTED:
		return LM_CADR_BUS_UNIMPLEMENTED;
	case LM_CADR_DEVICE_FAULT:
		break;
	}
	return LM_CADR_BUS_FAULT;
}

/*
 * The bus access (8.7) of a read (*value out) or a write (*value in).
 * *access names the address and the direction before any route is taken,
 * so a device sets only its detail; a read starts from 0, so no device
 * can hand the guest a word it did not set.
 */
static lm_cadr_bus_result_t
bus_access(lm_cadr_t *m, lm_cadr_memory_t *memory, uint32_t physical, lm_cadr_cycle_t kind,
           uint32_t *value, lm_cadr_access_t *access)
{
	uint32_t unibus;
	lm_cadr_bus_result_t result;

	physical &= LM_CADR_PHYSICAL_MASK;
	*access = (lm_cadr_access_t){.address = physical, .write = kind == LM_CADR_CYCLE_WRITE};
	if (kind == LM_CADR_CYCLE_READ)
		*value = 0;
	if (physical < LM_CADR_ADDR_XBUS_IO_FIRST) {
		/* Beyond the configured memory a read gives all ones and a write is dropped. */
		if (kind == LM_CADR_CYCLE_WRITE)
			(void)lm_cadr_physical_store(&memory->physical, physical, *value);
		else if (!lm_cadr_physical_load(&memory->physical, physical, value))
			*value = NONEXISTENT_WORD;
		return LM_CADR_BUS_OK;
	}
	if (physical < LM_CADR_ADDR_UNIBUS_FIRST) {
		return routed_access(m, memory,
		                     find_route(xbus_routes, sizeof(xbus_routes) / sizeof(xbus_routes[0]),
		                                physical),
		                     physical, kind, value, access, LM_CADR_ERROR_XBUS_NXM);
	}
	unibus = (physical - LM_CADR_ADDR_UNIBUS_FIRST) * 2u;
	*value &= UNIBUS_REGISTER_MASK;
	result = routed_access(
	    m, memory,
	    find_route(unibus_routes, sizeof(unibus_routes) / sizeof(unibus_routes[0]), unibus), unibus,
	    kind, value, access, LM_CADR_ERROR_UNIBUS_NXM);
	*value &= UNIBUS_REGISTER_MASK;
	return result;
}

lm_cadr_bus_result_t
lm_cadr_memory_read(lm_cadr_t *m, lm_cadr_memory_t *memory, uint32_t physical, uint32_t *value,
                    lm_cadr_access_t *access)
{
	return bus_access(m, memory, physical, LM_CADR_CYCLE_READ, value, access);
}

lm_cadr_bus_result_t
lm_cadr_memory_write(lm_cadr_t *m, lm_cadr_memory_t *memory, uint32_t physical, uint32_t value,
                     lm_cadr_access_t *access)
{
	return bus_access(m, memory, physical, LM_CADR_CYCLE_WRITE, &value, access);
}
