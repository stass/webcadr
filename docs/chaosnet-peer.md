# The Chaosnet peer: time and file service for the release tree

The release band does not contain the local file system. The release loads
it only from a Chaosnet file server, the site's system host MIT-OZ
([E11](../profiles/100/evidence/E11.md), part 3). This document designs
the peer that plays that host: an endpoint on the machine's virtual
Chaosnet that answers the guest's TIME request at boot and serves the
pinned release tree read-only through the FILE protocol, with the login
the protocol needs. [design.md](../design.md) section 11.1 sketches it;
plan S4.4 builds it. The Chaosnet interface itself, the registers and how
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
section 5.6), after `LOGIN`, `DATA-CONNECTION` and an `OPEN READ DEFAULT`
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

`src/host/` keeps only the host-specific parts: the native directory
store and the CHUDP socket.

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

A deterministic run can record each packet the peer delivered as a
`chaos` event at its delivery count. The resulting log replays without
the peer, in T0 and in the reference (section 8). The record holds every
input the run delivered, logged keys and mouse events too, each at the
count of the boundary that delivered it: a key held back behind a busy
keyboard is recorded where it was taken, so a peer packet delivered
meanwhile keeps its place. The replay therefore leaves the run's
machine, with one defined difference: the peer's packets are not logged
events and leave the event count (`events_delivered`, the log's cursor)
alone, while the replay's recorded packets advance it. The replay's
count is the run's plus the packets the peer delivered, and a
checkpoint of a run with the peer resumes with the peer, not with its
record.

`lm boot` attaches the peer with `--peer-pack PACK`, which it reads into
memory before handing it to `lm_pack_open`; `--start-time 'YYYY-MM-DD
HH:MM:SS'` (GMT, 1900-2035, the reference's `start_time` form) sets the
deterministic start time, and under `--interactive` the TIME answer is
the system clock. `--record LOG` writes the record from power-on under
deterministic time, and `--peer-trace` writes each packet's opcode,
indexes, number and printable data to standard error for diagnosis.

### 3.2 Addresses and the switch

The guest's address is the interface's `host_address`, which the guest
reads at boot (`chsncp.lisp` 748-751). It is 3050 for MIT-LISPM-1
(`site/hosts.text` 3; `docs/reference.md` configuration). The peer is
3060, MIT-OZ. Both are on subnet 6, so the guest sends to 3060 directly
and needs no routing (`chsncp.lisp` 304-317, 1932-1940).

The switch has one other host. A guest packet is the peer's when its
hardware destination, the word the guest appends after the packet
(`chsncp.lisp` 1939-1940, 2010-2020), is 3060. Every other packet,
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
hardware destination is 3060, and header words 2 and 4 are 3060 and
3050. Anything else is dropped without an answer. The source and check
words are ignored.

**To the guest.** The peer offers `8 + ceil(n/2)` words followed by three
trailer words: hardware destination 3050, source 3060, and the check word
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
control connection for a command's reply, and for `CLOSE` also a slot on
the file's data connection for the mark that follows (section 5.4).
Other packets produce nothing that needs a slot. Otherwise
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
window: no command needs more outstanding.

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

The peer's connections are not saved. After a state image is loaded, the
guest's open connections to OZ meet a fresh peer, which answers each with
LOS. The guest's file host then reconnects and logs in again. The time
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
| `FNF` | no file of that name | file not found (`open.lisp` 180-182): the only code probes and `lispm.init` treat as absence (`open.lisp` 546-548, 955-964) |
| `UKC` | a command the peer does not implement | unknown operation (`open.lisp` 63) |
| `ACC` | a write, delete, rename or other change to a read-only store | access error (`open.lisp` 219) |
| `IBS` | an OPEN with a byte size other than 8 for character or 16 for binary | invalid byte size (`open.lisp` 136) |
| `NER` | a `DATA-CONNECTION` with no slot free or to evict (section 3.7), an `OPEN READ` on a data connection that already carries a file | not enough resources (`open.lisp` 55) |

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
always `/user/`. With no user store mounted, which is always the case
in a deterministic run, the guest's probe for `/user/lispm.init` gets
`FNF`, which login accepts. The user token is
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

The direction is `PROBE` or `READ`, and the mode `CHARACTER`, `BINARY`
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
  digits, gets `IBS`. `BINARY` without `BYTE-SIZE` means 16.
* `IF-DOES-NOT-EXIST` with a token, `ESTIMATED-LENGTH` with up to 10
  digits, `INHIBIT-LINKS`, `PRESERVE-DATES`: accepted and ignored.
* Any other option: an `UKC` reply.
* `WRITE` and `PROBE-DIRECTORY` directions: `ACC` for a read-only store.

**The reply** (`qfile.lisp` 479-516):

    OPEN <mm/dd/yy> <hh:mm:ss> <length> <qfaslp> <characters> LISPM<Return><truename><Return>

* The date and time are the file's modification time, 17 characters in
  that fixed layout (`open.lisp` 1425-1451).
* `<qfaslp>` is `T` when the file's first two 16-bit elements are 143150
  and 71660 octal, the QFASL check (`sys/qfasl.lisp` 183-187), and `NIL`
  otherwise.
* `<characters>` is `NIL` for a QFASL file and `T` otherwise. For
  `DEFAULT` it decides whether the guest reads text or loads binary,
  and the peer streams accordingly: a QFASL file opened `DEFAULT` is
  sent as binary 16-bit elements, as for `BINARY BYTE-SIZE 16`.
* The author is always `LISPM`. The guest reads the fields in a fixed
  order that ends with the author (`qfile.lisp` 488-509), so sending
  every field ends its loop when the list is exhausted, whatever its
  reader does with the Return that follows.
* The truename is the store's name for the matched entry, under the
  mount. The peer sends no version; a UNIX truename has none
  (`io/file/pathst.lisp` 1099-1101).

Three parts of the reply are **provisional**, settled by P6's recorded
session, which loads the system through the reply:

* **The date's zone.** The guest decodes the date in its own zone
  (`open.lisp` 1447), which the site sets to EST (`site/site.lisp` 99).
  The peer writes it at UTC-5 without daylight saving. An hour's error in
  summer cannot matter, because the guest compares only dates the peer
  wrote.
* **The two-digit year.** The year is written as given.
* **The length.** The peer gives it in the units it streams: bytes for
  character, 16-bit elements for binary, including a QFASL file opened
  `DEFAULT`. Nothing on the load path is known to read it.
* **The author.** That the token `LISPM` reads as an acceptable author.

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
  guest refuses a file whose check words are wrong. A file of odd length
  loses its last byte, as the guest's count truncates (`chuse.lisp`
  675-679); no QFASL file in the release has odd length.
* **EOF** follows the last data packet.
* **A failed read.** If a store read fails, or returns fewer bytes than
  the chunk it asked for, the peer sends LOS on the data connection and
  releases the connection and the file. The read of a file's first bytes
  for `OPEN`'s QFASL check counts too: when it fails, the reply carries
  `NIL T`, and an `OPEN READ` then loses its data connection after the
  reply. The guest sees a connection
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
177 as 177, and the sources give no table for a UNIX host. The table is
**provisional** until P6's session reads `fs.lisp` and the patch
directories through it and loads them. P3's pack builder counts, per
text file, the bytes 010, 011, 012, 014, 015 and 177; a release file in
which one of them stands for a Lisp Machine graphic would read wrongly,
and the census shows whether any exists.

### 5.6 Commands implemented

| Command | Why |
|---|---|
| `LOGIN` | every control connection logs in first (`qfile.lisp` 105; `access.lisp` 177-183) |
| `DATA-CONNECTION`, `UNDATA-CONNECTION` | every read |
| `OPEN` (`PROBE`, `READ`) | the load path (section 5.3) |
| `CLOSE` | every read |

Every other command gets `UKC`, or `ACC` if it would change a store. The
uncovered commands are `DELETE`, `RENAME`, `COMPLETE`,
`CHANGE-PROPERTIES`, `CREATE-LINK`, `EXPUNGE`, `CREATE-DIRECTORY`, the
capability commands, `CWD`, `ACCESS`, `DIRECTORY`, `FILEPOS`,
`SET-BYTE-SIZE` and `CONTINUE` (`qfile.lisp` 569-814, 1162-1182,
1487-1539). The make-system load path uses none of them; it lists a
directory only if the user asks for one (`maksys.lisp` 1372-1390). The
user store is read-only too (section 6.3).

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

## 6. Stores: what the peer serves

### 6.1 The store interface

The peer reads files only through stores. A store is a read-only table of
entries, fixed when the store is attached:

* the entry's name, a path relative to the store's mount;
* its length in bytes;
* its modification time;
* and a read function `read(entry, offset, count, dst)`.

The peer resolves a guest path by comparison against that table, after
collapsing runs of `/` and ignoring ASCII case. A path names a mount by
starting with it (`/tree/` or `/user/`, ASCII case ignored); the rest,
from the `/` after the mount's name, goes to the store's one lookup
function, which every caller uses and so none can bypass. It skips the
`/` that begin the rest, collapses every other run of `/` to one,
applies the checks below to the result, and only then compares. A store
refuses at attach a table with two names equal under that comparison. Nothing the guest sends is ever concatenated into a
host path, and no host path or descriptor reaches the peer. A name that
is not in the table does not exist, so `..`, `.`, symbolic links,
absolute host paths, NUL bytes and other encodings cannot reach anything
outside the table by construction. The peer still answers `FNF` to a
path with an empty (a trailing `/`), `.` or `..` component, a byte
outside 041-176, more than 8 components or more than 255 bytes after
collapsing, without searching: those names are never in a table, and
saying so early keeps the matching simple.
The truename in a reply is the table's own spelling of the name.

Two mounts exist:

| Mount | Store | Writes |
|---|---|---|
| `/tree/` | the release pack (section 6.2), always | never |
| `/user/` | a directory the user explicitly supplies, interactive mode only (section 6.3) | never |

### 6.2 The release pack

The release tree is served from a **pack**, a single file built from the
pinned `sys-100-0.tar.gz`, whose digest `sources.lock` records. P3's
builder is a Ruby tool that reads only that archive, after checking its
digest against `sources.lock`. It keeps the
archive's regular files under `sys/`, their names relative to `sys/`,
their bytes and their recorded modification times. It drops links,
devices, modification times outside 1970-2099 and any name outside the
store's name rules, and lists every dropped name. Two builds give
identical bytes. Being generated from a pinned input, the pack is never
committed (CLAUDE.md, Licensing).

Layout, all integers unsigned and little-endian, the areas contiguous in
this order with no padding:

| Area | Size | Contents |
|---|---|---|
| Header | 20 bytes | the magic `LMPK`; the version, 32 bits, 1; the entry count n, 32 bits; the name area's size and the data area's size, 32 bits each |
| Entries | 32 n bytes | per entry: the name's offset in the name area and its length, 32 bits each; the modification time, 64 bits, seconds since 1970-01-01 GMT, below 4,102,444,800 (2100); the data's offset in the data area and its length, 32 bits each; 64 zero bits |
| Names | as the header gives | the names, ASCII, unterminated |
| Data | as the header gives | the files' bytes |

The file's size is exactly the sum of the four areas. Entries are sorted
by name, comparing bytes with ASCII letters folded to lower case, the
peer's own comparison (section 6.1); each entry's name starts where the previous one's ended, from
offset 0, and so does its data, so the areas have no gaps and no
overlap and the builder's output is determined by the archive.

The reader, shared by every host, checks before use:

* the header, against the file's size;
* every offset and length, without overflow, inside its area;
* every name, against the store's name rules;
* that names are strictly ascending in that order, so no two are equal
  under the peer's comparison;
* the limits of section 10.

It refuses the pack whole on any failure. The pack is untrusted input
with a fuzz target, like a band.

Deterministic runs use only the pack. The pack's SHA-256 is part of the
run's configuration, so a recorded session names the files it read.
`lm` takes the pack by path, which is the user's own command line, not
anything the guest supplies.

The release tree is 1,307 files, 40 MB unpacked (counted from the
archive at this pin). The pack keeps 1,300 of them: seven names hold
the byte 026, outside the name rules. The LOCAL-FILE load reads eight of them, under
200 KB. Whether the browser page ships the pack as a fifth asset, ships
only the files `LOCAL-FILE` needs, or ships a band with the file system
already loaded is an owner decision (section 12). design.md section 15
limits the page to four reviewed assets.

### 6.3 The user directory

In interactive mode the user may attach one directory, the source and
destination of "getting files in and out" (design 11.1). The native host
enumerates it at attach and builds the store's table from what it finds:

* regular files only, found by walking from the directory handle;
* symbolic links, other non-regular entries and names starting with `.`
  skipped, so a home directory's dotfiles are never exposed;
* names under the same rules as the pack;
* at most the limits of section 10.

It reads an entry by opening each component relative to the one before,
starting at the directory handle, as a directory without following links
and the last as a file without following links. A directory replaced by a
link after the walk therefore fails the open instead of leading outside.
It opens without blocking and checks, on the descriptor it opened, that
the file is still regular and of the size the walk saw; otherwise the
read fails (section 5.4). A file replaced by a FIFO or a device can
therefore neither block the machine nor be read.
The browser host instead reads the files the user picked into memory
before attaching, within the same limits; the store reads that copy.

The user store is read-only in this design, like the pack: the peer
answers writes `ACC` and the other commands of section 5.6 `UKC`. Writing
files out is a separate design (`TODO.md`).

## 7. Interface

The peer's C interface, in `include/lm/peer.h`:

| Entry | Effect | Refuses |
|---|---|---|
| `lm_peer_init` | A peer with its address (3060), the guest's address, the time mode, the start time, a time-of-day callback (interactive only) and its limits | an address of 0 or wider than 16 bits; equal addresses; a deterministic peer with a time-of-day callback; an interactive peer without one or with a start time |
| `lm_peer_mount` | Attaches a store at `/tree/` or `/user/`; the store outlives the peer | no store; a second store at one mount; `/user/` on a deterministic peer |
| `lm_peer_receive` | Queues one packet the guest transmitted (the transmit service's words) with the virtual time | a full queue (the packet is dropped, as on a network) |
| `lm_peer_step` | Consumes the inbound queue at a boundary | |
| `lm_peer_next` | The oldest packet not yet delivered, for the run loop to offer; `lm_peer_taken` after the interface took it | |
| `lm_peer_resend` | Marks each connection's oldest unacknowledged packet for delivery again; the CHUDP front end's timer calls it | |
| `lm_pack_open` (`include/lm/pack.h`; the store interface is `include/lm/store.h`) | Validates a pack in caller memory and returns its store | any check of section 6.2 |

The peer allocates nothing after `lm_peer_init`. Its queues,
connections, open files and the name table are sized from the limits.
It never calls into the machine. The run loop owns the order in which
`lm_peer_step`, `lm_peer_next` and `lm_cadr_chaos_offer` are called.

## 8. Determinism, lockstep and the reference's peer

Three configurations use the peer:

1. **T0 or a faster tier with the peer attached**, deterministic: the
   inputs are the disk, the PROM, the pack, the start time and the
   session's keyboard log. The session test of S4.4 runs this way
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
the S4.4 session (`TODO.md`, the reference item for a confined peer
serving the release tree as MIT-OZ). The fork removed upstream usim's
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
* with the pack mounted;
* translating between datagrams and `lm_peer_receive` / `lm_peer_next`.

```
lm peer --chudp --peer-pack PACK [--start-time 'YYYY-MM-DD HH:MM:SS']
        [--bridgeport N] [--bridgeport-local N] [--seconds N] [--peer-trace]
```

`--bridgeport` is the peer's own port and `--bridgeport-local` usim's,
named as usim's settings are, so both sides take the same two numbers.
They default to 42042 and 42043 and must differ. 42043 is usim's
documented default for `bridgeport_local`; 42042 for `bridgeport` is
provisional (section 12). No option names an address: the socket is
bound to and connected on 127.0.0.1 only. The guest is MIT-LISPM-1
(3050) and the peer MIT-OZ (3060). The peer runs until SIGINT or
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
bridge Chaosnet address 3060, which usim writes into the trailer's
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
nothing: the release pack is public and read-only, and the user directory
is what the user chose to expose.

| Limit | Value | When reached |
|---|---|---|
| Inbound queue | 16 packets | the packet is dropped; the guest retransmits |
| Stateless replies (ANS, a refusing CLS, LOS) | a ring of 8 | the request is dropped unanswered; the guest retransmits an RFC, and nothing else needs an answer |
| STS | at most one pending per connection; a newer one replaces it | not reached |
| Connections | 16 (the guest opens at most 20 data connections per host unit, `access.lisp` 71; the load path uses one control and one or two data connections) | the least recently active control connection is evicted with its data connections (section 3.7); a `DATA-CONNECTION` gets `NER` only when its own control connection holds every slot |
| Open files | one per data connection, so at most 15 | an `OPEN READ` on a data connection with a file open gets `NER` |
| Outbound ring | 128 packets per connection (section 3.6) | not reached: a command whose reply has no slot is dropped unacknowledged, data is generated only within the guest's window, and the last slot of a data connection is kept for `CLOSE`'s mark (section 5.4) |
| Name | 255 bytes after collapsing runs of `/`, 8 components, characters 041-176 | `FNF` |
| Store entries | 4,096 | the store is refused at attach |
| Entry size | 16 MiB (the largest release file is under 4 MiB) | the store is refused at attach |
| Pack size | 64 MiB | the pack is refused |
| User store total | 64 MiB in the browser, which holds it in memory | the attach is refused |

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
* `UKC`, `ACC` and `IBS`;
* every name rule;
* every limit of section 10 reached.

**Pack tests.** The builder's output is reproducible and the reader
refuses each malformed form: truncation, an offset past its area, an
overflowing length, unsorted or equal names, a bad name. The builder's
output from the pinned archive opens, and its `file/` entries match the
archive.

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
* `fuzz_pack`: feeds the pack reader.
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
its prompt. The same script, recorded in the reference through
configuration 2, is the S4.4 lockstep.

## 12. Provisional values and open questions

| Value | Settled by | Until then |
|---|---|---|
| Character translation (5.5) | P6 reads `fs.lisp` and the patch directories; P3's census | the table of 5.5 |
| OPEN reply's date zone, year, length and author (5.3) | P6's session loads through them | UTC-5, the year as given, the length in the streamed units, author `LISPM` |
| Recovery after a resumed checkpoint (3.8) | P5 resumes with a file open | LOS to unknown indexes |
| Whether the loaded file system works in `FILE` | E11 part 3 in the reference (P6) | design 11.1's fallback: files live only on the peer |
| usim's default `bridgeport` (9) | P6c reads the fork's `ucfg.defs` | `lm peer` defaults to 42042, the conventional CHUDP port; P6c's `usim.ini` sets `bridgeport` and `bridgeport_local` explicitly, so a wrong default only costs an explicit option |
| The `usim.ini` key of usim's bridge Chaosnet address (9) | P6c reads the fork's `ucfg.defs` | `docs/reference.md` names it as unrecorded |

**Owner decisions.**

* **What the browser page ships for the file system** (section 6.2): the
  pack, a pack of the eight `LOCAL-FILE` files, or a band saved with
  `LOCAL-FILE` loaded. Each is AGPL data with its notice and needs the
  asset review design 15 requires. Recommendation: the eight-file pack.
  It is small, it is built from the pinned archive, and the page then
  reproduces the release's own load.
* **Whether the user directory gets writes in S4.5 or S7.1** (section
  6.3).

## 13. Packages

The design is built in these packages, in plan S4.4 except P7, which
belongs to S5. Each is sized for one agent, ends in one reviewed commit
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
| P7 | The browser: the peer in the Wasm core, the asset chosen in section 12, the picked user files | Impl | P5, owner decision | With S5's page packages |

The user store (section 6.3) is part of P7 for the browser and of
S4.5 natively; S4.4's done-when needs only the pack.
