/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Physical memory, the bus access and the diagnostic interface
 * (docs/machine-contract.md 8.7, 8.8, 8.12), the device slots with their
 * resets (10.5), the bus interface model and the interrupt funnel
 * (docs/device-contract.md 3-5), and the H19 histogram. Each routing
 * table lists its ranges in the contract's order, and the first range
 * that holds the address decides; an address in none is unclaimed.
 */

#include "lm/cadr_memory.h"

/* What a range of the Xbus I/O space or the Unibus reaches. */
typedef enum route_kind {
	ROUTE_DEVICE,        /* the device attached to the range */
	ROUTE_DIAGNOSTIC,    /* the processor's diagnostic interface (8.8) */
	ROUTE_BUS_INTERFACE, /* the bus interface (device contract 3) */
	ROUTE_STOP           /* an address T0 does not model (8.12) */
} route_kind_t;

typedef struct route {
	uint32_t first;
	uint32_t last;
	route_kind_t kind;
	lm_cadr_device_t device; /* read for ROUTE_DEVICE only */
} route_t;

#define DEVICE(first, last, device) {first, last, ROUTE_DEVICE, device}
#define OTHER(first, last, kind) {first, last, kind, LM_CADR_DEVICE_COUNT}

/* Xbus I/O by physical address (8.7; cadr.dl xbus_io_devices). */
static const route_t xbus_routes[] = {
    DEVICE(LM_CADR_XBUS_TV_MEMORY_FIRST, LM_CADR_XBUS_TV_MEMORY_LAST, LM_CADR_DEVICE_TV),
    DEVICE(LM_CADR_XBUS_TV_CONTROL_FIRST, LM_CADR_XBUS_TV_CONTROL_LAST, LM_CADR_DEVICE_TV),
    DEVICE(LM_CADR_XBUS_DISK_CONTROLLER_FIRST, LM_CADR_XBUS_DISK_CONTROLLER_LAST,
           LM_CADR_DEVICE_DISK),
};

/* The Unibus by Unibus byte address (8.7; cadr.dl unibus_addresses). */
static const route_t unibus_routes[] = {
    OTHER(LM_CADR_UNIBUS_UNIBUS_MAP_WINDOW_FIRST, LM_CADR_UNIBUS_UNIBUS_MAP_WINDOW_LAST,
          ROUTE_STOP),
    /* Before the board's range, which holds it (device contract 1). */
    DEVICE(LM_CADR_UNIBUS_CHAOS_FIRST, LM_CADR_UNIBUS_CHAOS_LAST, LM_CADR_DEVICE_CHAOS),
    DEVICE(LM_CADR_UNIBUS_IOB_FIRST, LM_CADR_UNIBUS_IOB_LAST, LM_CADR_DEVICE_IOB),
    OTHER(LM_CADR_UNIBUS_DIAGNOSTIC_INTERFACE_FIRST, LM_CADR_UNIBUS_DIAGNOSTIC_INTERFACE_LAST,
          ROUTE_DIAGNOSTIC),
    OTHER(LM_CADR_UNIBUS_BUS_INTERFACE_FIRST, LM_CADR_UNIBUS_BUS_INTERFACE_LAST,
          ROUTE_BUS_INTERFACE),
    OTHER(LM_CADR_UNIBUS_UNIBUS_MAP_REGISTERS_FIRST, LM_CADR_UNIBUS_UNIBUS_MAP_REGISTERS_LAST,
          ROUTE_STOP),
    OTHER(LM_CADR_UNIBUS_TAPE_CONTROLLER_FIRST, LM_CADR_UNIBUS_TAPE_CONTROLLER_LAST, ROUTE_STOP),
};

/* The diagnostic interface's registers (8.8; cadr.dl spy_registers). */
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
_Static_assert(LM_CADR_UNIBUS_CHAOS_FIRST >= LM_CADR_UNIBUS_IOB_FIRST &&
                   LM_CADR_UNIBUS_CHAOS_LAST <= LM_CADR_UNIBUS_IOB_LAST,
               "the Chaosnet interface's registers lie inside the I/O board's range");

