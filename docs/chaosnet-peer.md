# The Chaosnet peer: time and file service for the release tree

The release band does not contain the local file system. The release loads
it only from a Chaosnet file server, the site's system host MIT-OZ
([E11](../profiles/100/evidence/E11.md), part 3). This document designs
the peer that plays that host: an endpoint on the machine's virtual
Chaosnet that answers the guest's TIME request at boot and serves the
pinned release tree read-only through the FILE protocol, with the login
the protocol needs. It also serves the files the user uploads,
read-only, and takes the files the guest writes into one download
directory, which reach the host only through the user (sections 5.6,
6.3, 6.4). [design.md](../design.md) section 11.1 sketches it; plan
S4.4 builds the time and release-tree service, and S4.5, S5 and S7.2 the rest
(section 13). The Chaosnet interface itself, the registers and how
a packet enters and leaves the machine, is
[the device contract](device-contract.md) section 9.

S4.4 is done when:

* a cold boot takes its date from the peer and does not ask for it;
* `(make-system (quote local-file))` loads the local file system from the
  peer;
* `(fs:initialize-file-system)` then formats the disk's `FILE` partition.

Facts about the guest cite the System 100 release sources by path
relative to its `sys/` directory (`profiles/100/sources.lock`,
`sys-100-0.tar.gz`), with line numbers. Facts about the reference cite
usim's source at the fork commit pinned in `reference/usim.pin`. Values
that only a run can settle are marked **provisional**; each names the run
that settles it and what the peer does until then. Section 12 collects
them.

The peer knows no world. Its own address, the guest's and the zone it
writes dates in are configuration, taken from the site the disk selects,
and the paths it serves are whatever its pack names
([worlds.md](worlds.md) 3.3, 3.4). System 100 is this document's example
throughout: the site `MIT`, with the guest MIT-LISPM-1 at 3050, the peer
MIT-OZ at 3060 and zone 5 (EST), and a pack whose names begin with
`tree/`. Another world differs in those values and in nothing else here.

## 1. What the guest does

**At boot.** The warm initialisation list sets the timebase
(`io1/time.lisp` 719-721, run from `sys/ltop.lisp` 337). Unless the site
is standalone, `TIME:INITIALIZE-TIMEBASE` asks the network time function
(`io1/time.lisp` 226-231). That function is `CHAOS:HOST-TIME`
(`network/chaos/chuse.lisp` 913). It sends an RFC to contact `TIME` at each
host of the site option `:CHAOS-TIME-SERVER-HOSTS`, here only `OZ`
(`site/site.lisp` 89). It waits 300 ticks (5 s) for the last host
(`chuse.lisp` 919-941); the guest's own retransmission repeats the RFC
every 30 ticks in that time (section 3.6). With no answer it prompts
`Please type the date and time:` (`io1/time.lisp` 238-240). No other boot
initialisation sends a packet: the file protocol's system initialisation
only resets local state (`network/chaos/qfile.lisp` 452-463), and the
guest sends routing packets only when it has secondary subnets
(`network/chaos/chsncp.lisp` 2267-2275).

**For `(make-system 'local-file)`.** The system's declaration file is
registered as `SYS: FILE; FS` (`sys/sysdcl.lisp` 452-453). `SYS:` is a
logical host on MIT-OZ whose directories translate to `/tree/<dir>/`
(`site/sys.translations` 8-14; `site/site.lisp` 5-38, 69-75). MIT-OZ is
Chaosnet host 3060, a UNIX server (`site/hosts.text` 4). A UNIX pathname
goes on the wire as `/a/b/name.type`, without a version
(`io/file/pathst.lisp` 1031-1097), and an all-uppercase component becomes
lowercase (`io/file/pathst.lisp` 1009-1011; `io/file/pathnm.lisp`
1053-1076). The guest therefore asks for names such as
`/tree/file/fsdefs.qfasl`. The translations hold doubled slashes
(`site/sys.translations` is read with the Common Lisp readtable), and the
UNIX parser collapses them: P5's session received every name lowercase
with single slashes, such as `/tree/file/fs.lisp` and
`/user/lispm.init`. The peer's lookup (section 6.1) still collapses runs
of `/` and ignores ASCII case.

Opening any file with nobody logged in first forces a login
(`io/file/open.lisp` 460, 572, 1053-1085). E11 run 2 observed the
resulting prompt `Please log in.`; the user types a name. The Listener
reads a form when its parenthesis closes, so a Return typed after
`make-system`'s form is the prompt's answer: an empty name, which the
guest sends as `LOGIN` with no user and the peer refuses with `UNK`,
after which the guest asks for a password. The session types no Return
after a form. Logging in
then tries to load `<home directory>lispm.init`, where a missing file is
not an error (`sys2/login.lisp` 27-60). The guest then connects to
contact `FILE 1` at OZ (`qfile.lisp` 16-17, 97-102), where E11 run 4
stopped with `Host MIT-OZ not responding`. That is `CHAOS:CONNECT`
giving up after 600 ticks (10 s) without an OPN (`chuse.lisp` 11-67).

Then, in order (`sys2/maksys.lisp` and `sys2/patch.lisp` as cited in
section 5.7), after `LOGIN`, `DATA-CONNECTION` and an `OPEN READ DEFAULT`
of `/user/lispm.init` that gets `FNF`, the guest:

1. probes `/tree/file/fs.qfasl`, which must not exist;
2. reads `/tree/file/fs.lisp`, the system declaration;
3. reads `/tree/file/fs.directory`, the patch directory;
4. loads `fsdefs`, `fsstr`, `fsguts` and `fsacc` `.qfasl` from
   `/tree/file/`;
5. reads `fs.directory` again and `fs-54.directory` twice.

It compiles nothing and loads no patch file. `fs-54.directory` lists only
patch 0. P5's session received exactly this order: the probe and the
declaration's read before a second probe of `fs.lisp`, the QFASL files
as `OPEN READ BINARY BYTE-SIZE 16`, the others as `OPEN READ CHARACTER`,
each read followed by `CLOSE`. The peer still serves whatever order comes.
One confirmation comes from the guest, not the peer, before the loads:
`Load all four of them and Make Local-File patchable? (S, Y, or N)`. The
session answers it with `Y`, or passes `:noconfirm`.

**For `(fs:initialize-file-system)`.** No network traffic. It asks
`Do you really want to clobber partition FILE on unit 0 ()? (Yes or No)`,
read as a line, and then writes the
`FILE` partition and stamps the root directory with the time of day
(`file/fsguts.lisp` 9-56, 863-870) and sets the partition's comment to
`LM File System` (`fsguts.lisp` 57). It needs a set clock, which the
boot's TIME answer provides.

## 2. Where the peer lives

The peer is a network endpoint, not Lisp semantics (design 11.1). It is
also not host-specific: the native tools, the browser and the reference
need the same protocol behaviour. It is therefore one portable C
component, `src/peer/`. It is built natively and into the Wasm core, has
no libc file or socket I/O and no browser dependency, and reaches files
only through a store interface (section 6). Hosts attach it; they do not
implement it:

* the native `lm` attaches it to the run loop in-process;
* the Wasm core links it, and the browser worker supplies only the stores'
  bytes and the time of day. No TypeScript speaks Chaosnet;
* `lm peer --chudp` wraps it in a UDP front end for the reference
  (section 9).

`src/host/` keeps only the host-specific parts: reading native uploads,
the native download sink and the CHUDP socket.

The peer is not part of the machine. Its state is not in the state image,
and a resumed checkpoint starts with a fresh peer (section 3.8).

## 3. The switch and the Chaosnet subset

### 3.1 Attachment and delivery

The interface hands each transmitted packet that is neither looped back
nor addressed to itself to the host's transmit service
(`include/lm/cadr_chaos.h` 88-99; device contract 9.4). The run loop
installs a service that only copies the packet into the peer's inbound
queue. The queue holds 16 packets; a packet arriving at a full queue is
dropped, as a busy network drops it, and the guest retransmits. The peer
never runs inside a bus access.

At each macroinstruction boundary the run loop does two things. It lets
the peer consume its inbound queue. Then, while the interface's
`receive_empty` is set, it offers the peer's oldest outbound packet with
`lm_cadr_chaos_offer` (`cadr_chaos.h` 124-133). This is the rule logged
packets already follow: an input is delivered at the first boundary at
which its device can take it (`adapter-events.c` 46-50 in the fork;
device contract 10). The peer's work is therefore a function of the
guest's packets and the virtual time at which they were sent, so a
deterministic run with the peer attached is reproducible.

The peer is the run's only packet source: a run with the peer attached
refuses an event log that holds `chaos` events. The log may still hold
keys and mouse events, as a scripted session does. At each boundary the
run loop delivers due logged input first, under its existing rule
(device contract 10), and then offers the peer's packet. A peer packet
never holds back a logged key.

**Counting and the record.** Every input a boundary delivers counts in
the machine's `events_delivered` (state contract 1.4): each logged key,
mouse event and packet, one the run skips included, and each packet the
peer delivers. A deterministic run can record each input it delivered,
in delivery order, at the count of the boundary that delivered it
(`--record`, which needs a run from power-on). The record therefore
holds exactly the inputs `events_delivered` counts, and the count is
always the number of record entries so far. A key held back behind a
busy keyboard is recorded where it was taken, so a peer packet
delivered meanwhile keeps its place. The run skips a logged event only
when it is of no known kind, outside its device's ranges, or a packet
the interface refuses; the log's reader refuses every such event before
a run starts (`include/lm/cadr.h`), and a run with the peer has no
logged packets. A run that records therefore skips nothing, and the
record needs no form for a skip.

The record replays without the peer, in T0 and in the reference
(section 8). By induction on the boundaries, the replay's machine equals
the run's before each boundary: each recorded input finds its device
able to take it at its recorded count, as it did in the run, and nothing
else is delivered. The replay therefore ends in the run's state,
`events_delivered` included, by construction; comparing the two needs
no defined difference.

**The log's position.** The position of the next logged event is not
in the state image. The machine keeps it beside its image state, as it
keeps other host-side fields, and only the run loop's logged delivery
advances it. Power-on sets it to 0. `lm_load_state`, the one path every
image load takes, sets it to the image's `events_delivered`: the
position in a log that holds every input the saving run delivered,
which is the saving run's record or, for a run without the peer, the
log it replayed. No host sets it, except as the continuation rule below
says. Each kind of run starts the two values as follows and advances
them separately:

| Run | `events_delivered` starts at | The position starts at |
|---|---|---|
| from power-on | 0 | 0 |
| from an image, replaying its record or log | the image's count | the image's count |
| from an image, with a continuation script | the image's count | 0 |

From there each logged input delivered or skipped advances both, and
each peer packet advances `events_delivered` alone. The difference
between them is therefore the peer's packets in a run from power-on,
0 in a replay from an image, which has no peer, and the image's count
plus the peer's packets in a continuation.

Before a log runs from a loaded image, the run checks that the position
is sound: at most the log's length, and, when it is not 0, the entry
before it is due no later than the image's `icount`. A log that fails
either check does not belong to the image and is refused.

A checkpoint saved by a run with the peer resumes in one of three ways:

* **from its record**, with `--load-state IMAGE --events RECORD` and no
  peer: the replay continues exactly where the run stood;
* **with a fresh peer and no log**, deterministic or interactive, its
  count continuing from the image's (section 3.8);
* **with a fresh peer and a continuation script**, `--load-state`,
  `--peer-pack` and `--events` together: the script is new input for
  the resumed run, not the saving run's log, so `lm boot` sets the
  position to 0 after the load and refuses a script with an entry due
  before the image's `icount`. A `--record` of such a run is not
  possible, since `--record` needs a run from power-on.

The state image's format is unchanged.

