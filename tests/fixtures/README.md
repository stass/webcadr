# Reference fixtures

Each directory `PROFILE/RUN/NAME/` here is a fixture of
[docs/fixtures.md](../../docs/fixtures.md): a short window of one
deterministic run of the reference simulator, cut down to the frames the
window uses. `entry.lmstate` and `exit.lmstate` are state images
(docs/state-contract.md) at the window's first and last boundary, and
`trace.txt` holds the reference's boundary records between them. The T0
interpreter's tests replay them.

`100/microload/` is not a run: it holds the boot PROM and the `MCR1`
control-store and dispatch-memory contents every such test starts from,
with its own README giving their licence (also AGPL-3.0-or-later) and
provenance.

## Licence

The fixtures are **data from the System 100.0 release, not project code**.
The images hold words of the System 100 world loaded from the release
disk, and their A-memory section holds the state of its microcode. They
are distributed under the **GNU Affero General Public License, version 3
or later** (AGPL-3.0-or-later), the licence of the release: the
`disk-sys-100-0.img.gz` and `sys-100-0.tar.gz` entries of
[profiles/100/sources.lock](../../profiles/100/sources.lock), which
record where the release and its corresponding source are published.
The licence text is [COPYING.AGPL-3.0](COPYING.AGPL-3.0), a
byte-identical copy of <https://www.gnu.org/licenses/agpl-3.0.txt>
(its digest is the `agpl-3.0.txt` entry of the same lock).

The MIT licence of the rest of the repository does not cover the
`.lmstate` and `trace.txt` files under this directory. Nothing under
`tests/fixtures` is linked into, embedded in or shipped with the runtime;
the files are test inputs only.

The other files are the project's own (MIT): this README, each run's
`run.json`, the hand-written event script `events.txt`, the row list
`required.txt` and the list `uncovered.txt` of required rows that no
fixture of the run holds and a purpose-made run covers instead.

## Provenance

A fixture is a function of the release disk, the usim fork, its
configuration, the event script and the window. A run's `run.json` records
them:

| Field | Value |
|---|---|
| `disk` | the release disk's `sources.lock` artifact, the image booted from it and that image's SHA-256, which every fixture image repeats in its IDNT section |
| `fork` | the usim fork commit, as `reference/usim.pin` names it |
| `memory_frames` | the configured main memory, in 256-word frames |
| `adapter` | the trace adapter's settings for the window pass (docs/reference.md) |
| `events` | the replayed script and its SHA-256 |
| `required` | the catalog rows the fixtures were chosen to cover |
| `last_digest` | the run's last digest line |
| `license` | the fixtures' licence |
| `windows` | each fixture's name and its boundaries N (`first`) and M (`last`) |

The run takes no live input: the event script is written by hand and
replayed, time is virtual and the local Chaosnet backend is not polled,
so every byte is a function of the public disk, the script and the fork.
No recording of a live session is used.

`tools/fixture-select` chooses the windows from a full-record run of the
same script and `tools/fixture-run` builds them (docs/fixtures.md
sections 5 and 6). Rebuilding needs the fork and the release disk; it is
a reference step, not part of `make test`. The committed-fixture test
(`tests/integration/test_committed_fixtures.rb`) checks every image with
the validating readers, each fixture against its `run.json` entry, the
coverage of `required.txt` less `uncovered.txt` and the 2 MB cap on a run
directory.