/* The frame f is absent: a load of a partial image left it so. */
static bool
frame_absent(const lm_cadr_physical_t *memory, uint32_t f)
{
	return (memory->absent[f / 8u] >> (f % 8u) & 1u) != 0;
}

/*
 * Configured memory is the whole frames below frames * 256, and presence
 * is a frame's, so the page's first word decides for all of its words.
 */
lm_cadr_physical_result_t
lm_cadr_physical_page(const lm_cadr_physical_t *memory, uint32_t address)
{
	uint32_t f = (address & LM_CADR_PHYSICAL_MASK) / LM_CADR_PAGE_WORDS;

	if (f >= memory->frames)
		return LM_CADR_PHYSICAL_NONEXISTENT;
	return frame_absent(memory, f) ? LM_CADR_PHYSICAL_ABSENT : LM_CADR_PHYSICAL_OK;
}

lm_cadr_physical_result_t
lm_cadr_physical_read(const lm_cadr_physical_t *memory, uint32_t address, uint32_t *word)
{
	lm_cadr_physical_result_t result = lm_cadr_physical_page(memory, address);

	if (result == LM_CADR_PHYSICAL_OK)
		*word = memory->words[address & LM_CADR_PHYSICAL_MASK];
	return result;
}

lm_cadr_physical_result_t
lm_cadr_physical_write(lm_cadr_physical_t *memory, uint32_t address, uint32_t word)
{
	lm_cadr_physical_result_t result = lm_cadr_physical_page(memory, address);

	if (result == LM_CADR_PHYSICAL_OK)
		memory->words[address & LM_CADR_PHYSICAL_MASK] = word;
	return result;
}

void
lm_cadr_physical_reset_frame(lm_cadr_physical_t *memory, uint32_t frame, bool present)
{
	uint8_t bit = (uint8_t)(1u << (frame % 8u));

	if (frame >= memory->frames)
		return;
	for (uint32_t w = 0; w < LM_CADR_PAGE_WORDS; w++)
		memory->words[frame * LM_CADR_PAGE_WORDS + w] = 0;
	if (present)
		memory->absent[frame / 8u] &= (uint8_t)~bit;
	else
		memory->absent[frame / 8u] |= bit;
}

/*
 * The device every range has until a model is attached: it stops at each
 * access and holds no state for a reset to change.
 */
static lm_cadr_device_result_t
placeholder_device(void *context, uint32_t address, lm_cadr_cycle_t kind, uint32_t *value,
                   lm_cadr_access_t *access)
{
	(void)context;
	(void)address;
	(void)kind;
	(void)value;
	(void)access;
	return LM_CADR_DEVICE_UNIMPLEMENTED;
}

static void
placeholder_reset(void *context, lm_cadr_reset_t kind)
{
	(void)context;
	(void)kind;
}

/*
 * The bus interface (device contract 3; devices.dl bus_interface): its
 * registers by Unibus byte address, and the bits a write of each takes.
 */
#define BUSI_INTERRUPT_STATUS 0766040u
#define BUSI_INTERRUPT_CLEAR 0766042u
#define BUSI_ERROR_STATUS 0766044u
#define BUSI_DEBUGGER_LINK_FIRST 0766100u
#define BUSI_DEBUGGER_LINK_LAST 0766116u
#define STATUS_WRITE_MASK 036001u  /* bits 0 and 10-13 */
#define CLEAR_WRITE_MASK 0101774u  /* bits 2-9 and 15 */
#define STATUS_READS_ONE 02u       /* bit 1, not stored */
#define UNIBUS_ACCEPT 02000u       /* bit 10: Unibus interrupts are accepted */
#define UNIBUS_VECTOR_MASK 01774u  /* bits 9-2 hold the accepted vector */
#define ERROR_STATUS_MASK 011u     /* bits 0 and 3 */

/* Every held Unibus request is presented again (device contract 3, 4). */
static void
present_every_request(lm_cadr_memory_t *memory)
{
	for (size_t i = 0; i < LM_CADR_DEVICE_COUNT; i++)
		lm_cadr_interrupt_present(memory, (lm_cadr_device_t)i);
}