`lm boot` attaches the peer with `--peer-pack PACK`, which it reads into
memory before handing it to `lm_pack_open`; `--start-time 'YYYY-MM-DD
HH:MM:SS'` (GMT, 1900-2035, the reference's `start_time` form) sets the
deterministic start time, and under `--interactive` the TIME answer is
the system clock. `--record LOG` writes the record from power-on under
deterministic time, and `--peer-trace` writes each packet's opcode,
indexes, number and printable data to standard error for diagnosis.

### 3.2 Addresses and the switch

The guest's address is the interface's `host_address`, which the guest
reads at boot (`chsncp.lisp` 748-751). The interface takes it at power-on
from the site the disk's pack name selects, and the peer's own address is
that site's server's; the peer is given both when it is attached and
compares packets with them ([worlds.md](worlds.md) 3.3). At the `MIT`
site the guest is 3050, MIT-LISPM-1 (`site/hosts.text` 3;
`docs/reference.md` configuration), and the peer is 3060, MIT-OZ. Both
are on subnet 6, so the guest sends to 3060 directly and needs no routing
(`chsncp.lisp` 304-317, 1932-1940). A site's two addresses are on one
subnet in every site the table holds.

The switch has one other host. A guest packet is the peer's when its
hardware destination, the word the guest appends after the packet
(`chsncp.lisp` 1939-1940, 2010-2020), is the peer's address. Every other packet,
broadcasts included, is dropped: no packet leaves the process (design
11.1).

### 3.3 Packet format

A packet is 8 header words, then data, 16 bits each (`chsncp.lisp`
78-82, 497-517):

| Word | Contents |
|---|---|
| 0 | opcode in bits 15-8; bits 7-0 must be 0 (a nonzero low byte makes the guest drop the packet, `chsncp.lisp` 1352) |
| 1 | data byte count in bits 11-0, at most 488; forwarding count in bits 15-12 |
| 2, 3 | destination address (subnet in bits 15-8, host in 7-0) and index |
| 4, 5 | source address and index |
| 6 | packet number |
| 7 | acknowledgement number |
| 8 on | data, two bytes a word, the first byte in bits 7-0 (`chsncp.lisp` 821-826, 1107-1114) |

A 32-bit quantity is its low half in the first word (`chsncp.lisp`
2167-2171).

**From the guest.** The transmit service delivers the packet's
`8 + ceil(n/2)` words, n the byte count, then three more: the hardware
destination, and the source and check word the interface adds (device
contract 9.4). The peer accepts a packet only when the count is exactly
`8 + ceil(n/2) + 3` with n at most 488, the low byte of word 0 is 0, the
hardware destination is the peer's address, and header words 2 and 4 are
the peer's address and the guest's (3060 and 3050 at the `MIT` site).
Anything else is dropped without an answer. The source and check
words are ignored.

**To the guest.** The peer offers `8 + ceil(n/2)` words followed by three
trailer words: the guest's address as hardware destination, the peer's
as source, and the check word
the interface computes for a transmission (device contract 9.4). The
guest drops a packet whose word count, bit count or hardware destination
disagree with that layout (`chsncp.lisp` 1895-1919). It never checks the
check word, only the CSR's CRC bit, which the interface never sets
(device contract 9.3). A peer packet is at most 8 + 244 + 3 = 255 words,
the most the microcode reads of one packet (device contract 9.2). The
words beyond 255 that the device contract's `TODO.md` question concerns
therefore never come from the peer.

### 3.4 Opcodes

Opcodes are octal (`chsncp.lisp` 57-71):

| Op | Name | The peer |
|---|---|---|
| 1 | RFC | receives (section 3.5); sends to open a data connection (section 5.2) |
| 2 | OPN | sends to accept a FILE RFC; receives in answer to its RFC |
| 3 | CLS | sends to refuse a contact; on receipt closes the connection |
| 5 | ANS | sends the TIME answer |
| 6 | SNS | on receipt answers STS and retransmits (section 3.6) |
| 7 | STS | sends and receives (section 3.6) |
| 11 | LOS | sends for a packet on an unknown connection (section 3.7); on receipt closes the connection |
| 14 | EOF | sends at the end of a file; controlled |
| 200 | DAT | character data, and every control command and reply |
| 201 | synchronous mark | sends after closing a read (section 5.4) |
| 300 | binary data | QFASL contents |

Controlled packets carry a packet number and are kept until acknowledged:
RFC, OPN, EOF and every opcode from 200 up (`chsncp.lisp` 1203-1211;
`chuse.lisp` 181-188, 376-383). The peer drops FWD (4), RUT (10), LSN
(12), MNT (13), UNC (15) and BRD (16), which the guest does not send to
it on these paths. Asynchronous marks (202) and notifications (203)
(`qfile.lisp` 25-31) are not part of the peer.

### 3.5 Opening

**The guest's RFC.** The data is the contact name, then a space and the
arguments (`chsncp.lisp` 1606-1610). The guest numbers it 0
(`chuse.lisp` 159-191). A retransmission carries the same number and
rewrites the acknowledgement field (`chsncp.lisp` 1801), so the peer
reads no meaning into an RFC's acknowledgement. The peer matches the
name up to the first space:

* `TIME`: an ANS with 4 data bytes, the time of day as seconds since
  1900-01-01 00:00 GMT, low half first (`chuse.lisp` 911-948; the
  guest's own server, `network/chaos/chsaux.lisp` 845-869). The guest
  accepts the ANS only while its RFC is outstanding and checks only the
  destination index and source address (`chsncp.lisp` 1386-1388,
  1730-1738). Section 4 gives the value.
* `FILE` with argument `1`: an OPN (below), and the connection becomes a
  FILE control connection (section 5).
* any other name: a CLS whose text says there is no server for it. The
  guest reports a CLS as a refusal (`chuse.lisp` 48-59).

A TIME RFC is answered each time it arrives; the peer keeps no state for
it. A repeated FILE RFC, one with the source address and index of a
connection the peer already has, is answered with that connection's OPN
again; it never opens a second connection.

**The peer's OPN.** The guest takes from it (`chsncp.lisp` 1646-1659):

* the peer's index, from the source index;
* the peer's window, from the second data word (packet word 9);
* the peer's first packet number, from word 6.

The OPN's acknowledgement must be at least the RFC's number, 0, or the
guest keeps retransmitting its RFC (`chsncp.lisp` 1430-1444). The peer
sends 4 data bytes: packet word 8 is the RFC's packet number and word 9
the peer's window, 5 (section 3.6). It numbers the OPN 1, the way the guest numbers its
own (`chuse.lisp` 370-383), and acknowledges 0. The guest answers with
an STS (`chsncp.lisp` 1656-1658).

**The peer's RFC.** For a data connection the peer opens a connection to
the guest (section 5.2). The guest learns the peer's window from the
RFC's acknowledgement field (`chsncp.lisp` 1634), so the peer puts its
window, 5, there. It numbers the RFC 0. The guest answers with an OPN, numbered 1,
that carries the guest's window in packet word 9 (`chuse.lisp` 370-383).
The guest sends no data until the peer acknowledges that OPN
(`chuse.lisp` 347-349, 373). The peer acknowledges it with an STS at
once.

**Indexes.** The peer numbers its connections from a counter that starts
at the same value in every run, never from a random source. The index's
low 7 bits are the connection's slot, 1 to 16 (never 0, which the guest
also never uses, `chsncp.lisp` 962-994). The high 9 bits are a per-slot
count raised at each reuse, so a stale packet never matches a new
connection.

### 3.6 Packet numbers, acknowledgement and windows

Packet numbers are 16-bit and compared modulo 2^16 (`chsncp.lisp`
689-702).

**Receiving.** The peer keeps the number of the last controlled packet it
received in order, R. A packet numbered R + 1 is consumed only if the
rings have room for everything consuming it can produce: a slot on the
control connection for a command's reply, and for an input file's
`CLOSE` also a slot on the file's data connection for the mark that
follows (section 5.4). Other packets, a write's data among them
(section 5.6), produce nothing that needs a slot. Otherwise
it is dropped unacknowledged and the guest retransmits it. The peer has
no read buffer, so received and read are the same. A packet at
or below R is a duplicate: the peer drops it and sends an STS. A packet
beyond R + 1 is dropped too, and the guest retransmits it
(`chsncp.lisp` 1781-1812); the peer keeps no out-of-order list. Every
packet the peer sends carries R as its acknowledgement.

**STS.** Its 4 data bytes are a receipt word, R, and the sender's window
(`chsncp.lisp` 1150-1158). The guest reopens its send window only from
the acknowledgement field, not from the receipt word
(`chsncp.lisp` 1413-1417, 1448-1462), so the peer's STS carries R in
both. The guest ignores an STS's packet number, and the guest's STS
packet numbers are stale buffer contents (`chsncp.lisp` 1087-1096); the
peer ignores them too.

**Sending.** The peer keeps every controlled packet it sends until the
guest's acknowledgement field covers it. It sends a new controlled packet
only while fewer than the guest's window are unacknowledged
(`chsncp.lisp` 1448-1454). The guest's window starts at 1 and is set by
its OPN or its STS: 15 for a data connection (`qfile.lisp` 22), 5 for the
control connection (`qfile.lisp` 18). The peer clamps it to 128, the
guest's own maximum (`chsncp.lisp` 102-103).

Each connection has an outbound ring of 128 packets, which holds every
packet sent and not yet acknowledged. Data is generated into it as the
window opens, a file chunk at a time, and a command is consumed only
when its reply has a slot (above). The ring therefore never overflows,
whatever the guest sends, and the peer holds at most one window of a
file in memory. The peer's own window is 5, the file protocol's control
window: no command needs more outstanding, and a write's data flows to
the peer at that window (section 5.6).

**Retransmission.** In-process, a delivered packet is lost only if the
guest resets its interface with the packet unread (device contract 9.2)
or drops it itself. The in-process peer therefore has no timer: it
retransmits all its unacknowledged packets when the guest sends SNS. The
guest sends SNS every 10 s while it has unacknowledged output, and after
1 minute of silence on an open connection (`chsncp.lisp` 90-91,
1816-1832). A timer could only fire at a slice boundary, and slices are
not part of a deterministic run's inputs. SNS-only recovery suffices
in-process: in P5's session the peer delivered each of its 362
connection packets once and retransmitted none; the guest's four SNS
came on idle connections after the load and were answered with STS.
Were a session to stall, the remedy would be a retransmission deadline
in virtual time, delivered like the interval timer's. The CHUDP front end
retransmits on a wall-clock timer as well (section 9).

A reset or receiver clear with a packet unread is not such a loss. The
interface then leaves `receive_empty` clear and takes no further packet
from the host (device contract 9.2), so nothing the peer sends reaches
the guest again. The guest resets its interface when it reinitialises
the network, as at a warm boot. Whether the interface should recover is
the device contract's open question (`TODO.md`, Chaosnet reception can
stop for good); the peer cannot repair it.

**Duplicates of the guest's packets.** The guest retransmits its
unacknowledged packets every 30 ticks, backing off to 960 ticks for later
ones (`chsncp.lisp` 89, 1781-1812). The peer answers each duplicate with
an STS, which stops that retransmission.

### 3.7 Closing and loss

* **EOF.** After the last data of a file the peer sends EOF, a controlled
  packet. The guest acknowledges it like data (`chsncp.lisp` 1418-1419).
  When the guest sends EOF at the end of its own output, it then waits
  with no timeout until the EOF is acknowledged (`chuse.lisp` 639-650;
  `chsncp.lisp` 1239-1251). The peer acknowledges it like any packet.
* **CLS from the guest** (`chuse.lisp` 498-523) closes the connection at
  the peer, and with it any file open on it. The peer sends nothing back.
  The guest closes a TIME request locally without sending anything
  (`chuse.lisp` 91-147).
* **LOS from the guest** closes the connection.
* **Ownership.** A FILE control connection owns the data connections
  made through it and the files open on them. Closing or losing the
  control connection, by CLS, LOS, the peer's LOS for an unknown index or
  eviction, releases all of them without sending anything. The guest drops its
  data connections locally when it resets a host unit
  (`qfile.lisp` 67-83), and frees a CLS for a connection it no longer
  has without answering (`chsncp.lisp` 1677-1697), so nothing would be
  gained by telling it.
* **A packet for no connection.** A controlled packet, STS or SNS whose
  destination index is no open connection of the peer gets a LOS. Its
  text says the index is unknown. The guest's LOS reply has the same
  shape (`chsncp.lisp` 1386-1393, 1098-1121). The guest moves such a
  connection to its lost state (`chsncp.lisp` 1699-1720), and the file
  protocol opens a new control connection on its next request.
* **Eviction.** A connection the guest forgets silently, as a host-unit
  reset or a warm boot does, is never closed. When a new connection finds
  every slot in use, the peer evicts the least recently active control
  connection, the one on which, or on whose data connections, it heard
  from the guest least recently, with its data connections, and takes a
  freed slot. For the guest's RFC any control connection may go; every
  data connection belongs to a control connection, so a full table always
  holds one. For a `DATA-CONNECTION` the requesting control connection is
  kept, and only when it is the sole control connection, holding every
  other slot with its own data connections, does the command get `NER`.
  So a forgotten connection never blocks a live one. A guest that still
  uses an evicted connection recovers through the LOS its next packet to
  the evicted index meets.

### 3.8 A resumed checkpoint

A checkpoint saved with the peer attached resumes either from the
run's record, with no peer (section 3.1), or with a fresh peer, as
described here. The peer's connections are not saved. After a state
image is loaded with the peer, the guest's open connections to OZ meet a
fresh peer, which answers each with LOS, and a download the guest had
open is lost (section 6.4). The guest's file host then reconnects and logs in again. The time
of day the guest holds is the one it had when saved; whether it asks
again is the open question `TODO.md` records for the Listener checkpoint.
Recovery after a resume is **provisional** until P5's session resumes a
checkpoint taken with a file open and reads the file again.

## 4. The time service

The peer answers TIME with seconds since 1900-01-01 GMT, 32 bits, so the
answer wraps at 2036-02-07 06:28:16 GMT, as the reference's does
(`docs/reference.md`, Deterministic mode). The value depends on the mode
(design 8.1, 8.2, 11.1):

| Mode | Answer |
|---|---|
| Interactive | the host's time of day, which the host passes to the peer at each TIME request; `lm` reads the system clock, the browser `Date.now()` |
| Deterministic, with a start time | the configured start time plus the whole virtual seconds elapsed since power-on |
| Deterministic, without one | no ANS: the guest asks for the date, and the session's log types it |
| Lockstep | the peer is not attached; both engines receive the oracle's recorded ANS as a logged packet (section 8) |

UPTIME and STATUS get the CLS of any other contact: no boot or load path
asks for them (section 1).

## 5. The FILE protocol subset

### 5.1 Commands and replies

Every command and reply is one DAT packet (opcode 200) on the control
connection, as Lisp Machine characters. A line ends with Return, 215
(`qfile.lisp` 339-340, 569-570, 913-916). A command reads:

    <tid> <handle> <command> <arguments>

* `<tid>` is `T` and four digits (`qfile.lisp` 119-140).
* `<handle>` is empty for commands without a file, which leaves two
  spaces (`qfile.lisp` 238, 414).
* Path arguments follow, each on its own line.

A reply starts with the same transaction id and handle, then the command
name, then its results (`qfile.lisp` 304-317, 347-371). An error reply
puts `ERROR` where the command name would be, then a three-letter code,
a severity letter `F` and a message (`qfile.lisp` 271-301).

The codes the peer uses, from the guest's table (`io/file/open.lisp`
36-350):

| Code | When | The guest's condition |
|---|---|---|
| `FNF` | no file of that name; an `OPEN WRITE` with `IF-DOES-NOT-EXIST ERROR` (section 5.6) | file not found (`open.lisp` 180-182): the only code probes and `lispm.init` treat as absence (`open.lisp` 546-548, 955-964) |
| `DNF` | a `DIRECTORY` whose pattern names no directory (section 5.8) | directory not found (`open.lisp` 203-204) |
| `IPS` | a `DIRECTORY` pattern or a `COMPLETE` line outside the limits of section 5.8 | invalid pathname syntax (`open.lisp` 240-241) |
| `UKC` | a command the peer does not implement | unknown operation (`open.lisp` 63) |
| `ACC` | a write anywhere but a single name in an enabled `/download/` (section 5.6); a delete, rename or other change to a store | access error (`open.lisp` 219) |
| `IBS` | an OPEN with a byte size other than 8 for character or 16 for binary; a binary read of an odd-length file (section 5.4) | invalid byte size (`open.lisp` 136) |
| `NER` | a `DATA-CONNECTION` with no slot free or to evict (section 3.7); an `OPEN READ` or `OPEN WRITE` on a data connection that already carries a file in that direction; a `DIRECTORY` on one whose read direction carries a file or a listing, and an `OPEN READ` on one that carries a listing (section 5.8) | not enough resources (`open.lisp` 55) |
| `NMR` | an `OPEN WRITE` the download sink has no room for, or whose `ESTIMATED-LENGTH` exceeds the file limit (section 5.6) | no more room (`open.lisp` 157-160) |

A transaction id is `T` and 1-4 digits. A handle is `I` or `O` and 1-4
digits, the form the guest generates (`qfile.lisp` 226-227); the
`DATA-CONNECTION` arguments must have that form too, since one becomes
the contact name of the peer's RFC. The peer parses only the fields
below. A command that does not start with a well-formed transaction id
is dropped. A command with a well-formed id but a malformed handle,
an unknown handle, an unknown command or a malformed argument gets an
error reply that echoes only the id and, if well formed, the handle. Its
code is `UKC`, the guest's code for an operation the server does not
perform, except where this section names another. A handle is known when
it is either handle of a data connection of the same control connection
(section 5.2); a command with any other nonempty handle gets `UKC`, and
so does `CLOSE` on a handle with no open file. A well-formed id followed
by nothing, or by no space, is malformed and gets `UKC`.

### 5.2 LOGIN and DATA-CONNECTION

**LOGIN.** The guest sends `LOGIN <user> <password> <account>` with an
empty account (`qfile.lisp` 390, 413-415). Without a stored password it
guesses the user name's last part (`io/file/access.lisp` 203-244), so it
does not prompt. The peer accepts any user and password; it holds
nothing a password could protect. It replies:

    LOGIN <user> /user/<Return><user><Return><space>

These fields are the user, the home directory, the personal name and a
one-character group (`qfile.lisp` 420-438; `access.lisp` 162-175). The
guest needs the space after the user token. The home directory is
always `/user/`, which no store serves: it is no mount, and no pack may
name a path under it (section 6.1). So the guest's probe
for `/user/lispm.init` gets `FNF`, which login accepts. Neither an
uploaded file nor a pack's is therefore ever loaded as an init file. The user token is
echoed only after the peer checks it: 1-32 characters from 041-176. A
longer or other name gets an error reply with code `UNK` (`open.lisp` 72), which the guest
treats as a login problem and asks again (`qfile.lisp` 423-428).

**DATA-CONNECTION.** The guest listens on contact `O<nnnn>` and sends
`DATA-CONNECTION I<nnnn> O<nnnn>` (`qfile.lisp` 226-239). The peer:

1. opens a connection to the guest with an RFC to contact `O<nnnn>`
   (section 3.5);
2. records the pair on it: `I<nnnn>` names the direction from the peer
   to the guest, and `O<nnnn>` the other, which only writes would use.
   Later commands name the connection by either. A pair that reuses a
   handle of an existing data connection of the same control connection
   replaces that connection, which is released first;
3. replies `DATA-CONNECTION`.

The guest accepts the reply before or after the RFC, and waits 30 s for
the RFC (`qfile.lisp` 240-260). One data connection carries one open
file at a time in each direction (`qfile.lisp` 53; `access.lisp`
669-681). `UNDATA-CONNECTION`, with the data connection's `I<nnnn>` in
the handle field, closes it (`qfile.lisp` 265-269): the peer releases the
connection, dropping any file on it, and replies `UNDATA-CONNECTION`. It
sends nothing on the released connection; a guest packet that still
reaches it gets LOS (section 3.7).

### 5.3 OPEN

    OPEN <direction> <mode> [options]<Return><path><Return>

The direction is `PROBE`, `READ` or `WRITE` (section 5.6), and the mode `CHARACTER`, `BINARY`
or `DEFAULT` (`qfile.lisp` 551-557, 917-946). The load path sends four
forms:

| Form | Sent by |
|---|---|
| `OPEN PROBE CHARACTER`, empty handle | `PROBEF`, `MULTIPLE-FILE-PLISTS` (`open.lisp` 955-964; `qfile.lisp` 1068-1119) |
| `OPEN READ CHARACTER` | `READFILE` (`open.lisp` 2048-2052) |
| `OPEN READ BINARY BYTE-SIZE 16` | `FASLOAD` (`sys/qfasl.lisp` 157-160) |
| `OPEN READ DEFAULT` | `LOAD` of the init file (`open.lisp` 2024-2040) |

A READ's handle is the data connection's `I<nnnn>`. A PROBE opens no
data connection.

Options:

* `BYTE-SIZE n`: accepted as 16 with `BINARY` and as 8 with
  `CHARACTER` or `DEFAULT`; any other value or pairing, or more than 2
  digits, gets `IBS`, as does a binary read of an odd-length file
  (section 5.4). `BINARY` without `BYTE-SIZE` means 16.
* `IF-DOES-NOT-EXIST` with a token, `ESTIMATED-LENGTH` with up to 10
  digits, `INHIBIT-LINKS`, `PRESERVE-DATES`: accepted and ignored.
* Any other option: an `UKC` reply.
* `WRITE` direction: section 5.6. `PROBE-DIRECTORY`: `ACC`.

**The reply** (`qfile.lisp` 479-516):

    OPEN <mm/dd/yy> <hh:mm:ss> <length> <qfaslp> <characters> LISPM<Return><truename><Return>

* The date and time are the file's modification time, 17 characters in
  that fixed layout (`open.lisp` 1425-1451).
* `<qfaslp>` is the entry's QFASL flag from the store's table (section
  6.1): `T` when the file's first two 16-bit elements are 143150 and
  71660 octal, the QFASL check (`sys/qfasl.lisp` 183-187), and `NIL`
  otherwise. The reply is built from the table alone, so an `OPEN` reads
  no file bytes and never waits for them (section 6.5).
