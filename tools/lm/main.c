/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The lm command line tool.
 *
 * Every command is one row of the command table below: its name, whether
 * it is a developer command (lm dev NAME), its entry, its synopsis, the
 * options it takes and the text of its help. The usage lines, `lm help`
 * and each command's help are printed from the table, and main parses a
 * command's arguments against its row: the command gets its options by
 * the ids its row gives them, with their values, and its operands
 * (cli.h). An option's name and whether it takes a value are written
 * only in its row, so the help and the parser cannot differ.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "band.h"
#include "census.h"
#include "cli.h"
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
#include "lm/site_table.h"

/*
 * An option: its id in the command's own enum (cli.h), its name, the name
 * of its value (NULL for a switch) and what it does.
 */
typedef struct option {
	int id;
	const char *name;
	const char *value;
	const char *help;
} option_t;

#define MAX_FORMS 3

typedef struct command {
	const char *name;
	bool dev;                     /* run as lm dev NAME, listed by lm help dev */
	int (*run)(const lm_cli_args_t *args);
	const char *summary;          /* one line, for the command lists */
	const char *forms[MAX_FORMS]; /* what follows "lm NAME" in the synopsis */
	size_t min_args, max_args;    /* operands: arguments other than options and their values */
	const char *about;            /* what it does, and its arguments */
	const option_t *options;      /* ends at a NULL name */
	const char *example;
} command_t;

static int
run_label(const lm_cli_args_t *args)
{
	char *const *operand = args->operands;

	return args->noperands == 1 ? lm_label_main(operand[0]) : LM_EXIT_USAGE;
}

static int
run_band(const lm_cli_args_t *args)
{
	size_t n = args->noperands;
	char *const *operand = args->operands;

	return n == 2 || n == 3 ? lm_band_main(operand[0], operand[1], n == 3 ? operand[2] : NULL) : LM_EXIT_USAGE;
}

static int
run_census(const lm_cli_args_t *args)
{
	char *const *operand = args->operands;

	return args->noperands == 2 ? lm_census_main(operand[0], operand[1]) : LM_EXIT_USAGE;
}

/*
 * The options of the commands whose entry is here. Each is the only option
 * of its row, so the entries take it without reading its id.
 */
enum {
	DISASM_OPT_BAND,
	STATE_OPT_REWRITE,
};

static int
run_disasm(const lm_cli_args_t *args)
{
	char *const *operand = args->operands;

	if (args->noperands != 2 || args->noptions > 1)
		return LM_EXIT_USAGE;
	if (args->noptions == 0)
		return lm_disasm_main(operand[0], operand[1]);
	return lm_disasm_band_main(args->options[0].value, operand[0], operand[1]);
}

static int
run_state(const lm_cli_args_t *args)
{
	return args->noperands == 1 ? lm_state_show(args->operands[0]) : LM_EXIT_USAGE;
}

static int
run_state_rewrite(const lm_cli_args_t *args)
{
	if (args->noperands != 1 || args->noptions != 1)
		return LM_EXIT_USAGE;
	return lm_state_rewrite(args->options[0].value, args->operands[0]);
}

#define NO_OPTIONS ((const option_t[]){{0}})

