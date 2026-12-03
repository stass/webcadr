/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_BOOT_H
#define LM_TOOL_BOOT_H

/*
 * `lm boot DISK [--state OUT]` (docs/lockstep.md 5.5): boots the disk
 * image with deterministic time and prints the entry, or the stop; with
 * --state writes the booted machine as a state image. Takes the arguments
 * after the command name and returns the exit status: 0 booted (and
 * written), 1 the boot stopped, 2 refused input or a failed write.
 */
int lm_boot_main(int argc, char **argv);

#endif