* `<characters>` is `NIL` for a QFASL file and `T` otherwise. For
  `DEFAULT` it decides whether the guest reads text or loads binary,
  and the peer streams accordingly: a QFASL file opened `DEFAULT` is
  sent as binary 16-bit elements, as for `BINARY BYTE-SIZE 16`.
* The author is always `LISPM`. The guest reads the fields in a fixed
  order that ends with the author (`qfile.lisp` 488-509), so sending
  every field ends its loop when the list is exhausted, whatever its
  reader does with the Return that follows.
* The truename is the matched entry's path in the table's own spelling
  (section 6.1). The peer sends no version; a UNIX truename has none
  (`io/file/pathst.lisp` 1099-1101).

Four parts of the reply are the peer's choice. The reference, recording
the S4.4 session against the peer (section 11), loads `LOCAL-FILE`
through replies made this way:

* **The date's zone.** The guest decodes the date in its own zone
  (`open.lisp` 1447), which its site sets: EST at `MIT`
  (`site/site.lisp` 99). The peer writes it at the zone it is configured
  with, the same site's ([worlds.md](worlds.md) 3.3), without daylight
  saving: UTC-5 at `MIT`. An hour's error in
  summer cannot matter, because the guest compares only dates the peer
  wrote.
* **The two-digit year.** The year is written as given.
* **The length.** The peer gives it in the units it streams: bytes for
  character, 16-bit elements for binary, including a QFASL file opened
  `DEFAULT`. Nothing on the load path is known to read it.
* **The author.** The peer gives `LISPM`.

### 5.4 Reading and CLOSE

After a successful `OPEN READ`, the peer streams the file on the data
connection, at most 488 bytes a packet, as the window allows:

* **Character mode** sends DAT (200) packets of translated characters
  (section 5.5).
* **Binary mode** sends opcode 300 packets. Each 16-bit element is two
  bytes of the file, the first in bits 7-0. The guest takes one element
  per packet word (`chuse.lisp` 675-679, 715-719). The release's
  `file/fsdefs.qfasl` begins with bytes 150, 306, 260, 163 (octal),
  which read in this order are the QFASL check words 143150 and 71660.
  The order is that evidence, not a guess. P5's load is the test: the
  guest refuses a file whose check words are wrong. The guest's count
  would drop an odd last byte (`chuse.lisp` 675-679), so an `OPEN READ`
  that would stream an odd-length file in binary, `BINARY` or a QFASL
  file opened `DEFAULT`, gets `IBS` instead; no QFASL file in the
  release has odd length.
* **EOF** follows the last data packet.
* **A pending read.** A store read answers with the bytes, with
  failure, or with *pending*: the bytes are not here yet and the host
  has been asked for them (section 6.5). On pending the peer generates
  nothing more for the file now and asks again at its next step. The
  connection stays open meanwhile: the peer answers the guest's SNS
  probes with STS as always (section 3.6), and the guest's read simply
  waits, since Chaosnet is asynchronous. Only the browser's lazily
  fetched pack answers pending; a deterministic peer refuses such a
  store (section 7).
* **A failed read.** If a store read fails, or returns fewer bytes than
  the chunk it asked for, the peer sends LOS on the data connection and
  releases the connection and the file. A fetch the browser could not
  complete or verify is such a failure. The guest sees a connection
  error (`qfile.lisp` 1270-1315), never a short file that ends in EOF. If
  that LOS is lost, the guest's next packet on the connection, at the
  latest its probe (section 3.6), meets an unknown index and gets LOS
  again (section 3.7).

The guest closes an input file with `CLOSE`, on the file's handle
(`qfile.lisp` 1355-1407):

* After EOF the guest does not wait for the reply.
* Before EOF it waits for the reply and discards data up to a
  synchronous mark.
* In either case the peer stops generating data, replies `CLOSE` with
  nothing after the command name, and then sends a synchronous mark
  (201, controlled, no data) on the data connection. A reply holding a
  Return would be parsed as a property list (`qfile.lisp` 1364-1369).
  The guest reads until it sees the mark.
* The mark has a reserved slot: the peer never fills the last free slot
  of a data connection's outbound ring with data or EOF, so a `CLOSE`
  does not wait behind the file. Like every command, a `CLOSE` is
  consumed only when its reply and its mark both have a slot (section
  3.6); otherwise it is dropped unacknowledged and the guest retransmits
  it.

### 5.5 Characters

The client never translates (`chuse.lisp` 661-665, 688-698), and the
protocol is defined on the Lisp Machine character set, in which Return is
215 (`doc/chfile.text` 70-75). The peer translates a store's bytes in
character mode:

| Store byte | Guest character |
|---|---|
| 012 (line feed) | 215 (Return) |
| 011 (tab) | 211 |
| 010 (backspace) | 210 |
| 014 (form feed) | 214 |
| any other | itself |

Every other byte passes through unchanged, 015 and 177 included. The
release's sources hold Lisp Machine graphics such as 032 and 034 as raw
bytes, which must reach the guest as themselves. The table maps the
four formatting characters the way the PDP-10 table does, where the
PDP-10 codes 010-012 and 014 stand for Lisp Machine 210-212 and 214 and
Return is the line end (`doc/chfile.text` 530-546); that table keeps
177 as 177, and the sources give no table for a UNIX host. The S4.4
session reads `file/fs.lisp` and Local-File's patch directories
(`file/fs.directory`, `file/fs-54.directory`) through the table and
loads them, in T0 and in the reference.

The pack builder counts, per text file, the bytes 010, 011, 012, 014,
015 and 177. Over the release's 915 text files (385 more are binary)
the totals are:

| 010 | 011 | 012 | 014 | 015 | 177 |
|---|---|---|---|---|---|
| 136 | 448,123 | 665,161 | 2,413 | 6 | 396 |

A file in which one of these bytes stands for a Lisp Machine graphic
reads wrongly through the table. 010, 015 and 177 occur in 35 files,
none on the load path; `make pack` lists them in `build/pack/census.txt`.
Whether those bytes are graphics there is unchecked; a file read through
the peer that needs them is the test.

### 5.6 Writing to the download directory

The guest writes a file with the sequence the protocol document gives
(`doc/chfile.text` 690-699) and the release's output stream follows:

1. `OPEN WRITE` on the data connection's `O<nnnn>` handle (`qfile.lisp`
   905-946).
2. Data packets on the data connection: DAT (200) in character mode,
   300 in binary (`qfile.lisp` 25-26, 1626-1628).
3. EOF on the data connection. The guest then waits until the peer has
   acknowledged every packet it sent (`qfile.lisp` 1508-1520), so the
   peer has consumed the whole file before the next step.
4. `CLOSE` on the handle, followed by a synchronous mark (201) on the
   data connection (`qfile.lisp` 339-341, 1413-1416, 1418-1438).

An abandoned write, such as an abort out of the copy, sends `DELETE` on
the handle before `CLOSE` (`qfile.lisp` 1422-1424; 998-1000 when the
`OPEN` itself is aborted). The copy a user is expected to use,
`COPY-FILE` (`io/file/open.lisp` 617, 686-777), opens the output in
character mode for text, in binary at the input's byte size, or in
`DEFAULT` mode when it cannot tell (`open.lisp` 698-748). Between the
`OPEN` and the data it sends `CHANGE-PROPERTIES` on the handle to copy
the author and the creation date, asking for no error to be signalled
(`open.lisp` 749-760; `qfile.lisp` 1475-1484).

**OPEN WRITE.** The path must be `/download/` followed by one name that
passes the name rules of section 6.1 and does not start with `.`, and
the host must have enabled downloads (section 6.4). Any other path,
under any mount or none, gets `ACC`, and so does every write when
downloads are not enabled. (A well-formed handle that names no data
connection is answered `UKC` before this, as for every command, section
5.1.) Then:

* The handle must be the `O<nnnn>` of a data connection of the same
  control connection; an `I<nnnn>` or unknown handle gets `UKC`, and a
  data connection that already carries an output file gets `NER`.
* `CHARACTER` and `DEFAULT` write characters, with `BYTE-SIZE 8` or
  none; `BINARY` writes 16-bit elements, with `BYTE-SIZE 16` or none.
  Any other byte size or pairing gets `IBS`.
* `IF-EXISTS` with `ERROR`, `NEW-VERSION`, `RENAME`,
  `RENAME-AND-DELETE`, `OVERWRITE`, `APPEND`, `TRUNCATE` or `SUPERSEDE`
  (`qfile.lisp` 883-884) is accepted: no file in `/download/` is ever
  visible to the guest (section 6.1), so none exists and none is
  replaced.
* `IF-DOES-NOT-EXIST CREATE`, or none, is accepted;
  `IF-DOES-NOT-EXIST ERROR` gets `FNF`, since the file does not exist.
* `ESTIMATED-LENGTH n`, up to 10 digits, gets `NMR` when n exceeds the
  download file limit (section 10) and is otherwise ignored.
  `PRESERVE-DATES` and `INHIBIT-LINKS` are ignored. `DELETED`,
  `TEMPORARY`, `RAW`, `SUPER`, `SUBMIT` and any other option get `UKC`.
* `NMR` also answers an `OPEN WRITE` when the open writes' total or the
  session's count of downloads is spent, which the peer counts, or when
  the sink refuses the new file (section 6.4).

The reply has the form of section 5.3's: the date and time are the
peer's time of day (the start time plus the virtual seconds elapsed, or
the host clock under interactive time, as the time service answers), the
length is 0, `<qfaslp>` is `NIL`, `<characters>` is `T` for `CHARACTER`
and `DEFAULT` and `NIL` for `BINARY`, the author is `LISPM`, and the
truename is `/download/` and the name as the guest sent it. For
`DEFAULT` the guest takes the stream's mode from `<characters>`
(`qfile.lisp` 963-964), so it writes characters.

**Data.** The peer consumes each data packet of an open output file in
order (section 3.6) and hands its bytes to the sink:

* Character mode translates each Lisp Machine character back by the
  inverse of section 5.5's table: 215 to 012, 211 to 011, 210 to 010,
  214 to 014, every other byte unchanged.
* Binary mode writes each 16-bit element as two bytes, bits 7-0 first,
  the order section 5.4 reads.

Neither mode carries every file unchanged. A host file read in
character mode and written back keeps its bytes exactly when it holds
none of 210, 211, 214 and 215, which UTF-8 text can hold; guest text
written and read back keeps its characters exactly when it holds none
of 010, 011, 012 and 014. Binary mode carries whole 16-bit elements
only: a binary read of an odd-length file gets `IBS` rather than losing
its last byte, and 8-bit binary is not offered, since how the guest
packs 8-bit binary packets is unverified (section 12).

The peer acknowledges what it consumed: after a step that consumed
controlled packets on a data connection and sent nothing on it, it
queues that connection's STS (section 3.6), so the guest's window
reopens without waiting for its own retransmission. EOF marks the file
complete. A synchronous mark (201) is never file data: the peer
consumes and ignores it in every state, since the guest sends it right
after its `CLOSE`, which the peer may consume later.

These fail the write: a packet whose opcode is not the file's mode,
EOF or the mark; a binary packet of odd length; data after EOF; data
that would take the file past the download file limit; a sink that
refuses the bytes. The peer then discards the file, sends LOS on the
data connection and releases it, as a failed read does (section 5.4).
The guest's output fails with a connection error, and the `CLOSE` it
sends next on the released handle gets `UKC` (section 5.1). P10's
session (`tests/integration/test_s4_peer_files.rb`, a copy past
`--download-limit 1000`) shows the result: the guest goes on sending on
the released connection, which gets LOS for an unknown index, sends the
`CLOSE`, which gets `UKC`, and enters the error handler with "Attempt to
transmit on" the connection, "which got a LOS", from the output
stream's synchronous mark. Nothing is saved under the name, and the
handler's abort returns the Listener to top level.

The protocol has its own way to report a full disk, an asynchronous
mark carrying `ERROR NMR F` on the control connection
(`doc/chfile.text` 705-725). The peer does not use it: the guest then
offers to continue (`qfile.lisp` 1215-1220), which needs `CONTINUE`,
while LOS is the failure path reads already have.

On a data connection with no output file open, the guest's data and
EOF packets are consumed and ignored, like its marks.

**CLOSE** on an output handle replies

    CLOSE <mm/dd/yy> <hh:mm:ss> <length><Return><truename><Return>

the date and time being the peer's time of day and the length counted
in the units written, bytes in character mode and elements in binary.
The guest parses the reply as a property list and needs the Return
(`qfile.lisp` 479-516, 1425-1432). The reply needs one slot on the
control connection; the peer sends no mark, since for a write the guest
sends it. If the file is complete, the peer hands it to the host
(section 6.4); otherwise, after a `DELETE` or a `CLOSE` without EOF, it
discards it, and the reply gives the length received. The reply never
depends on what the host or the user does with the file.

**DELETE** on the handle of an open output file discards the file and
replies `DELETE`; the `CLOSE` that follows gets the reply above and
hands nothing over. `DELETE` in any other form gets `ACC`.

**CHANGE-PROPERTIES** on an output handle gets `UKC`. `COPY-FILE` asks
for no error (`open.lisp` 749-760), and an error with no signal asked
for is returned to it, not signalled (`qfile.lisp` 1475-1484;
`io/file/access.lisp` 36-50), so the copy goes on. P10's session shows
it: `COPY-FILE` with `:CHARACTERS T` sends `CHANGE-PROPERTIES` with the
source's `CREATION-DATE` and `AUTHOR` right after the `OPEN`, takes the
`UKC`, sends the data and `CLOSE`, and returns; the saved file holds the
uploaded bytes, tabs and form feeds included.

Reading back from `/download/` is not possible: a file there is never
found (section 6.1). A copy *from* the peer with `COPY-FILE`'s default
`:CHARACTERS :DEFAULT` first asks for the source's properties
(`open.lisp` 702-707). Over the FILE protocol that is a `DIRECTORY`
command for the one file with the `DELETED` option (`open.lisp`
1630-1641; `io/file/access.lisp` 316-330; `io/file/pathnm.lisp`
2108-2120; `qfile.lisp` 1162-1182; the `PROPERTIES` method is commented
out, `qfile.lisp` 1205-1208), which the peer answers from the store's
table (section 5.8). The copy takes the file's `BYTE-SIZE` from the
answer: 7 or 8 copies characters and 16 copies binary (`open.lisp`
708-711). Reading an uploaded file with `LOAD`, `READFILE` or the editor
needs only `OPEN READ`.

### 5.7 Commands implemented

| Command | Why |
|---|---|
| `LOGIN` | every control connection logs in first (`qfile.lisp` 105; `access.lisp` 177-183) |
| `DATA-CONNECTION`, `UNDATA-CONNECTION` | every read and write |
| `OPEN` (`PROBE`, `READ`, `WRITE`) | the load path (section 5.3) and downloads (section 5.6) |
| `CLOSE` | every read and write |
| `DELETE` on an open output file | an abandoned write (section 5.6) |
| `DIRECTORY` | `listf`, `fs:directory-list`, Dired and a file's properties (section 5.8) |
| `COMPLETE` | completion in the editor's pathname minibuffer (section 5.8) |

Every other command gets `UKC`, or `ACC` if it would change a store. The
uncovered commands are `DELETE` in other forms, `RENAME`,
`CHANGE-PROPERTIES`, `CREATE-LINK`, `EXPUNGE`, `CREATE-DIRECTORY`, the
capability commands, `CWD`, `ACCESS`, `PROPERTIES`, `FILEPOS`,
`SET-BYTE-SIZE` and `CONTINUE` (`qfile.lisp` 569-814, 1187-1199,
1487-1539). The make-system load path uses none of them, nor
`DIRECTORY`: it lists a directory only if the user asks for one
(`maksys.lisp` 1372-1390).

The make-system sequence, for the session test (`sys2/maksys.lisp`,
`sys2/patch.lisp`):

* The declaration is reloaded first: a probe of `fs.qfasl`, then a read
  of `fs.lisp` (`maksys.lisp` 1525-1561). If `fs.qfasl` existed,
  `make-system` would compile `fs.lisp` and write the result to the
  peer, so the store must not contain it. The release does not.
* The modules are `:compile-load`, which compiles only when
  `make-system` is given `:compile` (`file/fs.lisp` 9-20;
  `maksys.lisp` 438-443, 861-862, 1102-1104).
* The system is patchable. The guest reads `fs.directory`, which names
  version 54, then `fs-54.directory`, which lists only patch 0
  (`maksys.lisp` 1637-1672; `patch.lisp` 65-145, 220-275). No patch file
  is loaded.

### 5.8 Directory listing and completion

`listf`, `fs:directory-list`, the editor's directory commands, Dired and
a request for one file's properties all read a directory through one
command, `DIRECTORY`. The pathname minibuffer completes a name with
`COMPLETE`. The peer answers both from its stores' tables alone (section
6.1): a listing reads no file bytes, so it never waits for the pack
(section 6.5) and gives the same bytes in every run with the same
tables.