/* The options of lm boot; lm dev boot takes these and the developer ones. */
#define BOOT_OPTIONS \
	{LM_BOOT_OPT_STEPS, "--steps", "N", "stop after N microinstruction steps of this run"}, \
	{LM_BOOT_OPT_BOUNDARIES, "--boundaries", "B", "stop when the machine stands at boundary B, counted from power-on"}, \
	{LM_BOOT_OPT_SCREEN, "--screen", "OUT", "write the screen at the stop to OUT as a PBM image"}, \
	{LM_BOOT_OPT_EVENTS, "--events", "LOG", "replay the inputs (keys, mouse, packets) of an event log, as recorded by --record"}, \
	{LM_BOOT_OPT_INTERACTIVE, "--interactive", NULL, "run on the host's clock instead of the deterministic one (not with --events, --record or --start-time)"}, \
	{LM_BOOT_OPT_LOAD_STATE, "--load-state", "IN", "start from a saved state image instead of power-on"}, \
	{LM_BOOT_OPT_SAVE_STATE, "--save-state", "OUT", "save the machine's state to OUT at the stop"}, \
	{LM_BOOT_OPT_SAVE_DISK, "--save-disk", "OUT", "write the disk, with the run's writes, to OUT at the stop"}, \
	{LM_BOOT_OPT_RECORD, "--record", "LOG", "record the inputs delivered as an event log (not with --load-state)"}, \
	{LM_BOOT_OPT_PEER_PACK, "--peer-pack", "PACK", "attach the Chaosnet file server, serving the pack PACK (make pack builds one)"}, \
	{LM_BOOT_OPT_PEER, "--peer", NULL, "attach the Chaosnet file server, with a pack only when --peer-pack gives one: the time, logging in, uploads and downloads"}, \
	{LM_BOOT_OPT_START_TIME, "--start-time", "TIME", "the file server's clock at the start, 'YYYY-MM-DD HH:MM:SS'; needed with --upload or --download-dir unless --interactive"}, \
	{LM_BOOT_OPT_UPLOAD, "--upload", "FILE", "offer the host file FILE to the guest through the file server (repeatable)"}, \
	{LM_BOOT_OPT_DOWNLOAD_DIR, "--download-dir", "DIR", "keep the files the guest writes through the file server in the host directory DIR"}, \
	{LM_BOOT_OPT_DOWNLOAD_LIMIT, "--download-limit", "BYTES", "the largest file the guest may write to DIR (at most 16 MiB)"}, \
	{LM_BOOT_OPT_PEER_TRACE, "--peer-trace", NULL, "print the file server's packets on stderr"}, \
	{LM_BOOT_OPT_SITE, "--site", "NAME", "give the Chaosnet interface the address of site NAME (" LM_SITE_NAMES ") instead of the one the disk's pack name selects (not with --load-state)"}

static const char boot_about[] =
    "Runs the machine from power-on (or from a state image) with no display,\n"
    "until it has taken N steps, until it stands at boundary B, or until it\n"
    "stops. At least one of --steps and --boundaries is needed. A step is one\n"
    "microinstruction. A boundary is the start of a macroinstruction:\n"
    "boundary B is the one before macroinstruction B, counted from power-on.\n"
    "\n"
    "Prints the stop, then steps, icount (macroinstructions executed), vtime\n"
    "(the machine's clock in microseconds), the inputs delivered, the TV mode\n"
    "register and the digest of the boundaries passed. icount and vtime stay\n"
    "0 for the first few million steps, while the PROM loads the microcode\n"
    "and the microcode starts the Lisp world. When stderr is a terminal a\n"
    "progress line shows the boundary, the steps and the rate.\n"
    "\n"
    "Files lm writes must not exist: lm never overwrites a file.\n"
    "\n"
    "Arguments:\n"
    "  PROM  the boot PROM image: tests/fixtures/100/microload/promh.mcr\n"
    "  DISK  a release disk image, uncompressed (gunzip\n"
    "        disk-sys-100-0.img.gz); lm reads it and never writes it. Its\n"
    "        label's pack name selects the site (" LM_SITE_NAMES "): the\n"
    "        interface's address, and the file server's address and zone.\n"
    "        A state image keeps the address it was saved with; when no\n"
    "        site has it, the file server is refused and the machine runs\n"
    "        isolated.\n";

