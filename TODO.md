# TODO

Open work, by category. Each item has a severity and a component. Closed
items are deleted; git history is the record.

## Major initiatives

The plan's stages are tracked in [plan.md](plan.md); this file holds work
that falls outside or between its packages.

## Bugs by subsystem

### Reference simulator (usim fork)

- [Medium] reference: the fork's usim, like upstream trunk, never answers the
  guest's Chaosnet TIME request on the release disk, so boot stops at the
  date prompt, while the release's 2023 package set the date. Find out why
  (S0.6 tracing) and decide whether the oracle keeps asking for the date,
  which then comes from recorded keyboard input.
- [Low] usim fork: the 60 Hz interval timer keeps running while the exit
  dump is written; disarm it before `usim_quit()` so timer-driven state
  cannot change mid-save.
- [Low] usim fork: `sys_directory` and `fs_root_directory` are still
  parsed and documented but do nothing since the FILE server was removed;
  `disk0_filename` is accepted and ignored. Remove the dead keys or reject
  them.
- [Low] usim fork: with FILE and MINI gone, the local backend's connection
  queue and SNS/STS/CLS handling in `uch11-local.c` are unreachable; remove
  them.

### Profile extractors

- [Low] tools/lib/lm/source_archive.rb: `fetch` decompresses the archive up
  to the member on every call; read the members once per run.
- [Low] tools/lib/lm/lisp_reader.rb: `#o`/`#x`/`#b` before a non-integer
  form is refused although the release reader accepts it, and `1_3..` reads
  as a symbol rather than a number.
- [Low] tools/lib/lm/lisp_reader.rb: the Lisp Machine graphic characters
  (bytes 0x1a-0x1d) used by some cold-load and io files are refused; the
  microcode sources (`Mode:Midas`, no Base attribute) need an explicit base.

## Security residuals

- [Medium] reference: plan S0.2's "boot reproduced on a second checkout"
  needs the usim fork to be reachable from another machine; it has no
  public URL yet (`reference/usim.pin`).

## Planned features
