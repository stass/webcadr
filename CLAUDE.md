# webcadr working agreement

webcadr is a WebAssembly-native MIT CADR Lisp Machine: it runs the
original System 100.0 world on a clean-room emulator of the CADR processor
that executes the original PROM and microcode 323
([the microcode engine design](docs/microcode-engine.md)). Other worlds
that boot the same microload, System 304.0 first, run beside it as data
([worlds](docs/worlds.md)). Faster tiers (the
microload compiled to Wasm at build time) must leave exactly the state the
emulator would. Read the
[design specification](design.md) before changing architecture or
interfaces; [the implementation plan](plan.md) orders the work.

## Collaboration

* Ask, don't assume. If something is unclear, ask before writing a single line.
  Never make silent assumptions about intent, architecture, or requirements.
* Flag uncertainty explicitly. If you are not confident about an approach or
  technical detail, say so before proceeding. Confidence without certainty
  causes more damage than admitting a gap.
* I'm always open to ideas on better ways to do things. Please don't hesitate
  to suggest a better way, or one that has long lasting impact over a tactical
  change.
* Security is paramount and on equal footing with correctness.
* **If you discover a bug, discrepancy, or something unexpected, fix it**
  whether or not it relates to the task at hand. Fix it if it is
  straightforward or required to make progress; otherwise document it in
  `TODO.md`.
* Read this file again after each context compaction.

## Historical evidence

* Guest semantics come from evidence, never from guesses. Opcode numbers,
  word and frame layouts, MISC/U-entry behaviour, disk and band formats
  are taken from the pinned System 100 sources, the original disassembler
  and compiler, or reference traces; microinstruction formats and hardware
  behaviour come from AI Memo 528, the CADR schematics and usim's source.
  Each definition in
  `profiles/100/` records where it came from. Never invent a missing value;
  mark it unverified and say what would confirm it.
* The reference is the original microcode running in `usim` (optionally
  cross-checked with `muir-sim`). Agreement between our own interpreter and
  compiled tiers proves nothing about correctness against the CADR.
* When documentation disagrees with System 100, record the discrepancy and
  test the selected machine.
* A world's own facts (its site, its paths, what its band expects of the
  network) come from that world's pinned sources and from observations of
  its band, recorded under `profiles/<world>/evidence/`.
* An unknown or unimplemented operation stops with a precise report. It is
  never silently substituted, and no unresolved `TODO` may silently change
  guest semantics.

## Licensing and dependencies

* Project-owned code is MIT-licensed. Project-owned files use
  `SPDX-License-Identifier: MIT` and
  `Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>` in their existing
  comment syntax. Preserve an existing project copyright year range.
* Check provenance and license terms per file before importing code;
  preserve required copyright, attribution, and license notices. A
  reference implementation or test oracle is not automatically suitable for
  inclusion. The System 100 release, `muir-sys` and `muir-sim` are
  AGPLv3-or-later, and so are System 304's disk and sources (the `sys`
  `system-304` check-in and the amssite site files) by the owner's
  determination, LM-3 having published no statement for them: never copy
  their code into the MIT runtime; implement
  independently and reach the oracle only through an external interface.
  The runtime is built clean-room: a specification role reads each world's
  pinned sources (the System 100 release, System 304's two check-ins), the
  CADR hardware documents and usim's source (BSD-2; not
  `udiss.c`, `defmic*`, `qcom*`, `unfasl*` or `chaos/`, which are
  translations of AGPL material or of unstated licence) and writes profile
  tables and prose contracts (facts with citations, no source text). An
  implementation role works from those alone. It does not read any world's
  sources, the oracle code, or the microcode's source, listings or symbol
  files; it uses the addresses and names the profile tables record as cited
  facts. It may see microcode words a run executed, as data: the raw word,
  its decode, the differing state values, and the step and address.
  Diagnosing a divergence is specification-role work. Agent briefs state
  the role. Do
  not infer a permissive license for System 100 from the 1980 MIT snapshot.
  unkernel has mixed GPL/MIT components; reuse only files verified as
  MIT-compatible.
* Historical images and disks are data, not source. Never commit them,
  except the boot PROM and the microload's control-store and
  dispatch-memory contents, which are committed as AGPL test fixtures with
  their notice and `sources.lock` digests. Build products such as the
  compiled microload are never committed. The public page ships separate,
  digest-verified assets, each with its AGPL notice and corresponding
  source: the boot PROM and the compiled microload, and for each world its
  release disk, its Listener checkpoint and the release pack the file peer
  fetches on demand. The page's own look (fonts, images, styles) may use
  any material, System 100's included, bundled or loaded from elsewhere:
  it needs only its licence notice on the page, not a manifest entry,
  digest check or review. Only the machine's assets are verified, because
  the machine runs them. The page may also serve cadr-doom
  (github.com/stass/cadr-doom, GPL-2.0-only) and the Freedoom data it
  converts (BSD-3-Clause) as a separately licensed guest program: built
  from an optional input, never committed here, digest-checked like the
  machine's assets, listed with its notices, and uploaded into the
  machine only when the user runs it. Test fixtures are small,
  provenance-aware extracts.
  Each world's `profiles/<world>/sources.lock` records URL, revision/hash,
  license and role for every artifact.
