/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_MICRO_H
#define LM_TOOL_MICRO_H

/*
 * lm micro-record [--start N] --steps N [--digest K] [--events LOG] PROM DISK OUT
 *   Powers T0 on with the PROM and disk images and writes its micro
 *   record (docs/micro-record.md) of the window of N steps from START
 *   (default 0) to OUT, which must not exist; D lines every K steps when
 *   K is given. 0 when the window is complete, 1 when T0 stopped first
 *   (the stop is reported on stderr), 2 on a usage error or refusal.
 *
 * --events LOG, for micro-record and boot (and lm trace), replays the
 *   reference's recorded event log LOG (docs/reference.md, Deterministic
 *   mode): the run loop delivers its keyboard words, mouse events and packets at their boundaries as
 *   the reference does (lm_micro_machine_replay). A log holding anything
 *   else, or refused by the reader's checks, is refused before the run.
 *
 * lm micro-compare [--start N] REFERENCE T0
 *   Compares the reference's record with T0's and reports the first
 *   divergence (micro_record.h); START is the window's first step. 0 when
 *   the records are the same, 1 when they differ or one is incomplete, 2
 *   when a record is refused.
 *
 * lm boot [--steps N] [--boundaries B] [--screen OUT] [--events LOG | --interactive] PROM DISK
 *   Powers T0 on with the PROM and disk images and runs it, under the
 *   reference's deterministic time unless --interactive asks for the
 *   host's (docs/microcode-engine.md 9.1, 9.2), until it has taken N
 *   steps, until it stands at boundary B (the reference's stop_at B), or
 *   until it stops; at least one of N and B is given, and N bounds a run
 *   to B that never gets there. Prints the stop, the counts (steps,
 *   icount, vtime, the logged events delivered) and the TV's mode
 *   register, whose bit 2 says how the
 *   screen shows. With --screen it writes the screen's 963 lines to OUT,
 *   which must not exist, as the reference's usim.pbm (lm_cadr_tv_pbm),
 *   whatever ended the run; a failed write leaves it partial, an interrupted run
 *   leaves it empty. 0 when the step count or the boundary ended the run,
 *   1 when the machine stopped first, 2 on a usage error, a refused image
 *   or file, or a failed write.
 */

int lm_micro_record_main(int argc, char **argv);
int lm_micro_compare_main(int argc, char **argv);
int lm_boot_main(int argc, char **argv);

#endif