**One construction.** An open listing is a pattern and a position in the
tables. The peer keeps no list of results: at each step it moves the
position forward and writes the records of the entries it passes, as the
data connection's window allows, exactly as it streams a file (section
5.4). Every property below follows from that: a listing needs no buffer
and no cap of its own, its size is bounded by the tables', and a wild
directory component costs nothing more than a wild name.

**The command** (`qfile.lisp` 1122-1135, 1162-1182; `doc/chfile.text`
432-456):

    <tid> I<nnnn> DIRECTORY[ <option>]...<Return><pattern><Return>

* The handle is the read handle of a data connection, as for `OPEN
  READ`. The guest takes a data connection for input before it sends the
  command (`qfile.lisp` 1127-1128), with a `DATA-CONNECTION` if it has
  none free.
* Each option is one token after one space. The guest forms five, in
  this order when several are present: `DELETED`, `FAST`,
  `DIRECTORIES-ONLY`, `NO-EXTRA-INFO`, `SORTED` (`qfile.lisp`
  1162-1181).
* The pattern is the pathname as the guest prints it for the host. It
  carries no host name (`qfile.lisp` 466-470, 1178).

What each caller sends:

| Caller | Options | Source |
|---|---|---|
| `listf`; the editor's directory listing and View Directory | none | `open.lisp` 1023-1035, 1317-1322; `zwei/files.lisp` 612-626, 861-884 |
| `fs:directory-list` | the caller's, except `SORTED`, which the guest applies itself after reading | `open.lisp` 1306-1315; `access.lisp` 441-454 |
| Dired, and a subdirectory opened in it | `DELETED` | `zwei/dired.lisp` 289, 380-387 |
| A file's properties: `fs:file-properties` and `COPY-FILE` (section 5.6) | `DELETED`; the pattern is the one file's name | `open.lisp` 1630-1641; `access.lisp` 316-330 |
| `fs:all-directories`, as the editor calls it | none. The caller's options go to `fs:directory-list` unchanged, and the editor passes only `:NOERROR`, which is no command option. The pattern is `/*`, and the guest keeps the records that carry `DIRECTORY` | `open.lisp` 1521-1531, 1539-1548; `io/file/pathst.lisp` 1009-1010, 1363; `zwei/files.lisp` 936 |

The peer accepts the five tokens in any order. `DELETED`, `FAST`,
`NO-EXTRA-INFO` and `SORTED` change nothing: no store holds a deleted
file, a record costs the same with or without its properties, and the
order is the tables' (below). `DIRECTORIES-ONLY` leaves out the file
records. Any other token gets `UKC`.

No caller in the release sends `DIRECTORIES-ONLY` to this host. The one
method that adds it belongs to the host pathname flavor
(`io/file/pathnm.lisp` 538-545), and a UNIX pathname takes the root
mixin's method of the table's last row instead, because its flavor
lists that mixin first (`pathst.lisp` 1009-1010, 1363). The peer honours
the token for a program that passes `:directories-only` to
`fs:directory-list` itself.

**The pattern on a UNIX host.** The guest prints a UNIX pathname as its
directory, each component followed by `/`, and then the name and type
(`io/file/pathst.lisp` 1031-1048, 1058-1097). A name is a string, wild
or NIL. A type is a string, wild, unspecific (the last component has no
`.` to split at) or NIL (not given):

| Name and type | Printed |
|---|---|
| a wild name; a wild or unspecific type | `*` |
| a wild name, type `lisp` | `*.lisp` |
| a wild name, type NIL | `*.'` |
| name `fs`, a wild type | `fs.*` |
| name `fs`, an unspecific type | `fs` |
| name `fs`, type `lisp` | `fs.lisp` |
| name `fs`, type NIL | `fs.'` |
| name NIL, type `lisp` | `'.lisp` |
| name NIL; type NIL or unspecific | nothing after the directory |
| a wild directory component | `*` |

The `'` is the guest's mark for a name or a type that is NIL beside one
that is not, and its parser reads a `'` back as NIL (`pathst.lisp` 1031,
1039, 1154, 1157). A pathname has no version on this host (`pathst.lisp`
1099-1101, 1160).

The guest's parser splits the last component at its final `.` into a
name and a type. A `.` that begins the component belongs to the name,
and a component with no other `.` has an unspecific type (`pathst.lisp`
1149-1156). The parser makes the name or the type wild only when it is
exactly `*` (`pathst.lisp` 1155, 1158); any other string holding a `*`,
such as `fs*`, is an ordinary name to the guest and is printed back
unchanged. It never makes a directory component wild: each stays the
string between two `/`, and `..` alone becomes a marker, for the
directory above (`pathst.lisp` 1121-1148). A `*` typed as a directory
therefore reaches the peer as the `*` that was typed, and the table's
last row arises only for a pathname a program builds.

`listf` makes a missing name wild and then merges in a wild type and
version (`open.lisp` 1027-1030), so it sends no `'`. By these rules
`(listf "OZ: //tree//*")` sends the pattern `/tree/*`, and Dired opening
the directory `/tree/file` sends `/tree/file/*` (`dired.lisp` 380-387).
Both follow from the printing rules and are not yet observed; the
listing session (section 11) shows the first form's bytes in the peer's
trace.

**Matching.** The peer collapses runs of `/` in the pattern, drops the
`/` it starts with and splits the rest into components at each `/`. So
`/` alone is one empty component, `/tree/*` is `tree` and `*`, and
`/tree/` is `tree` and an empty component. Section 6.1 defines the paths
and directories of the peer's name space. With n the pattern's number of
components:

* a path of exactly n components is listed as a file when each of its
  components matches the pattern's;
* a directory of exactly n components is listed as a directory when each
  of its components matches the pattern's;
* a component matches when it equals the pattern's component with ASCII
  case ignored, a `*` in the pattern standing for any run of
  characters, including none. A pattern component may hold any number
  of `*`. No other character is special;
* the pattern's last component is first split as the guest splits it,
  at its final `.` unless that `.` begins it (`pathst.lisp` 1149-1153).
  With a `.` to split at, it matches only a component that splits too,
  name against name and type against type, each by the rule above.
  Without one, it is compared whole.

The split makes the peer answer what the guest asked. To the guest
`fs.*` is the name `fs` with any type, and it reads each record's
pathname back by the same split (`open.lisp` 1380-1386). So `fs.*` lists
`fs.lisp` and `fs.qfasl`; it lists neither `fs`, which has no type, nor
`fs.tar.gz`, whose name is `fs.tar`. `*`, which the guest prints for a
wild name with a wild or unspecific type, has no `.` and lists every
name. `fs*` lists every name that begins with `fs`, with a type or
without: the guest sends that `*` only when a user typed it, as a
character of the name. The peer gives `'` no meaning, so `*.'` asks for
the type `'`, which no name has, and the listing is empty.

So `/*` lists the pack's first components and the mounts, `/tree/*` System 100's top level,
`/tree/*/*.lisp` every Lisp file one level down, and `/tree/file/fs.lisp`
one file. A pattern component that is empty (after a trailing `/`), `.`
or `..` matches nothing, because no path has such a component (section
6.1); no rule of its own is needed.

**Refusals**, each an error reply on the control connection (section
5.1), after which the peer sends nothing on the data connection and the
guest marks the connection free again (`qfile.lisp` 1136-1140). The
peer checks them in the table's order and gives the first that applies:

| Code | When |
|---|---|
| `UKC` | a handle that is not the read handle `I<nnnn>` of a data connection of this control connection; an option token outside the five; no pattern line ended by Return |
| `NER` | the data connection's read direction already carries a file or a listing |
| `IPS` | a pattern that, after collapsing, does not start with `/`, holds a byte outside 041-176, has more than 9 components (a mount's name and a name's 8; a pack's path has at most 8, section 6.1) or more than 265 bytes; the guest's condition is invalid pathname syntax (`open.lisp` 240-241) |
| `DNF` | a pattern of two or more components whose first n-1 components match no directory of n-1 components; the guest's condition is directory not found (`open.lisp` 203-204) |

A pattern of one component always has its directory, the root. A
pattern whose directory exists and that matches nothing is no error: the
listing holds the header alone. The guest's request for one file's
properties turns such a listing into file not found itself
(`access.lisp` 320-329). `listf` and View Directory offer the user
another pathname on any file error (`open.lisp` 1032-1034;
`zwei/files.lisp` 861-870).

The peer decides `DNF` when the command arrives, with one pass over the
tables. Examples, with System 100's pack: `/user/*` and `/nosuch/x` get
`DNF`, since `user` is reserved (section 6.1) and no path begins with
`nosuch`; `/tree/nosuch/*` and `/tree/../*` get `DNF`;
`/tree/nosuch` and `/tree/` are empty listings; `/download/*` is an
empty listing when downloads are enabled and `DNF` when they are not.

The guest cuts every command at 488 bytes, the most one packet holds
(`network/chaos/chsncp.lisp` 81, 874, 882). A pattern too long to fit
therefore arrives without its Return and gets `UKC`, not `IPS`.

**The reply** is the command name alone:

    <tid> I<nnnn> DIRECTORY

The guest checks only the name (`qfile.lisp` 304-317, 1142), and the
release's own file server sends this form (`file/server.lisp` 877-878,
893-898). The listing takes the data connection's read direction as an
open file does, until its `CLOSE`.

**The stream.** The listing goes out on the data connection as DAT (200)
packets of Lisp Machine characters, at most 488 bytes a packet, as the
window allows, and EOF follows the last one. A record may cross a packet
boundary. The format is the protocol document's (`doc/chfile.text`
443-453), read by the guest one line at a time (`open.lisp` 1372-1400):

    <Return>                          the header's empty pathname
    <Return>                          the header has no properties
    <pathname><Return>                one record per file or directory
    <property> <value><Return>        its properties, in the order below
    <Return>                          the record's end

The stream is the two header Returns, then each record, then EOF. An
empty listing is the two Returns. The release's own server writes the
same bytes for a header without properties (`file/server.lisp` 899-907,
915-928).

* **The pathname** is the entry's path (section 6.1) in the table's own
  spelling of its name, as an `OPEN`'s truename is (section
  5.3). A directory's pathname is the first n components of the first
  entry under it, with no `/` after it. The guest parses the line as a
  UNIX pathname and takes any directory it carries (`open.lisp`
  1380-1386), so the full path makes every record stand alone, whatever
  the pattern's wild components matched.
* **A file's properties**, in this order:

  | Line | Value | The guest's use |
  |---|---|---|
  | `BYTE-SIZE <n>` | 16 when the entry's QFASL flag is set (section 6.1), 8 otherwise | printed in parentheses after the length, and read whenever the length is present (`zwei/files.lisp` 681-692, 743-747); decides how `COPY-FILE` copies (`open.lisp` 708-711) |
  | `CREATION-DATE <mm/dd/yy> <hh:mm:ss>` | the entry's modification time in section 5.3's 17-character layout, zone and year | printed; the guest parses exactly this layout (`open.lisp` 1425-1447) |
  | `LENGTH-IN-BYTES <n>` | decimal; the entry's length in bytes when `BYTE-SIZE` is 8, and half of it, rounded down, when 16: the units an `OPEN` gives (section 5.3) | printed (`zwei/files.lisp` 681-692, 743-747) |

