/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The functional sources and destinations (cadr.json m_sources,
 * functional_destinations): what reading and writing each one does to the
 * machine's registers. A bus action a destination starts is returned to
 * the caller as a request.
 */

#include "lm/cadr.h"

#define BIT(n) (UINT32_C(1) << (n))
#define PDL_MASK LM_CADR_INDEX_MASK(LM_CADR_PDL_BUFFER_INDEX_BITS)
#define SPC_MASK LM_CADR_INDEX_MASK(LM_CADR_SPC_STACK_INDEX_BITS)
#define SPC_WORD_MASK LM_CADR_INDEX_MASK(LM_CADR_SPC_STACK_WORD_BITS)
#define CS_MASK LM_CADR_INDEX_MASK(LM_CADR_CONTROL_STORE_INDEX_BITS)
#define DCONST_MASK LM_CADR_FIELD_MASK(LM_CADR_F_DISPATCH_CONSTANT_SIZE)

/* m_sources 1: the SPC pointer in bits 28-24 over the top word. */
#define SPC_SOURCE_POINTER_POS 24
/* instruction_stream lc: LC is 26 bits. */
#define LC_MASK LM_CADR_INDEX_MASK(26)
/* m_sources 11: need-fetch in bit 31. */
#define LC_SOURCE_NEED_FETCH BIT(31)
/* functional_destinations 14 and 15: OA bits 25-0 and 47-26. */
#define OA_LOW_BITS 26
#define OA_LOW_MASK ((UINT64_C(1) << OA_LOW_BITS) - 1u)
#define OA_HIGH_MASK (LM_CADR_WORD48_MASK & ~OA_LOW_MASK)

/* The interrupt-control bits the register keeps, 29-26. */
#define IC_BYTE_MODE BIT(LM_CADR_IC_BYTE_MODE_POS)
#define IC_BUS_RESET BIT(LM_CADR_IC_BUS_RESET_POS)
#define IC_KEPT (IC_BYTE_MODE | IC_BUS_RESET | BIT(LM_CADR_IC_INTERRUPT_ENABLE_POS) | \
                 BIT(LM_CADR_IC_SEQUENCE_BREAK_POS))

_Static_assert(SPC_SOURCE_POINTER_POS >= LM_CADR_SPC_STACK_WORD_BITS,
               "the SPC pointer lies above the SPC word in source 1");

/* Halfword mode is interrupt-control bit 29 clear: LC bit 0 is 0. */
static uint32_t
lc_bit_0_mask(const lm_cadr_t *m)
{
	return (m->interrupt_control & IC_BYTE_MODE) ? LC_MASK : LC_MASK & ~UINT32_C(1);
}

static uint32_t
spc_source(lm_cadr_t *m)
{
	return ((m->spc_pointer & SPC_MASK) << SPC_SOURCE_POINTER_POS) |
	       (*lm_cadr_spc(m, m->spc_pointer) & SPC_WORD_MASK);
}

lm_cadr_status_t
lm_cadr_read_functional(lm_cadr_t *m, uint32_t code, uint32_t *value)
{
	switch (code) {
	case LM_CADR_MSRC_READ_I_ARG:
		*value = m->dispatch_constant & DCONST_MASK;
		return LM_CADR_OK;
	case LM_CADR_MSRC_MICRO_STACK_PNTR_AND_DATA:
		*value = spc_source(m);
		return LM_CADR_OK;
	case LM_CADR_MSRC_MICRO_STACK_PNTR_AND_DATA_POP:
		*value = spc_source(m);
		m->spc_pointer = (m->spc_pointer - 1u) & SPC_MASK;
		return LM_CADR_OK;
	case LM_CADR_MSRC_PDL_BUFFER_POINTER:
		*value = m->pdl_pointer & PDL_MASK;
		return LM_CADR_OK;
	case LM_CADR_MSRC_PDL_BUFFER_INDEX:
		*value = m->pdl_index & PDL_MASK;
		return LM_CADR_OK;
	case LM_CADR_MSRC_C_PDL_BUFFER_INDEX:
		*value = *lm_cadr_pdl(m, m->pdl_index);
		return LM_CADR_OK;
	case LM_CADR_MSRC_C_OPC_BUFFER:
		/* Slot 0, the executing instruction's address (cadr.json opc). */
		*value = m->opc[0] & CS_MASK;
		return LM_CADR_OK;
	case LM_CADR_MSRC_Q_R:
		*value = m->q;
		return LM_CADR_OK;
	case LM_CADR_MSRC_VMA:
		*value = m->vma;
		return LM_CADR_OK;
	case LM_CADR_MSRC_READ_MEMORY_DATA:
		*value = m->md;
		return LM_CADR_OK;
	case LM_CADR_MSRC_LOCATION_COUNTER:
		*value = (m->lc & lc_bit_0_mask(m)) | (m->interrupt_control & IC_KEPT) |
		         (m->need_fetch ? LC_SOURCE_NEED_FETCH : 0);
		return LM_CADR_OK;
	case LM_CADR_MSRC_RESERVED_13:
	case LM_CADR_MSRC_RESERVED_22:
		/* usim reads 0 (cadr.json m_sources 13 and 22, default). */
		*value = 0;
		return LM_CADR_OK;
	case LM_CADR_MSRC_C_PDL_BUFFER_POINTER_POP:
		*value = *lm_cadr_pdl(m, m->pdl_pointer);
		m->pdl_pointer = (m->pdl_pointer - 1u) & PDL_MASK;
		return LM_CADR_OK;
	case LM_CADR_MSRC_C_PDL_BUFFER_POINTER:
		*value = *lm_cadr_pdl(m, m->pdl_pointer);
		return LM_CADR_OK;
	default:
		/*
		 * LM_CADR_MSRC_ILLEGAL_4 (usim exits; default stop), the
		 * map source of the memory interface, and every code
		 * cadr.json does not list.
		 */
		return LM_CADR_UNIMPLEMENTED;
	}
}

