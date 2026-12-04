/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The TV (docs/device-contract.md section 8; lm/cadr_tv.h). The memory
 * decodes by its offset from 17000000, the control registers by their
 * offset from 17377760.
 */

#include "lm/cadr_tv.h"

/* Control register offsets from 17377760 (devices.json tv registers). */
enum {
	REG_MODE,             /* read and write: mode */
	REG_SYNC_DATA,        /* sync_ram[sync_pointer], with vertical_spacing bit 7 */
	REG_SYNC_ADDRESS,     /* write: sync_pointer */
	REG_VERTICAL_SPACING  /* write: vertical_spacing */
};

/* vertical_spacing bit 7 opens the sync RAM to the guest (sync_data). */
#define SYNC_RAM_ACCESS (UINT32_C(1) << 7)
#define SYNC_POINTER_MASK (LM_CADR_TV_SYNC_RAM_WORDS - 1u)
#define SYNC_BYTE_MASK UINT32_C(0377)

_Static_assert(LM_CADR_XBUS_TV_MEMORY_LAST - LM_CADR_XBUS_TV_MEMORY_FIRST + 1u ==
                   LM_CADR_TV_MEMORY_WORDS,
               "the TV memory is exactly as long as its address range");
_Static_assert((LM_CADR_TV_SYNC_RAM_WORDS & SYNC_POINTER_MASK) == 0,
               "sync_pointer's mask covers the sync RAM exactly");

static lm_cadr_device_result_t
memory_access(lm_cadr_tv_t *tv, uint32_t offset, lm_cadr_cycle_t kind, uint32_t *value)
{
	if (kind == LM_CADR_CYCLE_READ)
		*value = tv->state.memory[offset];
	else
		tv->state.memory[offset] = *value;
	return LM_CADR_DEVICE_OK;
}

/*
 * A control register. The write-only registers' reads and the offsets
 * 4-7 answer UNDECODED: 0 and Xbus NXM (sync_address, vertical_spacing,
 * undecoded).
 */
static lm_cadr_device_result_t
control_access(lm_cadr_tv_t *tv, uint32_t reg, lm_cadr_cycle_t kind, uint32_t *value)
{
	lm_cadr_tvds_t *s = &tv->state;
	bool read = kind == LM_CADR_CYCLE_READ;
	bool sync_open = (s->vertical_spacing & SYNC_RAM_ACCESS) != 0;

	switch (reg) {
	case REG_MODE:
		if (read)
			*value = s->mode;
		else
			s->mode = *value;
		return LM_CADR_DEVICE_OK;
	case REG_SYNC_DATA:
		if (read)
			*value = sync_open ? s->sync_ram[s->sync_pointer & SYNC_POINTER_MASK] : 0;
		else if (sync_open)
			s->sync_ram[s->sync_pointer & SYNC_POINTER_MASK] = *value & SYNC_BYTE_MASK;
		return LM_CADR_DEVICE_OK;
	case REG_SYNC_ADDRESS:
		if (read)
			return LM_CADR_DEVICE_UNDECODED;
		s->sync_pointer = *value & SYNC_POINTER_MASK;
		return LM_CADR_DEVICE_OK;
	case REG_VERTICAL_SPACING:
		if (read)
			return LM_CADR_DEVICE_UNDECODED;
		s->vertical_spacing = *value;
		return LM_CADR_DEVICE_OK;
	default:
		return LM_CADR_DEVICE_UNDECODED;
	}
}

static lm_cadr_device_result_t
tv_access(void *context, uint32_t address, lm_cadr_cycle_t kind, uint32_t *value,
          uint32_t *detail)
{
	lm_cadr_tv_t *tv = context;

	(void)detail;
	if (address >= LM_CADR_XBUS_TV_MEMORY_FIRST && address <= LM_CADR_XBUS_TV_MEMORY_LAST)
		return memory_access(tv, address - LM_CADR_XBUS_TV_MEMORY_FIRST, kind, value);
	if (address >= LM_CADR_XBUS_TV_CONTROL_FIRST && address <= LM_CADR_XBUS_TV_CONTROL_LAST)
		return control_access(tv, address - LM_CADR_XBUS_TV_CONTROL_FIRST, kind, value);
	return LM_CADR_DEVICE_UNDECODED;
}

/*
 * Power-on clears every field (power_on); the bus reset changes nothing
 * (bus_reset). The arrays are cleared in place: the structure is too
 * large for a temporary.
 */
static void
tv_reset(void *context, lm_cadr_reset_t kind)
{
	lm_cadr_tvds_t *s = &((lm_cadr_tv_t *)context)->state;

	if (kind != LM_CADR_RESET_POWER_ON)
		return;
	s->mode = 0;
	s->sync_pointer = 0;
	s->vertical_spacing = 0;
	for (uint32_t i = 0; i < LM_CADR_TV_SYNC_RAM_WORDS; i++)
		s->sync_ram[i] = 0;
	for (uint32_t i = 0; i < LM_CADR_TV_MEMORY_WORDS; i++)
		s->memory[i] = 0;
}

bool
lm_cadr_tv_init(lm_cadr_tv_t *tv, lm_cadr_memory_t *memory)
{
	if (tv == NULL || memory == NULL)
		return false;
	tv->memory = memory;
	tv_reset(tv, LM_CADR_RESET_POWER_ON);
	return lm_cadr_memory_attach(memory, LM_CADR_DEVICE_TV, tv_access, tv_reset, NULL, tv);
}

void
lm_cadr_tv_tick(lm_cadr_tv_t *tv)
{
	if (tv->state.mode & LM_CADR_TV_MODE_INTERRUPT_ENABLE) {
		tv->state.mode |= LM_CADR_TV_MODE_VERTICAL;
		lm_cadr_interrupt_raise_xbus(tv->memory);
	}
}
