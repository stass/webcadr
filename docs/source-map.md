# Source map: System 100.0 evidence

Where the facts in `profiles/100/` come from. Paths are relative to the
unpacked `sys-100-0.tar.gz` (pinned in `profiles/100/sources.lock`); the usim
package carries a byte-identical `sys/` tree. The digest column gives the
first 16 hex digits of each file's SHA-256, so a citation can be checked
against the pinned tree.

This map is for the specification role. The implementation role does not
open these files; it works from the profile tables and contracts derived
from them (CLAUDE.md, design 15).

Roles name the profile tables (design 3.1) and experiments (design 3.3) each
file informs. A role is taken from the file's own header, definitions and
names; the extractors (plan S0.4, S0.5) confirm the specific facts.

| Path | SHA-256 (prefix) | Role |
|---|---|---|
| `sys/cold/qcom.lisp` | `a380e21ef307d839` | Constants: datatypes, CDR codes, header and array-header types, FEF header fields, call-frame (%LP-) words, stack-group (SG-) fields, system-communication area, area list, PAGE-SIZE, LENGTH-OF-ATOM-HEAD, instance-descriptor offsets, ARRAY-ELEMENTS-PER-Q (word, frame, sg, layout, disk, transport, objects) |
| `sys/cold/qdefs.lisp` | `5f170ca7425073da` | Q-CORRESPONDING-VARIABLE-LIST and related lists of symbols and values the cold-load builder installs; wired, read-only, PDL-buffer, list-structured and static area lists, region sizes, scratch-pad words (layout) |
| `sys/cold/defmic.lisp` | `b06d43b2212bb1b8` | Miscellaneous-instruction and microcode-entry definitions: number, name, argument count; LAP instruction symbol values (QLVAL), the destination field, required destinations (misc, ucode, isa) |
| `sys/cold/docmic.lisp` | `7ae40baad591de67` | Documentation strings for microcoded functions |
| `sys/cold/coldut.lisp` | `7f5d92f5423f3292` | Cold-load builder utilities: band area, region and initial-object layout; value-cell forwarding of the microcode variables (STORE-A-MEM-LOCATION-NAMES, STORE-MEM-LOCATION); a fixed area's single region (CREATE-AREAS), symbol and string layout (STORE-SYMBOL-VECTOR, STORE-STRING) (layout, disk, ucode, objects, E9) |
| `sys/cold/coldpk.lisp` | `d0b63dfe6a80700d` | Package definitions for the cold-load builder |
| `sys/cold/coldld.lisp` | `d7083fea62850caa` | Cold-load loader (QFASL into the cold image) |
| `sys/cold/mini.lisp` | `05166090aadbf1b1` | MINI loader used by a cold band to fetch files over Chaosnet (S7.2) |
| `sys/cold/global.lisp` | `d3a55e2590623b01` | Global package symbol list |
| `sys/cold/system.lisp` | `e8919f2a71455ad6` | SYSTEM package symbol list |
| `sys/ucadr/uc-parameters.lisp` | `0aba5bad659ddd59` | Microcode registers, A/M-memory variables, A-VERSION, assignments the microcode assembles with; macroinstruction-buffer fields; dispatch tables on ADL fields; micro-stack bits, M-FLAGS and M-ERROR-SUBSTATUS fields; END-OF-MICRO-CODE-SYMBOL-AREA; transporter access kinds (I-ARG) and dispatch tables on data type and map bit (ucode, layout, isa, fef, frame, disk, transport, objects) |
| `sys/ucadr/uc-macrocode.lisp` | `6e4ed4a4309e4838` | Main macroinstruction loop: fetch, dispatch, field decode, destinations, branches; call-block open, special binding (isa, frame, E2, E3) |
| `sys/ucadr/uc-call-return.lisp` | `afe0fb8a6908a399` | Call open, activate, return, argument-descriptor processing, frame layout, special binding, the frame-leave routine that saves the micro-stack (frame, fef, sg) |
| `sys/ucadr/uc-fctns.lisp` | `5f100044ada1380b` | Microcoded functions reached through MISC; symbol cell locations and GET-PNAME (objects) |
| `sys/ucadr/uc-arith.lisp` | `491e9e546801f8d0` | Fixnum, bignum and flonum arithmetic; the bignum header's length field (E10, objects) |
| `sys/ucadr/uc-logical.lisp` | `5ff1d894f9d23c79` | Logical and shift primitives |
| `sys/ucadr/uc-array.lisp` | `8c5eb08d4855259a` | Array references and array-header decode |
| `sys/ucadr/uc-array-cache.lisp` | `65fbeb1dad8b8408` | Array cache |
| `sys/ucadr/uc-string.lisp` | `322e463019a7b513` | String primitives |
| `sys/ucadr/uc-storage-allocation.lisp` | `d549e550ebc6bb25` | Consing, area and region allocation, GC flip support; GET-AREA-ORIGINS, the fixed area origins from the REGION-ORIGIN table (E8, disk); the header-type dispatches D-FSHSH and D-SINFSH (fef); region-list walks (LCONS0, RCONS0) and STRUCTURE-INFO's size dispatches (objects) |
| `sys/ucadr/uc-transporter.lisp` | `3f8632630d95f85d` | Transporter, forwarding, old-space checks: handler rules by I-ARG bit, old-space dispatches, extra-PDL write check (transport, E8) |
| `sys/ucadr/uc-page-fault.lisp` | `11724698d46eaa92` | Page fault handling, page hash table, level-1/level-2 maps, physical page data; virtual address fields; map meta bits (old space, extra PDL) (layout, disk, transport, E4, E15) |
| `sys/ucadr/uc-disk.lisp` | `90a6e8175115d4e1` | %DISK-OP and disk channel programs (E5) |
| `sys/ucadr/uc-cold-disk.lisp` | `e3bd8ec79584232b` | Loading the initial map during cold boot (the wired map bits); %DISK-SAVE and %DISK-RESTORE: band formats, regionwise and incremental layouts, expanding a band into PAGE, COLD-SWAP-IN (layout, disk, E6, E11) |
| `sys/ucadr/uc-stack-groups.lisp` | `6f5d48e899c4526f` | Stack-group switch, saved state, resume; special-PDL walk and binding swap (sg, frame, E7) |
| `sys/ucadr/uc-stack-closure.lisp` | `4d4fa9b5e5164d1a` | Stack closures; the write check for a stored stack closure (transport) |
| `sys/ucadr/uc-interrupt.lisp` | `41fb86623bb304da` | Unibus and Xbus interrupt handler: interrupt-status fields, vector dispatch, the Unibus channel list, the TV frame-clock interrupt and the disk request bit; sequence breaks; the trap entry that records the trap micro-PC (io, sg, E12, E7) |
| `sys/ucadr/uc-tv.lisp` | `134594b037c04641` | TV/bit-block-transfer primitives (io) |
| `sys/ucadr/uc-chaos.lisp` | `6f74c15b8998c08d` | Chaosnet interface microcode (io) |
| `sys/ucadr/uc-track-mouse.lisp` | `38ca491fe7e8b0fc` | Microcode mouse tracking |
| `sys/ucadr/uc-cadr.lisp` | `6d5ff406ff821168` | First I-memory code, assembled after uc-parameters; lowest direct-mapped virtual address; Xbus I/O and Unibus window bases and device register addresses; the ILLOP halt (io, layout, transport, E6, E15) |
| `sys/ucadr/uc-hacks.lisp` | `50413b8cc8194aae` | Audio (beep) microcode; also the `%DRAW-TRIANGLE`, `%AOS-TRIANGLE` and `%COLOR-TRANSFORM` miscellaneous instructions (misc, io) |
| `sys/ucadr/uc-meter.lisp` | `8f62a2a62696da04` | Metering microcode |
| `sys/ucadr/promh.text` | `305d367e86b17029` | Boot PROM source (E6) |
| `sys/ubin/ucadr.sym` | `9071decf16fa8f11` | Assembled symbol table for the microcode in the release: version, addresses of labels and A/M-memory variables, read by one symbol-file reader (ucode, layout, E3, E7, E9) |
| `sys/ubin/ucadr.tbl` | `2011a5fb25d712be` | Microcode error table: trap address to error description, restart and annotation entries (ucode, E7) |
| `sys/sys2/usymld.lisp` | `03c44095b3cde0a6` | The guest's microcode symbol and error-table loader: symbol-file block layout and base (SYM-HEADER-DISPATCH, READ-OCTAL) (ucode) |
| `sys/sys/cadrlp.lisp` | `1e4373d9fee4d273` | The microcode assembler: error-table pseudo-op and writer (WRITE-ERROR-TABLE), dispatch tables, field placement (ucode, isa, frame) |
| `sys/ubin/ucadr.mcr` | `c62169b8ce3d675e` | Assembled microcode load |
| `sys/ubin/ucadr.locs` | `9b076b7c2a24b763` | Microcode location listing |
| `sys/ubin/promh.mcr` | `2c667f99f014a713` | Assembled boot PROM |
| `sys/ubin/promh.sym` | `e9e3dd6a541511dd` | Boot PROM symbol table |
| `sys/sys2/disass.lisp` | `c5fb32231a5c3c15` | The guest's disassembler: instruction field and MISC decoding as the system prints it; an ADL walker (DISASSEMBLE-ARG-NAME) (isa, misc, fef, E2) |
| `sys/sys/qclap.lisp` | `04b3263a8d2acf7b` | Compiler back end (LAP): instruction encoding, FEF construction, FEF header bits, ADL emission (QLP-A-D-L, LAP-ARGP) (isa, fef) |
| `sys/sys/qcp1.lisp` | `77816e7d1e04c9cc` | Compiler pass 1 and the per-function driver QCOMPILE0: the order of a FEF's boxed parts; which syntaxes take an init form (VAR-COMPUTE-INIT) (fef) |
| `sys/sys/qcdefs.lisp` | `dfa6613fd83ea40f` | Compiler definitions shared by passes |
| `sys/sys/qcp2.lisp` | `8dcfecf521d1b9b4` | Compiler pass 2: code generation, destinations, MISC use |
| `sys/sys/qcfasd.lisp` | `c0d6994bff6e55d0` | QFASL writer |
| `sys/sys/qfasl.lisp` | `d6e657cea0554361` | QFASL loader (untrusted input in S7); instruction length (FEF-INSTRUCTION-LENGTH), halfword fetch (FEF-INSTRUCTION) and end of code (FEF-LIMIT-PC) (isa, fef) |
| `sys/sys2/sgdefs.lisp` | `c073fb430e2181ec` | STACK-GROUP, REGULAR-PDL and SPECIAL-PDL structure definitions; FEF header accessors (sg, frame, fef) |
| `sys/sys2/struct.lisp` | `2f4f754bfdb73a5f` | DEFSTRUCT: structure types and how slots map to array-leader words and accessor names (sg) |
| `sys/sys2/describe.lisp` | `d7623e17f325bb46` | DESCRIBE, including an ADL walker (DESCRIBE-FEF-ADL) (fef, E2) |
| `sys/sys/sgfctn.lisp` | `bb2bac5a2cdefd4f` | Stack-group functions |
| `sys/eh/eh.lisp` | `12dfeb1a9c19ec8b` | Error handler: use of microcode error table (ASSURE-TABLE-PROCESSED splits restart, CALLS-SUB and argument annotations from errors) and trap state (ucode, E7) |
| `sys/sys2/gc.lisp` | `2fddc20ad14d34d7` | Garbage-collector policy: flip, scavenge control, GC-ON (E8) |
| `sys/sys2/band.lisp` | `b5f48e681ba3b2af` | Band transfer over Chaosnet: transfer server, transmit, receive and compare |
| `sys/io/disk.lisp` | `59b099c7e368aec1` | Disk label, partition table, band reads and writes from Lisp: the label blocks and validity tests, label word access, a band header block and the system-communication words read from it (disk) |
| `sys/io/dledit.lisp` | `874ed59ad54d8871` | Disk label editor: pack types and their geometry, the label initializer and printer (label field words and names, partition descriptor fields) (disk) |
| `sys/io1/inc.lisp` | `906d1059f0873cea` | Incremental DISK-SAVE: the base-band data, check page and bitmap of an incremental band; walking a band's regions (disk, E11) |
| `sys/io/read.lisp` | `07f0f56730256f42` | The reader: reader macros such as `#o` (the profile reader, tools/lib/lm/lisp_reader.rb) |
| `sys/io/unibus.lisp` | `ca2368cd172d9db5` | Unibus channels: interrupt-buffered device input as Lisp sees it (io, E12) |
| `sys/window/cold.lisp` | `8ad45ed6d879aa91` | Cold-load keyboard software: the keyboard's wired Unibus channel, keyboard CSR modes, Lisp's Unibus virtual addresses (io, E12) |
| `sys/window/tvdefs.lisp` | `0fb973f9ee9d3f9f` | Window-system definitions: the SCREEN flavor and its defaults (io) |
| `sys/window/shwarm.lisp` | `7e39368d65be8f90` | Main screen geometry, buffer and control addresses (io) |
| `sys/io/rtc.lisp` | `14a689acfeaf82cb` | Readtable compiler: builds the reader tables (not a clock) |
| `sys/sys/qmisc.lisp` | `478d1fd388dcf7f9` | Miscellaneous system functions, including DISK-SAVE (which sets the highest virtual address); system-communication area use (disk) |
| `sys/sys/ltop.lisp` | `25a22795b7437392` | Lisp top level and initialization after boot (E6) |
| `sys/file/fsguts.lisp` | `aff25a92445a1da4` | Local file system internals (E11) |
| `sys/network/chaos/chsncp.lisp` | `5eff2295f6cf9c62` | Chaosnet NCP in Lisp (S7.1) |

## Other release files

| File | Role |
|---|---|
| `disk-sys-100-0.img.gz` | Release disk: label, microcode and LOD partitions; the reference boots it and the browser ships it |
| `LOD1-cold-3-23-23.gz` | Standalone cold-load band, input to self-hosting (plan S7.3) |
| `LOD2-Exp-100-0.gz` | Standalone `LOD2` band, the System 100.0 world |
| `usim-100-0.ini` | The release's usim configuration: PROM and symbol files under `sys/ubin/`, disk, Chaosnet names |

## Notes

- `sys/patch/` in the source tree holds System 98 and 99 patch files, CADR
  and ZMail patches, and a System 100 patch directory that lists only patch
  0. A fact found only in an older system's patch is not evidence for the
  selected machine. The release's separate `patch/` directory (System 100
  patches 1 to 20) is not pinned.
- `ubin/ucadr.tbl` starts with `MICROCODE-ERROR-TABLE-VERSION-NUMBER 503`.
  The booted system reports microcode 323 (`docs/reference.md`, Observed
  boot), matching the release README.