static const command_t commands[] = {
    {.name = "label",
     .summary = "print a disk image's label and partition table",
     .run = run_label,
     .forms = {"IMAGE"},
     .min_args = 1, .max_args = 1,
     .about = "Prints the label of a disk image: the pack, the microload and band in\n"
              "use, and each partition with its name, start and size.\n"
              "\n"
              "Arguments:\n"
              "  IMAGE  a raw disk image, uncompressed, such as disk-sys-100-0.img\n",
     .options = NO_OPTIONS,
     .example = "lm label disk-sys-100-0.img"},
    {.name = "band",
     .summary = "decode a band: header, regions, page census",
     .run = run_band,
     .forms = {"IMAGE BAND [PAGES]"},
     .min_args = 2, .max_args = 3,
     .about = "Decodes a band, a partition holding a saved Lisp world: its header, its\n"
              "region tables and the pages each region uses.\n"
              "\n"
              "Arguments:\n"
              "  IMAGE  a raw disk image, uncompressed\n"
              "  BAND   a partition name as lm label lists them, such as LOD2\n"
              "  PAGES  also write the band's memory to the new file PAGES: the whole\n"
              "         virtual address space, 2^16 pages of 1024 bytes\n",
     .options = NO_OPTIONS,
     .example = "lm band disk-sys-100-0.img LOD2"},
    {.name = "census",
     .summary = "census the compiled functions (FEFs) of a band",
     .run = run_census,
     .forms = {"IMAGE BAND"},
     .min_args = 2, .max_args = 2,
     .about = "The FEF census of a band: walks the regions of the area\n"
              "MACRO-COMPILED-PROGRAM, checks each compiled function (FEF) and counts\n"
              "its macroinstructions by operation.\n"
              "\n"
              "Arguments:\n"
              "  IMAGE  a raw disk image, uncompressed\n"
              "  BAND   a partition name as lm label lists them, such as LOD2\n",
     .options = NO_OPTIONS,
     .example = "lm census disk-sys-100-0.img LOD2"},
    {.name = "disasm",
     .summary = "disassemble a compiled function (FEF)",
     .run = run_disasm,
     .forms = {"WORDS ADDRESS", "--band IMAGE BAND ADDRESS"},
     .min_args = 2, .max_args = 2,
     .about = "Prints the header, the argument list and the macroinstructions of the\n"
              "compiled function (FEF) at ADDRESS, read from a word file or a band.\n"
              "\n"
              "Arguments:\n"
              "  ADDRESS  the octal virtual address of the FEF's first word\n"
              "  WORDS    a word file: one \"ADDRESS WORD\" pair per line, both octal,\n"
              "           blank lines and text from # to the end of a line ignored\n"
              "  IMAGE    a raw disk image, uncompressed\n"
              "  BAND     a partition name as lm label lists them, such as LOD2\n",
     .options = (const option_t[]){
         {DISASM_OPT_BAND, "--band", "IMAGE", "read the words from band BAND of the disk image IMAGE"},
         {0}},
     .example = "lm disasm --band disk-sys-100-0.img LOD2 27500000"},
    {.name = "boot",
     .summary = "run the machine headless, from power-on or a state image",
     .run = lm_boot_main,
     .forms = {"[OPTIONS] PROM DISK"},
     .min_args = 2, .max_args = 2,
     .about = boot_about,
     .options = (const option_t[]){BOOT_OPTIONS, {0}},
     .example = "lm boot --boundaries 150000000 --screen listener.pbm \\\n"
                "      tests/fixtures/100/microload/promh.mcr disk-sys-100-0.img"},
    {.name = "state",
     .summary = "check a state image and summarise it",
     .run = run_state,
     .forms = {"IMAGE"},
     .min_args = 1, .max_args = 1,
     .about = "Checks a state image (a machine saved by lm boot --save-state or the\n"
              "web page) against every rule of docs/state-contract.md and prints what\n"
              "it holds.\n"
              "\n"
              "Arguments:\n"
              "  IMAGE  a state image file\n",
     .options = NO_OPTIONS,
     .example = "lm state listener.lmstate"},
    {.name = "state-diff",
     .summary = "compare two state images field by field",
     .run = lm_state_diff_main,
     .forms = {"[--max N] A B"},
     .min_args = 2, .max_args = 2,
     .about = "Prints every field in which two state images differ, one line each,\n"
              "then the number of differences. Exits 0 when the images are the same,\n"
              "1 when they differ, 2 when one is refused.\n"
              "\n"
              "Arguments:\n"
              "  A, B  the state images\n",
     .options = (const option_t[]){
         {LM_STATE_DIFF_OPT_MAX, "--max", "N", "print at most N differences (default 50)"},
         {0}},
     .example = "lm state-diff before.lmstate after.lmstate"},
    {.name = "peer",
     .summary = "serve a file pack to usim over Chaosnet (CHUDP)",
     .run = lm_peer_main,
     .forms = {"--chudp [--peer-pack PACK] [OPTIONS]"},
     .min_args = 0, .max_args = 0,
     .about = "Runs the Chaosnet file server on its own, for a usim reached through\n"
              "its CHUDP bridge on 127.0.0.1, until interrupted or --seconds pass.\n"
              "--chudp is needed; without --peer-pack it serves no pack. It has\n"
              "no disk to read a pack name from, so --site names the site whose\n"
              "addresses and zone it takes; usim must be configured with that\n"
              "site's host address.\n",
     .options = (const option_t[]){
         {LM_PEER_OPT_CHUDP, "--chudp", NULL, "talk CHUDP over UDP on 127.0.0.1"},
         {LM_PEER_OPT_PEER_PACK, "--peer-pack", "PACK", "the pack of files to serve (make pack builds one)"},
         {LM_PEER_OPT_START_TIME, "--start-time", "TIME", "the server's clock at the start, 'YYYY-MM-DD HH:MM:SS' (default: the host's)"},
         {LM_PEER_OPT_BRIDGEPORT, "--bridgeport", "N", "this server's CHUDP port (default 42042)"},
         {LM_PEER_OPT_BRIDGEPORT_LOCAL, "--bridgeport-local", "N", "usim's CHUDP port (default 42043)"},
         {LM_PEER_OPT_SECONDS, "--seconds", "N", "stop after N seconds"},
         {LM_PEER_OPT_PEER_TRACE, "--peer-trace", NULL, "print the packets on stderr"},
         {LM_PEER_OPT_SITE, "--site", "NAME", "serve as site NAME's server (" LM_SITE_NAMES "; default MIT)"},
         {0}},
     .example = "lm peer --chudp --peer-pack build/pack/sys-100-0.lmpk"},

    {.name = "boot",
     .dev = true,
     .summary = "lm boot with the measurement and the images on the way",
     .run = lm_boot_main,
     .forms = {"[OPTIONS] PROM DISK"},
     .min_args = 2, .max_args = 2,
     .about = boot_about,
     .options = (const option_t[]){
         BOOT_OPTIONS,
         {LM_BOOT_OPT_MEASURE, "--measure", "OUT", "write the run's measurement (docs/lockstep.md) to OUT"},
         {LM_BOOT_OPT_SAVE_STATE_AT, "--save-state-at", "B:OUT", "save the state at boundary B to OUT (repeatable, B increasing)"},
         {0}},
     .example = "lm dev boot --boundaries 3000 --save-state-at 1000:a.lmstate PROM DISK"},
    {.name = "state",
     .dev = true,
     .summary = "rewrite a state image as lm writes it",
     .run = run_state_rewrite,
     .forms = {"--rewrite IN OUT"},
     .min_args = 1, .max_args = 1,
     .about = "Reads the state image IN and writes it again to the new file OUT.\n",
     .options = (const option_t[]){
         {STATE_OPT_REWRITE, "--rewrite", "IN", "the state image to rewrite"},
         {0}},
     .example = "lm dev state --rewrite old.lmstate new.lmstate"},
    {.name = "trace",
     .dev = true,
     .summary = "record the boundary trace of a run",
     .run = lm_trace_main,
     .forms = {"[OPTIONS] --count N PROM DISK OUT"},
     .min_args = 3, .max_args = 3,
     .about = "Writes the version 3 boundary trace of a run from power-on to the new\n"
              "file OUT (docs/microcode-engine.md 7.1). Exits 0 when boundary N was\n"
              "reached, 1 when the run stopped first.\n",
     .options = (const option_t[]){
         {LM_TRACE_OPT_COUNT, "--count", "N", "end at boundary N (needed)"},
         {LM_TRACE_OPT_FULL, "--full", "N", "write an I line for the first N boundaries only (default all)"},
         {LM_TRACE_OPT_INTERVAL, "--interval", "K", "write a D line every K boundaries (default 1000000)"},
         {LM_TRACE_OPT_EVENTS, "--events", "LOG", "replay an event log"},
         {0}},
     .example = "lm dev trace --count 100000 PROM DISK t0.trace"},
    {.name = "trace-compare",
     .dev = true,
     .summary = "compare a boundary trace with the reference's",
     .run = lm_trace_compare_main,
     .forms = {"REFERENCE T0"},
     .min_args = 2, .max_args = 2,
     .about = "Exits 0 when the traces' I and D lines are equal, 1 when they differ\n"
              "or one ends first, 2 when a trace is refused.\n",
     .options = NO_OPTIONS,
     .example = "lm dev trace-compare usim.trace t0.trace"},
    {.name = "micro-record",
     .dev = true,
     .summary = "record a window of microinstruction steps",
     .run = lm_micro_record_main,
     .forms = {"[OPTIONS] --steps N PROM DISK OUT"},
     .min_args = 3, .max_args = 3,
     .about = "Writes the micro record (docs/micro-record.md) of N steps from step\n"
              "START to the new file OUT. Exits 0 when the window is complete, 1 when\n"
              "the machine stopped first.\n",
     .options = (const option_t[]){
         {LM_MICRO_OPT_STEPS, "--steps", "N", "the window's length (needed)"},
         {LM_MICRO_OPT_START, "--start", "START", "the window's first step (default 0)"},
         {LM_MICRO_OPT_DIGEST, "--digest", "K", "write a D line every K steps"},
         {LM_MICRO_OPT_EVENTS, "--events", "LOG", "replay an event log"},
         {0}},
     .example = "lm dev micro-record --steps 100000 PROM DISK t0.micro"},
    {.name = "micro-compare",
     .dev = true,
     .summary = "compare a micro record with the reference's",
     .run = lm_micro_compare_main,
     .forms = {"[--start START] REFERENCE T0"},
     .min_args = 2, .max_args = 2,
     .about = "Reports the first divergence of two micro records. Exits 0 when they\n"
              "are the same, 1 when they differ or one is incomplete, 2 when one is\n"
              "refused.\n",
     .options = (const option_t[]){
         {LM_MICRO_OPT_START, "--start", "START", "the window's first step"},
         {0}},
     .example = "lm dev micro-compare usim.micro t0.micro"},
    {.name = "cut",
     .dev = true,
     .summary = "save and load the machine at every step of a window",
     .run = lm_cut_main,
     .forms = {"[OPTIONS] --steps N PROM DISK"},
     .min_args = 2, .max_args = 2,
     .about = "Cuts a run at every step of a window, saves and loads the machine\n"
              "there, and checks that the continued run matches the uncut one\n"
              "(docs/state-contract.md 7).\n",
     .options = (const option_t[]){
         {LM_CUT_OPT_STEPS, "--steps", "N", "the window's length (needed)"},
         {LM_CUT_OPT_START, "--start", "START", "the window's first step (default 0)"},
         {LM_CUT_OPT_EVENTS, "--events", "LOG", "replay an event log"},
         {LM_CUT_OPT_LOAD_STATE, "--load-state", "IN", "start from a state image"},
         {0}},
     .example = "lm dev cut --steps 1000 PROM DISK"},
    {.name = "ucensus",
     .dev = true,
     .summary = "classify the microinstructions of a microload",
     .run = lm_ucensus_main,
     .forms = {"prom PROM", "imem IMEM [COUNT]"},
     .min_args = 2, .max_args = 3,
     .about = "The census of what a step does with each control-store word\n"
              "(docs/microcode-engine.md 4.5), of the boot PROM or of a control-store\n"
              "file, of which the first COUNT words are loaded.\n",
     .options = NO_OPTIONS,
     .example = "lm dev ucensus imem tests/fixtures/100/microload/mcr1.imem"},
    {.name = "compile",
     .dev = true,
     .summary = "compile the microload to a WebAssembly module (T1)",
     .run = lm_compile_main,
     .forms = {"[OPTIONS] --prom PROM --disk DISK -o MODULE", "[OPTIONS] --control-store FILE -o MODULE"},
     .min_args = 0, .max_args = 0,
     .about = "The build-time compiler of docs/design-ucode-compiler.md: compiles the\n"
              "microload, read from the disk the PROM boots or from a control-store\n"
              "file, to the WebAssembly module MODULE.\n",
     .options = (const option_t[]){
         {LM_COMPILE_OPT_PROM, "--prom", "PROM", "the boot PROM image"},
         {LM_COMPILE_OPT_DISK, "--disk", "DISK", "the disk whose microload is compiled"},
         {LM_COMPILE_OPT_CONTROL_STORE, "--control-store", "FILE", "compile this control-store file instead"},
         {LM_COMPILE_OPT_OUT, "-o", "MODULE", "the module to write"},
         {LM_COMPILE_OPT_CAPACITY, "--capacity", "BYTES", "refuse a module larger than BYTES"},
         {LM_COMPILE_OPT_REPORT, "--report", "FILE", "write the compile report to FILE"},
         {LM_COMPILE_OPT_NO_INLINE_FORMS, "--no-inline-forms", NULL, "compile no form inline (tests only)"},
         {0}},
     .example = "lm dev compile --control-store \\\n"
                "      tests/fixtures/100/microload/mcr1.imem -o t1.wasm"},
};

