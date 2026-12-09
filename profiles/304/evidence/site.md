# The site of the System 304 band

What the System 304.0 band expects of its network: its own name and
address, its file and time server, its time zone and where it looks for
the system's files. Facts only; no source text.

Citations marked `amssite` are to the site check-in and those marked
`sys` to the `system-304` check-in (Inputs). "Observed" means read from
the band running on T0, by the method below.
[docs/worlds.md](../../../docs/worlds.md) is the design that rests on
these facts.

## Inputs

- The disk `disk-sys-304-0.img.gz`, SHA-256
  `87f0434b54dd86fa1df5251b04e0c48b86c804fa5c5fc6faba6dafa818e2e584`.
  It unpacks to an image of 269,562,880 bytes, SHA-256
  `cee4cd172eb1f43166c03641685095322f40bf660a949d5f30d1b4e31fecac78`.
  The label's pack name field is 32 bytes, the name followed by NUL
  bytes. `lm label` reads: pack name `AMS-LISPM-1`; current microload `MCR1`,
  comment `UCADR 323`; current band `LOD2`, comment `Exp 304.0`; `LOD1`,
  comment `cold 27-May-25`; `LOD3` to `LOD6` with no comment; one `LOD9`
  of 51,067 blocks; no `FILE` partition.
- `sys`: <https://tumbleweed.nu/r/sys> (Fossil), branch `system-304`,
  check-in
  `c576cb32425c8b17e56e908c7f64baa5e2ab47a41f3f0805c3ad33d9756850b6`
  (2025-05-27 13:45:22 UT), the only check-in on that branch.
  - The check-in hash is the SHA-3-256 of the check-in's manifest. The
    manifest lists 4,934 files, 186,784,337 bytes together, each by a
    SHA-3-256 and none as a symbolic link; four are marked executable.
  - 1,432 of the files have no version suffix (52,009,793 bytes, the
    largest 1,214,684); the other 3,502 are older versions named
    `name.type.N`. No path is deeper than three components.
- `amssite`: <https://tumbleweed.nu/r/amssite> (Fossil), check-in
  `299f1f87108d49da1fb277b40320a38f442d7761aae89e7d3a6ca14ae7b772ec`
  (2025-05-29), directory `site/`, 27 files.
  - The check-in hash is the SHA-3-256 of the check-in's manifest, and
    each of the 27 files read for this note has the SHA-3-256 the
    manifest lists for it. The manifest lists 194 files, each by a
    SHA-3-256 and none as a symbolic link. The 27 files of `site/` are
    28,790 bytes together.
  - `site/` last changed in check-in `af14e050b4` (2025-05-12), before
    the date of the disk's cold-load band. The two later check-ins change
    files outside it.
  - `site/hsttbl.lisp` is a generated file. Its header says it was made
    from `/ams/site/hosts.text` on 21 April 2025 by a machine running
    System 303.0 (`site/hsttbl.lisp` 2-6).
  - The repository also holds `patch/`, `lispm.init` and other
    directories that this note does not use.

Neither repository states a licence. `profiles/304/sources.lock` records
the terms the project takes them under.

## Method

The disk was run unmodified on T0 (`lm`), with the peer of
[docs/chaosnet-peer.md](../../../docs/chaosnet-peer.md) attached, System
100's pack and a start time of 2026-12-08 12:00:00 UT. For results 1-7,
two builds of `lm` were used that differ only in two constants: the
interface's Chaosnet address and the peer's. Three kinds of run were
made:

1. Addresses 4401 and 4403. A cold boot to boundary 48,000,000, then
   sessions that continue from that state. Each session types forms at
   the Listener from an event log; the screen and the peer's packet trace
   are read afterwards.
2. Addresses 3050 and 3060, System 100's. A cold boot only.
3. No peer. A cold boot to the date prompt, where a date was typed.

