/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* The lm command line tool. */

#include <stdio.h>
#include <string.h>

#include "band.h"
#include "boot.h"
#include "census.h"
#include "disasm.h"
#include "fixture.h"
#include "label.h"
#include "lockstep_main.h"
#include "state.h"
#include "lm/core.h"

static int
usage(void)
{
	fputs("usage: lm --version\n"
	    "       lm label IMAGE\n"
	    "       lm disasm WORDS ADDRESS\n"
	    "       lm disasm --band IMAGE BAND ADDRESS\n"
	    "       lm band IMAGE NAME [PAGES]\n"
	    "       lm census IMAGE BAND\n"
	    "       lm state IMAGE\n"
	    "       lm state --rewrite IN OUT\n"
	    "       lm fixture ENTRY EXIT FRAMES TRACE DIR\n"
	    "       lm boot DISK [--state OUT] [--compare REF]\n"
	    "       lm run [--replay LOG] [--disk DISK] [--dump FILE] IMAGE M\n"
	    "       lm trace [--replay LOG] [--disk DISK] [--full] IMAGE M\n"
	    "       lm compare [--replay LOG] TRACE IMAGE [CHECKPOINT...]\n",
	    stderr);
	return 2;
}

static int
run(int argc, char **argv)
{
	if (argc == 2 && strcmp(argv[1], "--version") == 0) {
		puts(lm_version());
		return 0;
	}
	if (argc == 3 && strcmp(argv[1], "label") == 0)
		return lm_label_main(argv[2]);
	if (argc == 4 && strcmp(argv[1], "disasm") == 0)
		return lm_disasm_main(argv[2], argv[3]);
	if (argc == 6 && strcmp(argv[1], "disasm") == 0 &&
	    strcmp(argv[2], "--band") == 0)
		return lm_disasm_band_main(argv[3], argv[4], argv[5]);
	if (argc == 4 && strcmp(argv[1], "census") == 0)
		return lm_census_main(argv[2], argv[3]);
	if ((argc == 4 || argc == 5) && strcmp(argv[1], "band") == 0)
		return lm_band_main(argv[2], argv[3], argc == 5 ? argv[4] : NULL);
	if (argc == 3 && strcmp(argv[1], "state") == 0)
		return lm_state_main(argv[2]);
	if (argc == 5 && strcmp(argv[1], "state") == 0 &&
	    strcmp(argv[2], "--rewrite") == 0)
		return lm_state_rewrite_main(argv[3], argv[4]);
	if (argc == 7 && strcmp(argv[1], "fixture") == 0)
		return lm_fixture_main(argv[2], argv[3], argv[4], argv[5],
		    argv[6]);
	if (argc >= 2 && strcmp(argv[1], "boot") == 0)
		return lm_boot_main(argc - 2, argv + 2);
	if (argc >= 2 && strcmp(argv[1], "run") == 0)
		return lm_run_main(argc - 2, argv + 2);
	if (argc >= 2 && strcmp(argv[1], "trace") == 0)
		return lm_trace_main(argc - 2, argv + 2);
	if (argc >= 2 && strcmp(argv[1], "compare") == 0)
		return lm_compare_main(argc - 2, argv + 2);
	return usage();
}

/*
 * Every subcommand's report reaches stdout through this one exit: a write
 * that failed (a closed or full stdout) fails the command, whatever the
 * subcommand returned.
 */
int
main(int argc, char **argv)
{
	int status = run(argc, argv);

	if (fflush(stdout) != 0 || ferror(stdout)) {
		fputs("lm: write error on standard output\n", stderr);
		return 1;
	}
	return status;
}