* The machine implementation has no browser dependency and no runtime LLVM
  dependency. The browser host provides only platform services (display,
  storage, input, transport, Wasm instantiation); it never implements Lisp
  semantics. The reference simulator is a development tool, never part of
  the deployed runtime.

Development tools are a separate question. If a build or development tool is
missing, install it via homebrew or ask me to install it. Do not work around a
missing tool.

## Design

* Code should be simple and clean, never over-complicate things.
* **One semantic implementation.** T0, the microinstruction emulator, is
  the executable specification. Every faster tier is T0 specialised on
  data: it leaves exactly T0's state wherever control can leave it and is
  invalidated through the fetch source's generation. The Wasm emitter runs
  at build time only and is not part of the deployed runtime; it calls
  T0's operations and never bypasses the bus or memory bounds.
* **Weigh mechanism against what it buys.** Before adding a concept, state,
  option, limit or rule, name the concrete failure it prevents and how
  likely it is. If the gain is small, such as a rare tool quirk, a bound
  that other limits already imply, or a case a later stage covers properly,
  choose the smallest answer: document the limitation, skip the case or
  defer it. When fixing review findings keeps adding layers to the same
  mechanism, stop and ask whether the mechanism should exist at all.
* **Judge complexity by the model a maintainer must understand.** Compare the
  concepts, entities, independently varying states, ownership rules and
  coordination obligations a change introduces with those it removes across
  the whole system. Lines of code are a useful proxy for review effort, not
  an acceptance gate. A larger module is a win when it replaces scattered
  mechanisms with one clear owner and fewer rules for its callers. Moving
  the same obligations behind a new interface does not remove them.
* **Human readability is a requirement.** Another developer must understand
  purpose, data flow, invariants and failure paths without reconstructing
  the implementation or reading the conversation.
* If a design starts getting too complicated or convoluted, or accumulates a
  lot of edge cases, stop and re-evaluate the big picture. A pile of special
  cases is usually a symptom that the architecture is wrong: step back and ask
  whether changing the architecture would make the edge cases disappear rather
  than handling them one by one. A simpler design that eliminates a class of
  problems beats a clever one that patches each instance.
* **Open-ended enumeration is the smell; "by construction" is the fix.** The
  warning is a correctness argument that depends on remembering every caller,
  execution path or exception that must participate in a protocol. Each new
  caller can invalidate that argument. An explicit enum or exhaustive switch
  over a closed set of states can instead make a design easier to understand;
  spelling out necessary cases is not itself a defect. When review keeps
  finding missing participants or exceptions, stop adding entries. Ask what makes
  the enumeration necessary at all, and change that instead, so the property
  holds *by construction* rather than by exclusion: make the illegal state
  unrepresentable, make the invariant a derived fact nothing can destroy, make
  the one funnel the only way to reach the operation. Two questions get you
  there quickly -- "what is this list protecting?" and "what would make the
  list empty?" Prefer the answer that deletes mechanism over the one that adds
  it; a fix that is wider but shallower (many mechanical call-site edits, each
  failing loudly if wrong) beats one that is narrow but deep (a small clever
  interlock whose failures are schedule-dependent).

## Untrusted input

* Treat images, bands, disks, FEFs, QFASL files and generated modules as
  untrusted. Validate arithmetic, tags, addresses, geometry and termination
  before using them; bounds-check every decode, mapping, guest DMA and host
  bridge. Initialize all emitted bytes.
* The host controls capabilities: no guest-supplied URL or path access, no
  automatic LAN or host filesystem access, no telemetry by default. Limit
  disk/image sizes, CPU budgets and generated module sizes.

## Code

* The core and runtime build natively and for Wasm32 (linear memory, no
  required WasmGC). Use C (any standard the toolchain supports); Zig where
  it lets us reuse existing unkernel code; OCaml where its strengths pay
  off, provided its Wasm output meets the same no-WasmGC, shared
  linear-memory contract. Propose another language when it clearly fits
  better; do not introduce one without agreement. Keep host-specific
  behaviour in `src/host/` rather than spreading it through the runtime.
  TypeScript/ES modules for the browser worker and UI only.
* Use BSD-style `_t` typedefs for project-defined C types.
* Do not leave temporal or campaign-specific marks in code, comments, doc
  strings, specs or user-facing docs: no "now fixed", "previously broken",
  "as of <date>", "Wave 3", "Addressing BUG-12", "(fixed in commit abc123)".
  Code and docs describe the current state of the system; the why-and-when
  belongs in commit messages, which are read in temporal context.
