/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The A-memory window's device (design.md 4.4, docs/state-contract.md 1).
 *
 * What it serves: the window set, lm_state_window_a of lm/state_layout.h
 * (the Lisp-visible words and the Lisp-named temporaries 215-217), from
 * lm_t's a_memory. A read gives the stored word and changes nothing; a
 * write stores the exact word.
 *
 * Where: the A-memory window's slot and the M-memory's slot, which
 * receives the set's M-memory words (lm/mem.h).
 *
 * What it refuses (LM_MEM_DEVICE_ERROR, the report naming the word's
 * address): any other word of the window, which the runtime holds
 * elsewhere or not at all (state contract D4), and a write of any other
 * word to %LOWEST-DIRECT-VIRTUAL-ADDRESS (A 210), which would move the
 * paging bound (design.md 4.3).
 */

#ifndef LM_A_MEMORY_H
#define LM_A_MEMORY_H

#include <stdbool.h>

#include "lm/interp.h"
#include "lm/mem.h"

/*
 * Installs the window's device for vm in both slots, its reads declared
 * pure (LM_DEVICE_READS_PURE), so a typed write reads a forwarded
 * variable's word through it. The device holds vm, so vm must stay where
 * it is while it is installed; lm_a_memory_detach(), lm_mem_init() and
 * lm_mem_init_partial() remove it. Returns lm_mem_set_device()'s status.
 */
lm_mem_status_t lm_a_memory_attach(lm_t *vm);

/*
 * Removes the window's device from both slots, which then stop every
 * access with LM_MEM_NO_DEVICE. lm_load() calls it first and on every
 * refusal, so no load leaves a device holding an earlier machine or a
 * refused one.
 */
void lm_a_memory_detach(void);

/*
 * The device itself (lm_device_fn_t), ctx the lm_t, for a test that
 * wraps it to watch the window's accesses.
 */
bool lm_a_memory_device(void *ctx, lm_device_op_t op, lm_vaddr_t vaddr,
    lm_q_t *word);

#endif
