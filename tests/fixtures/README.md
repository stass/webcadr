# Test fixtures

`100/microload/` holds the boot PROM and the `MCR1` control-store and
dispatch-memory contents of the System 100.0 release, with its own README
giving their provenance. `tools/extract-microload` rebuilds them from the
pinned release artifacts and `make check-microload-fixtures` checks that
the files and their `profiles/100/sources.lock` entries are byte-identical.

`304/listener-checkpoint.events` is the event log of System 304's
Listener checkpoint (`profiles/304/world.json`): the keys the build types
on the System 304 band, written by the project
(`profiles/304/evidence/site.md`, result 11). It holds no release data
and is covered by the repository's MIT licence.

## Licence

The files under `100/` are **data from the System 100.0 release, not
project code**. They are distributed under the **GNU Affero General
Public License, version 3 or later** (AGPL-3.0-or-later), the licence of
the release: the `disk-sys-100-0.img.gz` and `sys-100-0.tar.gz` entries
of [profiles/100/sources.lock](../../profiles/100/sources.lock), which
record where the release and its corresponding source are published.
The licence text is [COPYING.AGPL-3.0](COPYING.AGPL-3.0), a
byte-identical copy of <https://www.gnu.org/licenses/agpl-3.0.txt>
(its digest is the `agpl-3.0.txt` entry of the same lock).

The MIT licence of the rest of the repository does not cover them.
Nothing under `tests/fixtures` is linked into, embedded in or shipped with
the runtime; the files are test inputs only. This README is the project's
own (MIT).