A session that reads a long value writes it to a file instead of the
screen: with `lm boot --download-dir`, the form
`(with-open-file (s "OZ: //download//NAME.text" :direction :output) ...)`
writes through the peer into the host directory, after `(login 'lispm)`.
Results 8 to 11 used the project's `lm` built at commit `ed32dc4e`,
unmodified and without `--site`, so the interface takes the address
4401 the disk label's pack name selects:

| Result | Run |
|---|---|
| 8, 9 | sessions that continue from a state image saved at boundary 48,000,000 by a cold boot with the interface at 4401 (run 1); a state image keeps the address it was saved with. Peer attached, start time 2026-12-08 12:00:00 UT |
| 10 | a cold boot with the peer attached, start time 2026-07-15 12:00:00 UT |
| 11 | cold boots with no peer, as `tools/build-listener-checkpoint` runs them; the state at boundary 48,000,000 of run 1 for the peer case |

In the band's readtable `/` quotes the next character, so a path inside a
string is typed with every `/` doubled.

The runs' logs and screens are not kept. Each result below names the form
that produced it, so a run can be repeated.

## Results

### 1. Boot and time

| Addresses | Observed |
|---|---|
| 4401, 4403 | The first packet the peer receives is an RFC to contact `TIME`. The peer answers with 4,005,720,000, the seconds since 1900 at the start time. The boot does not ask for the date and reaches the Listener before boundary 48,000,000. The who-line then shows `12/08/26 13:00` |
| 3050, 3060 | The peer receives no packet in 43,129,561 boundaries, and the boot stops at `Please type the date and time:` |

So the band asks for the time only when its interface holds its own
address, and it asks the host at 4403.

### 2. The machine and its hosts

The herald of the booted band reads `LM-3 System, band 2 of AMS-LISPM-1`,
then `Experimental System 304.0`, `Experimental ZWEI 130.0`, `Microcode
323`, and `AMS Lisp Machine One, with associated machine OZ`. It lists no
other system.

| Fact | Observed | Where the value is set |
|---|---|---|
| Site name | `AMS`, in the herald, which prints the site's name when the site has no pretty name (`sys` `io/disk.lisp` 1328-1331) | `amssite` `site/site.lisp` 3 |
| The machine's name | `si:local-host-name` is `"AMS-LISPM-1"`, the label's pack name | `amssite` `site/hosts.text` 15: Chaosnet 4401, a CADR running LISPM |
| The machine's pretty name | `Lisp Machine One`, in the herald and the who-line | `amssite` `site/lmlocs.lisp` 6 |
| Associated machine | `si:associated-machine` is the UNIX host `AMS-BRIDGE-1`; the herald prints it as `OZ` | `amssite` `site/lmlocs.lisp` 6 names `OZ`; the band takes it from the machine's location entry (`sys` `network/host.lisp` 626-636) |
| `OZ` | `(si:parse-host "OZ")` and `(si:parse-host "AMS-BRIDGE-1")` give one host: system type `:UNIX`, Chaosnet address 4403, UNIX pathnames | `amssite` `site/hosts.text` 17: addresses 4403 and 3123, nickname `OZ` |
| `AMS-FILECOMPUTER` | `(si:parse-host "AMS-FILECOMPUTER")` gives the host `AMS-LISPM-2`: system type `:LISPM`, address 4402, Lisp Machine pathnames | `amssite` `site/hosts.text` 16 |
| Time server | the host at 4403 (result 1) | `amssite` `site/site.lisp` 12 |
| File servers | `AMS-BRIDGE-1` is the only host any session contacted | `amssite` `site/site.lisp` 13 names `AMS-BRIDGE-1`, then `AMS-FILECOMPUTER` |
| Site options `:default-associated-machine`, `:sys-host` | both `NIL` (`si:get-site-option`) | `amssite` `site/site.lisp` 3-17 sets neither |
| Pathname hosts | `fs:*pathname-host-list*` holds the editor's three hosts (`ED-FILE`, `ED-BUFFER`, `ED`), `AMS-LISPM-2` and `AMS-BRIDGE-1` | |