#define NCOMMANDS (sizeof commands / sizeof commands[0])

static const char license_text[] =
    "lm is free software under the MIT License:\n"
    "\n"
    "Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>\n"
    "\n"
    "Permission is hereby granted, free of charge, to any person obtaining a copy\n"
    "of this software and associated documentation files (the \"Software\"), to deal\n"
    "in the Software without restriction, including without limitation the rights\n"
    "to use, copy, modify, merge, publish, distribute, sublicense, and/or sell\n"
    "copies of the Software, and to permit persons to whom the Software is\n"
    "furnished to do so, subject to the following conditions:\n"
    "\n"
    "The above copyright notice and this permission notice shall be included in all\n"
    "copies or substantial portions of the Software.\n"
    "\n"
    "THE SOFTWARE IS PROVIDED \"AS IS\", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR\n"
    "IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,\n"
    "FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE\n"
    "AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER\n"
    "LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,\n"
    "OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE\n"
    "SOFTWARE.\n"
    "\n"
    "The MIT CADR System 100 release that lm runs (the disk image, the boot PROM,\n"
    "the microload and the sources a file pack is built from) is licensed under\n"
    "the GNU Affero General Public License, version 3 or later. It is not part of\n"
    "lm and is not included in it: you obtain it separately. Its notices are in\n"
    "the release itself; the project's repository, github.com/stass/webcadr,\n"
    "keeps the licence text in tests/fixtures/COPYING.AGPL-3.0, the notice of the\n"
    "PROM and microload files it carries in tests/fixtures/README.md, and where\n"
    "each file comes from in profiles/100/sources.lock.\n";