* Source and build files, including headers and scripts, must be
  ASCII-only. Markdown prose is exempt. Enforce this in build checks and CI.
* Generated artifacts (decode tables, catalogs, docs) must be reproducible
  from their inputs.

## Ruby

Project-owned scripts, generators, test harnesses and development tools use
Ruby, POSIX shell or AWK. Scripts imported from elsewhere keep the language
they came in, with their original notices. Write Ruby that reads like the
problem: functional, idiomatic and small. The syntax floor is Ruby 3.2, so
use `_1` rather than `it`; CI runs the floor version so the floor is
enforced, not assumed. Every file starts with the SPDX MIT header and
`# frozen_string_literal: true`, uses two-space indentation, and is
ASCII-only like other source files.

Prefer:

* Immutable values: `Data.define`, frozen constants and configuration.
* Pure functions and pipelines: `then`, `Enumerable` and `Enumerator::Lazy`,
  `filter_map`, `each_with_object`, `sum`, `tally`, `group_by`, `zip`. No index
  loops.
* Small objects with one job, and `call`-style callables for steps so they
  compose.
* Keyword arguments for anything with more than two parameters, including
  case construction. No positional boolean flags.
* Pattern matching (`case ... in`) for shape-dependent logic, such as decoded
  words, FEF headers and trace records.
* Explicit errors under a project `Error` hierarchy. Raise; do not return
  `nil` to mean failure. Return `nil` only for "absent", and say so in the
  name (`find_` versus `fetch_`). A total decoder is the exception: it marks
  absent or undefined fields explicitly instead of raising.
* Endless methods for one-liners.
* `private` by default; expose the smallest surface.
* Binary strings via `String#b`, and explicit-endian `pack`/`unpack`
  directives (`v`, `V`, `S<`, `L<`).

Avoid:

* Mutating arguments or shared state, and `!` methods on anything you did not
  just create.
* `unless ... else`, nested ternaries and `and`/`or` as control flow.
* Broad `rescue`. Rescue the specific exceptions an operation expects, such
  as an `Errno` value mapped to an answer. A catch-all rescue appears only at
  a declared boundary that records the error as a result, such as a test
  harness's per-case boundary.
* Monkey patching core classes or gems; extend through wrapper objects.
* Classes that hold no state and only carry class methods. Write stateless
  operations as module functions.
* `eval`, `instance_eval` DSLs and `method_missing` on public interfaces.
  Rules and tables are plain values and procs. Binary record declarations
  (such as BinData) are the one sanctioned declarative DSL, confined to
  layout files.
* `Kernel#open`, `IO.read`, `IO.write`, `IO.readlines` and `IO.foreach` with
  a path built from data: a leading `|` runs a command. Use `File.open`,
  `File.read` and `File.binread`.

```ruby
# Bad
def legal_sizes(values)
  out = []
  for v in values
    out << v if v >= 512 && v <= 4096 && (v & (v - 1)).zero?
  end
  out
end

# Good
def legal_sizes(values) =
  values.select { power_of_two?(_1) && (512..4096).cover?(_1) }

private def power_of_two?(n) = n.positive? && (n & (n - 1)).zero?
```

Metaprogramming is allowed only to remove repetition that mirrors data, such
as accessors generated from a layout's field table, never to be clever.
Generated methods satisfy `respond_to?` and appear in `methods`; each
generated surface has a comment saying what it generates and a test that
calls a generated member. If plain code is within about 20% of the length,
write plain code.

Tests use Minitest. Test names describe behaviour, such as
`test_cdr_code_next_decodes_as_cdr_next`. Tests never reach the network;
fetching pinned sources is a separate, explicit tool step.

## Tests and sanitizers

* Write a detailed test suite as you add features. Document the actual build,
  test, and sanitizer commands alongside the build system; report
  unavailable or skipped checks explicitly.
* When fixing a non-trivial bug, write a regression test FIRST that exercises
  the broken path and confirm it actually fails against the unfixed tree. Only
  then apply the fix and re-run the test to confirm it now passes. A fix
  without a failing-then-passing test is not a fix - it is a guess that happens
  to compile. Trivial typo and one-line obvious-correct fixes are exempt;
  anything involving decoding, memory or tag handling, calls and frames,
  traps, GC, image parsing or code generation is not trivial.
* Every new instruction class or device register needs a unit test, a
  reference-derived vector (or a documented reason none is available), its
  `cadr.dl` entry, and defined behaviour for invalid input. Every faster
  tier needs a T0-equivalence test plus guard-failure and invalidation
  coverage. Every phase stays reproducible with T0 alone.
