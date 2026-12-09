# The lm tool

`lm` is the native command line tool of webcadr. It reads the System 100
disk image, runs the CADR headless on the same machine core the browser
page uses, and inspects what it finds: disk labels, bands, compiled
functions and saved machine states. Use it to look inside the release
disk, to run the machine without a display and keep its screen or state,
and to serve files to a reference `usim` over Chaosnet.

`lm help` and `lm help COMMAND` print each command's arguments and
options; if they ever differ from this document, the help is right.
[`lockstep.md`](lockstep.md) and [`micro-record.md`](micro-record.md)
define the developer commands' records and exit codes.

## 1. Building

```sh
make native     # build/native/lm
make            # lm and the WebAssembly core
```

`make` builds `build/native/lm`. The examples below run it as `lm`; put
`build/native` on `PATH` or type the path.

## 2. What the commands need

| Input | What it is | Where it comes from |
|---|---|---|
| disk image | the System 100 release disk, raw and uncompressed | `tools/fetch` downloads `disk-sys-100-0.img.gz` into `var/sources` (or `$LM_SOURCES`); `gzip -dc "${LM_SOURCES:-var/sources}/disk-sys-100-0.img.gz" > var/ref/disk-sys-100-0.img` unpacks it (`/var/` is not tracked; keep the 257 MiB image out of the repository) |
| PROM | the boot PROM image `lm boot` starts from | `tests/fixtures/100/microload/promh.mcr`, committed |
| band | a partition of the disk holding a saved Lisp world, named as `lm label` lists it; the release world is `LOD2` | the disk image |
| state image | a saved machine ([state-contract.md](state-contract.md)) | `lm boot --save-state`, or the page; `make web-checkpoint` builds the Listener checkpoint `build/web/assets/listener-sys-100-0.state` |
| pack | the file tree the Chaosnet peer serves ([chaosnet-peer.md](chaosnet-peer.md)) | `make pack` builds `build/pack/sys-100-0.lmpk` from the release archive in `LM_SOURCES` |
| event log | recorded keys, mouse events and packets, replayed at fixed boundaries | `lm boot --record`; committed logs are `tests/fixtures/100/*.events` |

The release disk is data, not part of the repository.
[reference.md](reference.md) and [build.md](build.md) describe fetching
and `LM_SOURCES`.

A file `lm` writes must not exist yet: `lm` refuses to overwrite a file
and creates its outputs readable by their owner only. The one exception
is the `PAGES` file of `lm band`, which replaces an existing file and
takes the mode the umask gives.

Exit status is 0 on success and 2 for a usage error, which also prints the
command's synopsis. Otherwise it is 1 when the command ran or read its
input and failed (a missing file, a refused image, a stopped machine, two
images that differ), except that `lm boot` and `lm state-diff` exit 2 for
a refusal too. Each command's section gives its own codes.

## 3. Inspecting a disk

### lm label IMAGE

Prints the disk's label: the geometry, the current microload and band,
the pack name, and each partition with its start block, size and comment.
`IMAGE` is a raw, uncompressed disk image.

```sh
lm label disk-sys-100-0.img
```

The release disk lists `MCR1` to `MCR8` (microcode), `PAGE` (the paging
area), `LOD1` to `LOD8` (bands) and `FILE`. The current band is `LOD2`,
`Exp 100.0`, and the current microload is `MCR1`, `UCADR 323`. A line
for each band follows the table with its format, valid size and
microcode number.

### lm band IMAGE BAND [PAGES]

Decodes a band: its header, its region tables and how many pages each
region space uses, and checks them. `BAND` is a partition name such as
`LOD2`. With `PAGES`, it also writes the band's memory to the new file
`PAGES`: the whole virtual address space, 2^16 pages of 1024 bytes.

```sh
lm band disk-sys-100-0.img LOD2
lm band disk-sys-100-0.img LOD2 lod2.pages
```

The report says `checks: passed` when the band is consistent. The
format is [band-format.md](band-format.md).

### lm census IMAGE BAND

The census of the band's compiled functions: it walks the regions of the
area `MACRO-COMPILED-PROGRAM` object by object, checks each compiled
function (FEF), and prints the words, list and structure objects of each
region, the FEF count with the name of the first, and then every
macroinstruction counted by its operation, with the legal, undefined and
invalid totals. A region it cannot walk is reported, not skipped. The
output is long and is the same for the same band.

```sh
lm census disk-sys-100-0.img LOD2
```

### lm disasm

```
lm disasm WORDS ADDRESS
lm disasm --band IMAGE BAND ADDRESS
```

Prints the header, argument descriptor list and macroinstructions of the
compiled function (FEF) whose first word is at the octal virtual address
`ADDRESS`. The words come from a band (`--band IMAGE BAND`) or from a word
file `WORDS`: one `ADDRESS WORD` pair per line, both octal, with blank
lines and text from `#` to the end of a line ignored.

```sh
lm disasm --band disk-sys-100-0.img LOD2 27500000
```