Addresses are octal, as the host table writes them. 4401 and 4403 are on
one subnet, so no packet is routed.

### 3. Time zone

| Form | Value |
|---|---|
| `time:*timezone*` | -1 |
| `(si:get-site-option :timezone)` | -1 (`amssite` `site/site.lisp` 4) |
| `(time:daylight-savings-p)` | `NIL`, on 8 December |
| `(time:print-current-time nil)` | `8-Dec-26 13:01:41`, on a clock the peer set from a start at 12:00:00 UT |

The zone is hours west of GMT, so -1 is one hour east. The band shows the
peer's UT as UT+1 in December.

The band's rule for daylight saving defaults to the USA's (`sys`
`io1/time.lisp` 16-18); result 10 gives what it shows in summer.

### 4. Dates typed at the prompt

- At the date prompt of a boot with no peer attached, `2026-12-08 12:00`
  was typed. The band answered with Tuesday the eighth of December,
  2026, 12:00:00 noon, and asked for confirmation.
- Of two numbers separated by `/`, the reader takes one above 12 as the
  day. When both are 12 or less it takes the first as the month only if
  the zone is 4 to 10, and otherwise the first as the day (`sys`
  `io1/timpar.lisp` 1086-1096). With the zone at -1, `12/8/2026` is
  therefore 12 August. This follows from the source and the observed
  zone; the form was not typed.

### 5. Login

`(login 'lispm)` returns `T`. The default host is the associated machine
(`sys` `sys2/login.lisp` 27). The peer's trace of the exchange:

| The band sends | The peer answers |
|---|---|
| RFC, contact `FILE 1` | OPN |
| `LOGIN LISPM LISPM` | `LOGIN LISPM`, home directory `/user/` |
| `DATA-CONNECTION` with an input and an output handle | `DATA-CONNECTION`, after opening the data connection |
| `OPEN READ DEFAULT` of `/user/lispm.init` | `ERROR FNF` |

This is the exchange System 100 makes (chaosnet-peer.md 5.2). After the
login the who-line shows the user `LISPM`.
`(si:get-site-option :sys-login-name)` is `"LISPM"` (`amssite`
`site/site.lisp` 7).

### 6. Where the band looks for files

`(fs:translated-pathname "SYS: <dir>; X LISP")` for eight directories:

| Logical directory | Translation |
|---|---|
| `SYS`, `SYS2`, `PATCH`, `ZWEI`, `FILE`, `UBIN`, `NETWORK` | `OZ: /sys/<dir>/x.lisp`, the directory in lower case |
| `SITE` | `OZ: /ams/site/x.lisp` |

`SYS: PATCH; SYSTEM DIRECTORY` translates to
`OZ: /sys/patch/system.directory`. These are the translations of
`amssite` `site/sys.translations` 3-16: `SITE;` at line 12, any other
directory at lines 14-16, and `AMS;` with its subdirectories under
`/ams/` at lines 6-10.

`(load-patches :noselective)`, after the login, prints that it is
checking whether the site configuration has changed, sends `OPEN PROBE
CHARACTER` for `/ams/site/hsttbl.qfasl`, is answered `FNF` (the pack
attached held no such path), and signals a file-not-found error that
offers to look again. It asks for nothing else. `load-patches` builds the
`SITE` system before it reads any patch (`sys` `sys2/patch.lisp`
278-289).

The check-ins hold `site/hsttbl.lisp` (`amssite`) and
`patch/system-304.patch-directory` (`sys`), and no QFASL file of either.
`sys` holds 84 QFASL files without a version suffix, 81 of them fonts,
and 84 older versions of QFASL files (`name.qfasl.N`); `amssite`'s
`site/` holds none.

### 7. The check-in and the band