* Differential tests compare against the reference under fixed state and
  input; replaying two engines with an uncontrolled clock or input is not a
  valid test. Compare full architectural state bit for bit where the slice
  is deterministic; where policy intentionally differs, define the
  equivalence explicitly rather than loosening the comparison. Trap/retry
  and nonlocal exits compare the exact frame and PC.
* Fuzz disk, band, FEF and decoder parsers with libFuzzer under sanitizers
  and finite limits.
* Run the native suite under AddressSanitizer and UndefinedBehaviorSanitizer
  before landing changes touching memory, tags, image parsing, arithmetic,
  offsets or code generation. Treat any sanitizer report as a HIGH finding
  and fix the root cause. A skipped or unsupported sanitizer is not a
  passing check.
* Implementation subagents do not run sanitizer or fuzz suites. The
  coordinating session runs them once, on the integrated tree, before the
  work lands.
* Run tests in proportion to the change. While developing, run only the
  affected tests. Run the full suite once, last, on the tree about to be
  committed. After a later test-only edit, rerun only the affected test; a
  comment or documentation edit needs no rerun. Briefs to subagents and
  Codex state this rule.

## Committing

* This is a hobby project, not a production service. Scale the gates
  below to the risk: the emulator core, the microcode compiler and the
  parsers of untrusted input (disks, bands, packs, state images, FEFs)
  get all of them. The web page's look and wiring, documents, scripts and
  development tools get one code-review subagent pass and the tests they
  touch: no `aireview`, no re-review rounds, no sanitizer or fuzz run
  unless they touch C. Fix real bugs; do not harden cosmetic findings.
* Each solid progress should be committed in the git repository.
* History is linear: no merge commits. Land a branch by rebasing it onto
  the target and fast-forwarding (`git rebase`, then `git merge --ff-only`);
  `git pull` rebases. Resolve conflicts during the rebase, commit by commit.
* Before committing code, test that what you produced is high quality and that
  it works:
  - Launch a code-review subagent **FIRST**, before running tests. Ask it to
    enumerate bugs, design issues, AND security / information-leak concerns.
    Frame the security pass explicitly in the prompt - don't assume the agent
    will check on its own.
  - Ask the reviewer to check readability. Require specific functions or
    passages as evidence; formatting, comment count, and passing tests are
    insufficient. Address readability findings before committing. For an
    architectural change, require a before/after comparison of the concepts
    and maintenance obligations added and removed across the system; a
    line-count delta alone does not establish simplification.
  - Address every CRITICAL and HIGH finding before committing. Note MEDIUM
    findings in `TODO.md` or the commit message if not fixed.
* Each implementation stage also receives an external, read-only review run
  with `aireview` (`~/aireview`): Codex `gpt-6.1-sol` at reasoning effort
  `xhigh` first, switching to zai `zai-coding-plan/glm-5.3` with `--variant
  max`, with a warning, only when Codex is out of quota, rate limited, or
  refused by its content filter. The review output names the reviewer
  used. This supplements the required code-review subagent and covers the
  same correctness, design, security/information-leak, and readability
  criteria. Re-review substantive fixes before committing the stage. Report
  an unavailable or failed external review explicitly; never substitute any
  other provider, model, or reasoning level.

## Documents

[design.md](design.md) is the authoritative design and
[plan.md](plan.md) the implementation sequencing. Keep open work in
`TODO.md`; keep the contracts and reports listed in plan.md section 7
(`docs/machine-contract.md`, `docs/state-contract.md`,
`docs/compatibility.md`, `profiles/100/`) current as the work they describe
lands.

* For every major feature, write a design document first and reference it
  from design.md before implementation.
* **Specs describe the target design, in the present tense.** Edit them when
  the design changes, not to record what shipped, what was deferred, or which
  parts are not built yet - that belongs in `TODO.md` or
  `docs/compatibility.md`. A design doc is never trimmed to match a partial
  implementation.
* **A design written ahead of its evidence marks what is unproven.** A value
  no observation has confirmed is labelled provisional and names the
  experiment that closes it; "E1 confirms" is written only once E1 has run.
  Each such value also says what the design does if the experiment cannot
  answer, so an unanswerable question has a safe default instead of
  blocking a gate.
* When a decision changes, edit it in place; git holds the history.
* `TODO.md` is split into categories (major initiatives, bugs by subsystem,
  security residuals, planned features). Each item has a `[Severity]` tag
  (Critical / High / Medium / Low) and a component pointer. Small items live
  inline as one- to few-line bullets. Larger initiatives fan out to category
  docs in `docs/todo-*.md` and are referenced from `TODO.md` by a
  one-paragraph summary. When an item is closed, delete it - git history is
  the record of completed work.
* `TODO.md` holds only work worth doing. Do not add an item for something
  not worth fixing, or for behaviour a design doc already states as a
  contract or limitation.