static const command_t *
find_command(const char *name, bool dev)
{
	for (size_t i = 0; i < NCOMMANDS; i++)
		if (commands[i].dev == dev && strcmp(commands[i].name, name) == 0)
			return &commands[i];
	return NULL;
}

/* The option of c called by the first length characters of name, or NULL. */
static const option_t *
find_option(const command_t *c, const char *name, size_t length)
{
	for (const option_t *o = c->options; o->name != NULL; o++)
		if (strncmp(o->name, name, length) == 0 && o->name[length] == '\0')
			return o;
	return NULL;
}

static void
print_synopsis(FILE *f, const command_t *c)
{
	for (int i = 0; i < MAX_FORMS && c->forms[i] != NULL; i++)
		fprintf(f, "%s lm %s%s %s\n", i == 0 ? "usage:" : "      ", c->dev ? "dev " : "", c->name, c->forms[i]);
}

/* The column of the options' help, and the width it is wrapped to. */
#define HELP_COLUMN 25
#define HELP_WIDTH 79

/* Prints text from HELP_COLUMN on, broken at spaces into lines of at most HELP_WIDTH columns. */
static void
print_wrapped(const char *text)
{
	int column = HELP_COLUMN;

	while (*text != '\0') {
		int word = (int)strcspn(text, " ");

		if (column > HELP_COLUMN && column + 1 + word > HELP_WIDTH) {
			printf("\n%*s", HELP_COLUMN, "");
			column = HELP_COLUMN;
		} else if (column > HELP_COLUMN) {
			putchar(' ');
			column++;
		}
		printf("%.*s", word, text);
		column += word;
		text += word;
		text += strspn(text, " ");
	}
	putchar('\n');
}