Read from the `sys` check-in; nothing here was run.

| Fact | Where |
|---|---|
| The patch directory of System 304 was written on 27-May-25 at 11:08:11 by a machine running System 303.7. It gives the status experimental and lists patch 0 alone | `sys` `patch/system-304.patch-directory` 2-5, 7-8 |
| The patch directory of ZWEI 130 was written on the same day at 11:08:53, with the same status and patch 0 alone | `sys` `zwei/patch/zwei-130.patch-directory` 2-5, 7-8 |
| The check-in was made the same day at 13:45:22 UT, and the disk's `LOD1` has the comment `cold 27-May-25` | the check-in's manifest; Inputs |
| `GET-SYSTEM-VERSION` returns a loaded system's major and minor version and its status | `sys` `sys2/patch.lisp` 721 |
| The compiler records the truename of the source file it read in the compiled file's property `:QFASL-SOURCE-FILE-UNIQUE-ID` | `sys` `sys/qcfile.lisp` 160-161 |
| The check-in defines `SETUP-CPT`, and `TV::INITIALIZE-RUN-LIGHT-LOCATIONS` calls it when a default screen exists. Whether that call runs in a cold boot was not traced | `sys` `window/cold.lisp` 2290; `sys/ltop.lisp` 46-52 |

The herald of result 2 reads `Experimental System 304.0` and
`Experimental ZWEI 130.0`, which is what the two patch directories
describe. Result 8 compares the band's own records with the check-in.

### 8. The band's systems and source files

Observed on the running band, by typing at the Listener, after the
login, forms that write each value to a file (Method).

**Versions.** `(mapcar #'(lambda (x) (multiple-value-list
(si:get-system-version (car x)))) si:patch-systems-list)` gives
`((304 0 :EXPERIMENTAL) (130 0 :EXPERIMENTAL))`, and
`si:patch-systems-list` names the two systems `System` and `ZWEI` and
no other. For each it holds the patch directory it read, as a truename
and a creation date, and that directory's contents:

| System | Patch directory the band read | Its contents in the band | The check-in's file |
|---|---|---|---|
| System 304 | `OZ: /sys/patch/system-304.patch-directory`, created 2025-05-27 07:40:39 UT | status experimental; patch 0, `System Loaded`, by `AMS` | the same status and patch (`sys` `patch/system-304.patch-directory` 7-8) |
| ZWEI 130 | `OZ: /sys/zwei/patch/zwei-130.patch-directory`, created 2025-05-27 07:41:20 UT | status experimental; patch 0, `ZWEI Loaded`, by `AMS` | the same (`sys` `zwei/patch/zwei-130.patch-directory` 7-8) |

The two creation dates are 41 seconds apart, and the two files' headers
say they were written 42 seconds apart, at 11:08:11 and 11:08:53 (result
7): one clock offset between the machine that wrote them and the file
server, not a second copy of the files.

**Source files.** For every source file of `System` and `ZWEI`,
`(si:system-source-files sy)`, the band holds on the file's generic
pathname the `:qfasl-source-file-unique-id` its compiled file recorded
(`sys` `sys/qcfile.lisp` 160-161). Of 197 files (155 of `System`, 42 of
`ZWEI`), 192 record one and five record none: `SYS: FONTS; EQUIVALENCE`,
`SYS: COLD; EXPORT`, `SYS: COLD; DEFMIC`, `SYS: COLD; DOCMIC` and
`SYS: IO1; FNTDEF`. Every recorded source is a file of `OZ`, the UNIX
host, under `/sys/`, without a version, since UNIX pathnames have none.
All 192 paths name a file the check-in holds without a version suffix,
and so do the five files that record none (`fonts/equivalence.lisp`,
`cold/export.lisp`, `cold/defmic.lisp`, `cold/docmic.lisp`,
`io1/fntdef.lisp`).