* **A directory's properties** are four lines, in this order: `BYTE-SIZE
  8`, `CREATION-DATE` with a date in the file record's layout,
  `DIRECTORY T` and `LENGTH-IN-BYTES 0`. The date is the modification
  time of the entry at which the walk writes the record, the first
  entry under the directory in table order (below); a pack's first
  component, such as `tree`, is such a directory. A mount's record,
  which no entry writes, carries time zero of the stores' clock,
  1970-01-01 00:00:00 GMT, written in section 5.3's zone:
  `12/31/69 19:00:00` at `MIT`. Both are functions of the tables and
  the zone alone.

  `DIRECTORY` is what the guest acts on. The lister tests it before it
  looks at the length, and prints the word in place of the length and
  byte size (`zwei/files.lisp` 682-683, 744-745); Dired makes the
  record's pathname a directory to open (`dired.lisp` 433-444). The
  other three lines are there for Dired's sorts, which read them from
  every line without a test: the sort by date compares two lines'
  creation dates as numbers (`zwei/dired.lisp` 1275-1287), and the sort
  by size multiplies each line's byte size by its length in bytes
  (`dired.lisp` 1289-1307). A directory record without them would be
  displayed, since the lister prints blanks for a missing date
  (`zwei/files.lisp` 762), and would then stop either sort on a value
  that is no number. With them a directory sorts as an empty file of
  its first entry's date.
* **Every property has a value.** The protocol lets a yes/no property
  stand without one (`doc/chfile.text` 449-451), and the guest's reader
  takes a line without a space as true (`open.lisp` 1391, 1398). The
  peer writes `DIRECTORY T` all the same, because those are the bytes
  the release's own server writes: it prints each property's name, a
  space and the value, a yes/no value with the printer the guest's
  property table names (`file/server.lisp` 918-928; `open.lisp` 1327).
  The guest reads the `T` with the reader the same table names
  (`open.lisp` 1327, 1464-1466).
* **No author and no block count.** A record carries neither `AUTHOR`
  nor `LENGTH-IN-BLOCKS`. No table holds an author, so the line could
  only say `LISPM` on every file, and a block count needs a block size
  the stores do not have. The guest needs neither: the lister prints
  nothing for a missing author and blanks for a missing block count
  (`zwei/files.lisp` 664-680, 709-713, 730-742), and Dired's sort by
  size turns to blocks only for a line without a byte size (`dired.lisp`
  1303-1307), which every record has.
* **Also left out**, because no table holds them: `REFERENCE-DATE`,
  `LINK-TO`, the `DELETED` and protection flags, and every header
  property (free space, settable properties). The lister prints an
  empty line for a header that holds no disk-space description or
  free-block count (`zwei/files.lisp` 632-641). The peer has no links,
  so no record is a link.
* **No translation.** A record holds only the characters of names,
  041-176, digits, spaces and Return (215), so section 5.5's table has
  nothing to map.

For example, with the pack holding `tree/file/fsacc.qfasl` of 10,244 bytes,
a QFASL file, the pattern `/tree/file` matches one directory and
`/tree/file/fsacc.qfasl` one file. The whole stream of each, one line of
the stream per line here and the dates examples, the directory's being
that of the first entry under `tree/file/`:

    <Return>
    <Return>
    /tree/file<Return>
    BYTE-SIZE 8<Return>
    CREATION-DATE 03/24/23 09:30:00<Return>
    DIRECTORY T<Return>
    LENGTH-IN-BYTES 0<Return>
    <Return>

    <Return>
    <Return>
    /tree/file/fsacc.qfasl<Return>
    BYTE-SIZE 16<Return>
    CREATION-DATE 03/24/23 09:30:00<Return>
    LENGTH-IN-BYTES 5122<Return>
    <Return>

**Order, and each directory once.** The peer walks the pack, then
`upload`, then `download`, and each store's table in index order
(section 6.1):

1. The pack's table is walked for every pattern. An entry whose path has
   exactly n components, all matching, gives a file record. An entry
   whose path has more than n components, the first n matching, gives a
   directory record, unless the entry just before it in the table also
   has more than n components and the same first n under the peer's
   comparison: the directory was written at an earlier entry.
2. For a pattern of one component, a mount whose name matches gives one
   directory record, and its table is not walked: a mount's paths have
   at least two components.
3. For a longer pattern whose first component matches `upload`, the
   upload store's table is walked by rule 1.

One entry back is enough because the entries under one directory are
adjacent in every table that has directories (section 6.1). So a
directory is written once, at its first entry, whose time it carries.
With System 100's pack `/*` therefore gives `tree`, then `upload` and
`download` when attached.

The position is the store, the entry's index and how much of the current
record has been sent; one record, under 512 bytes, is the most the peer
formats ahead. Since an entry never changes or leaves its table and
takes its index when it enters (section 6.1), an upload added while a
listing is open cannot move the position: it is listed if the walk has
not yet finished, and it writes no directory record, its name being one
component (section 6.3). The pack's records come in its sorted order
(section 6.2) and the uploads in the order they were added; the guest
sorts when its caller asked for that (`access.lisp` 449-453).

**Cost.** A `DIRECTORY` command passes twice over the pack's table, and
over the upload store's when its first component matches `upload`, at
most 4,096 entries a store
(section 10): once when it arrives, to decide `DNF`, and once to list.
Each pass compares an entry's components with the pattern's once, and
the listing pass compares them once more with those of the entry
before. The matcher keeps one place to resume from, the last `*` it
met, so comparing two components costs at most the product of their
lengths, each under 266 bytes, and only for a pattern of many `*`; a
component without a `*` costs its length. The listing pass is spent as
the guest reads, except that a run of entries that match nothing is
passed in one step.

**Closing.** The guest's directory stream is a character input stream
(`qfile.lisp` 1673), closed like one: `CLOSE` on the handle, before or
after EOF, gets section 5.4's reply and synchronous mark, with the same
reserved slot. A guest that abandons a listing sends the same `CLOSE`
(`qfile.lisp` 1150-1160). `UNDATA-CONNECTION`, an evicted control
connection or a LOS drops a listing with its connection as it drops a
file (sections 3.7, 5.2). A listing cannot fail part-way: it reads no
store bytes, so it has no pending and no failed read.

**COMPLETE** (`qfile.lisp` 625-665; `doc/chfile.text` 460-481):

    <tid>  COMPLETE[ DELETED][ WRITE][ NEW-OK]<Return><default><Return><string><Return>

The handle is empty. `<default>` is the default pathname, printed as a
pattern is, and `<string>` is what the user typed, without a host name
it began with (`open.lisp` 1550-1567). The editor's pathname minibuffer
is the caller (`zwei/files.lisp` 132-134, 155-162). The reply:

    <tid>  COMPLETE <status><Return><new-string><Return>

The guest reads `<status>` as a symbol, `OLD`, `NEW` or `NIL`, and puts
`<new-string>` in place of the typed text after writing the host's name
and `: ` before it (`qfile.lisp` 654-665, 1699-1704). The peer therefore
sends no host name, as the release's own server strips it
(`file/server.lisp` 1087-1088). The status means: the new string names
an existing file; it names none but something was completed; nothing
could be completed (`open.lisp` 1556-1559).

The peer completes with the listing's matcher:

1. The path is `<string>` when that starts with `/`, and otherwise
   `<default>` up to and including its last `/`, followed by `<string>`,
   with each run of `/` collapsed to one as in a pattern. Without the
   collapse, a default padded with `/` and a completed name could make
   the reply longer than one packet.
2. The candidates are the files and directories that the pattern made of
   the path and a final `*` lists. There are none when the path holds a
   `*` in any component, or when that pattern would get `IPS` or `DNF`.
3. With no candidate the reply is `NIL` and `<string>` as received.
4. Otherwise the new string is the path with its last component replaced
   by the longest string that begins every candidate's last component,
   ASCII case ignored, in the first candidate's spelling. When there is
   one candidate and it is a directory, a `/` follows.
5. The status is `OLD` when the new string, compared as section 6.1
   compares, is a file's path; otherwise `NEW` when the new string is
   longer than the path; otherwise `NIL`.

A `*` anywhere in the path ends the completion because a completion
names one thing in one directory. A `*` in a directory component would
spread the candidates over several directories, none of which the new
string could name, and a `*` in the last component is a pattern, which
has nothing left to complete. So the candidates always lie in one
directory, and step 4's new string is a path.

With the default `/tree/file/fs.lisp` and the string `fsac`, when the
pack holds `file/fsacc.lisp` and `file/fsacc.qfasl` and no other name
under `file/` starting with `fsac`, the reply is `NEW` and
`/tree/file/fsacc.`.

The options `DELETED`, `WRITE` and `NEW-OK` are accepted and change
nothing: no store holds a deleted file, and the peer completes only to
names that exist, for a read or a write. Any other token, or a nonempty
handle, gets `UKC`, as do missing lines. A `<default>` or `<string>`
line of more than 265 bytes, or with a byte outside 040-176, gets `IPS`;
a line within those limits is the only thing the reply echoes (section
10). A space is allowed there because a user can type one; a path
holding one has no candidates.

The 488-byte cut applies here too (`chsncp.lisp` 81, 874, 882), and two
lines within the 265-byte limit can together pass it. Such a command
arrives with its last line cut short or missing and without the final
Return. The peer cannot tell it from a malformed command and answers
`UKC`, as for any missing line.

**Provisional: the `<string>` line.** The guest function that sends
`COMPLETE` names its string twice in its variable list, once as an
argument and once as a local variable (`qfile.lisp` 625-628), and every
piece of a command is made a string before it is sent, so an empty
variable would go out as `NIL` (`network/chaos/chsncp.lisp` 865-881).
Whether the third line carries the typed text is therefore unverified.
P11's session (section 11) reads the command's bytes from the peer's
trace. If the line is the typed text, this section stands.

If the line is the three characters `NIL`, the peer cannot tell them
from a user's typing and completes the relative name `NIL` as it would
any other. The candidates are the names in the default's directory that
begin with `nil`, in practice none, and the reply is then the status
`NIL` and the string `NIL`. The editor puts the host's name and that
string in place of the typed text and beeps (`zwei/files.lisp` 132-134,
160-161). The completion is wrong and harms nothing: it reads the
tables and opens no file. No server can complete for a guest that does
not send the text, the peer's reply stays well formed, and section 12
records the guest's limit.

**The guest's reading of a record.** Two parts of it are established
from the guest's source and need no session:

* **The numbers are decimal.** The guest's property table gives
  `BYTE-SIZE` and `LENGTH-IN-BYTES` its number parser (`open.lisp`
  1335-1337), whose radix is decimal unless a caller passes another
  (`sys2/string.lisp` 1086), and the reader passes it only the line and
  the place the value starts (`open.lisp` 1398). The release's server
  prints them in decimal too (`file/server.lisp` 915).
* **A header without properties is accepted.** An empty first line
  makes an entry without a pathname, the empty second line ends its
  properties, and the reader then gives that entry the listing's own
  pathname (`open.lisp` 1377-1379, 1388-1390, 1399-1400).

**Provisional: the reading as a whole.** No session has shown this
guest parse a listing. Three things rest on that: that the guest
matches `BYTE-SIZE`, `CREATION-DATE`, `DIRECTORY` and `LENGTH-IN-BYTES`
to its known properties through the lookup table it builds when it
loads (`open.lisp` 1326-1348, 1393-1395); that a date reads back as the
time the peer wrote (`open.lisp` 1425-1447), the year 69 of a mount's
record included; and that a directory record's four lines parse into a
line Dired can sort. P11's session has the guest write what it parsed
to `/download/` and compares that with the pack's index (section 11);
Dired's sorts are tried on the page in P12. Until then the format
stands as written.

## 6. Stores: what the peer serves

### 6.1 The store interface

The peer reads files only through stores. A store is a read-only table of
entries. The table is fixed when the store is attached, except that the
upload store gains entries between slices (section 6.3); an entry,
once in a table, never changes or leaves it. Each entry has:

* the entry's name: for the pack the guest's whole path without the `/`
  it starts with, for the upload store a path relative to its mount;
* its length in bytes;
* its modification time;
* its QFASL flag: whether its first two 16-bit elements are the QFASL
  check words (section 5.3);
* and a read function `read(entry, offset, count, dst)`, which answers
  with the bytes, with failure, or with pending (section 5.4).

An entry's **index** is its position in the table, given when the entry
enters it and never changed: the upload store appends each entry it
adds after the existing ones. An open file holds its entry's index, so
an entry added while files are open cannot redirect their reads. The
lookup below therefore relies on no order in the table: it compares the
name with each entry in turn, at most 4,096 of them (section 10). The
pack's sorted order (section 6.2) serves its reproducible build, its
check for equal names and its read-ahead, not the lookup.

The peer resolves a guest path by comparison against that table, after
collapsing runs of `/` and ignoring ASCII case. A path whose first
component is `upload` or `download`, ASCII case ignored, belongs to that
mount, attached or not, and what follows the mount's name, from the `/`
after it, is the name looked up there. Every other path belongs to the
pack, and the whole path is the name looked up. Either way the name goes
to the store's one lookup
function, which every caller uses and so none can bypass. It skips the
`/` that begin the name, collapses every other run of `/` to one,
applies the checks below to the result, and only then compares. A store
refuses at attach a table with two names equal under that comparison. Nothing the guest sends is ever concatenated into a
host path, and no host path or descriptor reaches the peer. A name that
is not in the table does not exist, so `..`, `.`, symbolic links,
absolute host paths, NUL bytes and other encodings cannot reach anything
outside the table by construction. The peer still answers `FNF` to a
path with an empty (a trailing `/`), `.` or `..` component, a byte
outside 041-176, more than 8 components or more than 255 bytes after
collapsing, without searching: those names are never in a table, and
saying so early keeps the matching simple. The limits are a name's. A
pack's name is the whole path, so a path the pack serves has at most 8
components, its first included: a System 100 file lies at most 7
components below `/tree/`. The deepest file of either world's source
archive has 4 (`tree/network/chaos/` and a name; `sys/zwei/patch/` and a
name).
The truename in a reply is the table's own spelling of the path.

The peer serves three places:

| Place | What it holds | Reads | Writes |
|---|---|---|---|
| the root | the pack (section 6.2), when the host supplies one: its names are the guest's paths, `tree/file/fs.lisp` for `/tree/file/fs.lisp` | from the pack | `ACC` |
| `/upload/` | the upload store (section 6.3), when the host supplies one | from the uploads | `ACC` |
| `/download/` | the download sink (section 6.4), when the host enables downloads | `FNF`: no file there is ever found | a single name, section 5.6 |

The peer therefore knows no world's tree: which paths exist is a
property of the pack, pinned by its index digest (section 6.2;
[worlds.md](worlds.md) 3.4). The pack is optional. A peer without one
answers TIME, accepts LOGIN and serves uploads and downloads, and every
other path gets `FNF`.

Three first components are reserved: no pack holds a name whose first
component is `upload`, `download` or `user`, ASCII case ignored. The
builder refuses to write such a pack and the reader refuses it whole
(section 6.2). So the pack and a mount never name one path, and the
LOGIN home directory `/user/` (section 5.2) is empty in every
configuration: logging in loads no init file, whatever pack is attached.

A path no store holds is never found and never written: reads get `FNF`
and writes `ACC`. The download directory has no table; its name rules
for a write are section 5.6's, checked by the same function as a
lookup's.

**Paths and directories.** No store holds a directory; directories
follow from the names. An entry's *path* is `/` and its name for a pack
entry, and `/upload/` and its name for an upload. A *directory* is:

* the root, of no components;
* each attached mount's name, one component: `upload` when the host
  supplies an upload store and `download` when the host enables
  downloads;
* the first k components of any path that has more than k, which makes
  a pack's first components (`tree` for System 100) directories like
  any other.

Components are compared as names are, ASCII case ignored. A mount is
thus a directory even with an empty table, which `/download` always is
to a listing, and no other directory is empty. Without a pack and
without mounts the root is empty. Listing and completion
(section 5.8) are the only users of directories; `OPEN` never finds one
(a directory is no entry, so its name gets `FNF`).

**Table order.** A table that holds a name of more than one component
is in the order of the peer's comparison. The entries under one
directory are then adjacent: their names share everything up to the `/`
that ends the directory, and names with a common beginning stand
together in sorted order. The pack's table is sorted so and refused
otherwise (section 6.2), and an upload's name is one component (section
6.3). The listing writes each directory once by this rule (section
5.8); were a table to break it, a directory would be listed more than
once and nothing else would change. Lookup relies on no order.

### 6.2 The release pack

A world's release tree is served from a **pack**, a single file built from
the world's pinned source archive, `sys-100-0.tar.gz` for System 100,
whose digest the world's `sources.lock` records. The
builder is a Ruby tool that reads only that archive, after checking its
digest against the lock, and the world's record, whose `tree` field says
under which guest directory each of the archive's directories is served
([worlds.md](worlds.md) 3.1): for System 100, the archive's `sys/` at
`tree/`. It keeps the regular files of those directories with their
bytes and their recorded modification times. An entry's name is the
guest's path without the `/` it starts with: the served directory, then
the file's name relative to the archive directory, so `sys/file/fs.lisp`
becomes `tree/file/fs.lisp`. It drops links,
devices, names with a version suffix (a last component ending in `.` and
decimal digits, an older version kept as `name.type.N`, which a UNIX
pathname never asks for; [worlds.md](worlds.md) 3.4), modification
times outside 1970-2099 and any name outside the store's name rules,
and lists every dropped name. It refuses a `tree` field that is not a
non-empty list of `directory` and `served_at` pairs, each a relative
path within the name rules that ends in `/`; that serves anything
under a reserved first component (section 6.1); or in which one
directory lies within another, or one `served_at` within another, ASCII
case ignored, so that each archive file has at most one name and no
two directories are served at one path. Two builds give
identical bytes. Being generated from a pinned input, the pack is never
committed (CLAUDE.md, Licensing).

Layout, all integers unsigned and little-endian, the areas contiguous in
this order with no padding:

| Area | Size | Contents |
|---|---|---|
| Header | 20 bytes | the magic `LMPK`; the version, 32 bits, 3; the entry count n, 32 bits; the name area's size and the data area's size, 32 bits each |
| Entries | 32 n bytes | per entry: the name's offset in the name area and its length, 32 bits each; the modification time, 64 bits, seconds since 1970-01-01 GMT, below 4,102,444,800 (2100); the data's offset in the data area and its length, 32 bits each; the flags, 32 bits, bit 0 the QFASL flag (section 6.1) and the others zero; 32 zero bits |
| Names | as the header gives | the names, ASCII, unterminated |
| Digests | 32 n bytes | per entry, in entry order, the SHA-256 of its data |
| Data | as the header gives | the files' bytes |

The file's size is exactly the sum of the five areas. Entries are sorted
by name, comparing bytes with ASCII letters folded to lower case, the
peer's own comparison (section 6.1); each entry's name starts where the
previous one's ended, from offset 0, and so does its data, so the areas
have no gaps and no overlap and the builder's output is determined by
the archive. An entry's data therefore follows the previous entry's.
The files of one directory are in name order but not always adjacent:
a subdirectory's entries sort among them (`tree/network/chaos/` falls
between files of `tree/network/`).

**The index** is the header, the entries, the names and the digests:
the first 20 + 64 n + (name area size) bytes of the file, everything but
the data. Its SHA-256 is the pack's identity. It pins every entry's
digest, and every byte the peer serves is checked against its entry's
digest, so the index digest names every byte a run can read. The page's
asset manifest pins the index by its digest and length, with the file's
size (section 6.5); `lm boot` prints it as part of a run's
configuration, so a recorded session names the files it read.

The reader, shared by every host, checks the index before use:

* the header, against the file's size, or against the index's length
  and the manifest's file size when only the index is at hand;
* version 3; any other version is refused. A version 2 pack, whose
  names are relative to `/tree/`, is thus refused whole instead of
  answering `FNF` to every path;
* every offset and length, without overflow, inside its area;
* every name, against the store's name rules;
* that no name's first component is reserved (section 6.1);
* that names are strictly ascending in that order, so no two are equal
  under the peer's comparison;
* that every flag bit but bit 0, and every reserved bit, is zero;
* that the QFASL flag is clear on an entry under 4 bytes, which cannot
  hold the check words;
* the limits of section 10.

It refuses the pack whole on any failure. An entry of length 0 is
verified with the index, since its data is known without reading: its
digest must be the SHA-256 of no bytes and its QFASL flag clear. Such
an entry is present from the start in every store and is never
fetched. Every other entry's data is then
**verified** once, before the store answers any read of it with bytes:
its SHA-256 must equal the entry's digest, and its QFASL flag must be
set exactly when the data is at least 4 bytes long and its first two
elements are the check words. An entry that fails verification answers
reads with failure (section 5.4). When the whole pack is in memory the
failure is permanent: the file is not the pack its index describes.
When the browser fetched the entry, only that fetch failed, and a later
read fetches it again (section 6.5). The store keeps one state per entry, allocated
when it is opened. The pack is untrusted input with a fuzz target, like
a band, over the index and the verification alike.

The native host reads the whole pack from disk into memory and opens it
with every entry's data present, so its reads never answer pending.
Deterministic runs use only the pack and the uploads (section 6.3).
`lm` takes the pack by path, which is the user's own command line, not
anything the guest supplies.

System 100's release tree is 1,307 files, 40 MB unpacked (counted from the
archive at this pin). The pack keeps 1,300 of them: seven names hold
the byte 026, outside the name rules. The LOCAL-FILE load reads eight
of them, under 200 KB. The browser page ships the whole pack as one of
its reviewed assets (design.md section 15) and fetches each file only
when the guest reads it (section 6.5).

### 6.3 Uploads

The upload store holds files the user hands to the machine, read-only,
under `/upload/`:

* **In the browser**, files the user drops on the page or picks with a
  file chooser, at any time. The page takes the files one at a time, in
  the order given. Before reading a file it checks the file's name, its
  `File.size` against the entry size, and the store's file count and
  total with this file added, against the limits of section 10; it
  reads only a file that passes, so no file past the limits is ever in
  memory. It then adds the bytes to the store between slices, which
  checks them again, and refuses a file whose read did not give exactly
  `File.size` bytes.
* **Natively**, each file named with `lm boot --upload FILE` (the option
  repeats). `lm` opens each before the run without blocking or following
  a final symbolic link, checks on the descriptor that it is a regular
  file within the limits, and reads it whole into memory. No host path
  or descriptor reaches the peer.

An entry's name is the file's own last name component as the host got
it, never a path. A name outside the name rules of section 6.1, a name
starting with `.`, a name equal under the peer's comparison to one
already in the store, or a file past the limits of section 10 is
refused, and the page or `lm` says which and why; a file is never
renamed. Names with spaces or characters outside ASCII are therefore
refused, and since an entry never changes, a file edited on the host is
uploaded again under a new name. The store computes each entry's QFASL
flag when it adds the entry. An entry's modification time is the time
it was added: the run's start time under deterministic time, the host
clock otherwise, so no host file time reaches the guest. An entry's
time counts seconds from 1970 (section 6.2), so `lm boot` refuses
`--upload` with a start time before 1970-01-01. The store
holds the bytes, so its reads never answer pending and never fail.
Section 5.6 says which files a copy carries unchanged.

Under deterministic time the uploads are inputs of the run: `lm boot`
prints each one's name and SHA-256 with the pack's index digest, and
needs `--start-time` with `--upload`, since the entries' time comes from
it. A recorded session replays without them, as it does without the
pack. The page runs under interactive time with no event log or record
(design.md section 8.2: its inputs are placed between slices, and
its clock follows the host's), so its uploads, like its keys, are not
logged and a page session does not replay.

### 6.4 Downloads

The download sink takes the files the guest writes under `/download/`
(section 5.6) and gives each completed one to the host. It is an
interface the host implements (section 7); the peer never writes to the
host's file system. The guest learns nothing of what happens to a file
after its `CLOSE` reply.

The limits are split by who can see them (section 10). The peer
enforces those that depend only on the guest: the download file limit,
the open writes' total, and the session's count of files and bytes. The
sink enforces what only the host sees, through its refusals: in the
browser, the files it holds for the user. `append` copies exactly
the bytes it is given into memory the file owns, so no other memory can
reach a saved file.

* **In the browser** the sink holds each file in memory. When the guest
  closes a complete file, the page asks "Save NAME (SIZE) from the
  guest?", one question at a time, in order. NAME is the guest's name
  shown as text only, never as markup or a URL, and SIZE the length in
  bytes. Save saves a copy of exactly the file's bytes through the
  browser's own download, as `application/octet-stream` with NAME as the
  suggested name; Discard, or closing the question, drops them. A third
  answer, Refuse further downloads, drops them and makes the sink refuse every later
  `begin` for the rest of the session; the page discards, without asking,
  each download already waiting for its question, and each file still
  open then once it finishes. Downloads are otherwise always
  enabled in the page. The sink holds a file from its `begin` until the
  user answers or the peer discards it, open and awaiting files alike,
  and counts what it holds: it refuses a `begin` while it holds 16
  files, and an `append` that would take their bytes past 32 MiB. Every
  file is counted from the moment it exists, so no number of writes
  open at once can pass either limit.

  The guest can therefore learn from `NMR` that the sink is full or that
  the user refused further downloads, and that is the contract: both
  tell it how the user handles the session's downloads, not what
  became of a file. It cannot
  learn whether the user saved a file or dropped it, since Save and Discard
  give the peer the same replies.
* **Natively** downloads are enabled only by `lm boot --download-dir
  DIR`; without it every write gets `ACC`. Under deterministic time it
  needs `--start-time`, since the replies' dates come from it. `lm`
  opens DIR as a directory before the run. The sink buffers a file in
  memory and, at its `CLOSE`, publishes it in two steps, each relative
  to the directory's handle. It writes the bytes to a new staging name,
  `.lm-download-PID-SERIAL` (`lm`'s process id and the file's serial in
  the run), created exclusively and without following links, with mode
  0600, owner-only like `lm`'s other outputs (`lockstep.md`); then it
  hard-links that file as NAME, which fails rather than replace
  anything already there, and removes the staging name whatever
  happened. The file's times are those of the write. So NAME only ever
  holds a complete file: a run that ends before the link leaves at most
  a staging name, and one that ends between the link and the removal
  leaves it beside NAME; no guest can choose one (no guest name starts
  with `.`), and it can be deleted. The staging name is removed without
  a check of what it holds. Only another writer of DIR could have put
  something else there, and such a writer can replace NAME after
  publication just as well, so DIR should be writable by the user alone
  or sticky; `lm` never removes a name but its staging names. An
  existing NAME, one made while the guest was writing, a staging name
  already taken, a file over the process's file size limit
  (`RLIMIT_FSIZE`, checked before writing so no `SIGXFSZ` is raised)
  and a write or link that fails all leave DIR as it was: `lm` reports
  on standard error that the file was not saved and drops it. The guest
  sees the same `CLOSE` reply either way, as it would for a file saved.
  DIR must be on a file system with hard links. `--download-limit BYTES`
  lowers the download file limit (section 10) for the run, never above
  its 16 MiB, so a test can drive a write past it with a small file.

Under deterministic time the native sink's answers depend only on the
guest's packets: the session limits are the peer's, and a file is
written out and freed at its `CLOSE`, so what the sink holds is the
open writes alone. The browser's refusals depend on the user, and the
page is interactive. A download open when a checkpoint is saved is lost
with the peer's connections (section 3.8).

### 6.5 Fetching the pack on demand

The browser fetches the pack lazily, modelled on how the FreeBSD
unkernel fetches a read-only disk image (`HttpBase` in
`js/core/block.ts` of its `unkernel` repository at commit 3ee5f15): HTTP Range
requests, the response's size and validator checked on every request,
completion delivered asynchronously, and read-ahead after a first
access. P7 writes its own code from this section; it reuses none of
that file. Unlike that image, every byte is checked against a digest
the page pins before the peer uses it.

The page's asset manifest names the pack with the index's SHA-256, the
index's length L and the file's size. At start the page:

1. requests bytes 0 to L - 1 with one Range request. The response must
   have status 206 and a `Content-Range` of exactly that range whose
   total is the manifest's size. The page records its validator: the
   `ETag`, else the `Last-Modified`, else none;
2. hashes the bytes and compares them with the manifest's digest;
3. hands the index to the core, which checks it with the shared reader
   (section 6.2) and opens a lazy store in which every entry is absent but the empty
   ones, which are present (section 6.2).

The index request is bounded, timed and retried like an entry's fetch
(below). If any step fails, the last attempt included, the page
attaches no peer and says why: the machine
runs, asks for the date at boot and cannot load `LOCAL-FILE`.

Each entry of the lazy store is in one of five states:

| State | A read answers | Then |
|---|---|---|
| absent | pending | the entry becomes wanted |
| wanted (on the core's list for the host) | pending | `lm_pack_wanted` hands it to the host with its read-ahead, and they become fetching |
| fetching | pending | the host supplies its bytes, or reports that the fetch failed |
| present (verified) | the bytes | |
| failed | failure, once | the entry becomes absent, so a later read fetches it again |

**A fetch.** Between slices the page calls `lm_pack_wanted`, which
takes the oldest wanted entry and returns one byte range of the file:
that entry's data, at the index's length plus its data offset, followed
by the read-ahead below. Every entry in the range becomes fetching, so
no other request asks for it. The page fetches the range with one Range
request. The response must have status 206, the exact range asked for,
the manifest's total, the recorded validator when both it and the first
response carry one, and exactly the bytes asked for. The page reads every body of this
section as a stream into a buffer of the length asked for, and aborts
the request at the first byte past it, so a server cannot make it hold
more. Each attempt has a
deadline of 30 s from its start to the body's last byte; at the
deadline the page aborts the request, and the attempt counts as a
network error. A network error or a 5xx status is retried twice, after
1 s and 2 s, so a range whose every attempt stalls fails after at most
93 s and the read waiting on it fails (below). P7's page session, served
from 127.0.0.1, takes 48 ms for its one request of 252,730 bytes
(section 12); a loopback time says nothing of a slow link, so the
deadline is 30 s: a 256 KiB range that takes longer is below 9 KB/s. A
server that answers
with the whole file (status 200) fails the request, and the page
reports that the server does not serve ranges.

On success the page supplies each entry of the range with
`lm_pack_supply`, which copies its bytes and verifies them (section
6.2): the entry becomes present, or failed on a mismatch, each by
itself. When the request fails, the page calls `lm_pack_fetch_failed`
on the range: the entry that was wanted becomes failed, so the read
waiting on it fails, and the read-ahead entries become absent again,
since nothing asked for them.

**Read-ahead.** The range continues past the wanted entry with the
entries that follow it in pack order while each is absent, is in the
wanted entry's directory (the same name up to its last `/`), and keeps
the range within 256 KiB; it stops at the first entry that is not.
Pack order makes the data contiguous (section 6.2). The window is 256
KiB, which bounds what one request can waste. P7's page session loads
`file/fsacc.qfasl` (10,244 bytes) in one request of 252,730 bytes,
entries 261 to 267: the file and the six that follow it in `file/`,
which that load does not read (section 12).

At most four requests are in flight. Present entries stay in memory for
the session; the data area bounds them (section 10). The requests may
use the browser's HTTP cache, since every byte is verified. The pack's
URL is content-hashed like the page's other files (design 14), so a
deploy does not change the bytes under an open tab; the validator check
catches a server that does.

Only an interactive page fetches lazily. A deterministic peer refuses a
store that can answer pending (section 7), lockstep runs attach no peer
(section 8), and the native host reads the whole pack.

## 7. Interface

The peer's C interface, in `include/lm/peer.h`:

| Entry | Effect | Refuses |
|---|---|---|
| `lm_peer_init` | A peer with its address, the guest's address and the zone its dates are written in (all three filled by the core's one lookup from the interface's address, [worlds.md](worlds.md) 3.3), the time mode, the start time, a time-of-day callback (interactive only), the download sink (none disables downloads) and its limits: the queue, ring, connection and name limits, the download file limit, the open writes' total and the session's download count and bytes (section 10) | addresses and a zone that no site gives (the guest at a site's host address, the peer at its server's, its zone); a deterministic peer with a time-of-day callback; an interactive peer without one or with a start time |
| `lm_peer_mount` | Attaches the pack's store at the root or the upload store at `/upload/`; the store outlives the peer | no store; a second store at one place; any other place; a store that can answer pending on a deterministic peer |
| `lm_peer_receive` | Queues one packet the guest transmitted (the transmit service's words) with the virtual time | a full queue (the packet is dropped, as on a network) |
| `lm_peer_step` | Consumes the inbound queue at a boundary | |
| `lm_peer_next` | The oldest packet not yet delivered, for the run loop to offer; `lm_peer_taken` after the interface took it | |
| `lm_peer_resend` | Marks each connection's oldest unacknowledged packet for delivery again; the CHUDP front end's timer calls it | |
| `lm_pack_open` (`include/lm/pack.h`; the store interface is `include/lm/store.h`) | Validates a whole pack in caller memory and returns its store, whose reads never answer pending | any check of section 6.2, a version other than 3 and a reserved first component among them |
| `lm_pack_open_index` | Validates a pack's index in caller memory, with the file's size and a host buffer of the data area's size into which supplied bytes are copied, and returns a lazy store in which every nonempty entry is absent (section 6.5) | any check of section 6.2; a buffer of another size |
| `lm_pack_wanted` | Takes the oldest wanted entry of a lazy store and returns its fetch: the first and last entry and the byte range in the file, read-ahead included (section 6.5); every entry in it becomes fetching | |
| `lm_pack_supply` | Copies and verifies one fetching entry's bytes; it becomes present, or failed on a mismatch | an entry that is not fetching; a length other than the entry's |
| `lm_pack_fetch_failed` | The host could not fetch a range that `lm_pack_wanted` returned: its first entry becomes failed and the rest, still fetching, absent | a range it did not return |
| `lm_upload_open`, `lm_upload_add` (`include/lm/upload.h`) | An empty upload store with its limits; adds one file the host holds, computing its QFASL flag; called between slices only | any rule of section 6.3 |

The store's read answers `LM_STORE_BYTES`, `LM_STORE_FAILED` or
`LM_STORE_PENDING`, and a store says whether it can answer pending at
all. The download sink (`include/lm/sink.h`) is four host callbacks:
`begin(name, mode)` returns a file or refuses (`NMR`); `append(file,
bytes, count)` takes bytes or refuses (the write fails); `finish(file,
time)` hands a complete file to the host; `discard(file)` drops one. The
peer calls them only inside `lm_peer_step`, never for a name that broke
section 5.6's rules, and never appends past the download file limit.

The peer allocates nothing after `lm_peer_init`. Its queues,
connections, open files and the name table are sized from the limits;
the stores and the sink own their memory. It never calls into the
machine. The run loop owns the order in which `lm_peer_step`,
`lm_peer_next` and `lm_cadr_chaos_offer` are called. The lazy store's
calls from the host, like `lm_upload_add`, happen between slices, never
inside `lm_peer_step`.

## 8. Determinism, lockstep and the reference's peer

Three configurations use the peer:

1. **T0 or a faster tier with the peer attached**, deterministic: the
   inputs are the disk, the PROM, the pack, the uploads, the start time
   and the session's keyboard log. The session test of S4.4 runs this way
   (section 11).
2. **The reference with the peer attached**, through `lm peer --chudp`
   (section 9): the recording run for lockstep. The fork replays the
   session's script for its keys while polling the peer for packets, and
   records both (fork change 5). The fork's adapter
   records every packet a backend delivers as a `chaos` event at its delivery
   count (`adapter-events.c` 38-39, 437-447, 512-518 in the fork).
3. **Lockstep**: neither engine has a peer. Both replay the reference's
   recorded log, keys and packets alike, as design 11.1 requires for the
   TIME answer. The engines' transmissions go to no one. Lockstep
   compares the state the logged input produces, which includes the
   packets each engine queued, so a divergence in what the guest sends
   is found as any other.

Configurations 1 and 3 need the run loop to deliver logged `chaos`
events (package P1).

Configuration 1's recorded log (section 3.1) also replays in the
reference. That checks the reference against T0 on T0's inputs. It is
not evidence of what the reference does with its own peer, which only
configuration 2 gives.

## 9. The reference's peer

The reference needs an equivalent peer for E11 part 3 and for recording
the S4.4 session: a confined peer serving the release tree as the site's
server, MIT-OZ for System 100.
The fork removed upstream usim's
in-process FILE and MINI servers because they resolve guest paths
against the whole host file system (`docs/reference.md`, Host
exposure). Rather than confine those, the reference talks to this peer.
One implementation then serves both machines, so they are equivalent by
construction.

**Transport.** usim's `udp` Chaosnet backend sends each packet to one
configured UDP address as a CHUDP datagram. The datagram is a 4-byte
header, version 1 and function 1 (`uch11-udp.c` 147-150, 222-223), then
the packet's words with the hardware trailer, each word most significant
byte first (`uch11-udp.c` 178-184, 240, 332). On receipt usim takes the
trailer's destination from the third word from the end (`uch11-udp.c`
333). Fork line numbers throughout this document are of the commit
`reference/usim.pin` names.

`lm peer --chudp` runs the peer behind one UDP socket:

* bound to 127.0.0.1 and connected to usim's port;
* with the pack attached, when one is given;
* translating between datagrams and `lm_peer_receive` / `lm_peer_next`.

```
lm peer --chudp [--peer-pack PACK] [--site NAME]
        [--start-time 'YYYY-MM-DD HH:MM:SS']
        [--bridgeport N] [--bridgeport-local N] [--seconds N] [--peer-trace]
```

`--bridgeport` is the peer's own port and `--bridgeport-local` usim's,
named as usim's settings are, so both sides take the same two numbers.
They default to 42042 and 42043, usim's own defaults (`ucfg.defs`
35-36), and must differ. No option names an address: the socket is
bound to and connected on 127.0.0.1 only. This peer has no disk to read
a pack name from, so `--site NAME` names the site whose addresses and
zone it takes, `MIT` by default ([worlds.md](worlds.md) 3.7): the guest
MIT-LISPM-1 (3050) and the peer MIT-OZ (3060). Without `--peer-pack` it
serves no pack (section 6.1). The peer runs until SIGINT or
SIGTERM, which it notices within 0.5 s, or for `--seconds N`, then
writes its counters to standard error and exits 0. It exits 1 if the
socket fails. `--peer-trace` writes the packets as `lm boot`'s
does, and each refused datagram with its reason.

The front end is three parts. The framing, `include/lm/chudp.h` and
`src/peer/chudp.c`, is pure functions on caller memory, so it is
portable and fuzzed with the peer. The socket, `src/host/chudp_socket.c`,
binds, connects, reads and sends one datagram at a time without
blocking. The loop, `tools/lm/peer_chudp.c`, runs rounds. A round reads
at most 16 waiting datagrams, the size of the peer's inbound queue,
hands each that the framing accepts to `lm_peer_receive`, calls
`lm_peer_step`, and sends every packet the peer has to send. A packet
is reported taken only once the socket accepted it, and a refused one
is tried again at the next round. That does not make delivery reliable:
UDP accepts a send to a port nobody holds and reports the loss, if at
all, on a later call. Lost packets are recovered by the resends below
and the guest's own retransmissions. Between rounds the loop waits for
a datagram at most until the next resend is due, asks for it, and sends
it in the round that follows.

usim is configured with backend `udp`, bridge address 127.0.0.1, and
the peer's address as bridge Chaosnet address, 3060 at `MIT` (`bridgechaos`, octal, default 3040, so it
is always set; `ucfg.defs` 34), which usim writes into the trailer's
destination (`uch11-udp.c` 84-91, 230-237). The bridge address must be
an IPv4 address equal to 127.0.0.1, its default: usim does not look up
host names and stops on any other address (`uch11-udp.c` 73-83). `bridgeport` is the
peer's port; usim's own port, `bridgeport_local`, defaults to 42043 and
must differ from `bridgeport`, or usim stops (`uch11-udp.c` 114-115,
`ucfg.defs`). `udp_local_hybrid` must be off: with it on, usim hands
packets for its configured server to its local backend instead
(`uch11-udp.c` 191-198), and record and replay refuse it
(`adapter-events.c` 692-693).

usim reads a datagram only while its receive buffer is empty; until then
the datagram waits in the socket (`uch11-udp.c` 274-281), and one that
finds the socket's queue full is lost there. The front end therefore
calls `lm_peer_resend` each 0.5 s of wall time, the guest's own
interval. The front end's TIME answer is its configured start time plus
the wall seconds since it started, or the host clock if it has none. The
answer only has to be plausible: the recording keeps it, and every
replay delivers the recorded value.

**Fork changes** (package P6b, reference work in the fork):

1. The UDP socket is bound to 127.0.0.1 and connected to the peer at
   127.0.0.1. Datagrams queued between bind and connect ahead of the
   peer's first one are discarded; one another local process queues
   behind the peer's first datagram in that window is kept and checked
   as any other (`uch11-udp.c` 100-136).
2. A datagram is read into a buffer of its own and taken only if it
   is:
   * at least the CHUDP header and the hardware trailer long, at most the
     longest CHUDP datagram, and an even number of bytes;
   * version 1 and function 1;
   * addressed to this machine or broadcast.

   Anything else leaves the receive buffer as it was (`uch11-udp.c`
   296-340). On transmit a packet
   must hold the trailer and fit the datagram buffer after the CHUDP
   header, or it is not sent; the trailer is the packet's last three
   words (`uch11-udp.c` 199-237).
3. Record mode runs with the `udp` backend; the daemon backend and the
   hybrid with the local one are refused (`adapter-events.c` 67-73,
   692-695).
4. A replay configured with the local backend runs with none
   (`UCH11_BACKEND_NONE`): it delivers its log's packets, its
   transmissions go to no one, and nothing is polled (`adapter-events.c`
   75-78, 697-704).
5. A replay with the `udp` backend plays a script's keys and mouse events
   while polling the peer every 1024 counts, as record mode does, and
   with record set logs both at their delivery counts. The peer is its
   only packet source, so a script holding a `chaos` event is refused
   (`adapter-events.c` 120, 665-672, 697-701, 767-768).
6. The `udp` backend is polled only while the receive buffer is empty,
   leaving a datagram in the socket otherwise (`uch11-udp.c` 274-281).
   The adapter records a packet only when the buffer was empty before
   the poll (`adapter-events.c` 512-518), so a packet taken into a
   buffer that was not empty would be delivered unrecorded. The rule is
   also T0's (section 3.1).
7. The interface's own packets follow the device contract's rule
   (`device-contract.md` 9.4) for every backend: a packet sent with
   loopback set or with this host as the header's destination is
   received at once by `uch11_xmit_pkt`, and anything else goes to the
   backend (`uch11.c` 180-194). So a broadcast goes to the peer and is
   not received back, the same as when the run's log is replayed with
   no backend.

The fork's exported `events_delivered` counts only the replayed log's
events, and is 0 while recording (`adapter-events.c` 592-606 in the
fork), a rule other than section 3.1's in configuration 2. An image
the reference exports while it polls the peer therefore does not resume
from its record, and is not compared with T0's; lockstep (configuration
3) is unaffected, since both engines then replay one log (`TODO.md`).

## 10. Security and limits

Every guest packet is untrusted. The peer:

* reads a packet only after the length checks of section 3.3;
* reads each command field only inside the packet's byte count;
* echoes back only the transaction id, the handle and checked tokens.

Its only reachable data is its stores' tables, and it gives the guest no
host path, descriptor, environment or time other than the time of day.
usim's side of the transport sends every guest transmission to
whatever process on this host holds the peer's port (`docs/reference.md`,
Host exposure). Logins are accepted without a password because the peer protects
nothing: the release pack is public and read-only, the uploads are what
the user chose to expose, and a download reaches the host only through
the user's answer or the directory the user named.

**Uploads and downloads.** The guest chooses a download's name and
bytes, so both are untrusted:

* the name is one component under section 6.1's rules, not starting
  with `.`; it is never joined to a host path but linked relative to
  the directory handle natively, and passed to the browser only as the
  suggested name of a download the user accepted;
* the page shows the name as text and the size it computed itself;
* nothing is ever overwritten: natively the bytes go to a staging name
  only `lm` uses, created exclusively and without following links, and
  reach the guest's name by a link that fails rather than replace an
  existing name, which is reported; the sink removes no name but its
  own staging names, so no check-then-remove race can take another
  writer's file;
* the guest cannot read back what it wrote (`/download/` is never
  found), cannot learn whether the user saved a file or whether the
  native write succeeded, and cannot probe the host's directory: no
  reply's contents depend on what the host does with a file. The
  native sink writes a file inside `lm_peer_step` at its `CLOSE`,
  before the reply is offered, so under interactive time the guest
  could time that write, as it can time any host work; under
  deterministic time host work takes no virtual time. In the browser an `NMR` tells it
  only that the sink is full or that the user refused further downloads
  (section 6.4);
* the browser's sink holds at most 16 files, open or awaiting the
  user's answer, a session takes at most
  256 downloads, and the user can refuse every further download, so a
  guest that writes without end meets `NMR`, not a flood of questions
  or a full disk;
* the sink copies exactly the bytes it is given into memory each file
  owns, and the page saves exactly the file's length, so no other memory
  reaches a saved file.

Uploads are only the files the user handed over. Their names are
checked, never rewritten, and their times are the time of the upload,
not the host file's. Natively `lm` reads each once, before the run,
after checking on its descriptor that it is a regular file, so a FIFO
or device cannot block the machine and a file that changes later is not
seen.

**Listings.** A listing and a completion (section 5.8) read only the
tables. They give the guest names, and for each file the length, time
and QFASL flag that an `OPEN` of that name already gives. What a
listing adds is the names themselves:

* the release's names are public;
* an upload's name is one the user chose to hand to the guest, which
  can find it without guessing;
* `/download` lists as empty whatever it has taken, so a listing tells
  nothing of what was saved;
* `/*` shows which mounts are attached, which a write to `/download/`
  already showed for downloads.

The pattern is compared with table names only and never becomes a host
path, and `COMPLETE` echoes only a line it has checked. A listing holds
one pattern and one position, so its memory does not grow with its
length. Its work is bounded by the store limit: a command passes twice
over the pack's table and that of the mount it names, once to decide `DNF` and once to
list, and compares each entry with the pattern and, when listing, with
the entry before it (section 5.8). Comparing two components costs at
most the product of their lengths, each under 266 bytes. That product,
for every entry of the stores, twice, is the most work a guest can ask
of the peer with one command, and it takes a pattern of many `*`.

**The lazy pack.** Every byte the browser fetches is verified against
the index's digest, and the index against the manifest's, before the
peer uses it. A response's size and validator checks guard against a
pack replaced on the server, not against tampering, which the digests
catch.

| Limit | Value | When reached |
|---|---|---|
| Inbound queue | 16 packets | the packet is dropped; the guest retransmits |
| Stateless replies (ANS, a refusing CLS, LOS) | a ring of 8 | the request is dropped unanswered; the guest retransmits an RFC, and nothing else needs an answer |
| STS | at most one pending per connection; a newer one replaces it | not reached |
| Connections | 16 (the guest opens at most 20 data connections per host unit, `access.lisp` 71; the load path uses one control and one or two data connections) | the least recently active control connection is evicted with its data connections (section 3.7); a `DATA-CONNECTION` gets `NER` only when its own control connection holds every slot |
| Open files | one per direction of a data connection, so at most 15 reads and 15 writes | an `OPEN READ` or `OPEN WRITE` on a data connection with a file open in that direction gets `NER` |
| Listing | one per data connection, in place of its open read; at most one record per table entry and one per mount, each under 512 bytes; two passes over the pack's table and over the upload store's when the pattern names it, each entry compared once with the pattern and once with the entry before it; nothing held but the pattern and the position (section 5.8) | `NER` when the read direction is in use; the size is not reached, so a listing has no entry cap of its own |
| Pattern | 265 bytes after collapsing runs of `/`, 9 components, characters 041-176; a `COMPLETE` line 265 bytes, characters 040-176 | `IPS` |
| Outbound ring | 128 packets per connection (section 3.6) | not reached: a command whose reply has no slot is dropped unacknowledged, data is generated only within the guest's window, and the last slot of a data connection is kept for `CLOSE`'s mark (section 5.4) |
| Name | 255 bytes after collapsing runs of `/`, 8 components, characters 041-176; a pack's name is the whole path (section 6.1) | `FNF` |
| Store entries | 4,096 | the store is refused at attach |
| Entry size | 16 MiB (the largest release file is under 4 MiB) | the store is refused at attach |
| Pack size | 64 MiB, the whole file; it also bounds the lazy store's present entries | the pack is refused |
| Uploads | 256 files, each within the entry size, 64 MiB in all; the page checks `File.size` against them before reading a file | the file is refused, unread in the page, and the page or `lm` says so |
| Download file | 16 MiB, **provisional** (section 12) | `ESTIMATED-LENGTH` above it gets `NMR`; data past it fails the write (LOS) |
| Open writes | 32 MiB in all, counted by the peer | `OPEN WRITE` gets `NMR`; data past it fails the write (LOS) |
| Downloads per session | 256 files and 256 MiB, counted by the peer at `OPEN WRITE` and as data arrives | `OPEN WRITE` gets `NMR`; data past it fails the write (LOS) |
| Downloads held by the browser's sink | 16 files, at most 32 MiB, open and awaiting the user's answer together, counted from `begin` | the sink refuses: `NMR` at `begin`, LOS at `append` |
| Lazy fetch | a request of at most 256 KiB with read-ahead, or one entry's data without; 4 requests in flight; 2 retries; 30 s an attempt (section 12) | the read-ahead stops; requests wait; the attempt is aborted and retried; the entry fails |

The UDP front end is a development tool on the loopback interface only.
It accepts datagrams only from its connected peer address. It refuses a
datagram that is not a version 1, function 1 CHUDP header followed by an
even number of bytes, at least 11 words (a packet header and the
trailer) and at most 255, and then applies section 3.3's checks before
the peer sees it. The header's two argument bytes are written 0 and not
read. A refused datagram is counted by reason and otherwise ignored. The
front end sends only to its connected address and only what the peer
produces from accepted packets, whose replies are bounded by section
10's queues, so it cannot be used to send traffic elsewhere.

## 11. Tests

**Unit tests** (`tests/unit/test_peer_*.c`), one or more per message,
with hand-built packets:

* header parse and build, including every rejection of section 3.3;
* the opening exchanges: TIME gives the ANS bytes for a given time in
  each mode, and no ANS without a start time; FILE gives an OPN with the
  window and acknowledgement of section 3.5; an unknown contact gives
  CLS; a repeated RFC gives the same answer without a second connection;
* the peer's RFC for a data connection, the guest's OPN and the STS that
  acknowledges it;
* numbering and acknowledgement: in-order, duplicate and beyond-window
  packets, and 16-bit wraparound of packet numbers;
* the window limit on sending;
* SNS answered with STS plus retransmission;
* EOF, CLS, LOS, and LOS for an unknown index;
* LOGIN's reply, and `UNK` for a bad user token;
* DATA-CONNECTION and UNDATA-CONNECTION;
* OPEN PROBE found and `FNF`;
* OPEN READ in character mode, against section 5.5's table;
* OPEN READ binary, whose first elements of a store holding
  `fsdefs.qfasl`'s first bytes are 143150 and 71660;
* the QFASL and CHARACTERS flags, the 17-character date and `DEFAULT`
  mode;
* CLOSE before and after EOF, with the mark;
* a pending read: no data while the store answers pending, the SNS still
  answered, the file streamed once the bytes arrive; a failed read after
  pending gives LOS;
* `OPEN WRITE`: each accepted form of section 5.6 and its reply, `ACC`
  for every other path and with downloads disabled, `UKC` for an
  `I<nnnn>` handle and for each refused option, `NER`, `IBS`, `FNF` for
  `IF-DOES-NOT-EXIST ERROR`, `NMR` from `ESTIMATED-LENGTH` and from the
  sink;
* a write: character data translated back by the inverse table, binary
  elements in byte order, the STS that acknowledges consumed data, EOF,
  the `CLOSE` reply with its Return, and the sink's calls;
* a failed write: wrong opcode, odd binary length, data after EOF, the
  file limit and a refusing sink each give LOS and a discard;
* `DELETE` on an open output file, then `CLOSE`; `CHANGE-PROPERTIES` on
  an output handle; data, EOF and marks on a connection with no output
  file consumed and ignored; `/download/` never found by a read;
* the upload store: each refusal of section 6.3, the QFASL flag, an
  entry added between slices found by the next `OPEN`; an entry whose
  name sorts first, added while a later entry is being read, leaves
  that read's bytes unchanged;
* `UKC`, `ACC` and `IBS`;
* every name rule;
* every limit of section 10 reached.
* `DIRECTORY` (section 5.8). Each case comes with a changed store or
  command that must change the result, so a case cannot pass without
  the listing code having run:
  * `/tree/*` over a store with names at three depths gives the two
    header Returns, a record for each top-level file and one for each
    directory, in table order, then EOF; with a directory's only entry
    removed its record is gone, and with a second entry added under it
    the stream is unchanged;
  * a file record's three lines for an 8-bit entry and a QFASL entry,
    with the length in each one's units and the 17-character date;
    the same entry with its QFASL flag cleared gives `BYTE-SIZE 8` and
    the length in bytes;
  * a directory record's four lines, with the date of the first entry
    under it: that entry's time changed changes the date, and a later
    entry's under the same directory does not; a mount's record
    carries time zero; a directory whose subdirectory's entries sort
    among its files (section 6.2) is listed once, and still once when
    a file is added to the subdirectory;
  * each pattern form of section 5.8 (`*`, `*.lisp`, `fs.*`, `fs*`, a
    wild directory component, a literal name, mixed case) lists its
    names and leaves out a near miss placed beside each: `fs` and
    `fs.tar.gz` for `fs.*`, `.lisp` for `*.lisp`, `afs.lisp` for `fs*`,
    a name one level deeper; `*.'` gives the header alone beside `*.*`,
    which lists the names that have a type;
  * one file's name with `DELETED` gives one record, and a name absent
    from the table gives the header alone; the four ignored options
    give the same bytes as none, and a sixth token gives `UKC`;
  * `DIRECTORIES-ONLY` leaves out the file records that the same
    pattern without it lists;
  * over a pack whose names begin with `tree/`, `/*` lists `tree`
    alone, with its first entry's date, and `upload` and `download`
    once each is attached; over a pack with two first components it
    lists both, and with no pack only the mounts; `/download/*` is the header alone with downloads enabled
    and `DNF` without;
  * each refusal of section 5.8, beside the nearest accepted form: an
    `O<nnnn>` handle and the `I<nnnn>` one, 266 bytes and 265, 10
    components and 9, a space in the pattern and none, a relative
    pattern and an absolute one, `/tree/nosuch/*` and `/tree/nosuch`,
    a read direction in use and free;
  * a listing longer than the window stops at the window, resumes
    after an STS and ends with EOF, with a record split across two
    packets; `CLOSE` before and after EOF gets the reply and the mark
    and no data follows it; an `OPEN READ` on a connection with an
    open listing gets `NER`, and succeeds after the `CLOSE`;
  * an upload added while a listing of `/upload/*` is open is listed
    when the walk has not finished, and the records already sent are
    those of a listing without it;
  * over a lazy pack with every entry absent, a listing calls the
    store's read function and the host's fetch zero times, where an
    `OPEN READ` of one listed name asks for a fetch;
* `COMPLETE` (section 5.8): one candidate that is a file (`OLD`), two
  candidates with a common beginning (`NEW`), one candidate that is a
  directory (`NEW`, with the `/`), none (`NIL`, the string echoed), a
  relative string joined to the default's directory and an absolute
  one that ignores it, mixed case; each beside the store change that
  moves it to another status. A `*` in the string's last component, in
  one of its directories and in the default's directory each give `NIL`
  and the string echoed, beside the same command without the `*`,
  which completes. The string `NIL` completes as any name does: `NIL`
  when no name begins with `nil`, and that name once the store holds
  one. A line of 266 bytes or with a byte below 040 gets `IPS`, a
  nonempty handle `UKC`, and a command cut at 488 bytes, in its second
  line and in its third, `UKC`, beside the same lines shortened to
  fit, which are answered.

**Pack tests.** The builder's output is reproducible and the reader
refuses each malformed form: truncation, an offset past its area, an
overflowing length, unsorted or equal names, a bad name, version 1, a
nonzero reserved bit or flag bit. An entry whose data does not match its
digest, or whose QFASL flag does not match its data, fails its first
read. An empty entry whose digest is not that of no bytes, or whose
QFASL flag is set, refuses the pack; a valid one reads as an empty
file in both forms without a fetch. A lazy store opened from an index moves through the states of
section 6.5: absent, wanted, fetching, present; a supplied mismatch and
a reported fetch failure each answer failure once and return the entry
to absent; read-ahead supplies an absent entry. A deterministic peer
refuses a lazy store. The builder's output from the pinned archive
opens, and its `file/` entries match the archive.

**Counting tests.** A run with the peer and its record replayed without
the peer end in identical images (`lm state-diff` reports no
difference), `events_delivered` included. A checkpoint saved mid-session
resumes from the record to the same final image. A unit test delivers a
peer packet while a logged key is held back behind a busy keyboard and
replays the record to the same state. Loading an image sets the log's
position to its count through every path (`lm boot`, `lm dev cut`, the
Wasm core); a log that does not fit the image is refused; a
continuation script runs from its start and one with an entry before
the image's `icount` is refused.

**Native host tests.** `--upload` refuses a symbolic link, a FIFO, a
directory, a file over the limit and a file that grows while it is read
(the read stops at the limit plus one byte); the native sink publishes
a file with mode 0600, refuses to follow a link, reports an existing
name without touching it, also one made while the guest was writing,
leaves a file at its staging name alone, refuses a file over
`RLIMIT_FSIZE` without a signal, and leaves the directory as it was
after a run ended mid-download (a write the file system fails has no
portable test);
`--download-dir` and `--upload` need `--start-time` under deterministic
time, and `--upload` refuses one before 1970. `fuzz_peer` runs with a
store, an upload store and an in-memory sink attached, and generates
`OPEN WRITE`, `CLOSE` and `DELETE` on `/download/` files with data and
`EOF` on the data connections, so downloads are written, completed and
abandoned; the sink checks each file's length against the peer's.

**Browser tests** (P7). The sink refuses the seventeenth `begin` while
16 files are open or await an answer, however many are open at once,
and an `append` past 32 MiB held, and frees a file's place when the user
answers or the peer discards it. The page refuses an upload whose
`File.size`, name, or count or total with it added breaks a limit
without reading it. A Range request that never completes, headers or
body, is aborted at the deadline, retried, and ends in
`lm_pack_fetch_failed`, so the guest's read fails and a later read
fetches the entry again; a stalled index request ends with no peer
attached. A body longer than its range is aborted at the first byte
past it.

**CHUDP tests.** `tests/unit/test_chudp.c` checks the encoder's bytes,
the decoder at every legal length and on each malformed field, and the
front end over a pair of loopback sockets: a TIME RFC datagram is
answered with the ANS, malformed and misaddressed datagrams are counted
and unanswered, and a round reads at most the inbound queue's 16.
`tests/integration/test_lm_peer.rb` starts `lm peer --chudp`, sends a
TIME RFC datagram as usim would, expects the ANS with the start time,
stops the peer with SIGTERM and checks its counters and its refused
options.

**Fuzz targets** (`tests/fuzz/`):

* `fuzz_peer`: splits its input into a sequence of guest packets and
  feeds them to a peer with a small in-memory store. It checks that every
  outbound packet is well formed, and that queue and table bounds hold.
* `fuzz_pack`: feeds the pack reader, whole and index-only, and reads
  every entry through verification.
* `fuzz_chudp`: feeds the CHUDP front end's datagram decoder, and each
  datagram it accepts to a peer, whose every outbound packet must frame
  and decode back to its own words.

They run under ASan and UBSan with a fixed iteration budget (S4.7).

**Reference-derived vectors.** The guest's TIME RFC and the reference's
ANS, from a recorded log that replays the TIME answer (E11 run 4), as a
packet vector. The FILE exchange from P6's recording, once it exists.

**The session test** (S4.4's done-when): `lm` with T0, deterministic
time, a start time and the release pack. It is a fixture test that needs
the release disk, skipped with a message when the disk is absent, like
`check-release-disk`. The script:

1. Cold boot. The Listener appears without the date prompt, and
   `(time:print-current-time)` prints the start time's date.
2. Types `(make-system (quote local-file))` without a Return
   (section 1), then the user name at the login prompt and `Y` at the
   confirmation.
3. `(fboundp 'fs:boot-file-system)` gives `T`.
4. Types `(fs:initialize-file-system)` and `Yes` at its question.
5. The overlay's label gives the `FILE` partition the comment
   `LM File System` (`fsguts.lisp` 57), and the partition's first blocks
   are no longer zero (E11 part 1).

The run records its inputs (section 3.1), and the record replayed
without the peer must leave the same machine. The test
(`tests/integration/test_s4_peer.rb`) reads no screen text: it checks
the recorded TIME answer, the QFASL files the peer's trace shows served,
the saved disk's label and first `FILE` block, and the replay's screen,
digest and image. Each line is typed at a count by which T0's run shows
its prompt.

**The session in lockstep** (`tests/integration/test_s4_peer_lockstep.rb`):
the same keys, then E11 part 3's forms, which write a file in `FILE`,
read it back and write the text read, reversed, to a second file. The
test finds that text in `FILE`. The session is recorded in the reference
through configuration 2 against `lm peer --chudp`, and the recording replayed in both machines
(configuration 3). The packets' counts follow wall time, so each run
records anew; the log, which holds the served QFASL files, is not
committed.

**The listing session** (`tests/integration/test_s4_peer_dir.rb`,
package P11): `lm` with T0, deterministic time, a start time, the
release pack and a download directory, as the upload and download
session runs (`tests/integration/test_s4_peer_files.rb`), logging in at
the prompt the first FILE access raises. It needs the release disk and
the pack and is skipped, with a message, without either. At the
Listener the script:

1. evaluates `(listf "OZ: //tree//file//*")`;
2. evaluates Dired's own call, `fs:directory-list` of
   `OZ: /tree/file/fs*.*` with `:deleted :sorted` (`zwei/dired.lisp`
   289), and writes one line per element to a file under `/download/`:
   the pathname's string for the host, `:length-in-bytes`,
   `:byte-size`, `:directory`, and `:creation-date` printed back as
   month, day, year, hours, minutes and seconds; then writes the same
   lines for `OZ: /tree/*` and for `OZ: /*`, whose elements include
   directories, to two more files;
3. copies `OZ: /tree/file/fsacc.qfasl` to `/download/` with
   `COPY-FILE` and no `:CHARACTERS` argument;
4. evaluates
   `(fs:complete-pathname (fs:parse-pathname "OZ: //tree//file//fs.lisp") "fsac" nil nil :read)`.
   The arguments are the function's `DEFAULTS`, `STRING`, `TYPE` and
   `VERSION` and then its options (`open.lisp` 1550). `DEFAULTS` is a
   pathname object: `fs:default-pathname` takes an atom there as the
   default pathname itself, where a list would be a defaults list
   (`io/file/pathnm.lisp` 1254-1259). `TYPE` and `VERSION` are NIL,
   which leaves that default as given (`pathnm.lisp` 1279-1281), and
   `:read` is an option the command's sender accepts and sends no token
   for (`qfile.lisp` 629-636). The `//` is the Lisp reader's way of
   writing one `/` in a string.

The test reads no screen text. It reads the pack's index itself and
checks that:

* the peer's trace shows step 1's `DIRECTORY` with no option and the
  pattern `/tree/file/*`, the bare reply, a stream equal to the one the
  test builds from the index for `file/`, EOF and the `CLOSE`;
* step 2's command carries `DELETED` and the pattern `/tree/file/fs*.*`,
  and the downloaded lines equal the index's names, lengths, byte
  sizes and dates; the lines for `/tree/*` hold each top-level
  directory with `:directory` true, byte size 8, length 0 and the date
  of its first entry in the index, and those for `/*` hold `tree` so
  too and the attached
  mounts with the date the peer wrote; together they settle the
  guest's reading of a record (section 12);
* step 3's trace shows a `DIRECTORY DELETED` for the one file and then
  an `OPEN READ BINARY`, and the downloaded file's bytes equal the
  pack's;
* step 4's trace holds a `COMPLETE` command, whose three lines the test
  reports: they settle section 12's row, and the test asserts the
  reply the peer gives to the line it was sent;
* the run's record replays without the peer to the same screen and
  state image (section 3.1).

The test's comparison is itself checked: run against an index copy
with one length and one name changed, each of the first three checks
must fail.

Dired on the page is checked by hand in P12 (section 12): the session
runs the call Dired makes, not its display.

## 12. Provisional values and open questions

| Value | Settled by | Until then |
|---|---|---|
| Recovery after a resumed checkpoint (3.8) | P5 resumes with a file open | LOS to unknown indexes |
| Download file limit, 16 MiB (10) | P7's page session fills the sink to its 32 MiB with two files of the limit and measures the page's memory. The worker's sink alone is measured (`tests/web/downloads.test.mjs`, under Node): two files of the limit, appended 488 bytes at a time as the peer appends them, hold 33,554,432 bytes of array buffers, the bytes themselves, since each file fills 64 KiB blocks and holds at most one partly filled block past its bytes. The page's share, the `Blob` each save makes, which lives until its object URL is revoked 60 s later, is not measured | 16 MiB, four times the largest release file |
| Read-ahead window, 256 KiB (6.5) | P7's page session (`tests/browser/peer.test.mjs`, Chromium) loads `file/fsacc.qfasl`, 10,244 bytes, in 1 request of 252,730 bytes, entries 261-267; by the index, the S4.4 load's four files take 2 requests | 256 KiB |
| Fetch deadline, 30 s an attempt (6.5) | The same session's slowest request takes 48 ms from 127.0.0.1, which bounds nothing on a slow link | 30 s |
| How the guest packs 8-bit binary packets (5.6) | a study of the guest's binary output stream (`qfile.lisp` 1628, `chuse.lisp`) | 8-bit binary gets `IBS` |
| Whether `COMPLETE`'s third line carries the typed text (5.8) | P11's session reads the command's bytes from the peer's trace | the peer completes the line it is sent; a line that reads `NIL` completes the name `NIL` |
| The guest's reading of a listing as a whole: the four property names matched, a date read back as written, a directory record's four lines (5.8) | P11's session: the guest writes what it parsed from `fs:directory-list` to `/download/`, and the test compares it with the pack's index | the format of section 5.8 |
| The date a mount's record carries (5.8) | the owner. Recommended: time zero, written `12/31/69 19:00:00`. A mount has no entry to take a time from, and a constant keeps a listing a function of the tables. P11's session shows whether the guest reads the year 69 back as a number | time zero |
| Dired on the peer (5.8) | P12: Dired opened on `/tree/` in the page, a subdirectory opened in it, a file visited from it, and the listing sorted by date and by size, recorded in `docs/compatibility.md` | the call Dired makes is what P11's session runs |

## 13. Packages

The design is built in these packages: P1-P6 in plan S4.4, P8-P10 in
S4.5, P7 in S5, and P11-P12 in S7.2. Each is sized for one agent, ends in one reviewed commit
and names its tests. Implementation packages work from this document and the
device contract. Development runs only the package's tests; the full
suite runs once, before the commit.

| ID | Package | Role | Depends on | Done when |
|---|---|---|---|---|
| P1 | A `chaos` event kind delivered by the run loop at the first boundary with `receive_empty` set, in order with keys (closes the `TODO.md` `deliver_input` item) | Impl | - | A logged TIME answer replayed through `--events` sets the date without the prompt |
| P2 | `src/peer/` NCP: packets, connections, numbering, windows, STS and SNS, EOF, CLS, LOS, contact dispatch, TIME; `fuzz_peer` | Impl | - | Section 11's NCP and TIME unit tests pass; the fuzz target builds and runs |
| P3 | The pack: Ruby builder from the pinned archive with the character census, C reader, `lm_pack_open`; `fuzz_pack` | Impl | - | Pack tests pass; two builds are identical; the census is reported |
| P4 | The FILE subset of section 5 on P2's connections and P3's store | Impl | P2, P3 | Section 11's FILE unit tests pass |
| P5 | Attach in `lm`: run-loop delivery, `--peer-pack`, start time, interactive time of day, recording the peer's packets as events; the session test | Impl | P1, P4 | The session test passes: S4.4's done-when in T0 |
| P6a | `lm peer --chudp` | Impl | P4 | A unit test round-trips datagrams through a loopback socket pair |
| P6b | The fork changes of section 9 | Reference | - | The fork builds; its own checks pass; a short datagram is rejected; a scripted run with the `udp` backend records keys and packets |
| P6c | E11 part 3 in the reference with P6a; the S4.4 session recorded and run in lockstep; section 12's provisional values settled in this document | Spec | P5, P6a, P6b | E11 records the result; lockstep of the session agrees, or its first divergence is filed |
| P7 | The browser: the peer in the Wasm core; the pack fetched on demand with the manifest's index pin, the Range and validator checks, retries, deadline and read-ahead of section 6.5; uploads by drop and pick, checked before they are read; the sink counting each file from `begin`, and the download question | Impl | P5, P9, P10, S5.1, S5.5 | After S5.1 (the worker loop) and S5.5 (asset supply, to which it adds the pack); the page session loads `LOCAL-FILE` through the lazy pack, reports its requests and bytes, and saves a download after the question |
| P8 | Replay counting (section 3.1): the peer's packets count in `events_delivered`; the log's position kept in the machine beside its image state, set to 0 by power-on and to the image's count by `lm_load_state`, advanced only by logged delivery; the soundness check and the continuation script; `lm boot`, `lm dev cut` and the Wasm core's checkpoint load on that one rule; the comments of `include/lm/cadr.h` and the assertions of `tests/integration/test_s4_peer.rb` stating this rule | Impl | P5 | Section 11's counting tests pass: the session's run and its record's replay give identical images, and a mid-session checkpoint resumes from the record to the same image |
| P9 | The pack's per-entry digests and the pending store, native part: the builder's digests and QFASL flags, the reader (one version only), per-entry verification, the three read answers, the lazy store and its host calls (section 7) driven by unit tests, the peer deferring a pending read, taking the QFASL flag from the table and refusing a binary read of an odd-length file; `fuzz_pack` over both forms; `include/lm/pack.h` and its tests for version 2. The browser's fetch is P7 | Impl | P4 | Section 11's pack tests and pending-read tests pass; the session test passes with a version 2 pack |
| P10 | Uploads and downloads: the upload store, appending each entry, and `lm_store_find` comparing with each entry in turn instead of bisecting (section 6.1), the sink interface, the FILE write subset of section 5.6, the places of section 6.1 and no other, with `src/peer/file.c` citing section 5.7, `lm boot --upload FILE` and `--download-dir DIR` with the native sink and the native host tests of section 11; a session test that uploads an ASCII text file holding tabs and form feeds, copies it with `COPY-FILE` from `/upload/NAME` to `/download/NAME` on the peer's host, passing `:CHARACTERS T`, and finds the same bytes in the download directory | Impl | P9 | Section 11's write and upload tests pass; the session test passes and settles section 12's `CHANGE-PROPERTIES` row |
| P11 | Directory listing and completion (section 5.8): `DIRECTORY` and `COMPLETE` in `src/peer/file.c`, the paths and directories of section 6.1, the one matcher both commands use, the walk with its position kept on the data connection where an open read's state is, the refusals `IPS` and `DNF`, sections 5.1 and 5.7 cited; section 11's listing and completion unit tests, each with its counter-case; `fuzz_peer`'s store given names at three depths so its inputs reach the walk; the listing session `tests/integration/test_s4_peer_dir.rb` | Impl | P10 | The listing and completion unit tests pass; the session lists `/tree/file/*`, the guest's parsed entries equal the pack's index, `COPY-FILE` without `:CHARACTERS` copies a QFASL file from `/tree/` unchanged, and the trace holds the `COMPLETE` command's bytes |
| P12 | Section 12's listing rows settled from P11's trace and section 5.8 edited to match; Dired checked on the page and recorded in `docs/compatibility.md`; the `TODO.md` item for section 5.8 deleted | Spec | P11 | Section 12 holds no unsettled listing row, or names what stays open and why |

The pack at the root with its version 3, the optional pack, and the
configured addresses and zone are built by the parts of
[worlds.md](worlds.md) section 9, which name their own tests.

S4.4's done-when needs only the pack. P8-P10 follow it in S4.5 natively;
P7 takes their browser side to S5. P11 and P12 add listing and
completion in S7.2; the browser gets them with the same core.
