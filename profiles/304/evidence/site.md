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
100's pack and a start time of 2026-12-08 12:00:00 UT. Two builds of `lm`
were used that differ only in two constants: the interface's Chaosnet
address and the peer's. Three kinds of run were made:

1. Addresses 4401 and 4403. A cold boot to boundary 48,000,000, then
   sessions that continue from that state. Each session types forms at
   the Listener from an event log; the screen and the peer's packet trace
   are read afterwards.
2. Addresses 3050 and 3060, System 100's. A cold boot only.
3. No peer. A cold boot to the date prompt, where a date was typed.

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
`io1/time.lisp` 16-18). Whether the band keeps that default, and so what
it shows in summer, was not run.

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
describe. No file of the band has been compared with the check-in.

## Not confirmed

- That the host table and the location list in the band equal `amssite`'s
  `site/hosts.text` and `site/lmlocs.lisp` in every entry. Every value
  read above agrees. Printing `si:machine-location-alist` and the band's
  hosts and comparing them would settle it.
- The summer display (result 3).
- What `load-patches` and `make-system` do once `/sys/` and `/ams/site/`
  are served: no session ran with those paths in the pack.
- Whether the band has the `AMS-Specific` system, whose patches
  `amssite` `site/ams-specific.system` 7 puts under `SYS: AMS; PATCH;`,
  that is `/ams/patch/`. The herald does not list it.
- That the band was built from the `sys` check-in (result 7): the
  versions `si:get-system-version` returns in the band, and for a sample
  of its files the source file the compiler recorded, compared with the
  tree, would settle it.
- Whether the booted band shows black on white and tracks the mouse at
  every frame without `SETUP-CPT` typed, as System 100's does not.
- The reference simulator was not run on this disk; every observation
  here is T0's.
