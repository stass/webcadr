# Build and test

One Makefile builds and checks everything (design.md section 12). It needs
GNU make 3.81 or later (the version macOS ships), Clang, Ruby 3.2 or later,
Node 24 or later, LLVM and LLD for the Wasm32 core (Homebrew's on macOS,
the distribution's on Linux), `wasm-tools`,
and TypeScript and esbuild for the page (`web/`). There is no configure
step and no third-party library.

The native `lm` alone needs only make, a C compiler (Clang or GCC) and
an `ar`, on macOS or Linux (glibc or musl); `check-unit` adds Ruby and
`wasm-tools`. On Linux the system `ar` archives the core and nothing
comes from Homebrew; on macOS the archiver is Homebrew's `llvm-ar`
(`brew install llvm`), because Apple's `ar` lacks the `D` flag. `lm` uses no library beyond libc, so it also links
statically:

```sh
apt-get install clang make ruby          # Debian or Ubuntu; gcc works too
make build/native/lm                     # CC=gcc for GCC
make check-unit                          # with wasm-tools on the PATH

apk add build-base clang                 # Alpine
make build/native/lm LDFLAGS=-static     # a static musl lm
```

```sh
brew install llvm lld wasm-tools node ruby typescript esbuild   # macOS development tools
make            # native lm and unit tests, and the Wasm32 core
make check      # the full gate: every check below except check-repro
make check-dev  # the same without the sanitizer variant
make check-repro
```

## Targets

| Target | What it does |
|---|---|
| `all` (default) | `native` and `wasm` |
| `native` | `lm` and the unit-test runner for the current `VARIANT` |
| `wasm` | the freestanding Wasm32 core, `build/wasm/lm-core.wasm` |
| `check` | `check-dev` and `check-asan` |
| `web` | the page and the machine's worker in `build/web`: `index.html`, `ucode-labels-323.txt` (the Inside view's microcode routine names, page material copied from `profiles/100/ucode-labels.txt`; docs/inside-view.md 7.2), `licenses.html` (the licences page, its asset list drawn by `licenses.js` from the manifest), `style.css` (the page's look), `main.js`, `worker.js`, `licenses.js` (each entry type-checked by `tsc` under its own `web/tsconfig*.json`, then bundled by esbuild into `build/web-stage`; the page's and the worker's with a metafile beside them), and a copy of the core `lm-core.wasm`, every code file but the two pages written by `tools/name-web-code` under a content-hashed name (`main.0123456789abcdef.js`; see Publishing the page), and under `assets/` the boot PROM and the AGPL's text (`tests/fixtures`) |
| `web-release` | `web-t1`, then for every world the page offers (`RELEASE_WORLDS`: 100 and 304, docs/worlds.md 3.6) that world's `web-checkpoint` and `web-release-files` with `WORLD` set to it, so the published tree serves every world's disk, checkpoint, pack, source archive and function-name table, which the page fetches only when the world starts. `web-release-files` is `web` and one world's release files beside it, for System 100 the release disk `assets/disk-sys-100-0.img.gz` and the release source archive `assets/sys-100-0.tar.gz` (every asset's corresponding source; design.md 15), copied unchanged from `LM_SOURCES` (default `var/sources`), then checked, with the checkpoint and T1's module if built, against the manifest by the release-build test of `tests/web/assets.test.mjs`; refused when `LM_SOURCES` lacks either or a copy differs. Beside the page it writes the Inside view's function-name table `function-names-sys-100-0.json` (page material, not a manifest asset; docs/inside-view.md 3.4), walked from the release disk's band by `tools/gen-function-names` in a few seconds, which the release-build test of `tests/web/function-names.test.mjs` checks and walks again to require the same bytes. This is the tree that is published; `web`'s lacks the source archive and is for development only |
| `web-checkpoint` | the Listener checkpoint, `assets/listener-sys-100-0.state` (design.md 11.2, decision O8): `tools/build-listener-checkpoint` decompresses the release disk from `LM_SOURCES` and has `lm boot` run it twice in parallel, deterministic and with no peer, replaying `tests/fixtures/100/listener-checkpoint.events` (the date, `(si:setup-cpt)` and Return as the reference recorded them, then `(progn (send terminal-io ':clear-screen) (print-herald) (values))` and Return) to the pinned boundary 225,000,000; the two images and screens must be byte-identical and match `web/listener-checkpoint.json` (the image's size and SHA-256, and the SHA-256 of the screen, which shows Lisp Listener 1 at top level, black on white, only the boot banner). About 9 minutes. `lm` is a prerequisite, so any change to `lm` rebuilds the checkpoint and checks it against the pin. `WORLD=304` builds System 304's, `assets/listener-sys-304-0.state`, from `tests/fixtures/304/listener-checkpoint.events` (the date `2026-12-08 12:00` and Return, `y`, then the same clearing form) to boundary 100,000,000, against `web/listener-checkpoint-304.json`, in about 4 minutes; its screen shows `Lisp Listener 1` holding the banner alone, black on white. The pin's event log and boundary must be the world record's checkpoint (`tools/gen-asset-manifest`) |
| `pin-web-checkpoint` | as `web-checkpoint`, then writes the built image's size and digests into `web/listener-checkpoint.json` (`make generate` then carries them into the manifest). For an engine change that changes the checkpoint, after a person has looked at the screen the build leaves in `BUILD/listener-checkpoint` (`tools/pbm2png`); with `WORLD=304`, into `web/listener-checkpoint-304.json` |
| `check-dev` | `check-ascii`, `check-generated`, `check-tools`, `check-native`, `check-wasm`, `check-web` |
| `check-native`, `check-asan` | `check-unit` in the `native` or `asan` variant (a sub-make) |
| `check-unit` | builds and runs the unit tests in the current `VARIANT`, then runs `lm --version` and the host-side tests of `lm label`, `lm disasm`, `lm band` and `lm census` (`tests/integration/test_lm_label.rb`, `test_lm_band.rb`, `test_lm_disasm.rb`, `test_lm_census.rb`), `lm dev micro-record` and `lm dev micro-compare` on the PROM fixture (`test_lm_micro.rb`), `lm dev ucensus` on the PROM and `MCR1` fixtures (`test_lm_ucensus.rb`), `lm peer --chudp` answering a TIME RFC datagram on 127.0.0.1 and refusing bad options (`test_lm_peer.rb`), `lm dev compile`'s control-store form (`test_lm_compile.rb`, which runs `WASM_TOOLS`), and, when `LM_REF` holds a reference build, the micro lockstep of the PROM's first 20,000 steps (`test_micro_lockstep.rb`) |
| `check-wasm` | validates the Wasm core against exactly the pinned feature set, compares its imports with `src/host/wasm-imports.txt`, and runs `tests/wasm/selftest.mjs` under Node: the self-test, the version line, `lm_create`'s refusals, T1's block region in the exported table, and T1's module for a control store whose every word is declined, emitted by `lm dev compile` and instantiated against the core ([T1 below](#t1-the-module-build)) |
| `check-web` | `node --test` over every `tests/web/*.test.mjs` (files named, not the directory, which Node 24 does not take): the assets (`tests/web/assets.test.mjs`: the manifest regenerated twice from `sources.lock` and equal to the committed one, a wrong digest, a short or long body and a failed fetch refused with nothing cached, a cached copy used with the network gone, a damaged one deleted and fetched again, the release disk's bounded decompression, a user disk's separate overlay, the built page's PROM and licence text against the manifest, the source archive's pin and every asset's source link pointing at its served copy, and, with `LM_SOURCES` holding the release disk, a power-on from the real assets and again offline; with `LM_SOURCES` holding the release disk and the source archive, `check-web` runs `web-release-files` first (never the checkpoint's build) and checks that its tree serves the disk, the Listener checkpoint if built, and, at every asset's source link, the archive under the manifest's size and digest), the worker's run loop (`web/machine.ts`) over a scripted core and a manual clock (slices bounded by time, the host's time and the input before each `lm_run` (the leading motion, then at most one key or switch change, switch changes two frames of guest time apart), a click through the run loop on the real core from the Listener checkpoint (`tests/web/click-core.test.mjs`), the queue's order and bound, stop reports, frames of changed rows and their one frame of credit, the idle policy and its default, a hold that runs no slice until released), the session's hold (`tests/web/autosuspend.test.mjs`: the defaults per device, the checkpoint on hiding and the hold the switch adds, Pause and Continue, Pause joining a save under way, refused saves retried while hidden, failed saves turning saving on hiding off for the page load with one notice each, a late answer for an ended machine dropped, and the question on closing), the who-line's speed against a CADR (`tests/web/speed.test.mjs`: a steady rate's ratio to 5.56 M microinstructions a second, a spike smoothed by the window, no figure before the window spans enough time or after a reset; and on the page, the figure and its title while running and none while paused), the worker's message checks (`web/protocol.ts`), the persistent overlay over an in-memory storage that crashes at every step of a session in three modes, exhausts its quota and fails a write (`tests/web/block-store.test.mjs`, `tests/web/memory-storage.mjs`), host checkpoints over the same storage and a scripted machine (`tests/web/checkpoint.test.mjs`: the slots after a crash at every step, a torn or foreign slot refused, a checkpoint paired with the pass that saves its disk, a failed pass or save answered with the machine running and told apart as the storage's or the core's, a periodic one reported, one taken once a written disk has stayed still for `QUIET_MS` and none while it keeps changing or again at a generation already asked for, a failed one reported and not retried until the disk changes, none by itself once the saved disk has stopped, a session save holding the run loop and releasing it when not stored, the start point chosen, and kill-and-reload resuming or, once the disk has moved past the checkpoint, cold booting), the storage claim under a Web Lock and the persistence request (`tests/web/storage.test.mjs`), the display's row diff, credit, page-side screen, frame check and screen scale (`tests/web/display.test.mjs`), with `LM_REF` holding the release disk, the interactive exports, the run loop and an overlay saved from the core's writes on the real core (`tests/web/core.test.mjs`, skipped otherwise), and state images on the real core (`tests/web/checkpoint-core.test.mjs`: an image saved, loaded into a fresh core and run on alike, and, with `LM` naming an `lm` binary, equal to `lm boot`'s from the same image; an overlay's image refused at another generation or overlay, changing nothing; with the Listener checkpoint built, its pinned screen and kill-and-reload over the saved disk), and the page's input (`tests/web/input.test.mjs`: every recorded keyboard word against the reference's recording, the Command case, the mouse, and a session typed and clicked through a fake DOM with nothing held after focus loss), the page's failure surface and test hook (`tests/web/page-surface.test.mjs`: every failure path the page has, each with its message, the first failure kept, a frame acknowledged only once painted, an asset failure's stop report, the hook's digests (the screen's and a band of its rows'), held input and injected events, `web/index.html`'s early handler run over a fake document, the worker's unhandled-rejection report, the saved disk's page side: the storage line and the persistence request, export, the hidden message, the session's saves and each answer, Pause enabled only while the session can be saved and Continue while paused, a held machine's run light and status line, motion dropped and a key continuing while held, the page's own typing not counting as the user's, the Pause button and the question on closing, and malformed started, storage, disk-image and suspended messages; the page's starts: the release disk at once when the page is wired, Reset and Cold boot each asked first and each in a new worker with the old one terminated (Reset discarding the saved session, Cold boot from power-on), Boot image with a picked disk and a missing pick as a notice, and a restart while a picked disk is read; and `web/main.ts` loaded over fake globals: the hook only with `?test-hook`, the page starting the release disk by itself, the export, Reset and Cold boot buttons and the hidden page wired, a page with no 2D canvas failing visibly), the bundles' metafiles and text, which show that the page's bundle neither includes the core binding or the run loop nor names a WebAssembly API or core export |
| `serve-web` | `web-release`, then serves `build/web` on `127.0.0.1:WEB_PORT` (8000) with the browser harness's static server (`tests/browser/static-server.mjs`, which serves the single Range requests the lazy pack needs), for a manual smoke test |
| `check-ascii` | `tools/check-ascii`: every file git tracks or would track, except Markdown, is ASCII |
| `check-generated` | regenerates each committed generated file under `build/gen` and fails if the committed copy differs |
| `check-tools` | the Ruby tool tests, `tests/tools/test_*.rb` |
| `check-repro` | two clean builds of `all` in `build/repro/a` and `build/repro/b`, each `lm` then compiling `mcr1.imem`; their outputs must be byte-identical. Slow; not part of `check` |
| `t1-module` | T1's module, `build/t1/lm-t1.wasm` ([below](#t1-the-module-build)); needs the release disk in `LM_SOURCES`. Not part of `check` |
| `web-t1` | `t1-module`, checked against its pin `web/t1-module.json` (`tools/check-t1-pin`), then copied to `build/web/assets/lm-t1.wasm`, the page's compiled microload (design.md 9.3, decision O4), with the set of words it compiles beside the page, `build/web/ucode-compiled-323.bin` (page material, `tools/gen-t1-words`; docs/inside-view.md 7.2) |
| `pin-t1-module` | rewrites `web/t1-module.json` from the module `lm dev compile` emits for `mcr1.imem`, the same bytes as `t1-module`'s, so it needs no disk; run after an emitter change that changes the module, then `make generate` |
| `check-release-disk` | runs `lm label`, `lm band`, `lm census` and `lm disasm --band` on the unpacked release disk (`RELEASE_DISK`) and checks the facts in `profiles/100/evidence/E11.md` and `S1.8.md` (`tests/integration/test_release_label.rb`, `test_release_band.rb`, `test_release_census.rb`); prints a message and passes when the image is absent. Not part of `check` |
| `check-seeded` | the seeded failures of the state image readers (`docs/state-contract.md` 7, Reader rules): builds the C reader with `LM_STATE_SEEDED` (`tests/seeded/state_image_seeded.c`) and, for each reader rule, leaves out that rule's check in it and in the Ruby validator (`tests/seeded/state_image_seeded.rb`) and requires the rule's sample test to fail; names every rule whose seed was not caught; and the cut-at-every-step harness (`docs/state-contract.md` 7, Resume after any step) built with a writer that leaves MD out (`tests/seeded/cut_seeded.c`), which must find the difference within the first 100 steps after power-on. Not part of `check` |
| `check-microload-fixtures` | rebuilds the PROM and `MCR1` fixtures of `tests/fixtures/100/microload` from the pinned release artifacts in `LM_SOURCES` (`tools/extract-microload --check`) and fails unless the files and their `profiles/100/sources.lock` entries are byte-identical; prints a message and passes when the artifacts are absent. Not part of `check` |
| `check-profile-tables` | extracts every profile table from the pinned source archive in `LM_SOURCES` (`profiles/100/extract --check`) and fails unless each committed table (`T.dl`, or `T.json` for a table still in JSON) is byte-identical to what the extractor writes; prints a message and passes when the archive is absent. Not part of `check` |
| `pack` | builds `WORLD`'s release pack the Chaosnet peer serves ([chaosnet-peer.md](chaosnet-peer.md) 6.2) from the world's pinned source archive in `LM_SOURCES` (`tools/build-pack`, by the world record `profiles/WORLD/world.json`) into `build/pack/sys-WORLD-0.lmpk`, with its character census in `build/pack/census.txt` (`census-WORLD.txt` for another world than System 100), and prints the dropped members and the census summary; prints a message and passes when the archive is absent. For a world whose lock pins its archive as built (System 304), `pack` first builds an absent archive from the clones in `LM_SOURCES` (`make source-archive`, `tools/build-source-archive`). The pack is a build product, never committed. Not part of `check` |
| `check-pack` | runs `pack`, builds the pack a second time and fails unless the two are byte-identical, then opens it with the C reader (`LM_PACK=... lm-tests pack_release_opens`); for System 100 it compares its `file/` entries with the archive (`tests/integration/test_release_pack.rb`), and for a world with a built archive it first builds the archive again from the clones, which fails unless it has the lock's digest. Prints a message and passes when the archive is absent. Not part of `check` |
| `pin-web-pack` | builds `WORLD`'s pack and writes its pin, `web/release-pack.json` (`web/release-pack-WORLD.json` for another world), which `make generate` carries into the manifest |
| `check-world` | the world gate ([worlds](worlds.md) section 6; `tests/integration/test_world.rb`): checks that `WORLD`'s disk in `LM_SOURCES` holds the `MCR1` the microload fixtures were cut from, then has `lm boot` cold-boot it with the Chaosnet peer, a start time, the world's pack (`make pack`), one upload and a download directory, and types a session that writes `(login 'lispm)` and a `probef` of one file under each root of the world's tree to `/download/`, then copies the upload there. It fails unless the peer's first packets are the guest's RFC to `TIME` and the answer, the trace holds the `LOGIN` and an `OPEN` of each probed path, the written values are `T` and no `NIL`, and the copy has the upload's bytes. About 5 minutes for System 304, 10 for System 100. Skips without the disk or the pack. Not part of `check` |
| `check-micro-lockstep` | gate G1p: `tools/micro-lockstep` records the PROM's whole run from power-on on T0 and on the reference build in `LM_REF`, and fails unless the micro records are the same (`docs/micro-record.md` 5, `docs/lockstep.md` 5); the run directory is made under `LM_REF`. Prints a message and passes when `LM_REF` holds no build. Not part of `check` |
| `check-boot-screen` | the cold boot's screen: the reference build in `LM_REF` runs to boundary 150,000,000 (`stop_at`, or `LM_BOOT_SCREEN_BOUNDARY`) and writes `usim.pbm`, `lm boot --boundaries` runs T0 to the same boundary with `--screen`, and the two files must be byte-identical (`tests/integration/test_boot_screen.rb`); the runs are made under `LM_REF`. Skips when `LM_REF` holds no build. Not part of `check` |
| `check-replay-screen` | a typed session: the reference build in `LM_REF` replays a script that types a date at the cold boot's prompt and `(expt 2 10)` at the Listener, records its keys to `events.log` and stops at boundary 250,000,000; `lm boot --events events.log` runs T0 to the same boundary, every logged key must be delivered and the screens must be byte-identical, and the reference's screen without the form's keys must differ (`tests/integration/test_replay_screen.rb`); the runs are made under `LM_REF`. Skips when `LM_REF` holds no build. Not part of `check` |
| `check-time-replay` | a logged TIME answer: the reference build in `LM_REF` cold-boots with `start_time = 2026-12-03 00:00:00`, records the TIME answer it delivers as a `chaos` line in `events.log` and stops at boundary 200,000,000 at the Listener; `lm boot --events events.log` runs T0 to the same boundary, the packet must be delivered and the screens must be byte-identical, and T0 without the log must stop on another screen (`tests/integration/test_time_replay.rb`); the runs are made under `LM_REF`. Skips when `LM_REF` holds no build. Not part of `check` |
| `check-g2` | gate G2's whole images: the reference build in `LM_REF` replays the same typed session once per checkpoint (boundaries 1, 160,010,000, 160,060,000 and 250,000,000), in parallel, each run exporting a version 3 state image there (`export_at`, `stop_at`); the last run's `events.log` must equal `tests/fixtures/100/typed-session.events`, which `check-g2w` replays, and `lm dev boot --events` replays it on T0 once, saving an image at each earlier checkpoint (`--save-state-at B:OUT`) and at the last (`--save-state`), and each pair must be byte-identical, a differing pair reported with `lm state-diff` (`tests/integration/test_g2_images.rb`); the runs are made under `LM_REF`. Skips when `LM_REF` holds no build. Not part of `check` |
| `check-s4-errors` | package S4.1, the error-handler session: the reference build in `LM_REF` replays a script (`tests/integration/test_s4_errors.rb`) that types three erring forms at the Listener and handles each in the debugger, once per checkpoint, in parallel, exporting a state image at each; the last run's `events.log` must equal `tests/fixtures/100/error-session.events`, `lm dev boot --events` replays it on T0 once, and at each checkpoint the images must be byte-identical (reported with `lm state-diff`) and at the last the screens too; the runs are made under `LM_REF`. Skips when `LM_REF` holds no build. Not part of `check` |
| `check-s4-gc` | package S4.3, the collector session: as `check-s4-errors`, with a script (`tests/integration/test_s4_gc.rb`) that turns the incremental collector on at the Listener (it flips at once), runs an allocating loop, forces a second flip with `(si:gc-flip-now)` and allocates again; the last run's `events.log` must equal `tests/fixtures/100/gc-session.events`, and the images must be byte-identical at four checkpoints and the screens at the last. Skips when `LM_REF` holds no build. Not part of `check` |
| `check-s4-windows` | package S4.2, the window-system session: as `check-s4-errors`, with a script (`tests/integration/test_s4_windows.rb`) that selects the editor with System E, types a definition and evaluates it there (Control-Shift-E), selects Peek with System P, dismisses its help with a space and shows its process display with p, and returns to Lisp Listener 1 with System L to call the definition; the last run's `events.log` must equal `tests/fixtures/100/windows-session.events`, and the images must be byte-identical at four checkpoints and the screens at the last. Skips when `LM_REF` holds no build. Not part of `check` |
| `check-s4-peer` | package S4.4's session with the Chaosnet peer ([chaosnet-peer](chaosnet-peer.md) section 11): `lm boot` cold-boots T0 from `RELEASE_DISK` with the peer attached (`--peer-pack`, the pack `make pack` builds; `--start-time 2026-12-03 00:00:00`), types the script of `tests/integration/test_s4_peer.rb` (its keys from `tests/fixtures/100/cadet-keys.events`, the reference's recording of each character) to load `LOCAL-FILE` from the peer and format `FILE`, records every input it delivers (`--record`) and saves the disk (`--save-disk`); the first recorded packet must be the TIME answer, the saved label must give `FILE` the comment `LM File System` and its first block must not be zero, and a second run replaying the record without the peer must give the same screen, state image and digest. Skips without `RELEASE_DISK` or the source archive in `LM_SOURCES`. Not part of `check` |
| `check-s4-peer-files` | package P10's upload and download session ([chaosnet-peer](chaosnet-peer.md) sections 5.6, 6.3, 6.4 and 12): `lm boot` cold-boots T0 from `RELEASE_DISK` with the peer attached (`--peer-pack`, `--start-time 2026-12-03 00:00:00`), two uploads (`--upload`), a download directory (`--download-dir`) and the download file limit lowered to 1000 bytes (`--download-limit`); the script of `tests/integration/test_s4_peer_files.rb` copies a text holding tabs and form feeds from `/upload/` to `/download/` with `COPY-FILE` and `:CHARACTERS T`, logging in at the prompt the copy raises, and then a text longer than the limit; the download directory must hold the first file with exactly the uploaded bytes and nothing else, the peer's trace must show the first copy's `OPEN`, the `UKC` to its `CHANGE-PROPERTIES` and its `CLOSE`, and the second copy's failed write, and a second run replaying the record without the peer must give the same screen, state image and digest. Skips without `RELEASE_DISK` or the source archive in `LM_SOURCES`. Not part of `check` |
| `check-s4-peer-lockstep` | package S4.4's session in lockstep ([chaosnet-peer](chaosnet-peer.md) sections 8 and 11) with E11 part 3 in it: `lm peer --chudp` serves the pack `make pack` builds (`--start-time 2026-12-03 00:00:00`, on a free port on 127.0.0.1, for usim on another) and the reference in `LM_REF`, with its `udp` backend, replays the S4.4 script's keys and then types forms that write a file in `FILE`, read it back and write the text read, reversed, to a second file, recording keys and packets (`tests/integration/test_s4_peer_lockstep.rb`); the recording's first packet must be the TIME answer, the peer must have opened the four QFASL files of `LOCAL-FILE`, and the reference's disk must give `FILE` the comment `LM File System` and hold the written text and the reversed readback; then the recording, replayed in the reference with no backend once per checkpoint and on T0 by `lm dev boot`, must record itself again and give byte-identical state images at boundaries 250,000,000, 335,000,000 and 420,000,000 and the same last screen. The recording is made anew each run and never committed. Skips without `LM_REF` or the source archive in `LM_SOURCES`. Not part of `check` |
| `check-s4-pointer` | package S4.2, the pointer session: as `check-s4-errors`, with a script (`tests/integration/test_s4_pointer.rb`) that runs `(si:setup-cpt)` at the Listener, moves the cursor with `mouse` lines to (0, 0) and then to (480, 432), and double-clicks the right button, which brings up the System menu; the last run's `events.log` must equal `tests/fixtures/100/pointer-session.events`, and the images must be byte-identical at three checkpoints and the screens, with the menu, at the last. Skips when `LM_REF` holds no build. Not part of `check` |
| `check-mouse-lockstep` | mouse events in lockstep: as `check-s4-errors`, with a script (`tests/integration/test_mouse_lockstep.rb`) that sends four `mouse` lines at the idle Listener (both counters wrapped below 0, the head switch pressed and released); the last run's `events.log` must equal `tests/fixtures/100/mouse-session.events`, and the images must be byte-identical at one checkpoint after the mouse lines, the I/O board's counters, switches and CSR included. The screens are not compared. Skips when `LM_REF` holds no build. Not part of `check` |
| `check-g2w` | gate G2w: `tools/wasm-boot.mjs` runs the Wasm core under Node and `lm dev boot` runs T0 natively, in parallel, both replaying the typed session's recorded keys (`tests/fixtures/100/typed-session.events`) on the release disk in `LM_REF` to boundary 2,000,000, with the session's first eight keys moved to fall due from boundary 1,000,000 so that keys are delivered, saving a state image at boundary 1 and at the stop and dumping the screen; the images, the screens, the printed counts and the record digests each run prints at every checkpoint and at the stop (folded over every boundary from power-on, `docs/reference.md`, State and digest) must be byte-identical, a differing pair of images reported with `lm state-diff` (`tests/integration/test_g2w_images.rb`). `LM_G2W_FULL=1` takes `check-g2`'s four checkpoints to boundary 250,000,000 instead (about 10 minutes native and 12 under Node). A second test resumes the Wasm run from its image after the log's first keys with `--load-state` and requires the uncut run's counts, a digest of the boundaries after the load, and the uncut run's final image. The runs are made under `LM_REF`. Skips when `LM_REF` holds no release disk or `NODE` is missing. Not part of `check` |
| `check-t1` | T1 on the Wasm core (`tests/wasm/t1.mjs`, plan.md S6.5): four instances boot the release disk in `LM_REF` from the PROM in deterministic time to step 20,000,000: one offered no module, one offered the module `make t1-module` built, one offered it with a byte of its key's control-store digest changed and one with a byte of its ABI version changed, which the loader refuses before it writes a slot; a second module offered to the first is refused at the claim with the block region unchanged. All four must agree at ten checkpoints on the step count, stop, record digest and state digest (`lm_t1_state_digest`), the mismatched ones retiring no step in a block; then the module takes 40 single blocks (`lm_t1_retire`) with T0 run to the same step count and the state digests equal at each. Prints the steps retired in blocks. Skips without the module or the disk. Not part of `check` |
| `check-web-screen` | the browser display, pixel-exact (plan.md S5.2): `tools/wasm-boot.mjs --rows-screen` runs the Wasm core under Node replaying `tests/fixtures/100/typed-session.events` on the release disk in `LM_REF` to boundary 2,000,000 in the run loop's 50,000-step chunks; after each chunk the worker's display (`web/display.ts`) posts the changed rows with one frame of credit (the page acknowledging every other chunk), and the page's screen (`web/screen.ts`) checks and applies each frame received through a structured clone. The page's pixels, written as a PBM, must equal `lm boot --screen` at the same boundary byte for byte, and the two runs' counts must agree (`tests/integration/test_web_screen.rb`, about 10 s). Skips when `LM_REF` holds no release disk or `NODE` is missing. Not part of `check` |
| `check-web-browser` | the browser tests (plan.md S5.7b; `tests/browser/`): `web`, and `web-t1` and `web-release-files` when `LM_SOURCES` holds the release files, so the suite runs with T1's module in force, then `node --test` over the page in `build/web` served from 127.0.0.1 by the test's own static server and driven headless through its test hook by Playwright (`web/package.json`), in each browser of `BROWSERS` (default `chromium,firefox,webkit`). Every HTTP request to another origin and every WebSocket the page's frames open is aborted and fails the test, service workers are blocked, the browser's proxy is a port on 127.0.0.1 that closes every connection, and Chromium resolves no host name but 127.0.0.1's. A worker's connection to another port of 127.0.0.1 and UDP (WebRTC) are not confined; the page opens neither (`tests/browser/harness.mjs`). The page starts the machine by itself as it loads, after the harness's init scripts (a test's settings), so a test waits for it to run (`whenRunning`) rather than starting it; each test's clean profile has nothing saved, so the start is from the shipped Listener checkpoint, and a test comparing screens waits for the checkpoint's screen before its first key. `tests/browser/g3.test.mjs` plays G3's workload subset from the shipped Listener checkpoint (a Shift released by focus loss, letters, a space and digits typed and rubbed out with the browser's own key events, so the page's key map is checked end to end; a form at the Listener; a function defined, compiled and called; an error, the debugger entered and aborted; Zmacs and the Listener selected with System E and System L) and after each step requires the screen above the who-line, whose clock follows the host, to equal what `lm boot` shows after the same key words from the same checkpoint, run once as a chain of runs that each load the state the one before saved (about 1 minute). `tests/browser/display.test.mjs` requires the shown canvas, under Smooth (each screen pixel a 2 by 2 block at the harness's viewport) and then Sharp chosen in the Settings panel (one canvas pixel, pixelated, the choice in local storage), to hold one even block a screen pixel whose colours are the page's screen. `tests/browser/checkpoint.test.mjs` requires the shipped checkpoint's first frame to be black on white and a double right click, with nothing typed, to bring up the System menu (many bands of the screen above the who-line change); `tests/browser/pause.test.mjs` types a key into the screen, pauses the machine with the Pause button, requires it to run no steps while paused, and reloads the page with no question, which resumes the paused session. `tests/browser/input.test.mjs` clicks the screen and types with the browser's own trusted events (a button held and released) and checks that a held Shift, letter and button are released when the screen loses focus. `tests/browser/touch.test.mjs` runs Chromium emulating an iPhone (390x844, touch): a tap on a keycap latches it and a second lets it go, a tap on the screen focuses the text sink, `(+ 1 2)` and a line break typed as a soft keyboard's input events reach the guest, whose screen above the who-line must come to equal a desktop page's that was sent the same click and key words through the hook, and the screen, command bar and Keys pop-up must fit the phone's width (`SCREENSHOTS=dir` saves the phone's page as `ios-*.png`). `tests/browser/layout.test.mjs` lays the page out, without waiting for the machine to run, at a phone held upright (390x844) and sideways (844x390 and 667x375, where the command bar scrolls sideways), a tablet (768x1024), all with touch, and a desktop window (1280x900): the page must not scroll sideways or be taller than the window, the screen must lie within the width at its aspect, the commands must not overlap and each must be reachable in the bar, on a touch device stand at least 40px tall, and the Help and Demos panels and the Keys pop-up must fit the window (`SCREENSHOTS=dir` saves each as `layout-*.png`). `tests/browser/full-screen.test.mjs` enters full screen on a 1920x1080 window through the command bar's Full screen, or, where the headless browser refuses it, stands in for the browser (`document.fullscreenElement` and the `fullscreenchange` event), and says which ran: the bar, the who-line, the key clusters and the rail must be hidden, the screen as tall as the window and centred with the focus on it, a pointer on it must land on the guest pixel under it, and leaving must restore the screen's box and the rail exactly; Esc's exit is the browser's own and is not tested (`SCREENSHOTS=dir` saves `fullscreen-1920x1080.png`). A page cannot be hidden under a runner, so the hidden page's path is tested under Node by `check-web` (`main.ts` sending the hidden message on `visibilitychange` and `pagehide`, the page passing it on only while the machine runs, held input released; the write-behind's pass and the checkpointer's are tested on their own, not the worker's `hidden` case that starts them). Each test skips, saying what is missing, without `web/node_modules` (`npm ci --prefix web`), the browser in Playwright's cache (`PLAYWRIGHT_BROWSERS_PATH`; `npx --prefix web playwright-core install chromium firefox webkit`), the release disk and Listener checkpoint in `build/web` (`make web-release`) or `lm`. Chromium is Playwright's full Chromium in its headless mode: the default headless shell never runs a `requestAnimationFrame` callback on macOS 26, so the page would paint nothing. Not part of `check` |
| `measure-boot` | plan S6.1: `tools/measure-boot` times engine 11.5's boot workload (the cold boot from power-on to boundary 200,000,000, `start_time` 2026-12-03 00:00:00) on the reference build in `LM_REF`, on T0 native (`lm boot`) and on T0 in Wasm under Node (`tools/wasm-boot.mjs`), three interleaved rounds by default. The reference records the TIME answer in `events.log` and T0 replays it, and all runs must count the same steps. Before each run it waits up to `--max-wait` seconds for a quiet machine (1-minute load below `--quiet-load`, no other process above half a core) and marks a run started without one, or ended beside a busy process, as contaminated. It then runs `lm dev boot --measure` from power-on to each `--cuts` boundary in parallel and differences their `h13` records into the H13 profile by phase. Writes `machine.txt`, `runs.tsv`, `windows.tsv`, `summary.md` and `profile/` to `LM_MEASURE_OUT`, a new directory outside the repository; `MEASURE_BOOT_FLAGS` passes options (`--rounds N`, `--cuts B,...`, `--quiet-load L`, `--max-wait S`, `--no-profile`). Skips when either variable is unset. Not part of `check` |
| `fuzz` | builds the libFuzzer targets under `build/fuzz/` (see [Fuzzing](#fuzzing)); does not run them |
| `generate` | rewrites the committed generated files from their inputs |
| `clean` | removes `build/` |

Run a subset of unit tests by name with
`build/native/lm-tests TEST...`; with no arguments it runs them all. Run
it with `LM_STATE_IMAGE_SEEDS` naming a directory of
state-image seeds (`tests/fuzz/state-image-seeds DIR`); `make check-unit`
does both.

Do not combine a build target (`all`, `native`) with `check`,
`check-native` or `check-asan` in one parallel make: the checks build
through a sub-make, which would write the same build directory
concurrently. `make -j check` alone is safe.

GNU make 3.81 compares file times in whole seconds. A source added,
edited or deleted within the same second as the build that last used it
can be missed; a script that edits and rebuilds in quick succession runs
`make clean` first, or uses GNU make 4, which compares sub-second times.

## Variables

| Variable | Default | Meaning |
|---|---|---|
| `VARIANT` | `native` | `native` (`-O2`) or `asan` (`-O1 -g`, AddressSanitizer and UndefinedBehaviorSanitizer, no recovery) |
| `BUILD` | `build` | output root; must not be empty |
| `CC` | `clang` | native compiler; Clang or GCC |
| `CFLAGS`, `LDFLAGS` | empty | appended to the native compile and link flags |
| `HOMEBREW_PREFIX` | `brew --prefix`, or empty without Homebrew | where the Homebrew defaults below are found |
| `AR` | `ar`; on macOS `$(HOMEBREW_PREFIX)/opt/llvm/bin/llvm-ar`, or `llvm-ar` on the PATH without Homebrew's LLVM | archiver for the core library; must accept `D` (deterministic mode). Apple's `ar` builds `lm` but fails `check-repro` |
| `WASM_CC` | `$(HOMEBREW_PREFIX)/opt/llvm/bin/clang`, or `clang` on the PATH without Homebrew's LLVM | Clang with the wasm32 target |
| `WASM_LD` | `$(HOMEBREW_PREFIX)/opt/lld/bin/wasm-ld`, or `wasm-ld` on the PATH without Homebrew's LLD | Wasm linker |
| `WASM_TOOLS` | `wasm-tools` | module validator and printer |
| `WASM_FEATURES` | see below | the Wasm instruction set the core is compiled for |
| `WASM_VALIDATE_FEATURES` | see below | the same set in `wasm-tools --features` form; changes with `WASM_FEATURES` |
| `FUZZ_CC` | `$(WASM_CC)` | Clang with libFuzzer (Homebrew LLVM; Apple clang has none) |
| `RELEASE_DISK` | `var/ref/disk-sys-100-0.img` | the unpacked release disk `check-release-disk` reads |
| `WORLD` | `100` | the world (a directory of `profiles/` with a world record) whose release files `pack`, `check-pack`, `pin-web-pack`, `web-checkpoint`, `pin-web-checkpoint`, `web-release-files` and `check-world` build and check; its files are named after its release, `sys-WORLD-0`, and its pins carry `-WORLD` unless it is System 100 |
| `LM_SOURCES` | `var/sources` | the directory `tools/fetch` fills with every world's pinned release artifacts and check-in clones (see [Release sources](#release-sources)), which `check-microload-fixtures`, `check-profile-tables`, `pack` and `check-pack` read |
| `LM_REF` | empty | the reference build of `reference/build-usim.sh`, which `check-micro-lockstep` and the lockstep tests run |
| `LM_MEASURE_DIR` | empty | an environment variable, not a make variable: the directory (outside the repository; created if missing) where `check-g2`, `check-s4-errors`, `check-s4-gc`, `check-s4-windows`, `check-s4-pointer`, `check-s4-peer-lockstep` and `check-mouse-lockstep` copy the H18/H19 measurement file of their `lm dev boot` run once the session passes, as `NAME.measure` ([lockstep](lockstep.md) section 2); unset, nothing is kept. S4.8 collects the files |
| `LM_MEASURE_OUT` | empty | an environment variable: the new directory, outside the repository, where `measure-boot` writes its results; unset, `measure-boot` skips |
| `MEASURE_BOOT_FLAGS` | empty | options passed to `tools/measure-boot` |
| `NODE`, `RUBY` | `node`, `ruby` | interpreters for the Wasm self-test and the Ruby tools |
| `AWK` | `awk` | the POSIX awk that builds the unit-test registry (`tests/unit/registry.awk`) and runs `check-symbols`; `AWK` and the `PATH` that finds it are trusted toolchain inputs |

All C is compiled as C17 with `-Wall -Wextra -Wpedantic -Wshadow
-Wstrict-prototypes -Wmissing-prototypes -Wconversion -Wsign-conversion
-Wdate-time -Werror`, and with `-D_DEFAULT_SOURCE`: under `-std=c17`
glibc and musl hide the POSIX declarations the host side uses (`mkstemp`,
`pwrite`, `PATH_MAX`, `getentropy`), and the define restores them; macOS
ignores it. The Wasm core sees only the compiler's freestanding headers,
so the define gives it no POSIX.

## Outputs

| Path | Content |
|---|---|
| `build/VARIANT/liblm-core.a` | the core library (`src/core/`, `src/image/`, `src/isa/`, `src/cadr/`, `src/peer/`) |
| `build/VARIANT/lm` | the command line tool (`tools/lm/`) |
| `build/VARIANT/lm-tests` | the unit-test runner (`tests/unit/`) |
| `build/wasm/lm-core.wasm` | the Wasm32 core (the core library's sources and `src/host/wasm.c`) |
| `build/fuzz/` | the libFuzzer targets |
| `build/pack/` | the release pack and its census (`make pack`) |
| `build/gen/` | freshly generated copies of the committed generated files |

## Release sources

The release files and sources each world pins in
`profiles/<world>/sources.lock` ([worlds](worlds.md) section 3.5) are
never committed. `tools/fetch` puts them in `LM_SOURCES`, one directory
for every world, and `tools/build-source-archive` builds the source
archive of a world whose sources are Fossil check-ins, beside them:

```sh
tools/fetch                         # every lock: download, clone and verify
tools/fetch --world 304             # one world's lock only
tools/fetch --pin [--world W]       # re-pin the downloaded files' digests
tools/build-source-archive 304      # LM_SOURCES/sys-304-0.tar.gz from the clones
```

System 304's assets are built and checked as System 100's are, with
`WORLD=304`; its pins are `web/release-pack-304.json` and
`web/listener-checkpoint-304.json`:

```sh
make check-pack WORLD=304           # builds the archive, then the pack twice
make web-checkpoint WORLD=304       # build/web/assets/listener-sys-304-0.state, about 4 minutes
make web-release-files WORLD=304    # adds its disk, archive, pack and function-name table to build/web (not for publishing: the licences page lists System 100 only)
make check-world WORLD=304          # the world gate, about 5 minutes
```

`tools/fetch` verifies a downloaded file by size and SHA-256 and a
compressed disk also by the SHA-256 and size of its image; it clones a
check-in's repository into `<name>.fossil` with Fossil (`brew install
fossil`), with TLS capped at 1.2 and a 1 GiB file size limit, and keeps
the clone only if it holds the pinned check-in. A file or clone that
already verifies is kept. `--dest DIR` overrides `LM_SOURCES`.
`tools/build-source-archive WORLD` reads the clones from `--sources DIR`
(default `LM_SOURCES`) and writes the world record's `source` (or
`--out FILE`); it fails, leaving no output, unless the result has the
digest the lock pins, and with no pin it prints the digest it built.
Their tests (`tests/tools/test_sources.rb`,
`tests/tools/test_checkin_archive.rb`) make Fossil repositories of their
own and skip those cases when `fossil` is not installed; they never reach
the network.

## The Wasm32 core

The core is compiled with `--target=wasm32 -ffreestanding -nostdlibinc` and
linked by `wasm-ld --no-entry --stack-first -z stack-size=65536`. There is
no C library: `-nostdlibinc` leaves only the compiler's freestanding
headers, and the linker rejects any undefined symbol, so a libc or
compiler-runtime call (`memcpy`, `__multf3`) fails the link. The one way
to acquire an import is to declare it in `src/host/wasm.c` with
`import_module`/`import_name`; `check-wasm` then requires it to be listed
in `src/host/wasm-imports.txt`, and so also catches a link flag such as
`--allow-undefined` that would turn undefined symbols into imports. The
imports are `lm_host.disk_read`, the base disk image's block reads
(below), and `lm_host.time_of_day() -> i64`, the host's clock in seconds
since 1970 GMT, which the interactive Chaosnet peer answers TIME with
(docs/chaosnet-peer.md 4) and dates uploads by, and the download sink's
four, `lm_host.download_begin(name, name_size, mode) -> i32` (a nonzero
handle, or 0 to refuse the file), `download_append(file, bytes, count)
-> i32` (nonzero to take the bytes, 0 to refuse them), `download_finish(file)`
and `download_discard(file)`, which the peer calls inside `lm_run`
(docs/chaosnet-peer.md 6.4; `web/downloads.ts` implements them).
`src/host/wasm.c` also defines every export.

The instruction set is pinned rather than left to the compiler's default
CPU, which changes between LLVM releases: `WASM_FEATURES` is
`-mcpu=mvp -mbulk-memory -msign-ext -mmutable-globals
-mnontrapping-fptoint`, the WebAssembly 1.0 core plus four extensions every
current engine implements. Bulk memory lets the compiler lower block copies
to `memory.copy` instead of calling `memcpy`. `check-wasm` validates the
module with only these features enabled (`WASM_VALIDATE_FEATURES`), so
neither WasmGC nor any other proposal can appear. The two lists change
together.

`--stack-first` places the shadow stack at the bottom of linear memory, so
a stack overflow runs below address 0 and traps instead of silently
overwriting static data. The stack size is fixed in the Makefile so the
layout does not change with the linker's default.

**The core exports its memory; it does not import one.** The core owns
guest memory and all machine state in one linear memory (design.md
section 2), and a module compiled by T1 imports the core's memory and
function table (section 9.3). Exporting from the core means the core
decides its own initial size and layout, and the same memory object is
passed on to every generated module. Importing would only move the size
decision into each host. The function table's export and stub block are
the linking spike's subject (plan.md S1.7) and are not part of this build.

### The Wasm machine interface

`src/host/wasm.c` assembles one machine per module instance, as `lm boot`
does natively (`tools/lm/micro_machine.c`): the reference's 2048K words
of memory, the PROM, the disk, the IOB, TV and Chaosnet devices, and
deterministic time with a replayed event log, or interactive time with
the host's input between slices (`lm_set_interactive`). All of it lives in the
module's linear memory, taken from a bump allocator over `memory.grow`
that never frees, so every buffer the host reads is fresh, zeroed memory
before the core writes it.

The release disk is hundreds of megabytes, so it never enters linear
memory: the core reads base blocks through the import
`lm_host.disk_read(block, count, dst) -> i32`, which fills `count`
blocks of 1024 bytes at `dst` and returns 0, or nonzero on failure (the
disk layer then stops the machine `FAULT`). Guest writes go to an
in-memory overlay of a capacity the host chooses (design.md 10.2): an
overlay of the disk's block count never fills, and a smaller one bounds
memory at the price of a `FAULT` when it fills.

| Export | Effect |
|---|---|
| `lm_alloc(size)` | A zeroed buffer for the host to fill (the PROM image, the event log); 0 when memory cannot grow |
| `lm_create(prom, prom_size, disk_blocks, log, log_size, overlay_blocks, write_generation)` | Powers the machine on, the disk's write generation starting at `write_generation` (0 for the release disk; the saved overlay's when the host applied one to the base, design.md 10.2); false, with the reason in `lm_error()`, on a refusal: the PROM's size or SHA-256, the disk's label or geometry, a buffer outside the memory, the event log's rules (`include/lm/events.h`), an overlay of 0 or more than the disk's blocks, a write generation at or above 2^63. Once per instance |
| `lm_run(steps, boundary)` | Runs until `steps` steps (BUDGET), the machine standing at boundary `boundary` (BOUNDARY; 0 for none), or another stop, folding every boundary's record into the record digest (`lm_cadr_run_to`); returns the `lm_cadr_status_t`, -1 with no machine |
| `lm_digest`, `lm_digest_records` | The record digest of the runs since power-on and the records it folds |
| `lm_steps`, `lm_icount`, `lm_vtime`, `lm_events_delivered`, `lm_events_logged` (the log's events), `lm_tv_mode` | The counts and the TV's mode |
| `lm_stop_cause`, `lm_stop_upc`, `lm_stop_word` | The last stop's report |
| `lm_save_state()`, `lm_saved_size()` | A version 3 state image, in a core buffer sized at `lm_create` for the largest the overlay allows (address space comparable to the overlay's, touched only as far as a save writes), valid until the next save; with no base declared and no image loaded, the first save hashes the whole base image for IDNT. With an overlay named, the image records its identifier and write generation, not its blocks |
| `lm_declare_base(sha256)` | Declares the SHA-256 of the base image before any saved overlay was applied, for IDNT, since the browser serves the base with its overlay applied; reads the label's current band and microload partitions to name them. False with the reason in `lm_error` |
| `lm_set_overlay(id)` | Names the host's persistent overlay, 16 nonzero bytes (state contract 3.7): later saves record it and the write generation, and loads accept only an image of it at the disk's generation. Set after loading an image that records its own blocks |
| `lm_load_state(image, size)` | Loads a version 3 state image through `lm_load_state` with the PROM image `lm_create` checked and the image buffer's size as rule F2's bound; refuses what it refuses, changing nothing. The machine keeps its time mode and continues from the image's `vtime`; the record digest restarts. A replayed log that does not fit the image's position (`lm_cadr_log_fits`) leaves the instance with no machine |
| `lm_screen()`, `lm_screen_size()` | The screen as `lm boot --screen` writes it |
| `lm_error()` | The last refusal's text |
| `lm_set_interactive()` | Interactive time (engine 9.2) for a machine with no event log that has taken no step; false, with the reason in `lm_error()`, otherwise |
| `lm_advance_time(vtime)` | Delivers the host's time between slices under interactive time (`lm_cadr_advance_time`): the ticks and the interval timer it makes due; false under deterministic time |
| `lm_offer_key(word)` | Offers one keyboard word between slices under interactive time (`lm_cadr_iob_offer_key`): 0 taken, 1 busy (offer it again later), 2 refused; -1 with no machine or under deterministic time |
| `lm_mouse(dx, dy, switches)` | One mouse event between slices under interactive time (`lm_cadr_iob_mouse`); false under deterministic time or out of range |
| `lm_mouse_observe()` | Seven words for absolute pointer tracking, refreshed at each call and read between slices, NULL with no machine: A memory 115, 116, 117, 552 and 553 raw (cursor state, X and Y, fixnums read by their 25-bit pointer field, bit 24 the sign; and the 764104 and 764106 words at the guest's last reading; `LM_A_MEM_MOUSE_*` in `include/lm/address_layout.h`, `profiles/100/evidence/mouse-position.md`), then the 764104 and 764106 words the board holds now (`lm_cadr_iob_mouse_words`). Changes nothing: it makes no bus read, so CSR bit 4 stays |
| `lm_micro_pc()` | The micro-PC of the next step (the low 14 bits of `upc`), with bit 14 set while the PROM is the fetch source; -1 with no machine. Changes nothing (docs/inside-view.md 3.2) |
| `lm_observe(parts, selected, out, capacity)` | Fills `capacity` bytes at `out` with the snapshot of the parts `parts` selects and returns the record's length; 0, with `lm_error` set, with no machine, for a buffer outside the memory or below the 16-byte head. The layout is `include/lm/observe.h` and docs/inside-view.md 3.3. Changes nothing |
| `lm_framebuffer()`, `lm_framebuffer_words()` | The TV memory, read between slices: pixel `i` is bit `i` mod 32 of word `i` / 32, 768 pixels a line |
| `lm_disk_write_generation()` | The disk's write generation: the starting one plus the blocks written since |
| `lm_disk_take_dirty(from)` | The first block at or after `from` written since its write mark was last taken, the mark cleared (`lm_disk_take_dirty`); the disk's blocks when none is marked, 0 with no machine. The write-behind's input, read between slices |
| `lm_disk_overlay_block(block)` | The address of the block's overlay copy, valid until the next slice; 0 when the block has none and its content is the base's |
| `lm_peer_attach(index, size, file_size)` | Attaches the Chaosnet peer at MIT-OZ under interactive time, once, after any load (`lm_load_state` is refused from then on), serving the release pack at `/tree/` from a lazy store over its index, which the core copies and checks (`lm_pack_open_index`; docs/chaosnet-peer.md 6.5) |
| `lm_pack_next_fetch()` | Between slices, the next fetch the peer's reads want (`lm_pack_wanted`): the address of five words, its first and last entry, its byte range of the pack file and the address at which the host stages the range's bytes; 0 when none is wanted |
| `lm_pack_fetched(first)` | The host staged the bytes of the fetch headed by entry `first`: each entry is verified against the index's SHA-256 (`lm_pack_supply`); the entries that failed, or -1 for no such fetch outstanding |
| `lm_pack_fetch_failed(first)` | The host could not fetch it (`lm_pack_fetch_failed`): the wanted entry fails once and the read-ahead becomes absent; false for no such fetch outstanding |
| `lm_upload_reserve(name, name_size, size)`, `lm_upload_add()` | Between slices, the user's file for the peer's upload store at `/upload/` (docs/chaosnet-peer.md 6.3), dated by `lm_host.time_of_day`: the reserve checks every rule of section 6.3 (`lm_upload_check`) and only then allocates `size` bytes, returning their address (0, with the reason in `lm_error()`, with no peer, a name outside the memory, a refusal or no memory); the host writes the file there and `lm_upload_add` adds it, the store serving the bytes from then on |
| `lm_t1_abi()`, `lm_t1_claim(digest)`, `lm_t1_offer()` | Loading T1's module ([design-ucode-compiler](design-ucode-compiler.md) 7): the code ABI version the core was built with (32 bytes), which the loader compares with the first half of the module's `lm.t1.key` section; the claim of the key's control-store digest (32 bytes), granted once in the life of the instance and refused after, made before the module is instantiated with the core's memory and exported table; the offer, which puts the claimed digest in force with the entry that calls a block's table slot. Both refuse with no machine, the claim a buffer outside the memory, and the offer with no claim |
| `lm_t1_retire()`, `lm_t1_state_digest()`, `lm_t1_compiled_steps()` | For T1's tests (section 11 there): one step or one block, `lm_run`'s run with `run->one` and a budget of a digest's units and a block; the SHA-256 of the state image of the machine as it stands, stopped or not, written through the save buffer, so the last saved image is gone; the steps retired in blocks since power-on or a state load |

`tools/wasm-boot.mjs` is the Node host. It takes the options of `lm boot` and `lm dev boot`
(`--steps`, `--boundaries`, `--events`, `--save-state-at`,
`--save-state`, `--screen`), `--rows-screen`, `--overlay-blocks` and
`--t1`, which offers T1's module to the core before the run (a module
refused stops the run with exit 2, one that retires no step exits 1),
and `--load-state`, then the module, the PROM image and the disk image;
it prints `lm boot`'s stop, count and digest lines in `lm boot`'s order,
and its speed on stderr, over the steps run after any `--load-state`. A
run with `--load-state` resumes a state image saved over the same PROM
and disk, such as the Listener checkpoint, replaying an event log that
begins with the events the image has delivered: engine 11.5's compile
and collector workloads (plan S6.1b) are such runs. It refuses a module
or T1 module larger than 64 MiB, a state image larger than 256 MiB, a
PROM image or an event log larger than the
core accepts, or an input that is not a regular file, before reading
it. On the development machine it runs the typed session at about 13
million steps a second over the whole 250,000,000-boundary session, four
fifths of the native `lm boot`'s 16 million.

### The page and the worker

`web/` holds the browser host (design.md 10.3), in TypeScript that uses
only erasable syntax, so Node runs the shared modules unchanged by
stripping their types and `make web` bundles them with esbuild:

| File | Role |
|---|---|
| `web/assets.ts`, `web/asset-manifest.ts` | The machine's assets (design.md 10.3, 15): `loadImages` gives the boot PROM and the chosen disk, the release disk or a user's, with the digest and overlay directory that name it; `loadAsset` takes an asset from the Cache API or this origin and checks its size and SHA-256 against the manifest before use, caching it under a key that carries the digest; `gunzipDisk` decompresses the release disk into a buffer the gzip trailer sizes. The manifest also pins the release source archive the page serves beside the assets as their corresponding source (`SOURCE_ARCHIVE`, never loaded). It is generated from `profiles/100/sources.lock` by `tools/gen-asset-manifest` and committed (`make generate`) |
| `web/core.ts` | The core's exports as a host sees them, `lm_host.disk_read` over a disk the host holds (`diskReader`), `createInteractive`, which powers a machine on with no event log under interactive time, and `coreDisk`, the core's disk as the write-behind reads it. `tools/wasm-boot.mjs` uses its helpers too |
| `web/block-store.ts` | The disk's persistent overlay (design.md 10.2): `BlockStore.open` checks the saved overlay and applies it to the base before the core starts, `save` runs one write-behind pass, and `writeBehind` starts passes between slices and reports the first failure. The file's header comment gives the directory's layout and the crash argument |
| `web/storage.ts`, `web/opfs.ts` | The directory-and-file interface the store is written against, and its implementation over the origin private file system's synchronous file handles |
| `web/machine.ts` | The run loop, `RunLoop`, over a `RunHost` that supplies the clock, the scheduler and the outgoing messages. A slice runs `lm_run` in chunks of 50,000 steps, delivering before each the host's time, the mouse events at the queue's head that keep the switches (the board takes every one) and then at most one key or switch change, a switch change only once a chunk begun two 60 Hz frames of guest time after the last one has run (`SWITCH_SPACING_US`, device contract 7.3), until 10 ms of host time have passed; then it posts the screen's changed rows when the page has acknowledged the last frame (at most every 50 ms), a status every 500 ms, and yields. HALT, UNIMPLEMENTED, FAULT, a trap and the page's step limit end the loop with a stop report. The idle policy (engine 9.2) is a parameter whose default, `NO_THROTTLING`, never throttles |
| `web/keymap.ts`, `web/cadet-keys.ts` | The keyboard map: every Space Cadet key by its legend with its press word (the release word sets bit 8), with the shifting and locking keys and, for each printing character, the key that types it and whether with Shift, generated from the keyboard table `profiles/100/strata/keyboard.dl` by `tools/gen-keymap` and committed (`make generate`); the lock keys; the default map from `KeyboardEvent.code` to Space Cadet keys, each modifier to its own hand; the palette, which offers every key the default map does not reach but the right hand's Top, Greek and Hyper |
| `web/input.ts` | The page's input: `Keyboard` holds each Space Cadet key while any source (a browser key or a palette button) holds it; `BrowserKeys` maps browser keys, drops auto-repeat, leaves an unmapped key to the browser, and releases the keys macOS withholds (and Command's own) when an event shows Command up after one showed it down; `Mouse` turns each pointer event into one mouse event, its motion divided by the scale the screen is shown at so the cursor's speed does not depend on the screen's size; on a touch device, `TextInput` types a hidden textarea's soft-keyboard input as the keys that type each character (a keydown that names no key left to the input events, so each key is sent once), `TouchMouse` makes a drag relative motion and a tap a click, and `Latches` makes a tapped keycap latch (a modifier, for the next key typed; a double tap locks it), toggle (a lock key) or type once; `attachInput` wires the screen (keys in the document's capture phase while the screen or the textarea has focus, hover motion over the screen and a press's capture, coalesced moves one by one, a touch focusing the textarea), the palette, and the release of every key and button on focus loss or a hidden page |
| `web/protocol.ts` | The messages between page and worker; `checkPageMessage`, which checks every field of a message from the page before the worker acts on it; and `checkFrame`, the page's check of a frame before it touches the screen |
| `web/display.ts` | The worker's display, `ScreenRows`: after each slice it compares the screen's 963 rows of the TV memory and TV mode bit 2 with the last note, and builds a frame of the rows changed since the last frame, only once the page has acknowledged that one (a `shown` message): one frame of credit. The first frame carries every row |
| `web/screen.ts` | The page's screen, `Screen`: it applies checked frames to its copy of the bits and expands the changed rows to RGBA pixels in the polarity mode bit 2 selects, a 1 bit white on black with the bit clear and black on white with it set (`docs/device-contract.md` 8.3), repainting every row when the polarity changes; and `screenScale`, how the canvas is shown in the console: a whole number of device pixels a screen pixel pixelated at one canvas pixel a screen pixel; under the Smooth rendering (the default) any other fit is drawn at the next whole multiple above it (at most 4) and reduced smoothly, so strokes keep one weight; under Sharp, the most whole device pixels a screen pixel that fit; below one device pixel a screen pixel, a smooth reduction in either; under the screen size Fit the window (the default) the space is the console's, under Actual size never less than one CSS pixel a screen pixel, so the browser's zoom enlarges the screen, the console's grid outgrows a smaller window (`web/main.ts` `setLeastScreenArea`) and the page scrolls, and Sharp shows at least the whole device pixels one CSS pixel spans; and `sizeInForce`, which sets Actual size aside in full screen, where the screen fits the display |
| `web/pack.ts` | The release pack fetched on demand (docs/chaosnet-peer.md 6.5): `openPackIndex` fetches the index by one Range request and checks it against the manifest's SHA-256; `fetchRange` checks each response's status, `Content-Range`, total and validator, reads the body into a buffer of the range's length, aborting at the first byte past it and at the deadline, and retries a network error or 5xx; `PackFetcher` serves the core's fetches between slices, at most four in flight, and reports each request's bytes and time |
| `web/downloads.ts`, `web/transfers.ts` | Uploads and downloads (docs/chaosnet-peer.md 6.3, 6.4): `DownloadSink`, the worker's side of the `lm_host.download_*` imports, holds each file the guest writes under `/download/` until the user answers, at most 16 files and 32 MiB together, counted from `begin`; `Transfers`, the page's side, checks each dropped or picked file's name, size and the store's count and total before reading it, sends it to the worker for `lm_upload`, and asks about each finished download one at a time, saving it on Save |
| `web/t1.ts` | T1's module in the worker (docs/design-ucode-compiler.md 7): `offerT1` fetches the asset under the manifest's size and SHA-256 (`loadAsset`), compiles it, reads its one 64-byte `lm.t1.key` section and compares its first half with the core's `lm_t1_abi`, claims the key's digest (`lm_t1_claim`), instantiates the module with the core's memory and table and offers it (`lm_t1_offer`); a failure is a `T1Error` naming the step, and the machine stays on T0. `wantsT1` (`web/page.ts`) is false for a page whose URL carries `tier=0`, which the page passes in its start message (`offerT1`), so the worker offers no module and the machine runs T0 for its life |
| `web/worker.ts` | The dedicated worker: the only code that instantiates the core. It yields between slices through a `MessageChannel` and sleeps with `setTimeout` only under an idle policy. It loads the assets (`web/assets.ts`; a failed fetch or check stops the start with its reason), opens the disk's saved overlay before the core (a disk it cannot save is reported, and the session runs from the unchanged disk) and ticks the write-behind after a slice, at most once a second, and when the machine stops. It fetches the pack's index beside the disk; `start()` attaches the Chaosnet peer after the machine's state is loaded (the core refuses a load once the peer is attached) and awaits the attach before the first slice, so a cold boot's first request, for the time, finds the peer; without the index it says why there is no peer and runs without one. After each slice it pumps the pack's fetches |
| `web/main.ts`, `web/page.ts`, `web/index.html` | The development page: `web/main.ts` wires the document's elements, the canvas and the worker to the page's logic in `web/page.ts`, which Node tests drive through fakes. It starts the worker on the release disk or on a disk file the user picks (refused by its size before it is read, its buffer transferred), which fetches the core beside it, and shows the status, notices, the stop report and the screen: each frame is checked, applied, painted (its changed rows only) at the next animation frame and then acknowledged; each frame's changed rows go into an unscaled 768 by 963 canvas off the page, then are drawn onto the shown canvas at `screenScale`'s backing, each screen pixel a block of canvas pixels with smoothing off, and the shown canvas fills the console's screen area at `screenScale`'s size (`image-rendering: pixelated`, or `auto` where it is reduced), recomputed when the area, the device pixel ratio or the About panel's Smooth or Sharp choice (kept in local storage) changes. `web/style.css` gives the page the console's look: the screen in a bezel, the key palette as keycaps, the controls on a mouse-documentation line and the status and the latest notice (hover or focus it for all) in an inverse who-line, with the assets' licences below. The page is never blank: `web/index.html` shows a failure before any module runs, and after that every failure, in the page or the worker (an asset the worker cannot fetch or check included, as its stop report), goes through `Page.fail`, which keeps the first on the status line and adds later ones as notices. With the `test-hook` query parameter (`http://127.0.0.1:8000/?test-hook`) the page exposes `window.webcadrTestHook` for browser tests: `status()` (phase, status line, failure, the tier, 0 or 1 once T1's module is offered, frames painted, the run's counts with the steps retired in compiled code, the speed against a CADR the who-line shows or null while it shows none, notices), `screenDigest()` (SHA-256, hex, of the screen as the PBM `lm boot --screen` writes, so `shasum -a 256` of that dump matches; it needs a secure context such as localhost), `rowsDigest(top, bottom)` (SHA-256 of the same pixels in rows `top` up to `bottom` alone, one `0` or `1` byte each with no header or line breaks, so a test can leave out the who-line's clock), `heldWords()`, `heldSwitches()`, `key(name, down)` with a Space Cadet key name and `mouse(dx, dy, buttons)`, which go through the page's own keyboard and mouse. Only script on the page's origin reaches the hook, and it can already read the canvas and dispatch input, so the hook grants nothing new |
| `web/autosuspend.ts` | The session's hold with no DOM (adapted from freebsd-unkernel's module of the same name, MIT): `Session`, the one owner of whether the machine is held and why (idle; saving, then held by Pause or the hidden tab or running on; held), saves through the page (a suspend message; the worker holds its run loop while it takes a host checkpoint, `web/checkpoint.ts` `holdAndTake`), saves a machine worth keeping when the tab is hidden and holds it as the Settings switch says, retries a refused save at most 3 times while the tab stays hidden, stops saving on hiding for the page load after 2 failed saves, and asks on closing only for a machine worth keeping that runs unsaved. `web/page.ts` owns it; `web/main.ts` passes it the Pause button, the Settings switch, `visibilitychange` and `beforeunload` |

`tools/web-loop.mjs MODULE PROM DISK SECONDS` runs the same loop under
Node on the real core with no input and prints, each second, the steps,
the slices, how many were quiet (no screen change) and the frames
posted: a smoke test of the worker's path without a browser, and the
instrument for the idle policy's trace.

## The unit-test runner

The runner is plain C with no framework (`tests/unit/runner.c`). A test is
a function written `LM_TEST(name) { ... }` at the start of a line in a
`tests/unit/test_*.c` file, and `LM_CHECK(cond)` records a failure and lets
the test continue (`tests/unit/lm_test.h`). The build collects the
`LM_TEST` lines with `tests/unit/registry.awk` into
`build/VARIANT/tests/registry.h` on every build, so a new test file or
test runs without being listed anywhere and a deleted one stops running. A
line that looks like a test definition but is not written exactly
`LM_TEST(name)` at the start of a line fails the build rather than being
skipped, and two tests with the same name fail to link.

Each build directory also records the list of sources it was built from
(`sources.list`); adding or removing a source relinks the library, the
binaries and the Wasm module, so a deleted file leaves nothing behind.

## Generated files

Generated files are committed so the build needs neither Ruby nor the
profile tables' tools, and their diffs are reviewed. The Makefile's
`GENERATED` list names them, and each has a rule that writes it under
`build/gen`; the rules always rerun. A generator validates its table and
fails rather than write output from a malformed one. The set:

* `src/core/profile_id.h`, which `tools/gen-profile-id` writes from the
  archive header of `profiles/100/*.json` and which names the profile in
  `lm --version`.
* `include/lm/word_table.h`, which `tools/gen-word-table` writes from
  `profiles/100/strata/word.dl`: data types, CDR codes, header and array types,
  word, header and array fields, the fixnum range and array element sizes.
  `include/lm/word.h` builds and reads words with it. The header states
  its naming rule and how entries the table marks unverified appear.
* `include/lm/disk_layout.h`, which `tools/gen-disk-layout` writes from
  `profiles/100/strata/disk.dl`: the block size, pack types, label and
  partition-descriptor layout, the band-header words the label reader
  (`src/image/disk.c`) uses, and the band layout numbers, space types and
  table areas the band decoder (`src/image/band.c`) uses. The generator
  also checks the table's own consistency and refuses a layout the reader
  or decoder does not implement.
* `src/isa/decode_tables.h`, which `tools/gen-decode-tables`
  (`tools/lib/lm/decode_tables.rb`) writes from `profiles/100/strata/isa.dl`
  (through `LM::Isa`, whose rules `profiles/100/strata/rules/isa.dl` check the
  table) and `profiles/100/strata/misc.dl` (through `LM::Misc`, likewise):
  the instruction decoder's field layout, names,
  address-mode runs and misc table. The generator keeps the checks of
  what it reads by form: the disassembler's clauses in their order, the
  misc ranges, the mode names it maps to C, the dispatch tables' sizes
  against the fields the C indexes them by, and the misc numbers against
  the misc clause and encoding.
* `include/lm/address_layout.h`, which `tools/gen-address-layout` writes
  from `profiles/100/strata/layout.dl` (through `LM::Layout`, whose rules
  `profiles/100/strata/rules/layout.dl` check the table), the window aliases of
  `profiles/100/strata/io.dl` (through `LM::Io`) and the `instruction_fetch` rule of
  `profiles/100/strata/fef.dl` (through `LM::Fef`): the page geometry, the paged space, the gap,
  the direct windows and their 24-bit forms, the M-memory size, the page hash table
  entry size, and the halfword a code fetch selects. The rules refuse
  windows whose constant and microcode addresses disagree, windows that
  are unaligned, overlap or lie outside the pointer. The generator
  refuses what it picks by name and emits: an entry it names that the
  table lacks, an M-memory that does not fit the `a_memory` window, a
  valid bit wider than one bit, a status code its field cannot hold, a
  halting map status the resident fill loads, names that collide in C or
  text that cannot be a C comment, an alias that is not a routed window
  with bit `mapped_bits` clear, and a halfword rule other than the two
  16-bit halves of a word.
* `include/lm/fef_layout.h`, which `tools/gen-fef-layout`
  (`tools/lib/lm/gen/fef_layout.rb`) writes from
  `profiles/100/strata/fef.dl` (through `LM::Fef`, whose rules
  `profiles/100/strata/rules/fef.dl` check the table): the FEF header word indexes and fields, the start PC, halfword
  fetch and limit PC, the fast argument option, the ADL bounds, and the
  ADL entry fields and codes of the ADL walk that the FEF reader
  (`src/isa/fef.c`) uses. The generator refuses a table that is not the
  one the reader implements: a start PC, fetch, limit, ADL location or ADL
  entry-word rule other than the reader's, other fetch halves, ADL bounds
  or entry fields other than the ones the reader names, fast-option
  fields other than the argument descriptor's, or a bit-set code of 32 or
  more; and it marks the ADL bounds unverified while the table marks the guest's
  ADL accessors so.
* `tools/lm/catalog_rows.h`, which `tools/gen-catalog-rows`
  (`tools/lib/lm/gen/catalog_rows.rb`) writes from
  `profiles/100/catalog/catalog.json`: each catalog row's id and how its
  `encoding` selects instruction words, which `lm census` counts by. It
  refuses an encoding shape the census cannot count.
* `include/lm/objects_table.h`, which `tools/gen-objects-table`
  (`tools/lib/lm/gen/objects_table.rb`) writes from the facts
  `profiles/100/strata/objects.dl`, checked by
  `profiles/100/strata/rules/objects.dl`, and `strata/layout.dl` (both
  checked by the vendored Strata): the
  size dispatches of STRUCTURE-INFO as rule arrays with each size kind's
  values, the region-list encoding, REGION-BITS' representation type,
  the area numbers, and the symbol and string layout that the object
  walker (`src/core/objects.c`) reads. The rules refuse a size kind the
  walker does not implement, a dispatch that reaches another dispatch's
  kind or does not cover its field, a symbol layout that differs from its
  size rule, and a string packing other than a byte a character; the
  generator refuses a representation dispatch of another width than
  layout's `%%REGION-REPRESENTATION-TYPE` and an area name that is not
  a C name.
* `include/lm/state_layout.h`, which `tools/gen-state-layout`
  (`tools/lib/lm/gen/state_layout.rb`, over the model of
  `tools/lib/lm/state_layout.rb`) writes from the facts
  `profiles/100/strata/state-image.dl`, checked by
  `profiles/100/strata/rules/state-image.dl` (read by the vendored
  Strata), and the device record of `profiles/100/strata/devices.dl`,
  checked in the same program by `profiles/100/strata/rules/devices.dl`
  and `profiles/100/strata/rules/metadata.dl`:
  the offset, element count and mask of every field of state image
  version 3, a field table per layout, the section table and the device
  record's blocks and fields, which the C reader and writer take. The Ruby
  validator and the reader-rule samples read the same model. It refuses a
  layout with a byte in no field or in two, a device block of an odd
  number of u32, and a layout whose offsets or widths differ from the
  layout tables of `docs/state-contract.md` sections 2 and 3, which it
  reads.
* `include/lm/cadr_table.h`, `src/cadr/alu_table.h` and
  `tests/unit/cadr_alu_vectors.h`, which `tools/gen-cadr-tables`
  (`tools/lib/lm/gen/cadr_tables.rb`) writes from `profiles/100/strata/cadr.dl`
  (the latter two with `--alu-table` and `--alu-vectors`): the sizes of
  the internal memories, the microinstruction fields and their decoder
  (`lm_cadr_decode`), every code table as named constants, the bit fields
  of the dispatch-memory word, the interrupt-control and mode registers and
  the map words; the 32 ALU functions as rows of truth-table terms the ALU
  (`src/cadr/alu.c`) evaluates; and the expected ALU results over edge
  operands, computed by evaluating each formula directly. The generator
  refuses a memory size that is not a power of two, a field outside the
  word or wider than 16 bits, a formula it cannot parse or whose rows
  disagree with its direct evaluation, and names that collide in C.

Tables generated from the profile join the same list.

## The word file

`lm disasm WORDS ADDRESS` prints the header facts and disassembly of the
FEF at `ADDRESS` (octal), read from a word file: a text file of guest
words with one `ADDRESS WORD` pair per line, both octal, separated by
blanks. Text from `#` to the end of a line and blank lines are ignored.
An address is a virtual address (at most 25 bits), a word fits in 32
bits, no address appears twice, a line is at most 254 bytes before its newline and a
file holds at most 2^20 words. Any address the file does not list cannot
be read. `tests/integration/fef-sample.words` is an example. The format
is a test input, not a guest format.

`lm disasm --band IMAGE BAND ADDRESS` reads the FEF from the words band
partition `BAND` of disk image `IMAGE` carries instead (`tools/lm/pages.h`);
a word on a page the band does not carry cannot be read.

All numbers `lm disasm` prints are octal. The header's `name:` line is the
function name: a symbol's print name, each byte outside printable ASCII
and each backslash written `\ooo` (three octal digits); any other name
word, such as a list, as `dtp D pointer P` (`tools/lm/names.h`). After the header facts come the
ADL's origin, length and end word, then one line per entry: its number,
word index, the entry word, its argument syntax and init option, and the
name and init words that follow it. A code line is the PC, the
instruction as the decoder prints it (`include/lm/decode.h`), and the
FEF's annotations after ` ; `: the word a FEF operand addresses, and a
branch target outside the code.

## The census

`lm census IMAGE BAND` decodes a band and prints the S1.8 FEF census as
`name: count` lines in a fixed order, the same for the same band: one line
per region of MACRO-COMPILED-PROGRAM in chain order (origin, words used,
representation, objects walked, and where and why a walk stopped), then
regions and words walked, list and structure objects, structure objects
by header type, fast-FEF objects, the FEFs with the first one's address
and name, their words and ADL entries, refusals by `lm_fef_open` error,
instructions by status, instruction words by catalog row (`row ID: N`),
misc numbers (`misc N: N`), and every undefined or invalid instruction
word. Counts and region numbers are decimal, addresses and words octal.
`tools/lm/census.c` says how FEFs are found;
`profiles/100/evidence/S1.8.md` records the release band's census.

## The microassembler

`tools/uasm -o OUT SOURCE` assembles a microprogram into a microload
(`.mcr` file encoding, or partition encoding with `--partition`), and
`tools/uasm --read MICROLOAD` lists the words a microload loads. It reads
every field, class and code from `profiles/100/strata/cadr.dl` at run time.
[uasm.md](uasm.md) gives the syntax and the layout it writes; its tests
are `tests/tools/test_uasm.rb`.

## Fuzzing

`make fuzz` builds each target in `tests/fuzz/` with ASan, UBSan and
libFuzzer, from the core sources:

| Target | Input |
|---|---|
| `build/fuzz/fuzz-disk-label` | a disk size, then label and partition blocks (`tests/fuzz/fuzz_disk_label.c`); dictionary `tests/fuzz/disk_label.dict` |
| `build/fuzz/fuzz-band` | a partition size and flag, then band blocks (`tests/fuzz/fuzz_band.c`); its sink traps on a page outside the page field, a page handed twice or more pages than blocks |
| `build/fuzz/fuzz-events` | an event log, checked whole, its first 64 events read back and, for a log of at most 64, turned into the run loop's keyboard words, mouse events and packets, which must be within the devices' ranges (`tests/fuzz/fuzz_events.c`); dictionary `tests/fuzz/events.dict` |
| `build/fuzz/fuzz-peer` | a time mode, then operations on a Chaosnet peer (`tests/fuzz/fuzz_peer.c`): guest packets built from the input, well formed or with one word corrupted, a word out of 16 bits or the count off by one; steps; deliveries, some refused as by a busy interface; resends; and the FILE layer's calls, a data connection and a packet sent on a connection; FILE commands, among them `OPEN WRITE`, `CLOSE` and `DELETE` on `/download/` files, with the guest's data and `EOF` on a data connection, into an in-memory sink checked against the peer's file lengths; traps on an offered packet that breaks `docs/chaosnet-peer.md` 3.3 (length, addresses, trailer, check word) or on a queue, ring, window or connection invariant broken |
| `build/fuzz/fuzz-chudp` | datagrams, each a 2-byte big-endian length and its bytes, for the CHUDP decoder and, when it accepts one, a deterministic peer (`tests/fuzz/fuzz_chudp.c`); dictionary `tests/fuzz/chudp.dict`; traps on a refusal that reports words, an accepted datagram that does not frame back to its own bytes, or a peer packet the encoder refuses or that does not decode back to its words |
| `build/fuzz/fuzz-fef` | a FEF address and words for the FEF reader and disassembler (`tests/fuzz/fuzz_fef.c`) |
| `build/fuzz/fuzz-state-image` | a state image, read as given and with its size field and END digest repaired, in a machine of 4 frames and a disk of 8 blocks with a host limit of 1 MiB; an accepted image must read into a machine and be written back byte for byte (`tests/fuzz/fuzz_state_image.c`); seeds from `tests/fuzz/state-image-seeds DIR`, the base images and reader-rule samples of `docs/state-contract.md` 4, of about 340,000 bytes each, so a run needs `-max_len=1048576` |
| `build/fuzz/fuzz-objects` | region-table address and count, an area, a region number, an address, a symbol, a print-name capacity, a visit to stop at and a hand-built region, then a sparse memory of address and word segments, for the object walker (`tests/fuzz/fuzz_objects.c`); seeds from `tests/fuzz/objects-seeds DIR`; traps on an error code a function cannot return, a region out of range or visited twice, a stopped walk not reported as stopped, an object of no words or past the free pointer, or a print name written past its length or buffer |
| `build/fuzz/fuzz-observe` | a parts byte, a buffer capacity, an absent-frame mask, then segments, each a target (A memory, M memory, LC, the PDL buffer, either map level or the 16 frames of physical memory), a first word, a count and that many words, for the observation reader at a boundary of the MCR1 control store (`tests/fuzz/fuzz_observe.c`; run from the repository root, which holds `tests/fixtures`); seeds from `tests/fuzz/observe-seeds DIR`, a FEF named by a resident symbol or list through the page hash table and through the map; traps unless the boundary record is found, and on a record past its buffer or its length field, a byte past the record not cleared, or any change to the machine, its memory or its fetch source |
| `build/fuzz/fuzz-pack` | a release pack, for the pack reader (`tests/fuzz/fuzz_pack.c`); seeds from `tests/fuzz/pack-seeds DIR`; opened whole and as an index; an accepted pack is read entry by entry through verification, whole and in two pieces, and each entry looked up by its name; the lazy store is driven through `lm_pack_wanted`, `lm_pack_supply` (with the pack's bytes or one byte changed) and `lm_pack_fetch_failed` as the input's bytes choose; traps on a refused pack whose store has entries, the two forms disagreeing, an accepted entry outside the name rules or limits, names out of order, a read answering bytes for an entry that failed verification or not for one that passed, a lazy entry ending in another state than the whole pack's, a fetch outside the data area, or a lookup that misses an entry |
| `build/fuzz/fuzz-cadr-step` | flags (deterministic time, start in the PROM, a save and load mid-run), the first address, a register seed, dispatch-memory words and control-store words, for T0's run loop in four slices of 512 budget units, so a computed control-store digest costs a slice rather than the run, in a machine of 4 frames with every device model and a disk of 8 blocks reading as zeros (`tests/fuzz/fuzz_cadr_step.c`); every stop is a valid outcome; traps on a save refused to a machine that may be saved, a saved image that does not load, a loaded machine that differs from the machine saved, or a window of 16 steps after the load whose stops, image or architectural state (compared directly, also at a terminal stop) differ from the same steps before it; seeds from `tests/fuzz/cadr-step-seeds DIR`, from the committed microload fixture |
| `build/fuzz/fuzz-aot` | a flags byte (emit again one byte below the module, which must be `TOO_LARGE`; `--no-inline-forms`; a report), then control-store addresses and words over a zeroed store, for T1's emitter (`tests/fuzz/fuzz_aot.c`); seeds from `tests/fuzz/aot-seeds DIR`; each input gives a module that passes the framing check and `wasm-tools validate`, run as a child process for every module emitted |

Run a target with finite limits, for example
`build/fuzz/fuzz-band -max_total_time=600 -rss_limit_mb=2048 -timeout=10
CORPUS_DIR`, with the corpus outside the repository. A target with a seed generator starts from
its seeds, for example `tests/fuzz/objects-seeds CORPUS_DIR`, then
`build/fuzz/fuzz-objects -max_total_time=600 -max_len=4096
-rss_limit_mb=2048 -timeout=10 CORPUS_DIR`. `-max_len` must exceed the
largest seed, or libFuzzer truncates it: the state image seeds are about
340,000 bytes, so `fuzz-state-image` runs with `tests/fuzz/state-image-seeds
CORPUS_DIR`, then `build/fuzz/fuzz-state-image -max_total_time=600
-max_len=1048576 -rss_limit_mb=2048 -timeout=10 CORPUS_DIR`. `fuzz-pack`
runs after `tests/fuzz/pack-seeds CORPUS_DIR` with `-max_len=4096`, and
`fuzz-observe`, from the repository root, after `tests/fuzz/observe-seeds
CORPUS_DIR` with `-max_len=4096`; `fuzz-chudp` with
`-dict=tests/fuzz/chudp.dict -max_len=4096`. `fuzz-cadr-step`
reads the committed PROM fixture from `$LM_PROM` or, by default, the path
relative to the repository root, so it runs from the root: after
`tests/fuzz/cadr-step-seeds CORPUS_DIR`, `build/fuzz/fuzz-cadr-step
-max_total_time=600 -max_len=131072 -rss_limit_mb=2048 -timeout=10
CORPUS_DIR`. `fuzz-aot` runs after `tests/fuzz/aot-seeds CORPUS_DIR` with
`-max_len=131072 -rss_limit_mb=4096 -timeout=30`, `wasm-tools` on `PATH`
(or `WASM_TOOLS` naming it) and `TMPDIR` writable, since it validates
every module it emits in a child process; that validation makes it slow,
about 8 inputs a second (P10 of the compiler design), so its iteration
budget is set by `-runs` or `-max_total_time` and never by turning the
validation off.

## T1: the module build

T1 is the microload compiled to WebAssembly at build time
([docs/design-ucode-compiler.md](design-ucode-compiler.md)). Its emitter is
`src/aot`, linked into `lm` and the unit tests and never into the core
library or the Wasm core.

* **The ABI header.** `tools/gen-t1-abi src/aot` writes
  `include/lm/t1_abi.h` from `src/aot/interface.json` with the code ABI
  version, the SHA-256 over every file of `src/aot` in name order, each
  as its name, a NUL, its size in decimal, a NUL and its bytes (design
  6.2). `src/aot` is flat and holds only `.c`, `.h` and `.json` files
  with lower-case names; the generator refuses anything else, an editor's
  backup included. Any edit in `src/aot` changes the version, so it is
  followed by `make generate`; `check-generated` fails until then.
  `tools/gen-t1-abi --version src/aot` prints the version alone. The
  generator also refuses a table whose two types are not the signatures
  the emitter writes, `BLOCK` (i32) -> i32 and `OPERATION` (four i32) ->
  i32, and an operation whose arguments are not at most three of `M`,
  `A` and `RESULT` or whose yield is not the two source values
  (`M_VALUE`, `A_VALUE`), `RESULT` or nothing (design 5.2).
* **The Wasm build's checks.** `src/host/wasm.c` asserts each machine
  field of the table against the compiler's layout, so a stale offset or
  width fails `make wasm`. The core exports its table and is linked with
  `--table-base` past the block region, slots `LM_T1_SLOT_BASE` to
  `LM_T1_SLOT_BASE + LM_T1_SLOT_COUNT - 1`, which the core leaves empty
  for a module to fill (design 6.1, P6). `check-wasm` reads the region
  back, then instantiates the module `lm dev compile` emits for a control
  store whose every word has the statistics bit (stop form S1, so every
  address is declined) against the core's memory and table and requires the
  declining function in every slot of the region and nowhere else.
* **`lm dev compile`.** `lm dev compile --prom PROM --disk DISK -o MODULE` boots
  T0 until PROM-disable is in force with no change due, requires a
  microload record for the control store there, and emits it; it refuses
  a boot that stops or takes more than 13,523,650 steps (P9).
  `lm dev compile --control-store FILE -o MODULE` emits a file of 16,384
  little-endian 8-byte words, the format of `mcr1.imem`, and is for tests.
  `--capacity BYTES` lowers the bound `LM_T1_MODULE_BYTES` (8 MiB) for a
  test and cannot raise it. `--report FILE` writes the emitter's report
  (design 5.4 rule 4): a line for each compiled address, in octal, with
  its word in octal and the operations its step calls, or `-` for none.
  `--no-inline-forms` uses no inline form, so compiled code calls every
  operation; only tests pass it. `lm dev compile` prints the module's size
  and the number of words compiled. A module over the capacity is refused and no
  file is written; the output is never written over an existing file.
* **`make t1-module`** (needs `LM_SOURCES`) decompresses the release disk
  into a private directory `mktemp -d` makes under `build/t1`, removed on
  success, failure or interruption, emits the module from two boots, requires the two to be the same bytes
  and the same as the control-store form gives for `mcr1.imem`, and
  validates it with `wasm-tools validate --features=-all,wasm1`. It
  writes `build/t1/lm-t1.wasm`. The module is a translation of the AGPL
  microload and is never committed; the page ships it as an asset
  (`make web-t1`) whose size and SHA-256 `web/t1-module.json` pins.
  `check-wasm` compiles `mcr1.imem` and checks it against that pin, so
  an emitter change that changes the module fails `make check` until
  `make pin-t1-module` and `make generate` pin it again.
* **Tests.** `tests/unit/test_aot.c` checks the emitter's framing, key,
  determinism, size bound and operation-call routine, validating each
  module with `WASM_TOOLS` as a child process; `tests/tools/test_t1_abi.rb`
  the generator and the version; `tests/integration/test_lm_compile.rb`
  the command. All need `wasm-tools` on the path or in `WASM_TOOLS`.

## Reproducibility

`check-repro` builds from clean twice, in two build directories of the
same checkout, and compares `lm`, `lm-tests`, `liblm-core.a`,
`lm-core.wasm` and the T1 module each `lm` compiles from `mcr1.imem`
byte for byte. It catches output that depends on the build
directory. Output that depends on the checkout's path,
the host or the user is identical in both builds and is not caught;
sources are compiled by relative path, so `__FILE__` carries no absolute
path.
The native build carries no debug information, `-Wdate-time` rejects
`__DATE__` and `__TIME__`, and `ZERO_AR_DATE=1` keeps Apple's `ld` from
recording file times. `liblm-core.a` is written with `ar rcsD`, which
zeroes member times and owners and fixes modes. On macOS `AR` defaults
to Homebrew's `llvm-ar`, because Apple's `ar` and `libtool` pad the
archive's symbol table with bytes that vary from run to run and do not
accept `D`; an `AR` override must accept `D`.
The `asan` variant is not compared.

## Continuous integration

`.github/workflows/ci.yml` runs on Ubuntu with Ruby 3.2, the syntax floor:
it installs Clang and LLD from the distribution, Node 24 (whose type
stripping runs `web/*.ts` under Node), TypeScript and esbuild with `npm
install --global` at the versions pinned in the workflow, and `wasm-tools`
with `cargo install --locked` at the version pinned in the workflow, then
runs
`make check` and `make check-repro` with `CC=clang WASM_CC=clang
WASM_LD=wasm-ld`. A second job runs `make check-unit` once with GCC and
once with Clang, with only Ruby 3.2 and `wasm-tools` added, which shows
that the native `lm` builds from the distribution's compiler alone.

## Publishing the page

`.github/workflows/pages.yml` publishes the page to GitHub Pages. CI does
not fetch the release, so the site is built locally and carried by a
GitHub release, never by a commit (CLAUDE.md, Licensing):

    git diff --quiet HEAD && rm -rf build/web &&
        make web-release LM_SOURCES=/path/to/sources
    tar -czf site.tar.gz -C build/web .
    gh release create site-$(git rev-parse --short HEAD) site.tar.gz \
        --target $(git rev-parse HEAD) --title "Page build" \
        --notes "The built page for this commit."
    gh workflow run pages.yml -f tag=site-$(git rev-parse --short HEAD)

Add `LM_DOOM=DIR` to serve Doom under Demos (design.md 10.3): DIR is a
bundle written by `tools/web-bundle MAP SPR QFASLDIR DIR` in
[cadr-doom](https://github.com/stass/cadr-doom), whose `docs/levels.md`
makes the map, sprite and picture files from Freedoom and whose
`tools/compile-qfasl FRONT QFASLDIR` compiles the program, and saves the
front end's pictures `front.pic` as `front.qfasl`, on this checkout's
native `lm`. Without it the page has no
Doom entry.

Build from a clean, pushed commit: the checkpoint's source notice links
it. The repository's Pages source is GitHub Actions. The page uses
relative paths, so it is served from the repository's subpath.

GitHub Pages lets a browser keep any file for ten minutes, so after a
deploy a browser can hold one build's files beside the next build's. The
code files therefore carry content-hashed names: `tools/name-web-code`
writes `lm-core.HASH.wasm`, then `worker.HASH.js` naming it, then
`main.HASH.js` naming that worker, `licenses.HASH.js` and
`style.HASH.css`, and last `index.html` and `licenses.html` naming the
scripts and the style sheet, HASH being the first 16 hex digits of the
SHA-256 of the file as written. One `index.html` thus loads one matching
set, and a stale `index.html` asks for names the new tree does not hold
rather than for newer code under an old name; a reload after the cache
expires picks up the new build. The names depend on content alone, so
builds of one commit agree. The fonts, the function-name table and the
digest-pinned assets keep their names: the fonts do not change, the
worker revalidates the table and checks the release disk's digest it
records, and it checks every asset against the manifest it was built
with. `tests/web/code-names.test.mjs`
checks that every code reference in the built pages, page script and
worker is a file in the tree whose name carries its content's hash.

## Which tests a change needs

While developing, run only the tests for the area changed. Run `make check`
once on the tree about to be committed, and `make check-repro` when the
build changes. Implementation agents run `make check-dev`, not the
sanitizer variant (CLAUDE.md); the coordinating session runs `make check`,
which includes `check-asan`, once on the integrated tree before the work
lands.

| Change in | While developing | Before landing |
|---|---|---|
| `src/core/`, `include/lm/` | `make check-unit` (or `lm-tests NAME...`), `make check-wasm` | `make check` |
| `src/isa/`, `src/image/` | `make check-unit` with the affected tests | `make check` |
| `src/cadr/` | `make check-unit` with the affected `cadr_...` tests | `make check`, a `fuzz-cadr-step` run, `make check-t1` |
| `src/peer/`, `include/lm/peer.h` | `lm-tests` with the affected `peer_...` tests | `make check`, a `fuzz-peer` run |
| `profiles/sites.json`, `tools/gen-sites`, `src/core/site.c` | `make generate`, `ruby tests/tools/test_gen_sites.rb`, `lm-tests site_... micro_machine_... peer_file_...` | `make check` |
| `src/aot/`, `tools/gen-t1-abi`, `tools/lm/compile.c` | `make generate`, `lm-tests aot_...`, `ruby tests/tools/test_t1_abi.rb`, `LM=build/native/lm ruby tests/integration/test_lm_compile.rb`, `make check-wasm` | `make check`, `make t1-module`, a `fuzz-aot` run |
| `src/host/wasm.c`, `src/host/wasm-imports.txt`, `tools/wasm-boot.mjs`, `web/core.ts` | `make check-wasm`, `make check-web`, `make check-g2w` | `make check`, `make check-g2w`, `make check-web-screen` |
| `web/` | `make check-web` | `make check`, `make check-web-screen`, `make check-web-browser` |
| `tools/lm/` | `make check-unit` | `make check` |
| `src/image/disk.c`, `tools/lm/label.c`, `tools/lm/image.c` | `lm-tests disk_...`, `make check-release-disk` | `make check`, a `fuzz-disk-label` run |
| `src/isa/fef.c`, `tools/lm/disasm.c` | `lm-tests fef_...`, `LM=build/native/lm ruby tests/integration/test_lm_disasm.rb` | `make check`, a `fuzz-fef` run |
| `src/image/band.c`, `tools/lm/band.c` | `lm-tests band_...`, `make check-release-disk` | `make check`, a `fuzz-band` run |
| `src/image/state_image.c`, `src/image/state_core.c`, `tools/lm/cut.c`, `tools/lm/state.c`, `src/core/sha256.c`, `profiles/100/strata/state-image.dl`, `profiles/100/strata/rules/state-image.dl`, `tools/lib/lm/state_*.rb` | `LM_STATE_IMAGE_SEEDS=DIR lm-tests state_image_... state_... sha256_...` (DIR from `tests/fuzz/state-image-seeds DIR`), `ruby tests/tools/test_state_image.rb`, `ruby tests/tools/test_state_layout.rb` | `make check`, `make check-seeded`, a `fuzz-state-image` run |
| `src/core/objects.c` | `lm-tests objects_...`, `LM=build/native/lm ruby tests/integration/test_lm_census.rb` | `make check`, a `fuzz-objects` run |
| `src/peer/chudp.c`, `include/lm/chudp.h`, `src/host/chudp_socket.c`, `tools/lm/peer_chudp.c` | `lm-tests chudp_...`, `LM=build/native/lm ruby tests/integration/test_lm_peer.rb` | `make check`, a `fuzz-chudp` run |
| `src/peer/pack.c`, `src/peer/store.c`, `tools/lib/lm/pack.rb`, `tools/build-pack` | `lm-tests pack_... store_...`, `ruby tests/tools/test_pack.rb`, `make check-pack` | `make check`, a `fuzz-pack` run |
| `tests/unit/` runner or registry | `make check-unit` | `make check` |
| `profiles/100/`, `tools/gen-*` | `make generate check-generated`, the matching `tests/tools/test_profile_*.rb`, `test_gen_*.rb` or `test_decode_tables.rb`, and `make check-unit` when the decoder tables change | `make check` |
| other Ruby tools, `tests/tools/` | `ruby tests/tools/test_NAME.rb` | `make check-tools` |
| `Makefile`, `.github/`, compiler flags | `make check` | `make check`, `make check-repro` |
| Markdown only | nothing | nothing |

A change that touches memory, tags, image parsing, arithmetic, offsets or
code generation also needs the sanitizer variant before it lands
(CLAUDE.md), and a parser change runs its fuzzers.