So the band does not record which version of a file it was compiled
from. For 95 of the 192 files the check-in's file differs from its
newest numbered version (`name.lisp.N`), and in some of them a
definition exists in only one of the two. Seven such definitions were
asked of the band with `(fboundp f)`, `(si:get-source-file-name f)` and
`(arglist f)`:

| Function | Where the check-in defines it | Not in | The band |
|---|---|---|---|
| `letf-if` | `sys/eval.lisp` 1734 | `sys/eval.lisp.101` | defined, source `SYS: SYS; EVAL`, the same arguments |
| `eh::make-ucode-error` | `eh/trap.lisp` 29 | `eh/trap.lisp.1` | defined, source `SYS: EH; TRAP`, the same arguments |
| `si:lisp-top-level1` | `sys/rep.lisp` 36 | `sys/rep.lisp.1`; `sys/ltop.lisp.501` 430 defines it, `sys/ltop.lisp` does not | defined, source `SYS: SYS; REP` |
| `si::check-type-internal` | `eh/errmac.lisp` 514 | `eh/errmac.lisp.3`; `sys2/lmmac.lisp.393` 928 defines it, `sys2/lmmac.lisp` does not | defined, source `SYS: EH; ERRMAC`, the same arguments |
| `fef-debugging-info-present-p` | `sys/qfctns.lisp` 2799 | `sys/qfctns.lisp.779`; `sys2/sgdefs.lisp.58` 206 defines it, `sys2/sgdefs.lisp` does not | defined, source `SYS: SYS; QFCTNS`, the same arguments |
| `si::measured-from-part-size` | `io/disk.lisp` 1637 | `io/disk.lisp.295` | defined, source `SYS: IO; DISK`, the same arguments |
| `si::area-name-p` | `sys/qmisc.lisp` 92 | `sys/qmisc.lisp.664` | defined, source `SYS: SYS; QMISC`, the same arguments |

In each case the band has the definition, and the file, of the
check-in's unversioned file and not of the version before it, including
the three definitions that moved from one file to another. No compiled
code was compared with the source.

### 9. The host table and the machine locations

Observed on the running band, by typing at the Listener a form that
writes `si:machine-location-alist`, `si:host-alist` and
`(assoc "AMS-LISPM-1" si:machine-location-alist)` to a file (Method).

- `si:machine-location-alist` has six entries, `AMS-LISPM-1` to
  `AMS-LISPM-5` and `AMS-LISPM-TEST`, each with the pretty name, place,
  floor and associated machine of `amssite` `site/lmlocs.lisp` 6-20.
  The two `AMS-LAMBDA` entries, commented out there (16, 18), are
  absent. The entry of `AMS-LISPM-1` is `Lisp Machine One`, `The
  Crypt`, `(CRYPT 1)`, `OZ` (line 6).
- `si:host-alist` has twelve hosts, each with the names, system type,
  machine type, site `AMS` and Chaosnet addresses that `amssite`
  `site/hsttbl.lisp` 8-78 defines, and no other host. Nine are the
  hosts of `site/hosts.text` 15-25, with the same addresses and
  nicknames. Three, `LOCAL-BRIDGE`, `LOCAL-ITS` and `LOCAL-CADR`, at
  addresses 177001, 177002 and 177041, are those of `site/extra.hosts`
  9-11, the file `site/site.lisp` 16 names for hosts outside the host
  table.
- `LOCAL-ITS` has the system type `SERVER`, the machine type `ITS` and
  no nickname, as in `site/hsttbl.lisp` 68-72; `site/extra.hosts` 10
  has one field more than its other lines, with the nicknames `ITS`,
  `DB`, `KA` and `KL`, which neither keeps.
- Three hosts are instantiated: `AMS-LISPM-1` and `AMS-LISPM-2` as Lisp
  Machine hosts and `AMS-BRIDGE-1` as a UNIX host.

### 10. Summer time