/*
 * One access of 766040-766136. The debugger link stops (a host channel the
 * guest never has); a read of the clear register and every address the
 * interface leaves undecoded answer as unclaimed, 0 and Unibus NXM, which
 * the bus access sets. A write of 766040 or 766042 presents the held
 * requests again.
 */
static lm_cadr_device_result_t
bus_interface_access(lm_cadr_memory_t *memory, uint32_t address, lm_cadr_cycle_t kind,
                     uint32_t *value)
{
	lm_cadr_busi_t *busi = &memory->busi;

	if (address >= BUSI_DEBUGGER_LINK_FIRST && address <= BUSI_DEBUGGER_LINK_LAST)
		return LM_CADR_DEVICE_UNIMPLEMENTED;
	switch (address) {
	case BUSI_INTERRUPT_STATUS:
		if (kind == LM_CADR_CYCLE_READ) {
			*value = lm_cadr_interrupt_status(memory);
			return LM_CADR_DEVICE_OK;
		}
		busi->interrupt_status = (busi->interrupt_status & ~STATUS_WRITE_MASK) |
		                         (*value & STATUS_WRITE_MASK);
		present_every_request(memory);
		return LM_CADR_DEVICE_OK;
	case BUSI_INTERRUPT_CLEAR:
		if (kind == LM_CADR_CYCLE_READ)
			return LM_CADR_DEVICE_UNDECODED;
		busi->interrupt_status =
		    (busi->interrupt_status & ~CLEAR_WRITE_MASK) | (*value & CLEAR_WRITE_MASK);
		present_every_request(memory);
		return LM_CADR_DEVICE_OK;
	case BUSI_ERROR_STATUS:
		if (kind == LM_CADR_CYCLE_READ)
			*value = busi->error_status & ERROR_STATUS_MASK;
		else
			busi->error_status = 0;
		return LM_CADR_DEVICE_OK;
	default:
		return LM_CADR_DEVICE_UNDECODED;
	}
}

/*
 * Power-on zeroes both registers; the bus reset clears the error status
 * and keeps the interrupt status (device contract 5).
 */
static void
bus_interface_reset(lm_cadr_busi_t *busi, lm_cadr_reset_t kind)
{
	busi->error_status = 0;
	if (kind == LM_CADR_RESET_POWER_ON)
		busi->interrupt_status = 0;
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
	bus_interface_reset(&memory->busi, LM_CADR_RESET_POWER_ON);
	for (size_t i = 0; i < LM_CADR_DEVICE_COUNT; i++) {
		memory->devices[i] =
		    (lm_cadr_device_slot_t){.access = placeholder_device, .reset = placeholder_reset};
	}
	return true;
}

bool
lm_cadr_memory_attach(lm_cadr_memory_t *memory, lm_cadr_device_t device,
                      lm_cadr_device_fn_t access, lm_cadr_device_reset_fn_t reset,
                      lm_cadr_device_request_fn_t request, lm_cadr_device_xbus_fn_t xbus,
                      void *context)
{
	if ((unsigned)device >= LM_CADR_DEVICE_COUNT || access == NULL || reset == NULL)
		return false;
	memory->devices[device] = (lm_cadr_device_slot_t){
	    .access = access, .reset = reset, .request = request, .xbus = xbus, .context = context};
	return true;
}

void
lm_cadr_memory_reset(lm_cadr_memory_t *memory, lm_cadr_reset_t kind)
{
	bus_interface_reset(&memory->busi, kind);
	for (size_t i = 0; i < LM_CADR_DEVICE_COUNT; i++)
		memory->devices[i].reset(memory->devices[i].context, kind);
}

/* The Xbus line (device contract 4, xbus_line): any device's level. */
static bool
xbus_line(const lm_cadr_memory_t *memory)
{
	for (size_t i = 0; i < LM_CADR_DEVICE_COUNT; i++) {
		const lm_cadr_device_slot_t *slot = &memory->devices[i];

		if (slot->xbus != NULL && slot->xbus(slot->context))
			return true;
	}
	return false;
}

