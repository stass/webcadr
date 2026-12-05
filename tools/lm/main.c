/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* The lm command line tool. */

#include <stdio.h>
#include <string.h>

#include "band.h"
#include "census.h"
#include "compile.h"
#include "cut.h"
#include "disasm.h"
#include "label.h"
#include "micro.h"
#include "peer_chudp.h"
#include "state.h"
#include "trace.h"
#include "ucensus.h"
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
	    "       lm micro-record [--start N] --steps N [--digest K] [--events LOG] PROM DISK OUT\n"
	    "       lm micro-compare [--start N] REFERENCE T0\n"
	    "       lm boot [--steps N] [--boundaries B] [--screen OUT] [--events LOG | --interactive]\n"
	    "               [--load-state IN] [--save-state OUT] [--save-state-at B:OUT ...]\n"
	    "               [--measure OUT] PROM DISK\n"
	    "       lm state IMAGE\n"
	    "       lm state --rewrite IN OUT\n"
	    "       lm state-diff [--max N] A B\n"
	    "       lm cut [--start N] --steps N [--events LOG] [--load-state IN] PROM DISK\n"
	    "       lm trace [--full N] [--interval K] [--events LOG] --count N PROM DISK OUT\n"
	    "       lm trace-compare REFERENCE T0\n"
	    "       lm ucensus prom PROM\n"
	    "       lm ucensus imem IMEM [COUNT]\n"
	    "       lm compile [--capacity BYTES] --prom PROM --disk DISK -o MODULE\n"
	    "       lm compile [--capacity BYTES] --control-store FILE -o MODULE\n"
	    "       lm peer --chudp --peer-pack PACK [--start-time 'YYYY-MM-DD HH:MM:SS']\n"
	    "               [--bridgeport N] [--bridgeport-local N] [--seconds N] [--peer-trace]\n",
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
	if (argc >= 2 && strcmp(argv[1], "micro-record") == 0)
		return lm_micro_record_main(argc - 2, argv + 2);
	if (argc >= 2 && strcmp(argv[1], "micro-compare") == 0)
		return lm_micro_compare_main(argc - 2, argv + 2);
	if (argc >= 2 && strcmp(argv[1], "state") == 0)
		return lm_state_main(argc - 2, argv + 2);
	if (argc >= 2 && strcmp(argv[1], "state-diff") == 0)
		return lm_state_diff_main(argc - 2, argv + 2);
	if (argc >= 2 && strcmp(argv[1], "cut") == 0)
		return lm_cut_main(argc - 2, argv + 2);
	if (argc >= 2 && strcmp(argv[1], "boot") == 0)
		return lm_boot_main(argc - 2, argv + 2);
	if (argc >= 2 && strcmp(argv[1], "trace") == 0)
		return lm_trace_main(argc, argv);
	if (argc >= 2 && strcmp(argv[1], "trace-compare") == 0)
		return lm_trace_compare_main(argc, argv);
	if (argc >= 2 && strcmp(argv[1], "peer") == 0)
		return lm_peer_main(argc - 2, argv + 2);
	if (argc >= 2 && strcmp(argv[1], "ucensus") == 0)
		return lm_ucensus_main(argc - 2, argv + 2);
	if (argc >= 2 && strcmp(argv[1], "compile") == 0)
		return lm_compile_main(argc - 2, argv + 2);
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