A cold boot with the peer and a start time of 2026-07-15 12:00:00 UT,
then `(list time:*timezone* time:*daylight-savings-time-p-function*
(time:daylight-savings-p) (time:print-current-time nil))` typed at the
Listener, gives `(-1 TIME::DAYLIGHT-SAVINGS-TIME-IN-USA-P T
"15-Jul-26 14:00:54")`. The who-line shows `07/15/26 14:01`. The band
keeps the USA's rule, and in July shows the peer's UT as UT+2, Central
European summer time.

The rule (`sys` `io1/time.lisp` 220-238) has summer time from the first
Sunday in April at 2:00 standard time to the last Sunday in October at
1:00 standard time. With the zone at -1 the band therefore shows UT+1,
an hour behind Central European summer time, from the last Sunday in March to
the first Sunday in April, and on the last Sunday in October it moves
back an hour earlier, at 00:00 UT instead of 01:00. This follows from
the source and the observed rule; no boot in those weeks was run.

### 11. The display after the boot, and the checkpoint

- The boot sets TV mode bits 3 and 2 itself: `lm boot` reports TV mode
  14 (octal) at boundary 48,000,000 of the cold boot with the peer and
  at boundary 60,000,000 of one without it, standing at the date
  prompt, before any key. Its screen is black on white from then on.
  These are the bits `(si:setup-cpt)` sets on System 100: the frame
  interrupt enabled, the mouse tracked at every frame, black on white
  (`docs/compatibility.md`, The display and the mouse after a cold
  boot). Whether the band's own call of `SETUP-CPT` (result 7) is what
  sets them was not traced.
- With the peer, the Listener at boundary 48,000,000 shows the boot
  banner and the Listener's two lines on its package and readtable,
  and nothing else.
- Without the peer the date prompt is the first line of `Lisp Listener
  1` at boundary 60,000,000. `2026-12-08 12:00` and Return typed there,
  and `y` at 63,000,000, are answered `Time is Tuesday the eighth of
  December, 2026; 12:00:00 noon, OK? (Y or N) Yes.`, and the banner
  follows. By boundary 79,000,000 the Listener is idle.
- `(progn (send terminal-io ':clear-screen) (print-herald) (values))`
  and Return typed at 80,000,000 leave the Listener holding the banner
  alone.

The keys, at 20,000 boundaries per key transition, are
`tests/fixtures/304/listener-checkpoint.events`. Two runs of `lm boot
--events` with that log and `--boundaries 100000000`, no peer, as
`tools/build-listener-checkpoint` runs them, saved byte-identical state
images (23,313,408 bytes, SHA-256
`b6171807d687cc048941921c1360aa4c4abb25b85a7d8a3b809188a9d862800f`) and
screens (SHA-256
`209c8a3fe5b998b594b704751ce9fc9922f623ad4d2a55680d28c432a6c09454`),
with `lm` built at commit `ed32dc4e`, unmodified and without `--site`. The screen shows the
banner, black on white, in an idle `Lisp Machine One` Listener; the
who-line reads `12/08/26 12:00:37`.

## Not confirmed

- What `load-patches` and `make-system` do once `/sys/` and `/ams/site/`
  are served: no session ran with those paths in the pack.
- Whether the band has the `AMS-Specific` system, whose patches
  `amssite` `site/ams-specific.system` 7 puts under `SYS: AMS; PATCH;`,
  that is `/ams/patch/`. The herald does not list it, and
  `si:patch-systems-list` holds only `System` and `ZWEI` (result 8).
- That the band's compiled code is the compilation of the check-in's
  files: result 8 shows the files and definitions the band records
  agree with the check-in's unversioned files, and no build record
  ties the two.
- The summer display in the weeks the band's rule and the European one
  differ (result 10) was derived, not run.
- The mouse at every frame is read from the TV mode bits (result 11);
  no mouse was moved on this band.
- The reference simulator was not run on this disk; every observation
  here is T0's.