uint32_t
lm_cadr_interrupt_status(const lm_cadr_memory_t *memory)
{
	return memory->busi.interrupt_status | STATUS_READS_ONE |
	       (xbus_line(memory) ? LM_CADR_INTERRUPT_XBUS : 0u);
}

bool
lm_cadr_interrupt_raise_unibus(lm_cadr_memory_t *memory, uint32_t vector)
{
	lm_cadr_busi_t *busi = &memory->busi;

	if ((busi->interrupt_status & UNIBUS_ACCEPT) == 0)
		return false;
	busi->interrupt_status = (busi->interrupt_status & ~UNIBUS_VECTOR_MASK) |
	                         (vector & UNIBUS_VECTOR_MASK) | LM_CADR_INTERRUPT_UNIBUS;
	return true;
}

void
lm_cadr_interrupt_present(lm_cadr_memory_t *memory, lm_cadr_device_t device)
{
	const lm_cadr_device_slot_t *slot;
	uint32_t vector;

	if ((unsigned)device >= LM_CADR_DEVICE_COUNT)
		return;
	slot = &memory->devices[device];
	if (slot->request == NULL || (memory->busi.interrupt_status & LM_CADR_INTERRUPT_UNIBUS) != 0)
		return;
	if (slot->request(slot->context, &vector))
		(void)lm_cadr_interrupt_raise_unibus(memory, vector);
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
		case ROUTE_BUS_INTERFACE:
			result = bus_interface_access(memory, address, kind, value);
			break;
		case ROUTE_DEVICE: {
			const lm_cadr_device_slot_t *slot = &memory->devices[route->device];

			result = slot->access(slot->context, address, kind, value, access);
			break;
		}
		}
	}
	switch (result) {
	case LM_CADR_DEVICE_OK:
		return LM_CADR_BUS_OK;
	case LM_CADR_DEVICE_UNDECODED:
		*value = 0;
		memory->busi.error_status |= nxm;
		return LM_CADR_BUS_OK;
	case LM_CADR_DEVICE_UNIMPLEMENTED:
		return LM_CADR_BUS_UNIMPLEMENTED;
	case LM_CADR_DEVICE_FAULT:
		break;
	}
	return LM_CADR_BUS_FAULT;
}

/*
 * H19: one more access of a physical address at or above Xbus I/O. A
 * 22-bit address there is below LM_CADR_ADDR_UNIBUS_LAST + 1, so its slot
 * lies inside the histogram.
 */
static void
count_h19(lm_cadr_bus_histogram_t *histogram, uint32_t physical, lm_cadr_cycle_t kind)
{
	lm_cadr_bus_count_t *count = &histogram->slot[physical - LM_CADR_ADDR_XBUS_IO_FIRST];

	if (kind == LM_CADR_CYCLE_READ)
		count->reads++;
	else
		count->writes++;
}

/*
 * The bus access (8.7) of a read (*value out) or a write (*value in).
 * *access names the address and the direction before any route is taken,
 * so a device sets only what its contract adds; a read starts from 0, so no device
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
		lm_cadr_physical_result_t word = kind == LM_CADR_CYCLE_WRITE
		                                     ? lm_cadr_physical_write(&memory->physical, physical, *value)
		                                     : lm_cadr_physical_read(&memory->physical, physical, value);

		switch (word) {
		case LM_CADR_PHYSICAL_OK:
			return LM_CADR_BUS_OK;
		case LM_CADR_PHYSICAL_NONEXISTENT:
			/* Beyond the configured memory a read gives all ones and a write is dropped. */
			if (kind == LM_CADR_CYCLE_READ)
				*value = NONEXISTENT_WORD;
			return LM_CADR_BUS_OK;
		case LM_CADR_PHYSICAL_ABSENT:
			break;
		}
		/* An absent frame of a partial image (docs/state-contract.md 3.6); *access names it. */
		return LM_CADR_BUS_FAULT;
	}
	if (memory->histogram != NULL)
		count_h19(memory->histogram, physical, kind);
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