static void
print_help(const command_t *c)
{
	print_synopsis(stdout, c);
	printf("\n%s", c->about);
	if (c->options[0].name != NULL) {
		puts("\nOptions:");
		for (const option_t *o = c->options; o->name != NULL; o++) {
			char flag[40];

			snprintf(flag, sizeof flag, "%s%s%s", o->name, o->value != NULL ? " " : "", o->value != NULL ? o->value : "");
			printf("  %-*s", HELP_COLUMN - 2, flag);
			print_wrapped(o->help);
		}
	}
	printf("\nExample:\n  %s\n", c->example);
}

static void
print_commands(FILE *f, bool dev)
{
	for (size_t i = 0; i < NCOMMANDS; i++)
		if (commands[i].dev == dev)
			fprintf(f, "  %-14s %s\n", commands[i].name, commands[i].summary);
}

static void
print_usage(FILE *f)
{
	fputs("usage: lm COMMAND [ARGUMENTS]\n"
	      "\n"
	      "lm runs and inspects the MIT CADR Lisp Machine's System 100 world:\n"
	      "disk images, bands, compiled functions and state images.\n"
	      "\n"
	      "Commands:\n",
	      f);
	print_commands(f, false);
	fputs("\n"
	      "  lm help COMMAND      the command's arguments and options (or lm COMMAND --help)\n"
	      "  lm help dev          the developer commands, run as lm dev COMMAND\n"
	      "  lm --version         the version and the release it runs\n"
	      "  lm --license         the licence of lm and of the release\n",
	      f);
}

