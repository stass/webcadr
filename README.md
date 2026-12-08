# webcadr

webcadr runs the MIT CADR Lisp Machine in a web browser.

SEE IT LIVE [HERE](https://stass.github.io/webcadr/).

The CADR was the Lisp Machine built at the MIT AI Lab in the late 1970s
and 1980s: a microprogrammed computer whose whole operating system, editor
(Zmacs), window system and network software were written in Lisp. webcadr
runs the System 100 release unmodified: the original boot PROM, the
original microcode and the original disk.

## How it works

- **A CADR emulator.** webcadr emulates the CADR processor one
  microinstruction at a time, along with its memory, disk, display,
  keyboard, mouse and Chaosnet interface. It is written in portable C and
  compiled to WebAssembly. Faster execution tiers must leave exactly the
  state the emulator would.
- **Checked against a reference.** Every change runs in lockstep against
  `usim`, an established CADR simulator, and both machines must reach
  bit-identical states.
- **A built-in file server.** A small Chaosnet peer answers the guest's
  time and file requests, as MIT's file servers once did. It serves the
  System 100 source tree, so the machine can load the software that is not
  in its saved world, such as the local file system. In the browser you
  will move files in and out of the Lisp Machine with uploads and
  downloads.

## Status

Work in progress. The native build boots System 100 to the Lisp Listener
and agrees with the reference through scripted sessions. Those sessions
cover errors, garbage collection, windows and the mouse, and loading and
formatting the local file system over the network. The browser page is not
built yet. See [plan.md](plan.md) for the stages and [TODO.md](TODO.md) for
open work.

[docs/things-to-try.md](docs/things-to-try.md) is a tour of the machine for
someone new to Lisp Machines: what to type at the Listener, the editor, the
window system and the demos.

## Building

```sh
brew install llvm lld wasm-tools node ruby
make            # the native lm tool and the WebAssembly core
make check      # the test suite
```

[docs/build.md](docs/build.md) lists every target. The System 100 release
is not in this repository. `tools/fetch` downloads it and verifies it
against pinned digests. [design.md](design.md) describes the architecture.

## The lm tool

`lm` is the native command line tool: it inspects the release disk's label,
bands and compiled functions, runs the machine headless, and checks and
compares saved state images. [docs/lm.md](docs/lm.md) lists every command
with its options and examples.

## License

webcadr's own code is MIT-licensed. The System 100 software it runs is
AGPLv3-or-later and is distributed separately, with its notices and
source.
