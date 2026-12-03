/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The device windows, the 60 Hz tick, keyboard delivery and the TV dump
 * (docs/device-contract.md sections 1, 3-8), on a machine built by hand.
 * Numbers octal unless marked decimal.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "lm/a_memory.h"
#include "lm/devices.h"
#include "lm/interp_layout.h"
#include "lm_test.h"
#include "test_pht.h"

#include "../../src/core/interp_internal.h"
#include "../../tools/lm/tv_dump.h"

#define XBUS   0177000000u
#define UNIBUS 0177400000u
#define UB(u)  (UNIBUS + (u) / 2u)
#define A_INDEX(va) ((va) - LM_WINDOW_BASE)

static lm_t vm;
static const insn_t in;

/* Virtual pages 0 and 1 in frames 1 and 2; the table in frame 3. */
static void
setup(void)
{
	LM_CHECK(lm_mem_init(4) == LM_MEM_OK);
	LM_CHECK(test_pht_declare(3));
	LM_CHECK(test_pht_map(0, 1, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(1, 2, LM_XLATE_READ_WRITE, 0));
	vm = (lm_t){.state = {.vtime = 01000, .next_tick = 16667u}};
	LM_CHECK(lm_a_memory_attach(&vm) == LM_MEM_OK);
	LM_CHECK(lm_devices_attach(&vm) == LM_MEM_OK);
}

static bool
refused(lm_mem_status_t st, uint32_t slot)
{
	return st == LM_MEM_DEVICE_ERROR && lm_mem_report()->detail == slot &&
	    lm_devices_refusal() != NULL;
}

static lm_q_t
peek(lm_vaddr_t va)
{
	lm_q_t q = 0;

	LM_CHECK(lm_mem_read(va, &q) == LM_MEM_OK);
	return q;
}

static void
poke(lm_vaddr_t va, lm_q_t q)
{
	LM_CHECK(lm_mem_write(va, q) == LM_MEM_OK);
}

/* --- Windows --------------------------------------------------------------- */

LM_TEST(dev_tv_memory_without_a_device_record_refuses_every_access)
{
	lm_q_t q = 0;

	setup();
	LM_CHECK(refused(lm_mem_read(XBUS, &q), LM_WINDOW_IO_SPACE));
	LM_CHECK(refused(lm_mem_write(XBUS + 077777, 1), LM_WINDOW_IO_SPACE));
	LM_CHECK(lm_tv_memory() == NULL);
}

LM_TEST(dev_tv_memory_stores_exact_words_in_either_address_form)
{
	lm_q_t q = 0;

	setup();
	lm_devices_power_on();
	poke(XBUS + 055107, 0xdeadbeefu);
	LM_CHECK(peek(077055107u) == 0xdeadbeefu);
	poke(077077777u, 5);
	LM_CHECK(lm_tv_memory()[077777] == 5);
	/* Past the TV memory, below the registers. */
	LM_CHECK(refused(lm_mem_read(XBUS + 0100000, &q), LM_WINDOW_IO_SPACE));
	/* Reads are pure, so a typed write reaches the TV memory. */
	LM_CHECK(lm_mem_write_typed(XBUS + 1, LM_KIND_TRANSPORT_WRITE,
	    lm_q_make(0, LM_DTP_FIX, 7), NULL) == LM_MEM_OK);
	LM_CHECK(lm_q_pointer(peek(XBUS + 1)) == 7);
}

LM_TEST(dev_tv_control_keeps_bits_0_to_3)
{
	setup();
	lm_devices_power_on();
	LM_CHECK(peek(XBUS + 0377760) == 0);
	poke(XBUS + 0377760, 0xfffffff4u);
	LM_CHECK(peek(XBUS + 0377760) == 4);
}

LM_TEST(dev_xbus_registers_without_a_model_refuse)
{
	static const uint32_t offsets[] = {0377761, 0377763, 0377770, 0377773,
	    0377774, 0377777, 0377757};
	lm_q_t q = 0;

	setup();
	for (size_t i = 0; i < sizeof offsets / sizeof offsets[0]; i++) {
		LM_CHECK(refused(lm_mem_read(XBUS + offsets[i], &q),
		    LM_WINDOW_IO_SPACE));
		LM_CHECK(refused(lm_mem_write(XBUS + offsets[i], 0),
		    LM_WINDOW_IO_SPACE));
	}
}

LM_TEST(dev_clock_reads_latch_and_advance_virtual_time)
{
	lm_q_t q = 0;

	setup();
	lm_devices_power_on();
	vm.state.vtime = 0x123456789ull;
	LM_CHECK(peek(UB(0764122)) == 0);
	LM_CHECK(peek(UB(0764120)) == 0x6789u && vm.state.vtime == 0x12345678aull);
	LM_CHECK(peek(UB(0764122)) == 0x2345u && vm.state.vtime == 0x12345678aull);
	LM_CHECK(peek(UB(0764120)) == 0x678au);
	/* Without deterministic time there is no host clock to read. */
	vm.state.next_tick = 0;
	LM_CHECK(refused(lm_mem_read(UB(0764120), &q), LM_WINDOW_UNIBUS));
	LM_CHECK(refused(lm_mem_write(UB(0764120), 0), LM_WINDOW_UNIBUS));
}

LM_TEST(dev_clock_read_us_gives_vtime_sets_the_latch_and_advances)
{
	uint32_t us = 0;

	setup();
	vm.state.vtime = 0x123456789ull;
	LM_CHECK(lm_clock_read_us(&vm, &us) && us == 0x23456789u &&
	    vm.state.vtime == 0x12345678aull);
	LM_CHECK(peek(UB(0764122)) == 0x2345u);
	/* Without deterministic time: a stop, nothing changed. */
	vm.state.next_tick = 0;
	us = 7;
	LM_CHECK(!lm_clock_read_us(&vm, &us) && us == 7 &&
	    vm.state.vtime == 0x12345678aull &&
	    vm.state.stop.reason == LM_STOP_UNIMPLEMENTED &&
	    strstr(vm.state.stop.what, "host clock") != NULL);
	LM_CHECK(peek(UB(0764122)) == 0x2345u);
}

LM_TEST(dev_unibus_reads_may_act_so_a_typed_write_is_unsupported)
{
	setup();
	LM_CHECK(lm_mem_write_typed(UB(0764120), LM_KIND_TRANSPORT_WRITE, 0,
	    NULL) ==
	    LM_MEM_UNSUPPORTED && vm.state.vtime == 01000);
}

LM_TEST(dev_iob_csr_takes_4_or_5_and_refuses_the_rest)
{
	lm_q_t q = 0;

	setup();
	poke(UB(0764112), 0xffff0004u);
	poke(UB(0764112), 5);
	LM_CHECK(refused(lm_mem_write(UB(0764112), 6), LM_WINDOW_UNIBUS));
	LM_CHECK(refused(lm_mem_read(UB(0764112), &q), LM_WINDOW_UNIBUS));
}

LM_TEST(dev_mouse_beeper_timer_and_other_unibus_registers)
{
	static const uint32_t refused_both[] = {0764100, 0764102, 0764124,
	    0764150, 0764156, 0766040, 0766042, 0764126};
	lm_q_t q = 1;

	setup();
	lm_devices_power_on();
	LM_CHECK(peek(UB(0764104)) == 0 && peek(UB(0764106)) == 0);
	LM_CHECK(refused(lm_mem_write(UB(0764104), 0), LM_WINDOW_UNIBUS));
	LM_CHECK(refused(lm_mem_write(UB(0764106), 0), LM_WINDOW_UNIBUS));
	poke(UB(0764110), 1);
	LM_CHECK(refused(lm_mem_read(UB(0764110), &q), LM_WINDOW_UNIBUS));
	for (size_t i = 0; i < sizeof refused_both / sizeof refused_both[0];
	    i++) {
		LM_CHECK(refused(lm_mem_read(UB(refused_both[i]), &q),
		    LM_WINDOW_UNIBUS));
		LM_CHECK(refused(lm_mem_write(UB(refused_both[i]), 0),
		    LM_WINDOW_UNIBUS));
	}
}

/*
 * Without a device record (section 8) the TV control register, the mouse
 * registers and the clock latch are unknown: their uses stop until a write
 * of 377760, never for the mouse, until a clock read for the latch.
 */
LM_TEST(dev_without_a_device_record_control_mouse_and_latch_stop_until_defined)
{
	static lm_device_record_t record;
	lm_q_t q = 0;

	setup();
	LM_CHECK(refused(lm_mem_read(XBUS + 0377760, &q), LM_WINDOW_IO_SPACE) &&
	    strstr(lm_devices_refusal(), "device record") != NULL);
	LM_CHECK(refused(lm_mem_read(UB(0764104), &q), LM_WINDOW_UNIBUS) &&
	    strstr(lm_devices_refusal(), "device record") != NULL);
	LM_CHECK(refused(lm_mem_read(UB(0764106), &q), LM_WINDOW_UNIBUS));
	LM_CHECK(refused(lm_mem_read(UB(0764122), &q), LM_WINDOW_UNIBUS) &&
	    strstr(lm_devices_refusal(), "device record") != NULL);
	/* The tick's test of bit 3 stops, and the tick stays due. */
	vm.state.vtime = 16667u;
	LM_CHECK(!lm_devices_tick(&vm, &in) &&
	    vm.state.stop.reason == LM_STOP_UNIMPLEMENTED &&
	    strstr(vm.state.stop.what, "device record") != NULL &&
	    vm.state.next_tick == 16667u);
	/* A clock read sets the latch; a write of 377760 stores the control. */
	vm.state.vtime = 0x12345678u;
	LM_CHECK(peek(UB(0764120)) == 0x5678u && peek(UB(0764122)) == 0x1234u);
	poke(XBUS + 0377760, 4);
	LM_CHECK(peek(XBUS + 0377760) == 4);
	LM_CHECK(lm_devices_tick(&vm, &in) &&
	    vm.state.next_tick == (0x12345679u / 16667u + 1u) * 16667u);
	/* The mouse stays unknown, and so does the TV memory: no record. */
	LM_CHECK(refused(lm_mem_read(UB(0764104), &q), LM_WINDOW_UNIBUS));
	LM_CHECK(!lm_devices_save(&record));
}

/* --- The tick -------------------------------------------------------------- */

LM_TEST(dev_tick_without_the_frame_interrupt_only_moves_next_tick)
{
	setup();
	lm_devices_power_on();
	vm.state.vtime = 3u * 16667u;
	vm.state.next_tick = 16667u;
	vm.state.tv_clock_counter = 5;
	LM_CHECK(lm_devices_tick(&vm, &in));
	LM_CHECK(vm.state.next_tick == 4u * 16667u &&
	    vm.state.tv_clock_counter == 5 && !vm.state.sb_request);
}

LM_TEST(dev_tick_with_the_frame_interrupt_counts_down_the_clock)
{
	setup();
	poke(XBUS + 0377760, 010);
	vm.state.vtime = 16667u;
	vm.state.tv_clock_counter = 2;
	LM_CHECK(lm_devices_tick(&vm, &in) && vm.state.tv_clock_counter == 1);
	/* At 0 it reloads from A-TV-CLOCK-RATE and, with M-SBS-CLOCK, breaks. */
	vm.state.tv_clock_counter = 0;
	vm.a_memory[120] = 6;
	LM_CHECK(lm_devices_tick(&vm, &in) && vm.state.tv_clock_counter == 5 &&
	    !vm.state.sb_request);
	vm.state.tv_clock_counter = 0xffffffffu;
	vm.a_memory[A_INDEX(LM_MVAR_SEQUENCE_BREAK_SOURCE_ENABLE)] = 010;
	LM_CHECK(lm_devices_tick(&vm, &in) && vm.state.tv_clock_counter == 5 &&
	    vm.state.sb_request);
	/* A set cursor state needs TRACK-MOUSE; the tick stays due. */
	vm.a_memory[A_INDEX(LM_AVAR_MOUSE_CURSOR_STATE)] = 1;
	vm.state.next_tick = 16667u;
	LM_CHECK(!lm_devices_tick(&vm, &in) &&
	    vm.state.stop.reason == LM_STOP_UNIMPLEMENTED &&
	    strstr(vm.state.stop.what, "TRACK-MOUSE") != NULL &&
	    vm.state.next_tick == 16667u && vm.state.tv_clock_counter == 5);
}

/* --- The keyboard (section 3.2) -------------------------------------------- */

/* System 100's channel at 500 with its buffer at 200-400 (3.1). */
static void
keyboard_channel(uint32_t in_ptr, uint32_t out_ptr)
{
	poke(0400 + 10, 0500);
	poke(0500 + 1, 0);
	poke(0500 + 2, 0260);
	poke(0500 + 3, 077772045);
	poke(0500 + 4, 040 | 1u << 18 | 1u << 19);
	poke(0500 + 5, 077772040);
	poke(0500 + 6, 0200);
	poke(0500 + 7, 0400);
	poke(0500 + 8, in_ptr);
	poke(0500 + 9, out_ptr);
	poke(UB(0764112), 4);
}

LM_TEST(dev_kbd_delivers_the_worked_example)
{
	setup();
	lm_devices_power_on();
	keyboard_channel(0200, 0200);
	LM_CHECK(lm_kbd_deliver(&vm, &in, 015) == LM_DELIVERY_DONE);
	LM_CHECK(peek(0200) == 015 && peek(0500 + 8) == 0201 &&
	    vm.state.events_delivered == 1 && !vm.state.sb_request);
}

LM_TEST(dev_kbd_wraps_and_loses_a_code_when_the_buffer_is_full)
{
	setup();
	lm_devices_power_on();
	keyboard_channel(0376, 0201);
	LM_CHECK(lm_kbd_deliver(&vm, &in, 1) == LM_DELIVERY_DONE &&
	    peek(0500 + 8) == 0377);
	LM_CHECK(lm_kbd_deliver(&vm, &in, 2) == LM_DELIVERY_DONE &&
	    peek(0377) == 2 && peek(0500 + 8) == 0200);
	poke(0500 + 9, 0200);
	poke(0500 + 8, 0377);
	LM_CHECK(lm_kbd_deliver(&vm, &in, 3) == LM_DELIVERY_DONE &&
	    peek(0377) == 3 && peek(0500 + 8) == 0377 &&
	    vm.state.events_delivered == 3);
}

LM_TEST(dev_kbd_requests_a_break_only_from_the_buffer_end_word)
{
	setup();
	lm_devices_power_on();
	keyboard_channel(0200, 0200);
	vm.a_memory[A_INDEX(LM_MVAR_SEQUENCE_BREAK_SOURCE_ENABLE)] = 2;
	LM_CHECK(lm_kbd_deliver(&vm, &in, 1) == LM_DELIVERY_DONE &&
	    !vm.state.sb_request);
	poke(0500 + 7, 0400 | 1u << 19);
	LM_CHECK(lm_kbd_deliver(&vm, &in, 2) == LM_DELIVERY_DONE &&
	    vm.state.sb_request && peek(0500 + 8) == 0202);
}

LM_TEST(dev_kbd_waits_until_the_csr_and_the_channel_list_are_set)
{
	setup();
	lm_devices_power_on();
	/* The CSR unwritten. */
	LM_CHECK(lm_kbd_deliver(&vm, &in, 1) == LM_DELIVERY_WAITS);
	keyboard_channel(0200, 0200);
	poke(0400 + 10, 0);
	LM_CHECK(lm_kbd_deliver(&vm, &in, 1) == LM_DELIVERY_WAITS &&
	    peek(0200) == 0 && vm.state.events_delivered == 0);
	poke(0400 + 10, 0500);
	poke(UB(0764112), 5);  /* mouse via keyboard: bit 2 set too */
	LM_CHECK(lm_kbd_deliver(&vm, &in, 1) == LM_DELIVERY_DONE);
}

LM_TEST(dev_kbd_without_a_device_record_stops)
{
	setup();
	LM_CHECK(lm_kbd_deliver(&vm, &in, 1) == LM_DELIVERY_STOPPED &&
	    vm.state.stop.reason == LM_STOP_UNIMPLEMENTED);
}

LM_TEST(dev_kbd_refuses_other_channel_layouts)
{
	setup();
	lm_devices_power_on();
	keyboard_channel(0200, 0200);
	poke(0500 + 2, 0261);
	LM_CHECK(lm_kbd_deliver(&vm, &in, 1) == LM_DELIVERY_STOPPED &&
	    vm.state.stop.reason == LM_STOP_HALT);
	poke(0500 + 1, 0500);  /* a loop */
	LM_CHECK(lm_kbd_deliver(&vm, &in, 1) == LM_DELIVERY_STOPPED &&
	    vm.state.stop.reason == LM_STOP_FAULT);
	keyboard_channel(0200, 0200);
	poke(0500 + 4, 040 | 1u << 16);
	LM_CHECK(lm_kbd_deliver(&vm, &in, 1) == LM_DELIVERY_STOPPED &&
	    vm.state.stop.reason == LM_STOP_UNIMPLEMENTED &&
	    vm.state.stop.address == 0504);
	keyboard_channel(0200, 0200);
	poke(0500 + 5, 077772042);
	LM_CHECK(lm_kbd_deliver(&vm, &in, 1) == LM_DELIVERY_STOPPED &&
	    vm.state.stop.address == 0505 && peek(0200) == 0);
}

/* --- The TV dump (6.3) ----------------------------------------------------- */

LM_TEST(dev_tv_dump_writes_a_p4_pbm_with_pixel_0_in_bit_7)
{
	static uint8_t buf[32 + 963 * 96];
	FILE *f;
	size_t n;
	const char header[] = "P4\n768 963\n";

	setup();
	f = tmpfile();
	LM_CHECK(f != NULL && !lm_tv_dump(&vm, f));
	lm_devices_power_on();
	poke(XBUS + 0, 1);                       /* line 0, pixel 0 */
	poke(XBUS + 1, 0x80000000u);             /* line 0, pixel 63 */
	poke(XBUS + 962 * 24 + 23, 0x00000102u); /* line 962, pixels 737, 744 */
	rewind(f);
	LM_CHECK(lm_tv_dump(&vm, f));
	rewind(f);
	n = fread(buf, 1, sizeof buf, f);
	fclose(f);
	LM_CHECK(n == sizeof header - 1 + 963u * 96u);
	LM_CHECK(memcmp(buf, header, sizeof header - 1) == 0);
	{
		const uint8_t *px = buf + sizeof header - 1;
		size_t ones = 0;

		LM_CHECK(px[0] == 0x80 && px[7] == 0x01);
		LM_CHECK(px[962 * 96 + 92] == 0x40 && px[962 * 96 + 93] == 0x80);
		for (size_t i = 0; i < 963u * 96u; i++)
			ones += px[i] != 0;
		LM_CHECK(ones == 4);
	}
}