static void
print_dev_usage(FILE *f)
{
	fputs("usage: lm dev COMMAND [ARGUMENTS]\n\nDeveloper commands, for the project's tests and builds:\n", f);
	print_commands(f, true);
	fputs("\n  lm help dev COMMAND  the command's arguments and options\n", f);
}

typedef enum parse {
	PARSE_RUN,
	PARSE_HELP,
	PARSE_REFUSED,
} parse_t;

/*
 * Parses the argc arguments after a command's name against its row into
 * args, whose arrays options and operands have room for argc entries
 * each. An argument that starts with '-', "-" alone aside, is an option:
 * --help or -h asks for the help, and any other must be one of the row's.
 * An option the row gives a value takes the next argument, whatever it
 * is, as its value; NAME=VALUE is refused for every option, so a value is
 * never split off a name. Every other argument is an operand, and the
 * operands must be as many as the row allows. A refusal names what was
 * wrong on stderr.
 */
static parse_t
parse_arguments(const command_t *c, int argc, char **argv, lm_cli_option_t *options, char **operands,
                lm_cli_args_t *args)
{
	const char *dev = c->dev ? "dev " : "";

	*args = (lm_cli_args_t){.options = options, .operands = operands};
	for (int i = 0; i < argc; i++) {
		const char *arg = argv[i];
		size_t length = strcspn(arg, "=");
		const option_t *o;

		if (arg[0] != '-' || arg[1] == '\0') {
			operands[args->noperands++] = argv[i];
			continue;
		}
		if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0)
			return PARSE_HELP;
		if ((o = find_option(c, arg, length)) == NULL) {
			fprintf(stderr, "lm %s%s: unknown option %s\n", dev, c->name, arg);
			return PARSE_REFUSED;
		}
		if (arg[length] == '=') {
			if (o->value == NULL)
				fprintf(stderr, "lm %s%s: %s takes no value\n", dev, c->name, o->name);
			else
				fprintf(stderr, "lm %s%s: %s takes its value as the next argument: %s %s\n", dev,
				        c->name, o->name, o->name, o->value);
			return PARSE_REFUSED;
		}
		if (o->value != NULL && i + 1 == argc) {
			fprintf(stderr, "lm %s%s: %s needs a value (%s)\n", dev, c->name, o->name, o->value);
			return PARSE_REFUSED;
		}
		options[args->noptions++] = (lm_cli_option_t){.id = o->id, .value = o->value != NULL ? argv[++i] : NULL};
	}
	if (args->noperands < c->min_args || args->noperands > c->max_args) {
		fprintf(stderr, "lm %s%s: wrong number of arguments\n", dev, c->name);
		return PARSE_REFUSED;
	}
	return PARSE_RUN;
}