static lm_cadr_request_t
start_request(uint32_t code)
{
	switch (code) {
	case LM_CADR_DEST_VMA_START_READ:
	case LM_CADR_DEST_MD_START_READ:
		return LM_CADR_REQUEST_READ;
	case LM_CADR_DEST_VMA_START_WRITE:
	case LM_CADR_DEST_MD_START_WRITE:
		return LM_CADR_REQUEST_WRITE;
	case LM_CADR_DEST_VMA_WRITE_MAP:
	case LM_CADR_DEST_MD_WRITE_MAP:
		return LM_CADR_REQUEST_MAP_WRITE;
	default:
		return LM_CADR_REQUEST_NONE;
	}
}

lm_cadr_status_t
lm_cadr_write_functional(lm_cadr_t *m, uint32_t code, uint32_t value, lm_cadr_request_t *request)
{
	*request = LM_CADR_REQUEST_NONE;
	switch (code) {
	case LM_CADR_DEST_NONE:
		return LM_CADR_OK;
	case LM_CADR_DEST_LOCATION_COUNTER:
		m->lc = value & lc_bit_0_mask(m);
		m->need_fetch = true;
		return LM_CADR_OK;
	case LM_CADR_DEST_INTERRUPT_CONTROL:
		m->interrupt_control = value & IC_KEPT;
		/* usim resets the bus at every write with bit 28 set (default). */
		if (value & IC_BUS_RESET)
			*request = LM_CADR_REQUEST_BUS_RESET;
		return LM_CADR_OK;
	case LM_CADR_DEST_C_PDL_BUFFER_POINTER:
		*lm_cadr_pdl(m, m->pdl_pointer) = value;
		return LM_CADR_OK;
	case LM_CADR_DEST_C_PDL_BUFFER_POINTER_PUSH:
		m->pdl_pointer = (m->pdl_pointer + 1u) & PDL_MASK;
		*lm_cadr_pdl(m, m->pdl_pointer) = value;
		return LM_CADR_OK;
	case LM_CADR_DEST_C_PDL_BUFFER_INDEX:
		*lm_cadr_pdl(m, m->pdl_index) = value;
		return LM_CADR_OK;
	case LM_CADR_DEST_PDL_BUFFER_INDEX:
		m->pdl_index = value & PDL_MASK;
		return LM_CADR_OK;
	case LM_CADR_DEST_PDL_BUFFER_POINTER:
		m->pdl_pointer = value & PDL_MASK;
		return LM_CADR_OK;
	case LM_CADR_DEST_MICRO_STACK_DATA_PUSH:
		m->spc_pointer = (m->spc_pointer + 1u) & SPC_MASK;
		*lm_cadr_spc(m, m->spc_pointer) = value & SPC_WORD_MASK;
		return LM_CADR_OK;
	case LM_CADR_DEST_OA_REG_LOW:
		/* Each loads its half (machine contract 7.8). */
		m->pending.oa = (m->pending.oa & OA_HIGH_MASK) | (value & OA_LOW_MASK);
		return LM_CADR_OK;
	case LM_CADR_DEST_OA_REG_HIGH:
		m->pending.oa = (m->pending.oa & OA_LOW_MASK) |
		                (((uint64_t)value << OA_LOW_BITS) & OA_HIGH_MASK);
		return LM_CADR_OK;
	case LM_CADR_DEST_VMA:
	case LM_CADR_DEST_VMA_START_READ:
	case LM_CADR_DEST_VMA_START_WRITE:
	case LM_CADR_DEST_VMA_WRITE_MAP:
		m->vma = value;
		*request = start_request(code);
		return LM_CADR_OK;
	case LM_CADR_DEST_MD:
	case LM_CADR_DEST_MD_START_READ:
	case LM_CADR_DEST_MD_START_WRITE:
	case LM_CADR_DEST_MD_WRITE_MAP:
		m->md = value;
		*request = start_request(code);
		return LM_CADR_OK;
	default:
		return LM_CADR_UNIMPLEMENTED;
	}
}