prints `MAKE-COLOR-FONT`, the first FEF `lm census` finds. An address
that is not the first word of a FEF, or whose words the band does not
hold, is refused with exit status 1.

## 4. Running the machine

### lm boot [OPTIONS] PROM DISK

Runs the machine with no display, from power-on or from a state image,
and stops where asked. At least one of `--steps` and `--boundaries` is
needed.

* A *step* is one microinstruction. `--steps N` stops after N steps of
  this run.
* A *boundary* is the start of a macroinstruction: boundary B is the one
  before macroinstruction B, counted from power-on; the count carries across
  `--load-state`. `--boundaries B` stops there.

`lm` reads the disk and never writes it; the run's disk writes live in
the machine and go out only through `--save-disk` or `--save-state`.
On exit it prints the stop (`BUDGET` when the count was reached,
otherwise what stopped the machine), `steps`, `icount` (macroinstructions
executed), `vtime` (the machine's clock in microseconds), the inputs
delivered, the TV mode register and a digest of the boundaries passed.
`icount` and `vtime` stay 0 for the first few million steps, while the
PROM loads the microcode. When stderr is a terminal a progress line shows
the rate. Exit status is 0 when the count was reached, 1 when the machine
stopped first, and 2 when the arguments or an output were refused.

| Option | Meaning |
|---|---|
| `--steps N` | stop after N steps of this run |
| `--boundaries B` | stop when the machine stands at boundary B |
| `--screen OUT` | write the screen at the stop to `OUT` as a PBM image (`tools/pbm2png` converts it to PNG) |
| `--events LOG` | replay the keys, mouse events and packets of an event log under deterministic time |
| `--interactive` | run on the host's clock instead of the deterministic one; not with `--events`, `--record` or `--start-time` |
| `--load-state IN` | start from a saved state image instead of power-on |
| `--save-state OUT` | save the machine's state to `OUT` at the stop |
| `--save-disk OUT` | write the disk, with the run's writes, to `OUT` at the stop |
| `--record LOG` | record the inputs delivered as an event log; not with `--load-state` |
| `--peer-pack PACK` | attach the Chaosnet file server, serving the pack `PACK` |
| `--peer` | attach the Chaosnet file server without a pack: the time, logging in, uploads and downloads |
| `--start-time TIME` | the file server's clock at the start, `'YYYY-MM-DD HH:MM:SS'`; needed with `--upload` or `--download-dir` unless `--interactive` |
| `--upload FILE` | offer the host file `FILE` to the guest through the file server; repeatable |
| `--download-dir DIR` | keep the files the guest writes through the file server in the host directory `DIR` |
| `--download-limit BYTES` | the largest file the guest may write to `DIR`, at most 16 MiB |
| `--peer-trace` | print the file server's packets on stderr |
| `--site NAME` | give the Chaosnet interface the address of site `NAME` (`MIT` or `AMS`) instead of the one the disk's pack name selects; not with `--load-state` |

`--start-time`, `--peer-trace`, `--upload` and `--download-dir` need
the file server, `--peer` or `--peer-pack`, and `--download-limit` needs `--download-dir`. A request
that breaks one of these rules, or the exclusions in the table, is
refused with the usage line; a `--site` that names no site is refused
with the list of sites.

`DISK` is a release disk. Its label's pack name selects the site
([worlds.md](worlds.md) 3.3): the site whose host name it is, ASCII case
ignored, or `MIT` when no site has it. The site gives the Chaosnet
interface its address, and the file server its own address and the zone
it writes dates in. `--site` is the only override, for a disk whose pack
name was changed. A state image carries the interface's address, so
`--load-state` keeps the site the image was saved with. When no site's
host has the interface's address (an image saved with other settings),
the file server is refused with the address on stderr and the machine
runs isolated, as without it: transmissions are dropped. A
continuation log (`--events` with the file server) needs the file server,
so it is then refused.

Without `--interactive` the run is deterministic: it is a function of the
disk, the PROM, the event log and the options, so two runs give the same
state. That is what makes a saved state a checkpoint.

Run to boundary 150000000, where the release has booted to the Lisp
Listener, and keep the screen (a long run):

```sh
lm boot --boundaries 150000000 --screen listener.pbm \
    tests/fixtures/100/microload/promh.mcr disk-sys-100-0.img
```

Run two million steps, save the state, and continue from it:

```sh
lm boot --steps 2000000 --save-state a.lmstate \
    tests/fixtures/100/microload/promh.mcr disk-sys-100-0.img
lm boot --steps 3000000 --load-state a.lmstate --save-state b.lmstate \
    tests/fixtures/100/microload/promh.mcr disk-sys-100-0.img
```

The second run reports `steps 5000000`: the step count continues from the
image.

Replay a recorded session to a boundary (the Listener checkpoint's run):

```sh
lm boot --events tests/fixtures/100/listener-checkpoint.events \
    --boundaries 225000000 --save-state listener.lmstate \
    tests/fixtures/100/microload/promh.mcr disk-sys-100-0.img
```

`--peer-pack` attaches the file server of
[chaosnet-peer.md](chaosnet-peer.md) to the machine, so the guest can
read the pack's files at the paths the pack names (`/tree/` for System
100's) and, with `--download-dir`, write files out to the host. `--peer`
attaches it without a pack: every path but `/upload/` and `/download/`
is then not found. Under deterministic time `lm` prints the run's site on
stderr, as `site NAME HOST SERVER`, the two addresses in octal, and with
a pack the pack's digest.

### lm peer --chudp [--peer-pack PACK] [OPTIONS]

Runs the Chaosnet file server on its own, for a reference `usim` reached
through its CHUDP bridge on 127.0.0.1. It runs until interrupted or
`--seconds` pass, then prints what it queued, sent and dropped.
`--chudp` is needed; without `--peer-pack` it serves no pack. It has no disk to read a pack
name from, so `--site` names the site whose addresses and zone it takes;
usim must be configured with that site's host address.

| Option | Meaning |
|---|---|
| `--chudp` | talk CHUDP over UDP on 127.0.0.1 |
| `--peer-pack PACK` | the pack of files to serve; none when absent |
| `--start-time TIME` | the server's clock at the start, `'YYYY-MM-DD HH:MM:SS'` (default: the host's) |
| `--bridgeport N` | this server's CHUDP port (default 42042) |
| `--bridgeport-local N` | usim's CHUDP port (default 42043) |
| `--seconds N` | stop after N seconds |
| `--peer-trace` | print the packets on stderr |
| `--site NAME` | serve as site `NAME`'s server, `MIT` (the guest 3050, the server 3060, zone 5) by default, or `AMS` |

```sh
make pack
lm peer --chudp --peer-pack build/pack/sys-100-0.lmpk \
    --start-time '2026-12-03 00:00:00'
```

[reference.md](reference.md) gives the `usim.ini` settings that connect
usim to it.

## 5. State images

### lm state IMAGE

Checks a state image (a machine saved by `lm boot --save-state` or by the
page) against every rule of [state-contract.md](state-contract.md) and
prints what it holds: the version, size, the disk, band, microload and
PROM digests, and the run's steps, `icount`, `vtime` and whether the machine had
halted. It exits 1 and says
which rule failed when the image is refused.

```sh
lm state a.lmstate
```

### lm state-diff [--max N] A B

Prints every field in which two state images differ, one line each, then
`differences COUNT`. With `--max N` it prints at most N lines (default
50). It exits 0 when the images are the same, 1 when they differ and 2
when one is refused.

```sh
lm state-diff a.lmstate b.lmstate
```

## 6. Other commands

`lm --version` prints the version and the release it runs, and
`lm --license` prints the licence of `lm` and of the release.

## 7. Developer commands

`lm help dev` lists the commands the project's tests and builds use. They
run as `lm dev COMMAND`, and `lm help dev COMMAND` prints each one's
arguments and options. A developer command is not found without `dev`.
[lockstep.md](lockstep.md) and [micro-record.md](micro-record.md) define
the records and exit codes of the comparison commands.

| Command | Synopsis | What it does |
|---|---|---|
| `boot` | `lm dev boot [OPTIONS] PROM DISK` | `lm boot` with every option of section 4, and also `--measure OUT` (the run's measurement, [lockstep.md](lockstep.md)) and `--save-state-at B:OUT` (save the state at boundary B on the way; repeatable, B increasing) |
| `state` | `lm dev state --rewrite IN OUT` | reads the state image `IN` and writes it again to the new file `OUT` |
| `trace` | `lm dev trace [OPTIONS] --count N PROM DISK OUT` | writes the boundary trace of a run from power-on to boundary N; `--full N`, `--interval K`, `--events LOG` |
| `trace-compare` | `lm dev trace-compare REFERENCE T0` | compares a boundary trace with the reference's; exits 0 equal, 1 differ, 2 refused |
| `micro-record` | `lm dev micro-record [OPTIONS] --steps N PROM DISK OUT` | records a window of N microinstruction steps; `--start START`, `--digest K`, `--events LOG` |
| `micro-compare` | `lm dev micro-compare [--start START] REFERENCE T0` | reports the first divergence of two micro records |
| `cut` | `lm dev cut [OPTIONS] --steps N PROM DISK` | cuts a run at every step of a window, saves and loads the machine there, and checks the continued run against the uncut one; `--start START`, `--events LOG`, `--load-state IN` |
| `ucensus` | `lm dev ucensus prom PROM` or `lm dev ucensus imem IMEM [COUNT]` | classifies what a step does with each control-store word of the PROM or of a control-store file |
| `compile` | `lm dev compile [OPTIONS] --prom PROM --disk DISK -o MODULE` or `... --control-store FILE -o MODULE` | compiles the microload to a WebAssembly module ([design-ucode-compiler.md](design-ucode-compiler.md)); `--capacity BYTES`, `--report FILE`, `--no-inline-forms` |