static int
refuse_usage(const command_t *c)
{
	print_synopsis(stderr, c);
	fprintf(stderr, "Run 'lm help %s%s' for the options.\n", c->dev ? "dev " : "", c->name);
	return 2;
}

/* lm help [dev] [COMMAND]: the help on stdout. */
static int
help(int argc, char **argv)
{
	bool dev = argc > 0 && strcmp(argv[0], "dev") == 0;
	const command_t *c;

	if (dev) {
		argc--;
		argv++;
	}
	if (argc == 0) {
		if (dev)
			print_dev_usage(stdout);
		else
			print_usage(stdout);
		return 0;
	}
	if (argc == 1 && (c = find_command(argv[0], dev)) != NULL) {
		print_help(c);
		return 0;
	}
	if (argc > 1)
		fprintf(stderr, "lm help: one command at a time\n");
	else
		fprintf(stderr, "lm help: no %scommand %s\n", dev ? "developer " : "", argv[0]);
	return 2;
}

/* Parses the arguments after a command's name against its row and runs the command with them. */
static int
run_command(const command_t *c, int argc, char **argv)
{
	/* Each argument is at most one option or one operand; +1 keeps the sizes above 0. */
	lm_cli_option_t *options = calloc((size_t)argc + 1, sizeof *options);
	char **operands = calloc((size_t)argc + 1, sizeof *operands);
	lm_cli_args_t args;
	int status = 2;

	if (options == NULL || operands == NULL)
		fputs("lm: out of memory\n", stderr);
	else
		switch (parse_arguments(c, argc, argv, options, operands, &args)) {
		case PARSE_HELP:
			print_help(c);
			status = 0;
			break;
		case PARSE_REFUSED:
			status = refuse_usage(c);
			break;
		case PARSE_RUN:
			status = c->run(&args);
			if (status == LM_EXIT_USAGE)
				status = refuse_usage(c);
			break;
		}
	free(options);
	free(operands);
	return status;
}

static int
run(int argc, char **argv)
{
	const command_t *c;
	bool dev;

	if (argc == 2 && strcmp(argv[1], "--version") == 0) {
		puts(lm_version());
		return 0;
	}
	if (argc == 2 && strcmp(argv[1], "--license") == 0) {
		fputs(license_text, stdout);
		return 0;
	}
	if (argc >= 2 && (strcmp(argv[1], "help") == 0 || strcmp(argv[1], "--help") == 0 ||
	                  strcmp(argv[1], "-h") == 0))
		return help(argc - 2, argv + 2);
	dev = argc >= 2 && strcmp(argv[1], "dev") == 0;
	if (argc < 2 + dev) {
		if (dev)
			print_dev_usage(stderr);
		else
			print_usage(stderr);
		return 2;
	}
	if ((c = find_command(argv[1 + dev], dev)) == NULL) {
		fprintf(stderr, "lm: no %scommand %s; run 'lm help%s'\n", dev ? "developer " : "", argv[1 + dev],
		        dev ? " dev" : "");
		return 2;
	}
	return run_command(c, argc - 2 - dev, argv + 2 + dev);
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
