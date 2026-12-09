# Worlds: System 304 beside System 100

webcadr runs one machine, the CADR with microcode 323, and on it one
world, System 100.0. This document designs running other worlds on that
machine as an option beside System 100, and applies the design to the
first of them, LM-3's System 304.0.

[design.md](../design.md) section 1.1 states the decision, and
[chaosnet-peer.md](chaosnet-peer.md) the peer's side of it; section 8
lists where each document carries this design.

Facts about System 100 cite its release sources by path under `sys/`
(`profiles/100/sources.lock`). Facts about System 304 cite the two Fossil
check-ins of section 1 by path, or are observations of its disk and of its
band running on T0, recorded in
[`profiles/304/evidence/site.md`](../profiles/304/evidence/site.md). Values
no observation has settled are marked **provisional** and collected in
section 7.

## 1. What the design rests on

| | System 100.0 | System 304.0 |
|---|---|---|
| Microload: `MCR1`, comment `UCADR 323` | partition SHA-256 `5e1fd852...57360e` (`sources.lock`) | the same bytes |
| Boot PROM, disk geometry | Trident T-300, 263,245 blocks | the same |
| Label: pack name | `MIT-LISPM-1` | `AMS-LISPM-1` |
| Label: current band | `LOD2`, `Exp 100.0` | `LOD2`, `Exp 304.0` |
| Label: partitions after `LOD6` | `LOD7`, `LOD8`, `FILE` (2,617 blocks) | one `LOD9` of 51,067 blocks; no `FILE` |
| Other bands on the disk | none | `LOD3` to `LOD6`, compressed, no comments |
| Compressed disk | 22,548,169 bytes | 76,847,673 bytes |
| `lm band LOD2` | checks passed | checks passed |
| `lm census LOD2` | 17,707 FEFs, 597,525 instructions, all legal | 18,550 FEFs, 666,137 instructions, all legal |
| Area `MACRO-COMPILED-PROGRAM` | 38 | 38 |
| The machine's host | `MIT-LISPM-1`, Chaosnet 3050 (`site/hosts.text` 3) | `AMS-LISPM-1`, 4401 (amssite `site/hosts.text` 15) |
| File and time server | `MIT-OZ` (`OZ`), 3060, UNIX (`site/hosts.text` 4) | `AMS-BRIDGE-1`, nickname `OZ`, 4403, UNIX (amssite `site/hosts.text` 17; `site/site.lisp` 12-14) |
| `SYS: <dir>;` | `/tree/<dir>/` (`site/sys.translations` 8-14) | `/sys/<dir>/`, and `SYS: SITE;` is `/ams/site/` (amssite `site/sys.translations` 3-16; seen in the peer's trace) |
| Time zone | 5, EST (`site/site.lisp` 99) | -1, CET (amssite `site/site.lisp` 4); no daylight saving set |
| Login | `(login 'lispm)` (chaosnet-peer.md 5.2) | the same form and FILE exchange, observed: `LOGIN LISPM LISPM`, home `/user/` |
| Published | disk, bands, `sys-100-0.tar.gz`, a README | the disk; no source archive |
| Licence | AGPL-3.0-or-later, stated in the README | the same terms, by the owner's determination; LM-3 has published no statement for System 304 (3.5) |

**System 304's sources** are two Fossil check-ins, not release files:

* the system: `https://tumbleweed.nu/r/sys`, branch `system-304`,
  check-in `c576cb32425c8b17e56e908c7f64baa5e2ab47a41f3f0805c3ad33d9756850b6`
  (2025-05-27, the date of the disk's cold-load band), the only check-in
  on that branch. Its patch directories for System 304 and ZWEI 130 were
  written that day and list patch 0 alone, as the band's herald reads;
  that the band was built from exactly this tree is W8. It is the whole
  tree, its directories at the top (`sys/`, `sys2/`, `patch/`, ...):
  4,934 files, 187 MB, of which 1,432 (52 MB) have no version suffix;
  the rest are older versions kept as `name.type.N`. Its `site/`
  directory describes MIT. It holds sources and almost no compiled
  files: 84 QFASL files without a version suffix, 81 of them fonts, and
  84 older versions of QFASL files.
* the site: `https://tumbleweed.nu/r/amssite`, directory `site/` at
  check-in `299f1f87108d49da1fb277b40320a38f442d7761aae89e7d3a6ca14ae7b772ec`
  (2025-05-29): 27 files, among them `site.lisp`, `hsttbl.lisp`,
  `lmlocs.lisp`, `hosts.text`, `sys.translations` and the `.system`
  declarations, 28,790 bytes. These are what the band reads at
  `/ams/site/`. The directory last changed on 2025-05-12, before the
  band was made.

Neither repository states a licence; section 3.5 gives the terms the
project takes them under.

The unmodified disk was cold-booted on T0 three times (evidence note,
Method). With the peer attached, the interface at 4401 and the peer at
4403, the boot asks the peer for the time, is answered, and reaches the
Listener before boundary 48,000,000; `(login 'lispm)` then returns `T`.
With the peer attached at System 100's addresses the peer receives no
packet, and the boot stops at `Please type the date and time:`. Nothing
but the two addresses differs between those two runs. The third boot had
no peer and reached the same prompt, where a date was typed.

The date prompt of this band reads `12/8/2026` as 12 August, because the
reader takes the month first only when the zone is American
(`io1/timpar.lisp` 1086-1096). `2026-12-08 12:00` reads the same in both
worlds.

System 303.0, which LM-3 publishes as a disk with a source archive, has
the same microload, pack name and site (checked on its disk); it would be
a world by this design and is not built.

## 2. Where System 100 is fixed in the tree

The engine has no System 100 assumption: it runs the microload the disk
holds. The fixed points are constants and paths around it. The design
replaces each:

| Fixed point | Where | Replaced by |
|---|---|---|
| The guest's address 3050, defined twice and passed by each host to the interface's power-on | `tools/lm/peer_host.h` 24, `src/host/wasm.c` 152; `tools/lm/micro_machine.c` 227, `wasm.c` 467 | the interface's power-on takes the disk's label and finds the address in the site table (3.3) |
| The peer's address 3060 | `include/lm/peer.h` 36, used by `micro_machine.c` 474, `peer_chudp.c` 277, `wasm.c` 1039 | the one core lookup that configures a peer from the interface's address (3.3) |
| File dates written at UTC-5 | `src/peer/file.c` 68 | the peer's configured zone, from the same lookup (3.3) |
| The mount name `/tree` | `src/peer/file.c` 84 | the pack's own names (3.4) |
| The release files, the pack, the checkpoint and the function-name table, by name | `Makefile` 529-530, 581, 945; `tools/build-pack` 26; `tools/gen-asset-manifest` 39, 41; `tools/build-listener-checkpoint`; `web/worker.ts` 113 | per-world rules and pins driven by the world record (3.5, 3.6) |
| The release pack attached to whatever disk runs | `web/worker.ts` 293 | a world's assets go only to that world's release disk (3.6) |
| Host and release names in the page's texts | `web/worker.ts`, `web/transfers.ts`, `web/tour.ts`, `web/index.html`, `web/licenses.html` | the world's title and tree from the manifest; the tour stays System 100's (3.6) |
| Help texts that name the System 100 disk | `tools/lm/main.c` | texts that name a release disk (3.7) |

The author `LISPM` in an `OPEN` reply stays a constant: it is the peer's
own choice, nothing on a load path reads it (chaosnet-peer.md 5.3), and
both sites log in as `LISPM`. The peer's host name is never sent in a
packet; it appears only in texts.

## 3. The design

### 3.1 The machine, a site, a world

**The machine** is everything that depends only on the microload: the
emulator core and its tiers, the boot PROM, the compiled microload, the
profile tables in `profiles/100/`, the microload fixtures, the state image
format, the peer's protocol code and the pack format. None of it is
selected, copied or parameterised.

**A site** is what a band expects of its network: who it is and who
serves it. It is all the core needs to run a disk correctly, and disks of
different systems can share one, as System 303's and 304's do. The sites
are one file, `profiles/sites.json`:

| Field | `MIT` | `AMS` |
|---|---|---|
| `host`: the machine's name, which is the label's pack name, and its Chaosnet address | `MIT-LISPM-1`, 3050 | `AMS-LISPM-1`, 4401 |
| `server`: the peer's name and address | `MIT-OZ`, 3060 | `AMS-BRIDGE-1`, 4403 |
| `timezone`: whole hours west of GMT, the guest's own measure | 5 | -1 |

`tools/gen-sites` writes it as a C table, `include/lm/site_table.h`,
committed and checked by `check-generated`. No address or zone is written
anywhere else. The generator refuses a file the core could not use
safely (section 5): among other things a zone outside -12 to 12, and a
site whose two addresses are on different subnets, since the peer does
no routing (chaosnet-peer.md 3.2).

**A world** is a system the project builds assets from: a disk, its
source, and what is made from them. Each has a record,
`profiles/<world>/world.json`, beside its own `sources.lock` and evidence
notes:

| Field | System 100 | System 304 |
|---|---|---|
| `name`, `title` | `100`, `System 100.0` | `304`, `System 304.0` |
| `disk` (an artifact of the world's lock) | `disk-sys-100-0.img.gz` | `disk-sys-304-0.img.gz` |
| `source` (an artifact of the world's lock) | `sys-100-0.tar.gz` | `sys-304-0.tar.gz`, which the project builds (3.5) |
| `site` | `MIT` | `AMS` |
| `tree`: where the source archive's directories are served | `sys/` at `tree/` | `sys/` at `sys/`, `ams/site/` at `ams/site/` |
| `checkpoint`: the event log and boundary of its Listener checkpoint | `tests/fixtures/100/listener-checkpoint.events`, 225,000,000 | (W4) |

Every value in either file carries its citation or the observation it
came from, as a profile entry does. Only the build and the page read
world records; the core and `lm` know sites alone, so a disk with no
record, such as System 303's or a band the user saved, still runs with
the right site.

A world is admissible only when its disk's current microload has a record
in the `ucode` table, which is keyed by the control store's SHA-256
(design.md 3.1). System 304's `MCR1` is System 100's byte for byte, so it
has one. A world that needs another microload is another machine, and
outside this design.

### 3.2 One set of profile tables

The profile tables are not split into shared and per-world sets, and no
world carries an overlay. Three facts decide it:

* The tables describe the machine microcode 323 implements: word and
  instruction formats, FEF and area layouts, device registers, the disk
  label. A band that boots on this microload obeys them or does not run.
  System 100's archive is where the facts are cited from, not the thing
  they describe.
* The entries that only Lisp fixes are read by tools, never by the
  engine: the band reader, the census, the disassembler and the Inside
  view. On the System 304 band the band reader's checks pass and the
  census finds every instruction legal (section 1). The fixed-area
  origins derived for System 100's cold load (`LM_AREA_ORIGIN_*`) have no
  user in the code; the tools read region origins from the band.
* A split would add a table selector to some twenty build rules and to
  every tool, and a rule for a disk that holds bands of two systems, to
  carry differences no observation shows.

So `profiles/100/` stays the one set of tables, `lm --version` keeps
naming it, and `profiles/304/` holds a record, a lock and notes but no
tables. What remains unconfirmed for System 304 is W3; a tool that meets
a structure the tables do not describe stops with its report, as it does
on any band.

### 3.3 The site follows from the disk

A CADR's Chaosnet address is set on its interface board; the band then
finds its own name, its file server and its time server by that address
in the host table it was saved with. The address is therefore power-on
configuration, as the memory size is, and it belongs to the disk: the
label's pack name is the machine's host name in both releases.

The core holds the site table and three ways to find a site in it
(`include/lm/site.h`): by a label's pack name, by a site's name, and by a
`host` address. A site is a pointer into the generated table, so nothing
outside the table can supply an address. Three rules use them, and no
host passes or holds an address of its own:

1. **Power-on.** `lm_cadr_chaos_init` is the interface's power-on and the
   only code that sets the interface's address apart from a state image
   load. It takes the attached disk's label and no address: the address
   is the `host` address of the site whose host name equals the label's
   pack name. A pack name no site has gives `MIT`'s,
   which keeps scratch and test disks as they are. The pack name is
   compared, never interpreted: no address is read from the disk. The
   call also takes an optional site, which replaces the label's; only
   `lm boot --site` passes one (3.7).
2. **A state image** carries the interface's address as device state
   (`CHAO.host_address`), so a resumed machine keeps the address it was
   saved with.
3. **Peer attach.** One core function fills a peer's configuration from
   an interface's address: the guest's address is that address, and the
   peer's own address and zone are those of the site whose `host`
   address it is. It fails when no site has the address. `lm`'s run
   loop and the Wasm host call it with the address the interface holds,
   and `lm peer --chudp`, which has no interface, with the `host`
   address of the site `--site` names; none of them sets one of the
   three fields itself.

**Comparing the pack name.** The pack name is the label's 32-byte field
without its trailing NUL bytes, as `lm label` reads it (`string_at`,
`src/image/disk.c` 157-166); both release disks pad the field with NUL
(checked on the two labels). It equals a site's host name when the two
have the same length and the same bytes with ASCII letters folded to one
case. Nothing else is trimmed or folded: a name padded with spaces
matches no site and gets `MIT`'s address.

Every later value follows from the first, so nothing can disagree: a
checkpoint of System 304 resumes with the AMS peer without anyone saying
which site it is, and a disk file the user picks on the page gets its
own site. The pack name is used and not the band's comment because
`DISK-SAVE` writes a new comment with each band, while the pack name
stays with the disk.

The peer's configuration gains one field, the zone, and the peer writes
file dates at it, without daylight saving (chaosnet-peer.md 5.3). The
peer compares packet addresses with its configuration
(chaosnet-peer.md 3.2, 3.3). `LM_PEER_OZ_ADDRESS`,
`LM_PEER_LISPM_ADDRESS`, `CHAOS_HOST_ADDRESS` and the zone constant are
deleted, so the lookups are the only way to an address.

### 3.4 The pack names the guest's paths

System 100 asks its server for `/tree/<dir>/<file>`; System 304 asks for
`/sys/<dir>/<file>` and `/ams/site/<file>`. A mount name per site would
not be enough: AMS has two roots, one of them two components deep, and a
mount is a single component.

Instead the pack's names are the guest's paths. A pack entry is named
`tree/file/fs.lisp`, `sys/sys/qcom.lisp` or `ams/site/hsttbl.lisp`, and
the peer serves the pack at the root: a path is looked up in the pack
unless its first component is `upload` or `download`
(chaosnet-peer.md 6.1). The world's `tree` field tells `tools/build-pack`
where each archive directory goes. The peer then knows nothing about any
world's tree; which paths exist is a property of the pack, pinned by its
index digest.

What follows:

* The pack's format version is 3 and the reader refuses any other. A
  version 2 pack, whose names are relative to `/tree/`, is thus refused
  whole instead of answering `FNF` to every path.
* Three first components are reserved: `upload` and `download`, which are
  the peer's mounts, and `user`, the home directory the peer's `LOGIN`
  reply names, from which the guest loads `lispm.init` when it exists
  (chaosnet-peer.md 5.2). A pack with a name whose first component is
  one of the three, ASCII case ignored as every path comparison ignores
  it, is refused by the builder and by the reader. So a pack and a mount
  never name one path, and logging in loads no init file whatever pack
  is attached.
* A name is at most 8 components and 255 bytes
  (chaosnet-peer.md 6.1), and a pack's name is the whole path. A path
  the pack serves therefore has at most 8 components counting the
  first: a System 100 file lies at most 7 components below `/tree/`.
  The deepest file in either world's archive has 4.
* A pack's first components are directories like any other, so the
  root's listing gives each with the date of its first entry, then the
  attached mounts (chaosnet-peer.md 5.8).
* The pack is optional. A peer without one answers TIME, accepts LOGIN and
  serves uploads and downloads; every other path gets `FNF`. That is what
  a disk with no world has (3.6).
* System 100's guest paths do not change; its pack's bytes, index digest
  and pin do.

System 304's pack keeps the names without a version suffix: a UNIX
pathname carries no version, and the 1,432 such files fit the pack's
4,096 entries where the whole check-in does not. With amssite's 27 they
come to 52.0 MB, under the pack's 64 MiB. Whether they are the files the
band asks for is W2. The system check-in's own `site/` directory is
served where the tree puts it, `sys/site/`, and never at `ams/site/`: it
describes MIT, and loading it would replace the band's host table with
one that lacks its own host.

The band is served the site it was saved with. Giving it a generic site
instead would mean saving a new band, so the project would ship a disk of
its own making in place of the published one.

### 3.5 Assets and licensing

The page's assets divide the way section 3.1 divides everything:

| Asset | Count | Corresponding source |
|---|---|---|
| Boot PROM, compiled microload | one each, for every world | System 100's archive, which holds the PROM's and the microcode's sources (design.md 15) |
| Release disk, Listener checkpoint, release pack | one each per world | the world's own source archive, served beside them; for the checkpoint and the pack, with their builders at the commit that built them |

Each is digest-verified against the manifest and carries its notice.
`tools/gen-asset-manifest` writes the two machine assets and one group
per world, with the world's title, its tree roots and the SHA-256 of its
disk image (3.6), from the world records and each world's lock. The page
offers exactly the manifest's worlds, and `make web-release` copies and
checks exactly their assets.

**Every world ships, with corresponding source under a stated licence.**
A world is a record, and `tools/gen-asset-manifest` fails on a record
whose lock leaves the licence of its disk or of any input of its source
empty. So there is no world that is built but held back, and no flag to
set wrongly. A disk the project has no licence for gets no record; it
still runs, as any disk does (3.1).

**System 304's licence.** LM-3 has published no licence statement for
the System 304 disk, the `system-304` branch or amssite's site files.
The owner takes all three to be under the terms of the System 100
release, AGPL-3.0-or-later. The lock records that licence for the disk,
for both check-ins and for the archive built from them, and each of
those entries carries a `license_note`: the licence follows the System
100 release's terms by the owner's determination, and upstream has made
no explicit statement. The archive's note adds what is known of the
source: it is the `system-304` check-in, made on the date of the disk's
cold-load band and the nearest to the band, and no record of the band's
build ties the two (W8). The manifest carries the notes, and the
licences page prints them with the world's group. System 304 ships as
System 100 does.

`profiles/<world>/sources.lock` has the format of System 100's and pins
that world's artifacts only. An entry is one of three kinds, told apart by
its fields, and each has a name, a licence, a role and an optional
`license_note`:

* a **downloaded file**: `url` (HTTPS), `sha256` and `size`, and for a
  compressed disk `image_sha256` and `image_size`, the image it unpacks
  to;
* a **check-in**: the repository's `url` (HTTPS, with no user or
  password), the full `checkin` hash, an optional `directory` of the tree
  the archive takes (the whole tree when absent) and `archive_at`, the
  directory of the archive it goes to, both relative and ending in `/`;
* a **built file**: `built_by`, the tool that builds it, `sha256` and
  `size`.

`tools/fetch` reads every lock and fetches into one directory
(`LM_SOURCES`): a downloaded file under its name, a check-in's clone as
`<name>.fossil`, and nothing for a built file. It fails unless those
names are distinct across all the locks, as the page's assets, served
from one directory, must be too. System 304's lock holds:

* **The disk**,
  `https://tumbleweed.nu/system-304-0-release/disk-sys-304-0.img.gz`, by
  SHA-256 (`87f0434b54dd86fa1df5251b04e0c48b86c804fa5c5fc6faba6dafa818e2e584`).
  A disk entry in either lock also records the SHA-256 of the image the
  file unpacks to (`cee4cd17...ecac78` here, 269,562,880 bytes), which
  `tools/fetch` checks with the file's own.
* **The two check-ins** of section 1, each by repository URL and full
  check-in hash. A check-in's hash is the SHA3-256 of its manifest, and
  the manifest names every file by a hash of its bytes. Both pinned
  manifests were read: the system's names all of its 4,934 files and
  amssite's all of its 194 by SHA3-256, none by the older SHA1, and
  neither lists a symbolic link. The two hashes therefore fix every byte
  the archive takes. `tools/fetch` clones each repository with Fossil
  and keeps the clone only if Fossil gives the artifact of the pinned
  hash and its SHA3-256 is that hash. The server refuses Fossil's TLS 1.3
  handshake, so every Fossil run has TLS capped at 1.2
  ([reference.md](reference.md)) by an `OPENSSL_CONF` the tool writes,
  and a Fossil home of its own. The clone runs under a file size limit
  of 1 GiB, so a repository that has grown past it fails the fetch
  instead of filling the disk; the `sys` repository, with its whole
  history, is 93 MB. The system's check-in goes to `sys/`, amssite's
  `site/` to `ams/site/`.
* **The source archive** `sys-304-0.tar.gz`, by SHA-256 and size, as a
  file `built_by` `tools/build-source-archive`. That digest is the pin
  every build checks: the build fails unless its output has it,
  whatever Fossil delivered. With no pin, the build fails and prints the
  digest and size it built.

**Building the archive.** The clones are untrusted input, so the builder
never checks one out. It asks Fossil for each pinned check-in as one tar
archive (`fossil tarball`) and copies entries from that archive to its
output: no file of either tree is written to disk under its own name,
nothing in a tree is run, and a link has nothing to resolve against. It:

* takes regular files only, and fails on any entry that is neither a
  regular file nor a directory (a symbolic or hard link, a device, a
  FIFO);
* fails on a name that is absolute, holds an empty, `.` or `..`
  component or a NUL, lies outside the tar's top directory, occurs
  twice in the output, or does not fit a ustar header (up to 100 bytes,
  after a prefix of up to 155 cut at a slash), and on a pax header other
  than one `path` record;
* keeps every other byte of a name, control characters included: ITS
  names quote with ^V (026 octal), and the System 304 check-in has files
  so named. Every message prints a name escaped (Ruby `String#dump`), so
  no control character reaches a terminal raw;
* fails when the check-ins' tars together hold more than 16,384 entries
  or 512 MiB, counting every entry, taken or not, with its header and
  padding, before its body is read (the two tars hold 5,128 files in 44
  directories; the archive takes 4,961 files and 187 MB);
* fails unless each tar ends in zero blocks, at most a record of them,
  and its gzip stream ends there with a sound length and CRC;
* fails when a check-in's `directory` holds no file;
* writes each check-in's tree, or its `directory`, under its
  `archive_at`, in byte order of the names, each entry with its
  check-in's time, owner 0 and the mode Fossil gave it (0644, or 0755 for
  a file the check-in marks executable), and compresses with no time or
  name in the gzip header, so two builds are byte-identical.

The pin is the digest of the compressed file, the bytes the page serves,
so it also depends on two things the check-in hashes do not fix: the
deflate output of the zlib that compresses (a different zlib, such as
zlib-ng, may compress the same tar differently) and the check-in time
Fossil reports, which an amended date upstream would change. Either
makes the build fail against the pin, loudly; it never yields a
different archive under the old digest. Fossil's own work in writing a
tar is that of the pinned check-in, whose manifest fixes its content;
the tar it writes falls under the clone's 1 GiB file size limit, and
the builder's limits apply as it reads. No Fossil run has a time limit:
a server that stalls a clone stalls `tools/fetch` until it is
interrupted.

It lists no fixtures: the microload fixtures are System 100's, and the
world gate checks that the disk's `MCR1` has the digest they were cut
from. Like System 100's sources, both check-ins are read by the
specification role only and never copied into the runtime; the two tools
handle them as opaque data (section 9).

System 304 adds the 77 MB disk, its source archive and its checkpoint to
the published tree, and a pack fetched file by file.

### 3.6 The page

**Choosing.** Settings has a World choice listing the manifest's worlds,
stored in the browser (`webcadr.world`), System 100 by default. A stored
value the manifest lacks reads as the default. The setting chooses which
world's release disk the page starts by itself, and nothing else.
Changing it starts the chosen world in a new worker, as Boot image
starts a picked disk (design.md 10.3): the running session is kept as
its last checkpoint and nothing is asked.

**A disk's world.** What a world adds to a running disk, the pack, the
function-name table, the texts and the tour's offer, is paired with the
disk by the disk's bytes and never by the setting. The worker takes the
SHA-256 of the disk image it is about to start, the digest a state image
names as its disk's base (state-contract.md 3.1), and the disk's world is
the manifest's world whose disk image has that digest:

* The release disk the page fetched has the world it was fetched for;
  the manifest's check admitted it.
* A disk file the user picks has a world only when it is that world's
  release image byte for byte. It then gets that world's pack, table
  and texts.
* Any other picked disk has no world. It runs with the site its label
  names (3.3), a peer without a pack (3.4), no function-name table, and
  notices and Help that name no world; the tour is not offered. A notice
  says that the disk is no release disk, so no system files are served.

So no setting can serve one system's sources to another's band, and a
disk with the pack name of a release but other contents, such as System
303's, is served nothing of System 304's. A disk the user changed and
saved outside the page is such a disk too: its changes are the user's
own, and the page cannot tell which release's files still fit it.
Natively the pack is on the user's own command line (3.7). A picked disk
keeps the storage and the start design.md 10.3 gives it, with a world
or without: its own overlay, from power-on.

The site is not the page's business; the core takes it from the disk
(3.3).

**Assets and storage per world.** A world's disk, checkpoint and pack are
fetched when that world first starts, not when the page loads, so a
visitor who stays with System 100 downloads nothing more. Each world's
release disk has its own overlay directory and its own saved session, so
switching loses neither. The start order of design.md 10.3 applies within
the world: its saved session, else its checkpoint, else power-on.

**Typing.** The login form the page types is the same at both sites.
The page never types a date: with the peer attached the boot does not
ask. A date typed for System 304, in a checkpoint's event log or a test
session, has the form `YYYY-MM-DD HH:MM`, and so does the date Help
tells a user without a peer to type: both worlds read it alike
(section 1). System 100's recorded sessions keep the keys the reference
recorded. What the page types after a cold boot, `(si:setup-cpt)` and
the banner form on System 100, is per world and comes with the
checkpoint's script (W4).

**Checkpoint.** `tools/build-listener-checkpoint` takes the world and
builds from its record's event log to its boundary, checked against the
world's pin. A world with no checkpoint cold-boots (design.md 10.3).

**Texts and tour.** Notices and Help name the world by the manifest's
title and its tree roots (`the System 304 sources are under /sys/`), and
name no host. The tour and the Demos are System 100's: they use the local
file system in the `FILE` partition, which System 304's disk does not
have, and `/tree/` paths. They are offered only while the running disk's
world is System 100. The licences page draws one group per world from
the manifest.

**The Monitor.** The microcode labels and the profile-derived names are
the machine's and shared. The function-name table is per world,
`function-names-<release>.json`, walked from that world's current band by
`tools/gen-function-names`; it records its disk's digest and the worker
refuses it for any other disk (inside-view.md 3.4), so a table can never
be shown for the wrong world.

### 3.7 `lm`

`lm` has no notion of a world: it is given a PROM, a disk and optionally
a pack, and the label selects the site (3.3). The pack is the user's own
command line, so pairing a pack with a disk is the user's choice there.
The run's configuration, printed with the pack's digest, names the site
and both addresses. Two options exist:

* `lm boot --site=NAME` sets the interface to that site's address
  instead of the label's, for a disk whose pack name was changed. It is
  the only override of the label, in `lm` or anywhere.
* `lm peer --chudp --site=NAME` (default `MIT`) gives the reference's
  peer that site's addresses and zone; it has no disk to read.

`--peer-pack PACK` attaches the peer with a pack and `--peer` attaches it
without one, on `lm boot`; `lm peer --chudp` serves no pack unless
`--peer-pack` names one. The help texts describe `DISK` as a release
disk and list the site names from the table. `lm label`, `lm band`,
`lm census` and `lm disasm` take any disk.

## 4. Starts and failures

Nothing here adds concurrency. A worker holds one machine for its life, so
a change of world is a start in a new worker after the old one is
terminated, with the storage lock released as for any other start.

A failed fetch or digest check of the new world's disk stops the start
with its reason, as any asset failure does. The previous world's session
was saved before its worker ended and resumes when the user chooses that
world again. A missing checkpoint means a cold boot, and a missing or
refused pack means a peer without one, each with a notice. A picked disk
with no world starts the same way, with the notice of 3.6.

A machine whose interface address no site has (from a state image made
with other settings) runs without a peer: transmissions are dropped and a
boot asks for the date, as design.md 11.1 describes for an isolated
interface.

## 5. Refusals

| Case | Result |
|---|---|
| `--site` names no site | usage error listing the names |
| `--site` with `--load-state` | refused: the image carries its address |
| Peer attach when no site has the interface's address | refused with the address; the machine runs isolated |
| A pack of any version but 3, a version 2 pack among them | refused whole at open |
| A pack with a name whose first component is `upload`, `download` or `user`, ASCII case ignored | refused whole at open; `tools/build-pack` refuses to write one |
| A site, host or server name that is empty or holds a byte outside 041-176; a host name longer than the label's 32 bytes; two sites with one site name, host name (ASCII case ignored) or `host` address; an address of 0 or wider than 16 bits; a `host` and `server` with equal addresses or on different subnets; a zone that is not a whole number from -12 to 12 | `tools/gen-sites` fails |
| A record whose `disk` or `source` its lock does not pin, whose lock leaves the licence of the disk or of a source input empty, whose site the table lacks, or whose `tree` serves a reserved first component | `tools/gen-asset-manifest` fails |
| A repository whose clone passes 1 GiB, or a check-in the clone does not hold | `tools/fetch` fails; nothing is built from it |
| A check-in's tar with an entry that is neither a regular file nor a directory, with an absolute name, a `..` component, a NUL (other control characters are kept, and printed escaped) or a repeated name; tars of more than 16,384 entries or 512 MiB together; an archive whose digest is not the lock's | `tools/build-source-archive` fails and leaves no output |
| A stored World setting the manifest lacks | the default world, silently |
| A picked disk whose image digest no world has | no world: no pack, table or world texts (3.6) |
| A function-name table for another disk | refused |

## 6. Tests

A world is data, so the engine's suites (lockstep sessions, whole-image
comparisons, tier equivalence, fuzzing, the browser workload) run on
System 100 only. A world proves three things of its own: that its disk
runs this machine, that its site is selected, and that its assets are
pinned and licensed. Each case has a seeded failure that shows
the code under test ran.

| Test | Passes when | Seeded failure |
|---|---|---|
| Site table (`check-tools`, `check-generated`) | `sites.json` generates the committed table | each refusal of section 5 on its own: a repeated host name in another case, an address of 0, two subnets, a zone of 13 and of 1.5 |
| Lookups (unit) | `AMS-LISPM-1` and `ams-lispm-1` find `AMS`; 4401 finds `AMS`; `MIT` by name finds `MIT` | `AMS-LISPM-2` and `AMS-LISPM-1` followed by a space find no host name; an unknown address and an unknown site name find none |
| Power-on address (unit) | the interface powered on with a label whose pack name is `AMS-LISPM-1` holds 4401, and with a 32-byte pack name no site has, 3050; a state image saved at 4401 and loaded into a machine powered on at 3050 holds 4401 | the first label with the site `MIT` passed holds 3050; the image with its address field changed to 3050 loads as 3050 |
| Peer configuration (unit) | from 4401 the peer's address is 4403 and its zone -1; from 3050, 3060 and 5 | from 4402 the function fails and no peer is attached |
| Peer zone (unit) | one modification time is written six hours apart under zones 5 and -1, each matching a vector, in a probe's reply, a listing's records and a write's `OPEN` and `CLOSE` replies; the store's last second, 2099-12-31 23:59:59 GMT, is written with the year `99` under both zones | the vectors for -1 fail with the zone left at 5 in each path; under -1 the last second must not print as year `00` |
| Pack at the root (unit, fuzz target) | `/tree/file/fs.lisp` is found in a pack that names it, and `/TREE//file/fs.lisp` too; a name of 8 components is found; a peer with no pack answers TIME and LOGIN and reads an upload, and its `/*` lists the mounts alone | the same path is `FNF` in a pack that names it `sys/...`; a version 2 pack is refused; packs naming `upload/x`, `Download/x` and `USER/lispm.init` are refused, where `uploads/x` is not; a name of 9 components is refused |
| Listing at the root (unit; chaosnet-peer.md 11) | `/*` over a pack with first components `sys` and `ams` gives both, each with its first entry's date, then the mounts | with the `ams/` entries removed the `ams` record is gone |
| `check-s4-peer` on the rebuilt System 100 pack | the `LOCAL-FILE` load and `FILE` format pass unchanged | its existing replay without the peer |
| Source archive (`check-tools`, on fixture tars the test writes; with the clones fetched, `check-pack WORLD=304`) | two builds from one fixture are byte-identical, with the stated entry order, times and owners, and have the fixture's pinned digest; the archive built from the real check-ins has the locked digest | a fixture file changed by one byte gives another digest and the build fails against the pin; fixtures with a symbolic link, a device, a `..` name and a repeated name each fail, and so does one file past a lowered limit |
| `check-world WORLD=304` (a new integration test; skips without the disk) | the disk's `MCR1` digest is the pinned one; T0 cold-boots with the peer, a start time and one upload; the peer's trace begins with the guest's RFC to contact `TIME` and the peer's answer, and that answer is the first packet the record holds; `(login 'lispm)` shows the `LOGIN` exchange in the trace; the guest copies the upload to `/download/` and the bytes are equal; with the pack, reads of one `SYS: SYS;` and one `SYS: SITE;` file open their `/sys/` and `/ams/site/` paths; a replay of the record without the peer gives the same state image | the same run with `--site=MIT` shows no packet in the trace and stops at the date prompt, so its screen differs |
| `check-world WORLD=100` | the same script passes, reading a `/tree/` path | the same seed with `--site=AMS` |
| `check-boot-screen WORLD=304` (W5) | the reference, configured at 4401, and T0 show the same screen at one boundary | T0 on the System 100 disk at that boundary differs |
| Manifest (`check-web`) | each world gets its group, with every source link at its served copy, its disk image's digest and System 304's licence notes | a fixture lock with one licence emptied fails the generator, and so does a record naming an unpinned source |
| Page (`check-web`, scripted core) | the chosen world's disk starts with that world's pack; each world keeps its own overlay and session across a switch; the tour is offered on System 100 only; a picked file that is no world's image starts with a peer and no pack, whatever the World setting | an unknown stored world starts the default; one world's saved session is not offered to the other; a picked file equal to System 304's image gets System 304's pack while the setting says System 100 |

`check-world` runs for every world whose disk is present; one cold boot
to the Listener is some 48,000,000 boundaries. Only `check-boot-screen`
ties a world to the reference; agreement of T0 with itself does not
(CLAUDE.md, Historical evidence).

## 7. Provisional values

Closing a value that needs a world's sources read, or the band's output
interpreted, is specification-role work (S), recorded in the evidence
note. A value a test closes by passing is marked I; diagnosing its
failure is specification-role work again.

| | Role | Question | Closed by | Until then, or if it cannot be answered |
|---|---|---|---|---|
| W1 | S | Is amssite's `site/` at the pinned check-in what the band was saved with? Every value read from the band so far agrees with it (evidence note, result 2), and the directory last changed before the band was made | comparing `si:machine-location-alist` and the whole host table in the band with `lmlocs.lisp` and `hosts.text` | the pinned check-in is served; a difference is recorded in the evidence note |
| W2 | S | Are the unversioned files the ones the band asks for, and which names do the pack's name rules drop? (Their count and size fit the pack, 3.4.) | building the pack and reading its list of dropped names; the paths in the peer's trace of sessions that load from `SYS:` | the pack keeps unversioned names and lists what it drops, as it does for System 100 |
| W3 | S | Do the Lisp-fixed table entries hold on the System 304 band beyond the band reader and census? | `tools/gen-function-names` on the disk; `lm disasm` of one function compared with the guest's `DISASSEMBLE` of it | `docs/compatibility.md` says the tools are confirmed on System 100; they stop with a report on a structure that fails their checks |
| W4 | S | System 304's checkpoint: the forms typed after the boot, if any, and the boundary. The check-in defines `SETUP-CPT` (`window/cold.lisp` 2290; evidence note, result 7); whether the booted band already shows black on white and tracks the mouse, or needs the form typed as System 100 does, is not observed | a cold boot with the peer, its screen and mouse tracking read before and after the form; the event log written from that | no checkpoint; the world cold-boots and the page types only the login |
| W5 | I | Does the reference boot System 304 at address 4401? | `check-boot-screen WORLD=304` | `docs/compatibility.md` records System 304 as checked on T0 only |
| W6 | S | Summer time: the band's daylight saving rule defaults to the USA's (`io1/time.lisp` 16-18), so it may show UT+2 in summer. In December it reports no daylight saving | a deterministic boot with a start time in July, reading the who-line | the peer sends UT, which is correct; a wrong display is recorded in `docs/compatibility.md` and not corrected by the peer |
| W7 | S | What `(load-patches)` and `make-system` do when served sources but no compiled files. Without `/ams/site/` served, `load-patches` stops at `/ams/site/hsttbl.qfasl`; the check-ins hold `hsttbl.lisp` and `patch/system-304.patch-directory` but no QFASL of either, the peer takes no writes outside `/download/`, and the disk has no `FILE` partition to compile into. amssite also holds a `patch/` directory, which `SYS: AMS; PATCH;` puts at `/ams/patch/` for the `AMS-Specific` system (amssite `site/ams-specific.system` 7); it is not served, because the band's herald lists no such system | a session with the pack, reading the screen and the peer's trace | the pack serves the sources as pinned; the page never runs either form by itself; a failure is an error the user can abort, recorded in `docs/compatibility.md` |
| W8 | S | Is the `system-304` check-in the source the shipped `LOD2` band was built from? It is pinned by its date, that of the disk's cold-load band (`LOD1`, comment `cold 27-May-25`), and by being the branch's only check-in. Its patch directories agree with the herald: System 304 and ZWEI 130, each experimental with patch 0 alone, written 27-May-25 (evidence note, result 7). No file's contents have been compared | `(si:get-system-version)` for each system the herald lists (`sys2/patch.lisp` 721), against the patch directories; for a sample of the band's files, the source file identity the compiler recorded (`:qfasl-source-file-unique-id`, `sys/qcfile.lisp` 160-161) against the tree's file of that name and the versions the check-in keeps | System 304 ships with this archive as its corresponding source; the archive's licence note says it is the check-in nearest the band by date and that no build record ties the two (3.5). A difference found is recorded in the evidence note and the note on the page |

No decision is open with the owner.

## 8. Where the other documents carry this design

The documents that state the target design agree with this one:

* [design.md](../design.md): section 1.1's first row is the decision
  (one machine, System 100 its reference world, other worlds as data),
  and 1.3 names other microcode versions, not other systems, among the
  non-goals. Sections 3.1 (the site table and world records), 5.1 (the
  label's pack name at power-on), 10.3 (the World setting, a world's
  assets and a picked disk), 11.1 (the peer's site and pack), 11.2 (a
  checkpoint per world), 12 and 15 (assets and licences per world)
  state their parts.
* [chaosnet-peer.md](chaosnet-peer.md): the configured addresses and
  zone (3.2, 3.3, 5.3), the pack at the root, its reserved first
  components and version 3 (6.1, 6.2), the listing over it (5.8), the
  interface and the reference's peer (7, 9).
* [device-contract.md](device-contract.md) 9.1: where the interface's
  address comes from.

`docs/build.md`, `docs/lm.md`, `docs/things-to-try.md`,
`docs/reference.md` and `docs/compatibility.md` describe the tools and
the page as they are built and what was checked, so each part of section
9 edits them for what it changes.

## 9. Implementation order

Each part is one agent's work and one reviewed commit. S marks
specification-role work, I implementation-role work.

Implementation agents work from this document, chaosnet-peer.md and the
records. They never read either check-in, the source archive's contents
or the System 304 disk's Lisp, and they do not interpret what the band
prints. `tools/fetch` and `tools/build-source-archive` handle the
check-ins and the archive as opaque data, by entry names, kinds, sizes
and digests only; they are written and tested on fixture trees the tests
make, and the real check-ins pass through them unread. Running a session
on the band and saying what its output means (which paths it asked for,
what a form printed, whether a function is there) is an observation the
specification role makes and records in the evidence note, before the
implementation part that depends on it.

Parts 2 and 3 change C that parses untrusted input, so the coordinating
session runs the sanitizer and fuzz gates on them; the rest take the
tests they touch.

1. **Records (S).** `profiles/sites.json`; `profiles/100/world.json`;
   `profiles/304/` with its record and its lock (the disk with both
   digests and both check-ins, each with its licence and note).
2. **Sites (I).** `tools/gen-sites` and its table; the three lookups;
   `lm_cadr_chaos_init` taking the label and the optional site; the
   function that fills a peer's configuration, with the zone; `--site`
   on `lm boot` and `lm peer`; the fixed constants deleted. Tests: site
   table, lookups, power-on address, peer configuration, peer zone.
3. **Pack at the root (I).** Pack version 3 in the reader and in
   `tools/build-pack`, which the world's `tree` drives; the reserved
   first components; the listing walk of chaosnet-peer.md 5.8; the
   optional pack and `--peer`; System 100's pack rebuilt and pinned
   again. Tests: pack at the root, listing at the root,
   `check-s4-peer`, `check-pack`.
4. **World gate (I).** `check-world` with its session script for both
   worlds, without System 304's pack; `check-boot-screen` by world
   (W5). The script types the forms of System 100's peer sessions
   (`tests/integration/test_s4_peer_files.rb`) and `(login 'lispm)`; a
   step that fails on System 304 goes to the specification role.
   Release files are fetched into `LM_SOURCES`, never committed.
5. **Fetch and archive tools (I).** The Fossil step of `tools/fetch`
   with its TLS cap and size limit; `tools/build-source-archive` with
   its refusals and limits. Tests: source archive, on fixtures.
6. **System 304's sources and observations (S).** Both check-ins
   fetched; the archive built and its digest pinned in the lock; the
   pack built and its dropped names read (W2). Sessions on the band
   with the pack: the host table and the versions and source files the
   band records (W1, W8), the paths it reads (W2), `load-patches` and
   `make-system` (W7), the forms and boundary of the checkpoint, written
   as its event log and the record's `checkpoint` field (W4), the tools
   on the band (W3) and the July boot (W6). Each is recorded in the
   evidence note, and what the page should say of a limitation in
   `docs/compatibility.md`.
7. **Build per world (I).** The Makefile's disk, pack, checkpoint and
   function-name rules, and the built assets' pins, take the world;
   `tools/gen-asset-manifest` writes machine assets and world groups by
   the rule of 3.5; System 304's checkpoint built from the record's
   event log and pinned; `check-world` with the pack, opening the paths
   part 6 recorded. Tests: manifest, `check-pack WORLD=304`.
8. **Page (I).** The World setting, a disk's world by its image's
   digest, per-world assets, overlay and session, texts from the
   manifest, the tour's condition, the licences page. Tests: page.
