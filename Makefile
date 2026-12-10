# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
#
# The webcadr build, for GNU make 3.81 or later. docs/build.md
# describes the targets, variables and outputs.
#
# One variant is built per invocation: VARIANT=native (default) or
# VARIANT=asan, each in its own directory under $(BUILD). The Wasm32 core is
# built separately in $(BUILD)/wasm. `make check` runs both variants through
# a sub-make.

# Tools. Each may be overridden on the command line.
ifeq ($(origin CC),default)
CC := clang
endif
# Homebrew's prefix (/opt/homebrew on Apple silicon, /usr/local on Intel
# Macs), asked of brew once per make; empty where brew is not installed.
# A tool installed by Homebrew's llvm or lld is the default for the Wasm
# tools and, on macOS, the archiver; without it, the one on the PATH.
ifeq ($(origin HOMEBREW_PREFIX),undefined)
HOMEBREW_PREFIX := $(shell brew --prefix 2>/dev/null)
endif
brew_tool = $(or $(wildcard $(HOMEBREW_PREFIX)/opt/$(1)/bin/$(2)),$(2))
WASM_CC    ?= $(call brew_tool,llvm,clang)
WASM_LD    ?= $(call brew_tool,lld,wasm-ld)
WASM_TOOLS ?= wasm-tools
NODE       ?= node
TSC        ?= tsc
ESBUILD    ?= esbuild
# libFuzzer ships with Homebrew LLVM, not with Apple clang.
FUZZ_CC    ?= $(WASM_CC)
RUBY       ?= ruby
# The pinned release artifacts (profiles/*/sources.lock), fetched by
# tools/fetch; never committed.
LM_SOURCES ?= var/sources
# A Doom bundle, as cadr-doom's tools/web-bundle writes it: web-release
# serves it under Demos (web/doom.ts) when set. Optional; never committed.
LM_DOOM    ?=
# The world whose release files the per-world rules build and check
# (docs/worlds.md 3.1): a directory of profiles/ with a world record. Its
# files are named after its release, sys-WORLD-0. System 100's pins have
# no suffix; another world's carry its name.
WORLD      ?= 100
RELEASE    := sys-$(WORLD)-0
WORLD_SUFFIX := $(if $(filter 100,$(WORLD)),,-$(WORLD))
WORLD_PIN    = web/$(1)$(WORLD_SUFFIX).json
COMMA      := ,
NM         ?= nm
# The POSIX awk that builds the unit-test registry and checks the core's
# symbols.
AWK        ?= awk

# The archiver. Apple's ar and libtool pad the archive's symbol table
# with bytes that vary from run to run, so two builds of liblm-core.a
# differ; on macOS the default is llvm-ar from the Homebrew LLVM that
# WASM_CC already needs. Elsewhere the system ar (GNU or LLVM) is used.
# Every archive is written with `D`, which zeroes member times and owners
# and fixes modes.
ifeq ($(origin AR),default)
ifeq ($(shell uname -s),Darwin)
AR := $(call brew_tool,llvm,llvm-ar)
endif
endif

# Apple's ld records object-file modification times unless this is set;
# other toolchains ignore it.
export ZERO_AR_DATE := 1

BUILD   ?= build
ifeq ($(strip $(BUILD)),)
$(error BUILD must not be empty)
endif
VARIANT ?= native
O := $(BUILD)/$(VARIANT)
W := $(BUILD)/wasm

# ISO C17. Under -std=c17 glibc and musl hide every POSIX declaration;
# _DEFAULT_SOURCE restores them (POSIX.1-2008 and the common BSD
# additions such as getentropy) for the hosted native build, and changes
# nothing on macOS. The Wasm core includes only the compiler's
# freestanding headers (-nostdlibinc), so the define cannot let it reach
# POSIX.
WARNINGS := -std=c17 -D_DEFAULT_SOURCE -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes \
	-Wmissing-prototypes -Wconversion -Wsign-conversion -Wdate-time -Werror

ifeq ($(VARIANT),native)
VARIANT_CFLAGS  := -O2
VARIANT_LDFLAGS :=
else ifeq ($(VARIANT),asan)
VARIANT_CFLAGS  := -O1 -g -fno-omit-frame-pointer \
	-fsanitize=address,undefined -fno-sanitize-recover=all
VARIANT_LDFLAGS := -fsanitize=address,undefined
else
$(error VARIANT must be native or asan, not '$(VARIANT)')
endif

NATIVE_CFLAGS = $(WARNINGS) $(VARIANT_CFLAGS) -Iinclude -MMD -MP $(CFLAGS)
NATIVE_LDFLAGS = $(VARIANT_LDFLAGS) $(LDFLAGS)

# The Wasm core has no C library: -nostdlibinc leaves only the compiler's
# freestanding headers, and wasm-ld rejects any undefined symbol not
# declared as an import. WASM_FEATURES pins the instruction set, so the
# module does not change with the compiler's default CPU; check-wasm
# validates against the same set (WASM_VALIDATE_FEATURES).
WASM_FEATURES := -mcpu=mvp -mbulk-memory -msign-ext -mmutable-globals \
	-mnontrapping-fptoint
WASM_VALIDATE_FEATURES := \
	wasm1,bulk-memory,sign-extension,mutable-global,saturating-float-to-int
# A frame past 24 KiB would crowd the 64 KiB stack (WASM_LDFLAGS). The
# largest frame is lm_band_decode's band_t, about 19 KiB, at the top of a
# boot.
WASM_CFLAGS := --target=wasm32 $(WASM_FEATURES) -ffreestanding -nostdlibinc \
	-Wframe-larger-than=24576 \
	-O2 $(WARNINGS) -Iinclude -MMD -MP
# T1's block region (docs/design-ucode-compiler.md 6.1, P6): the exported
# table's slots LM_T1_SLOT_BASE to LM_T1_SLOT_BASE + LM_T1_SLOT_COUNT - 1,
# left empty because the core's own functions are placed after them;
# check-wasm reads the region back.
T1_SLOT_BASE  := $(shell $(AWK) '$$2 == "LM_T1_SLOT_BASE" { print $$3 }' include/lm/t1_abi.h)
T1_SLOT_COUNT := $(shell $(AWK) '$$2 == "LM_T1_SLOT_COUNT" { print $$3 }' include/lm/t1_abi.h)
T1_TABLE_BASE := $(shell echo $$(($(T1_SLOT_BASE) + $(T1_SLOT_COUNT))))
WASM_LDFLAGS := --no-entry --stack-first -z stack-size=65536 --fatal-warnings \
	--export-table --table-base=$(T1_TABLE_BASE)

CORE_SRCS := $(wildcard src/core/*.c src/image/*.c src/isa/*.c src/cadr/*.c \
	src/peer/*.c src/observe/*.c)
LM_SRCS   := $(wildcard tools/lm/*.c)
# T1's emitter (docs/design-ucode-compiler.md 6.5): in lm and the unit
# tests, never in the core library or the Wasm core.
AOT_SRCS  := $(wildcard src/aot/*.c)
# The native host's parts (docs/chaosnet-peer.md section 2): the CHUDP
# socket. src/host/wasm.c is the Wasm core's.
HOST_SRCS := src/host/chudp_socket.c
TEST_SRCS := $(wildcard tests/unit/test_*.c)
WASM_SRCS := $(CORE_SRCS) src/host/wasm.c

CORE_OBJS := $(CORE_SRCS:%.c=$(O)/%.o)
LM_OBJS   := $(LM_SRCS:%.c=$(O)/%.o) $(HOST_SRCS:%.c=$(O)/%.o) $(AOT_SRCS:%.c=$(O)/%.o)
# The unit tests also cover the lockstep record, trace, event log, the
# micro-record machine and the CHUDP front end (tools/lm).
TEST_TOOL_SRCS := tools/lm/lockstep.c \
	tools/lm/tv_dump.c tools/lm/file.c \
	tools/lm/micro_record.c tools/lm/micro_machine.c tools/lm/image.c \
	tools/lm/cut.c tools/lm/measure.c tools/lm/peer_host.c \
	tools/lm/peer_chudp.c $(HOST_SRCS) tests/unit/small_disk.c \
	tests/unit/peer_guest.c
TEST_OBJS := $(TEST_SRCS:%.c=$(O)/%.o) $(O)/tests/unit/runner.o \
	$(TEST_TOOL_SRCS:%.c=$(O)/%.o) $(AOT_SRCS:%.c=$(O)/%.o)
WASM_OBJS := $(WASM_SRCS:%.c=$(W)/%.o)

CORE_LIB   := $(O)/liblm-core.a
LM_BIN     := $(O)/lm
TEST_BIN   := $(O)/lm-tests
WASM_CORE  := $(W)/lm-core.wasm

# Committed files produced by a generator. Each has a rule below that
# writes it under $(BUILD)/gen; `make generate` copies the results into the
# tree and `make check-generated` fails while any committed copy differs.
GENERATED := src/core/profile_id.h
GENERATED += include/lm/word_table.h
GENERATED += include/lm/disk_layout.h
GENERATED += src/isa/decode_tables.h
GENERATED += include/lm/address_layout.h
GENERATED += include/lm/fef_layout.h
GENERATED += include/lm/objects_table.h
GENERATED += include/lm/state_layout.h
GENERATED += include/lm/cadr_table.h
GENERATED += src/cadr/alu_table.h
GENERATED += src/cadr/microload_table.h
GENERATED += tests/unit/cadr_alu_vectors.h
GENERATED += profiles/100/catalog/catalog.json
GENERATED += profiles/100/catalog/frequency.txt
GENERATED += tools/lm/catalog_rows.h
GENERATED += profiles/100/evidence/H12-census.md
GENERATED += web/asset-manifest.ts
GENERATED += web/cadet-keys.ts
GENERATED += include/lm/site_table.h
GENERATED += include/lm/t1_abi.h

# The layout table with its rules (docs/profile-datalog.md section 4),
# which tools/gen-address-layout and tools/gen-objects-table read.
STRATA_LAYOUT := profiles/100/strata/layout.dl profiles/100/strata/documents.dl \
	$(addprefix profiles/100/strata/rules/,metadata.dl extracted.dl layout.dl)

# The cadr table with its rules (docs/profile-datalog.md section 4), which
# tools/gen-cadr-tables and tools/ucode-census read.
STRATA_CADR := profiles/100/strata/cadr.dl profiles/100/strata/documents.dl \
	$(addprefix profiles/100/strata/rules/,metadata.dl cadr.dl)

# The isa table with its rules (docs/profile-datalog.md section 4), which
# tools/gen-decode-tables and tools/gen-catalog read.
STRATA_ISA := profiles/100/strata/isa.dl profiles/100/strata/documents.dl \
	$(addprefix profiles/100/strata/rules/,metadata.dl extracted.dl isa.dl)

# The state-image table with the device table its program reads
# (docs/profile-datalog.md section 4), which tools/gen-state-layout reads.
STRATA_STATE_IMAGE := profiles/100/strata/state-image.dl profiles/100/strata/devices.dl \
	profiles/100/strata/documents.dl $(addprefix profiles/100/strata/rules/,metadata.dl devices.dl state-image.dl)

# The word table with its rules (docs/profile-datalog.md section 4), which
# tools/gen-word-table and tools/gen-profile-id read.
STRATA_WORD := profiles/100/strata/word.dl profiles/100/strata/documents.dl \
	$(addprefix profiles/100/strata/rules/,metadata.dl extracted.dl word.dl)

# The disk table with its rules (docs/profile-datalog.md section 4), which
# tools/gen-disk-layout reads.
STRATA_DISK := profiles/100/strata/disk.dl profiles/100/strata/documents.dl \
	$(addprefix profiles/100/strata/rules/,metadata.dl extracted.dl disk.dl)

# The objects table with its rules (docs/profile-datalog.md section 4), which
# tools/gen-objects-table reads.
STRATA_OBJECTS := profiles/100/strata/objects.dl profiles/100/strata/documents.dl \
	$(addprefix profiles/100/strata/rules/,metadata.dl extracted.dl objects.dl)

# The fef table with its rules (docs/profile-datalog.md section 4), which
# tools/gen-fef-layout and tools/gen-address-layout read.
STRATA_FEF := profiles/100/strata/fef.dl profiles/100/strata/documents.dl \
	$(addprefix profiles/100/strata/rules/,metadata.dl extracted.dl fef.dl)

# The io table with the cadr and device tables its program reads
# (docs/profile-datalog.md section 4), which tools/gen-address-layout reads.
STRATA_IO := $(addprefix profiles/100/strata/,io.dl cadr.dl devices.dl documents.dl) \
	$(addprefix profiles/100/strata/rules/,metadata.dl extracted.dl cadr.dl devices.dl io.dl)

# The ucode table with its rules (docs/profile-datalog.md section 4), which tools/gen-microload-table and tools/measure-boot read.
STRATA_UCODE := profiles/100/strata/ucode.dl profiles/100/strata/documents.dl \
	$(addprefix profiles/100/strata/rules/,metadata.dl extracted.dl ucode.dl)

# The misc table with its rules (docs/profile-datalog.md section 4), which
# tools/gen-decode-tables and tools/gen-catalog read.
STRATA_MISC := profiles/100/strata/misc.dl profiles/100/strata/documents.dl \
	$(addprefix profiles/100/strata/rules/,metadata.dl extracted.dl misc.dl)

.PHONY: all native wasm t1-module pin-t1-module web-t1 web web-release web-release-files web-doom web-checkpoint pin-web-checkpoint pin-web-pack listener-checkpoint-build source-archive source-archive-if-absent generate clean serve-web
.PHONY: check check-dev check-native check-asan check-unit check-wasm check-web check-web-browser check-ascii \
	check-symbols
.PHONY: check-ucode-labels check-generated check-tools check-repro check-release-disk check-t1
.PHONY: check-seeded check-microload-fixtures check-profile-tables check-micro-lockstep check-boot-screen check-replay-screen check-time-replay check-g2 check-g2w check-web-screen measure-boot check-s4-errors check-s4-gc check-s4-windows check-s4-peer check-s4-peer-files check-s4-peer-lockstep check-s4-pointer check-mouse-lockstep pack check-pack check-world fuzz FORCE

all: native wasm

native: $(LM_BIN) $(TEST_BIN)

wasm: $(WASM_CORE)

# Native objects and binaries.

$(O)/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(NATIVE_CFLAGS) -c -o $@ $<

# A list of the sources each output directory was built from. It changes
# only when a source file is added or removed, which relinks the outputs
# so a deleted file's object does not linger in them.
$(O)/sources.list $(W)/sources.list: FORCE
	@mkdir -p $(@D)
	@printf '%s\n' $(if $(filter $(W)/%,$@),$(WASM_SRCS),$(CORE_SRCS) $(LM_SRCS) $(HOST_SRCS) $(AOT_SRCS) $(TEST_SRCS)) > $@.tmp
	@cmp -s $@.tmp $@ && rm $@.tmp || mv $@.tmp $@

$(CORE_LIB): $(CORE_OBJS) $(O)/sources.list
	rm -f $@
	$(AR) rcsD $@ $(CORE_OBJS)

$(LM_BIN): $(LM_OBJS) $(CORE_LIB) $(O)/sources.list
	$(CC) $(NATIVE_LDFLAGS) -o $@ $(LM_OBJS) $(CORE_LIB)

# The runner's test table, collected from the LM_TEST lines of the tests.
# It is rebuilt on every run and replaced only when it changes, so adding or
# deleting a test or a test file updates it. /dev/null keeps awk off stdin
# when there are no test files.
$(O)/tests/registry.h: FORCE
	@mkdir -p $(@D)
	@$(AWK) -f tests/unit/registry.awk /dev/null $(TEST_SRCS) > $@.tmp
	@cmp -s $@.tmp $@ && rm $@.tmp || mv $@.tmp $@

$(O)/tests/unit/runner.o: $(O)/tests/registry.h
$(O)/tests/unit/runner.o: NATIVE_CFLAGS += -I$(O)/tests

$(TEST_BIN): $(TEST_OBJS) $(CORE_LIB) $(O)/sources.list
	$(CC) $(NATIVE_LDFLAGS) -o $@ $(TEST_OBJS) $(CORE_LIB)

# The Wasm32 core.

$(W)/%.o: %.c
	@mkdir -p $(@D)
	$(WASM_CC) $(WASM_CFLAGS) -c -o $@ $<

$(WASM_CORE): $(WASM_OBJS) $(W)/sources.list
	$(WASM_LD) $(WASM_LDFLAGS) -o $@ $(WASM_OBJS)

# Generated files. The rules always run, so a check never trusts an old
# output.

$(BUILD)/gen/src/core/profile_id.h: $(STRATA_WORD) FORCE
	@mkdir -p $(@D)
	$(RUBY) tools/gen-profile-id profiles/100 > $@.tmp
	mv $@.tmp $@

$(BUILD)/gen/include/lm/word_table.h: $(STRATA_WORD) FORCE
	@mkdir -p $(@D)
	$(RUBY) tools/gen-word-table profiles/100 > $@.tmp
	mv $@.tmp $@

$(BUILD)/gen/include/lm/disk_layout.h: $(STRATA_DISK) FORCE
	@mkdir -p $(@D)
	$(RUBY) tools/gen-disk-layout profiles/100 > $@.tmp
	mv $@.tmp $@

$(BUILD)/gen/src/isa/decode_tables.h: $(STRATA_ISA) $(STRATA_MISC) FORCE
	@mkdir -p $(@D)
	$(RUBY) tools/gen-decode-tables profiles/100 > $@.tmp
	mv $@.tmp $@

$(BUILD)/gen/include/lm/address_layout.h: $(STRATA_LAYOUT) $(STRATA_FEF) $(STRATA_IO) FORCE
	@mkdir -p $(@D)
	$(RUBY) tools/gen-address-layout profiles/100 > $@.tmp
	mv $@.tmp $@

$(BUILD)/gen/include/lm/fef_layout.h: $(STRATA_FEF) FORCE
	@mkdir -p $(@D)
	$(RUBY) tools/gen-fef-layout profiles/100 > $@.tmp
	mv $@.tmp $@

$(BUILD)/gen/include/lm/objects_table.h: $(STRATA_OBJECTS) $(STRATA_LAYOUT) FORCE
	@mkdir -p $(@D)
	$(RUBY) tools/gen-objects-table profiles/100 > $@.tmp
	mv $@.tmp $@

$(BUILD)/gen/include/lm/state_layout.h: $(STRATA_STATE_IMAGE) FORCE
	@mkdir -p $(@D)
	$(RUBY) tools/gen-state-layout profiles/100 docs/state-contract.md > $@.tmp
	mv $@.tmp $@

$(BUILD)/gen/include/lm/cadr_table.h: $(STRATA_CADR) FORCE
	@mkdir -p $(@D)
	$(RUBY) tools/gen-cadr-tables profiles/100 > $@.tmp
	mv $@.tmp $@

$(BUILD)/gen/src/cadr/alu_table.h: $(STRATA_CADR) FORCE
	@mkdir -p $(@D)
	$(RUBY) tools/gen-cadr-tables --alu-table profiles/100 > $@.tmp
	mv $@.tmp $@

$(BUILD)/gen/src/cadr/microload_table.h: $(STRATA_UCODE) FORCE
	@mkdir -p $(@D)
	$(RUBY) tools/gen-microload-table profiles/100 > $@.tmp
	mv $@.tmp $@

$(BUILD)/gen/tests/unit/cadr_alu_vectors.h: $(STRATA_CADR) FORCE
	@mkdir -p $(@D)
	$(RUBY) tools/gen-cadr-tables --alu-vectors profiles/100 > $@.tmp
	mv $@.tmp $@

$(BUILD)/gen/profiles/100/catalog/catalog.json: $(STRATA_ISA) $(STRATA_MISC) FORCE
	@mkdir -p $(@D)
	$(RUBY) tools/gen-catalog profiles/100 > $@.tmp
	mv $@.tmp $@

$(BUILD)/gen/profiles/100/catalog/frequency.txt: $(STRATA_ISA) $(STRATA_MISC) FORCE
	@mkdir -p $(@D)
	$(RUBY) tools/gen-catalog --frequency profiles/100 > $@.tmp
	mv $@.tmp $@

# The rows come from the catalog this run generates, not the committed
# one, so one `make generate` leaves the two consistent.
$(BUILD)/gen/tools/lm/catalog_rows.h: $(BUILD)/gen/profiles/100/catalog/catalog.json
	@mkdir -p $(@D)
	$(RUBY) tools/gen-catalog-rows $< > $@.tmp
	mv $@.tmp $@

$(BUILD)/gen/profiles/100/evidence/H12-census.md: $(STRATA_CADR) FORCE
	@mkdir -p $(@D)
	$(RUBY) tools/ucode-census profiles/100 tests/fixtures/100/microload > $@.tmp
	mv $@.tmp $@

# One --world per world record, the default (System 100) first.
MANIFEST_WORLDS := profiles/100/world.json,web/release-pack.json,web/listener-checkpoint.json \
	profiles/304/world.json,web/release-pack-304.json,web/listener-checkpoint-304.json
$(BUILD)/gen/web/asset-manifest.ts: $(subst $(COMMA), ,$(MANIFEST_WORLDS)) profiles/100/sources.lock \
		profiles/304/sources.lock profiles/sites.json web/t1-module.json tools/gen-asset-manifest
	@mkdir -p $(@D)
	$(RUBY) tools/gen-asset-manifest --t1 web/t1-module.json $(addprefix --world ,$(MANIFEST_WORLDS)) > $@.tmp
	mv $@.tmp $@

$(BUILD)/gen/web/cadet-keys.ts: profiles/100/strata/keyboard.dl profiles/100/strata/documents.dl \
		$(addprefix profiles/100/strata/rules/,metadata.dl keyboard.dl) tools/gen-keymap \
		tools/lib/lm/keyboard.rb tools/lib/lm/strata_table.rb tools/lib/lm/error.rb FORCE
	@mkdir -p $(@D)
	$(RUBY) tools/gen-keymap profiles/100 > $@.tmp
	mv $@.tmp $@

# Every file of src/aot is an input: the version is their SHA-256.
$(BUILD)/gen/include/lm/t1_abi.h: tools/gen-t1-abi tools/lib/lm/t1_abi.rb tools/lib/lm/error.rb FORCE
	@mkdir -p $(@D)
	$(RUBY) tools/gen-t1-abi src/aot > $@.tmp
	mv $@.tmp $@

$(BUILD)/gen/include/lm/site_table.h: profiles/sites.json tools/gen-sites tools/lib/lm/gen/site_table.rb \
		tools/lib/lm/error.rb FORCE
	@mkdir -p $(@D)
	$(RUBY) tools/gen-sites profiles/sites.json > $@.tmp
	mv $@.tmp $@

generate: $(GENERATED:%=$(BUILD)/gen/%)
	@for f in $(GENERATED); do \
		cmp -s $(BUILD)/gen/$$f $$f || cp $(BUILD)/gen/$$f $$f; \
	done

check-generated: $(GENERATED:%=$(BUILD)/gen/%)
	@for f in $(GENERATED); do \
		cmp -s $(BUILD)/gen/$$f $$f || { \
			echo "$$f is out of date: run make generate" >&2; exit 1; }; \
	done

# Checks. `check` is the full gate; `check-dev` is the same without the
# sanitizer variant, for implementation agents (CLAUDE.md). Do not combine
# a build target with check-native or check-asan in one parallel make: the
# sub-make and the outer make would write the same build directory.

check: check-dev check-asan

check-dev: check-ascii check-generated check-tools check-native check-wasm check-web

check-native:
	$(MAKE) VARIANT=native check-unit check-symbols

check-asan:
	$(MAKE) VARIANT=asan check-unit

# The unit tests, a smoke run of lm and the host-side tests of lm label,
# lm disasm, lm band and lm census, in the current VARIANT. The unit tests
# read the state-image samples, which are written fresh for each run.
check-unit: $(TEST_BIN) $(LM_BIN)
	rm -rf $(O)/state-image-seeds
	$(RUBY) tests/fuzz/state-image-seeds $(O)/state-image-seeds
	LM_STATE_IMAGE_SEEDS=$(O)/state-image-seeds WASM_TOOLS=$(WASM_TOOLS) $(TEST_BIN)
	@out=`$(LM_BIN) --version` && case "$$out" in "lm "*) ;; \
		*) echo "lm --version printed '$$out'" >&2; exit 1;; esac
	LM=$(LM_BIN) $(RUBY) -e 'ARGV.each { require File.expand_path(_1) }' \
		tests/integration/test_lm_label.rb tests/integration/test_lm_disasm.rb \
		tests/integration/test_lm_band.rb tests/integration/test_lm_census.rb \
		tests/integration/test_lm_micro.rb tests/integration/test_lm_ucensus.rb \
		tests/integration/test_micro_lockstep.rb tests/integration/test_lm_state.rb \
		tests/integration/test_lm_state_diff.rb tests/integration/test_lm_trace_compare.rb \
		tests/integration/test_lm_peer.rb tests/integration/test_lm_cli.rb
	LM=$(LM_BIN) WASM_TOOLS=$(WASM_TOOLS) $(RUBY) tests/integration/test_lm_compile.rb

# The self-test also instantiates T1's module for a control store whose
# every word is declined (lm dev compile), each word with the statistics bit,
# stop form S1, against the core's memory and table. MCR1's module, which
# make t1-module requires to equal the page's, must be the one
# web/t1-module.json pins, so an emitter change that changes it fails
# here until make pin-t1-module pins it again.
check-wasm: $(WASM_CORE) $(LM_BIN)
	rm -f $(W)/t1-mcr1.wasm
	$(LM_BIN) dev compile --control-store tests/fixtures/100/microload/mcr1.imem -o $(W)/t1-mcr1.wasm
	$(RUBY) tools/check-t1-pin web/t1-module.json $(W)/t1-mcr1.wasm
	tools/check-wasm-imports $(WASM_TOOLS) $(WASM_VALIDATE_FEATURES) \
		$(WASM_CORE) src/host/wasm-imports.txt
	rm -f $(W)/t1-declined.wasm
	$(RUBY) -e 'print([1 << 46].pack("Q<") * 16384)' > $(W)/t1-declined.imem
	$(LM_BIN) dev compile --control-store $(W)/t1-declined.imem -o $(W)/t1-declined.wasm
	$(NODE) tests/wasm/selftest.mjs $(WASM_CORE) tests/fixtures/100/microload/promh.mcr \
		$(T1_SLOT_BASE) $(T1_SLOT_COUNT) $(W)/t1-declined.wasm

# The browser page and the machine's worker (web/; design.md 10.3): each
# entry type-checked under its own library (DOM for the page, WebWorker
# for the worker) and bundled with its metafile, which check-web reads
# (WEB_STAGE).
# The assets the repository holds go beside them under assets/: the boot
# PROM and the AGPL's text (web/asset-manifest.ts names them). The page's
# typeface goes under fonts/ with its licence (web/fonts/README.md).
WEB_DIR    := $(BUILD)/web
WEB_TS     := $(wildcard web/*.ts)
WEB_FONTS  := $(wildcard web/fonts/*.woff2) web/fonts/OFL-IBM-Plex-Mono.txt
# The bundles are built under WEB_STAGE; tools/name-web-code then writes
# them, the pages, the style sheet and the core into WEB_DIR under
# content-hashed names, each file naming the others' hashed names, so a
# browser holding one build's index.html never loads another build's code
# (docs/build.md, Publishing). index.html stands for them all in make's
# view: the recipe touches it after the tool has written every file.
WEB_STAGE  := $(BUILD)/web-stage
WEB_CODE   := web/index.html web/licenses.html web/style.css $(WEB_STAGE)/main.js $(WEB_STAGE)/licenses.js \
	$(WEB_STAGE)/worker.js $(WASM_CORE)
WEB_FILES  := $(WEB_DIR)/index.html \
	$(WEB_DIR)/assets/promh.mcr $(WEB_DIR)/assets/COPYING.AGPL-3.0.txt \
	$(WEB_DIR)/ucode-labels-323.txt \
	$(patsubst web/fonts/%,$(WEB_DIR)/fonts/%,$(WEB_FONTS))

web: $(WEB_FILES)

# The Inside view's microcode routine names (docs/inside-view.md 7.2):
# the profile table, page material served beside the page under a fixed
# name (web/micro-labels.ts LABELS_FILE), which the page checks on load.
$(WEB_DIR)/ucode-labels-323.txt: profiles/100/ucode-labels.txt
	@mkdir -p $(@D)
	cp $< $@

$(WEB_STAGE)/main.js: $(WEB_TS) web/tsconfig.json
	@mkdir -p $(WEB_STAGE)
	$(TSC) -p web/tsconfig.json
	$(ESBUILD) web/main.ts --bundle --format=esm --target=es2022 --log-level=warning \
		--metafile=$(WEB_STAGE)/main.meta.json --outfile=$@

# main.js's rule type-checks licenses.ts with the page (web/tsconfig.json).
$(WEB_STAGE)/licenses.js: $(WEB_STAGE)/main.js
	$(ESBUILD) web/licenses.ts --bundle --format=esm --target=es2022 --log-level=warning --outfile=$@

$(WEB_STAGE)/worker.js: $(WEB_TS) web/tsconfig.worker.json
	@mkdir -p $(WEB_STAGE)
	$(TSC) -p web/tsconfig.worker.json
	$(ESBUILD) web/worker.ts --bundle --format=esm --target=es2022 --log-level=warning \
		--metafile=$(WEB_STAGE)/worker.meta.json --outfile=$@

$(WEB_DIR)/index.html: $(WEB_CODE) tools/name-web-code
	@mkdir -p $(WEB_DIR)
	$(RUBY) tools/name-web-code --out $(WEB_DIR) $(WEB_CODE)
	touch $@

$(WEB_DIR)/fonts/%: web/fonts/%
	@mkdir -p $(@D)
	cp $< $@

$(WEB_DIR)/assets/promh.mcr: tests/fixtures/100/microload/promh.mcr
	@mkdir -p $(@D)
	cp $< $@

$(WEB_DIR)/assets/COPYING.AGPL-3.0.txt: tests/fixtures/COPYING.AGPL-3.0
	@mkdir -p $(@D)
	cp $< $@

# The page with the release files beside it, the tree that is published
# (design.md 15): the release disk and the release's source archive, the
# corresponding source of every asset, copied unchanged from LM_SOURCES
# (they are not in the repository), the Listener checkpoint built from
# the disk, T1's module compiled from the microload the disk loads
# (web-t1), and the release pack built from the archive (make pack), which
# the page fetches on demand (docs/chaosnet-peer.md 6.5). The copies, the
# checkpoint, the module and the pack are then checked against the
# manifest's sizes and digests, which the page shows, so a tree serving
# another revision of any of them is refused here. (The worker checks the
# disk, the checkpoint and the module again before use; nothing loads the
# archive.) Beside them goes the Inside view's function-name table, page
# material walked from the disk's band (tools/gen-function-names,
# docs/inside-view.md 3.4, a few seconds); the same test walks the disk
# again and requires the same bytes. web-release-files copies and checks
# the release files alone, and the checkpoint and the module only if they
# are built: check-web runs it, so a check never starts the checkpoint's
# 9-minute build or links lm beside check-native. web-release-files's
# release files are WORLD's; web-release builds and copies every world's
# (RELEASE_WORLDS), each world's checkpoint and release files in turn, so
# the published tree serves every system the page's World picker offers
# (docs/worlds.md 3.6), and the page fetches a world's only when it starts.
RELEASE_FILES := disk-$(RELEASE).img.gz $(RELEASE).tar.gz
FUNCTION_NAMES := $(WEB_DIR)/function-names-$(RELEASE).json
RELEASE_WORLDS := 100 304

web-release: web web-t1 web-doom
	@for w in $(RELEASE_WORLDS); do \
		$(MAKE) --no-print-directory web-checkpoint web-release-files WORLD=$$w || exit 2; \
	done

# Doom under Demos (web/doom.ts): LM_DOOM's bundle copied to assets/doom/
# with its files.json (tools/gen-doom-index), the list the page offers
# Doom from and checks each file against. Without LM_DOOM the tree has no
# assets/doom/, and the page no Doom.
DOOM_DIR := $(WEB_DIR)/assets/doom
web-doom:
	rm -rf $(DOOM_DIR)
ifneq ($(LM_DOOM),)
	@for f in doom.lisp NOTICE COPYING; do \
		[ -f "$(LM_DOOM)/$$f" ] || { echo "web-doom: no $(LM_DOOM)/$$f (set LM_DOOM to a web-bundle directory)" >&2; exit 2; }; \
	done
	mkdir -p $(DOOM_DIR)
	cp "$(LM_DOOM)"/*.lisp "$(LM_DOOM)"/*.qfasl "$(LM_DOOM)"/*.map "$(LM_DOOM)"/*.spr "$(LM_DOOM)"/*.pic "$(LM_DOOM)"/NOTICE "$(LM_DOOM)"/COPYING $(DOOM_DIR)/
	$(RUBY) tools/gen-doom-index $(DOOM_DIR) > $(DOOM_DIR)/files.json.tmp
	mv $(DOOM_DIR)/files.json.tmp $(DOOM_DIR)/files.json
endif

# T1's module as the page's asset (docs/design-ucode-compiler.md 6.5, 7;
# design.md 9.3, decision O4), built by t1-module from the release disk
# and checked against its pin, web/t1-module.json, whose size and SHA-256
# the manifest gives the page. pin-t1-module pins a module an emitter
# change has changed, from MCR1's control-store form, which needs no disk
# and gives the same bytes (t1-module checks that they are). Beside the page
# goes the set of words the module compiles (tools/gen-t1-words,
# docs/inside-view.md 7.2), from the emitter report of the control-store
# compile, whose module is the one served.
web-t1: t1-module
	$(RUBY) tools/check-t1-pin web/t1-module.json $(T1_MODULE)
	@mkdir -p $(WEB_DIR)/assets
	cp $(T1_MODULE) $(WEB_DIR)/assets/lm-t1.wasm
	$(RUBY) tools/gen-t1-words $(T1_MODULE) $(T1_REPORT) $(WEB_DIR)/ucode-compiled-323.bin

pin-t1-module: $(LM_BIN)
	@mkdir -p $(T1_WORK)
	rm -f $(T1_WORK)/pin.wasm
	$(LM_BIN) dev compile --control-store tests/fixtures/100/microload/mcr1.imem -o $(T1_WORK)/pin.wasm
	$(RUBY) tools/check-t1-pin --repin web/t1-module.json $(T1_WORK)/pin.wasm
	rm -f $(T1_WORK)/pin.wasm

web-release-files: web
	@for f in $(RELEASE_FILES); do \
		if [ ! -f "$(LM_SOURCES)/$$f" ]; then echo "web-release: no $(LM_SOURCES)/$$f (set LM_SOURCES)" >&2; exit 2; fi; \
		cp "$(LM_SOURCES)/$$f" $(WEB_DIR)/assets/ || exit 2; \
	done
	$(MAKE) --no-print-directory pack
	cp "$(PACK)" $(WEB_DIR)/assets/
	$(RUBY) tools/gen-function-names --world $(WORLD) "$(LM_SOURCES)/disk-$(RELEASE).img.gz" > $(FUNCTION_NAMES).tmp
	mv $(FUNCTION_NAMES).tmp $(FUNCTION_NAMES)
	WEB_BUILD=$(WEB_DIR) LM_SOURCES="$(LM_SOURCES)" WORLD=$(WORLD) $(NODE) --test \
		--test-name-pattern='^the release build serves' tests/web/assets.test.mjs tests/web/function-names.test.mjs

# The Listener checkpoint (design.md 11.2, decision O8), built headlessly:
# lm boot runs WORLD's release disk from LM_SOURCES (decompressed under
# BUILD) to the pin's boundary twice, in parallel; the two images and
# screens must be byte-identical and match the world's pin,
# web/listener-checkpoint.json or web/listener-checkpoint-WORLD.json
# (tools/build-listener-checkpoint), whose event log and boundary are the
# world record's checkpoint (tools/gen-asset-manifest checks that).
# About 9 minutes for System 100, 4 for System 304. lm is a
# prerequisite, so the checkpoint a release serves was built, and checked
# against its pin, by the lm of the commit that publishes it; the page
# names that commit's builder as part of the checkpoint's source. A build
# after an engine change that changes the image fails until
# pin-web-checkpoint pins it again, after a person has looked at the
# screen the build leaves in its work directory.
# The pin's file name; tools/build-listener-checkpoint refuses another.
LISTENER_CHECKPOINT := $(WEB_DIR)/assets/listener-$(RELEASE).state
LISTENER_PIN        := $(call WORLD_PIN,listener-checkpoint)
LISTENER_WORK       := $(BUILD)/listener-checkpoint$(WORLD_SUFFIX)
LISTENER_INPUTS     := $(LISTENER_PIN) tools/build-listener-checkpoint \
	tests/fixtures/$(WORLD)/listener-checkpoint.events tests/fixtures/100/microload/promh.mcr

web-checkpoint: $(LISTENER_CHECKPOINT)

$(LISTENER_CHECKPOINT): $(LISTENER_INPUTS) $(LM_BIN)
	$(MAKE) --no-print-directory listener-checkpoint-build LISTENER_REPIN=

pin-web-checkpoint: | $(LM_BIN)
	$(MAKE) --no-print-directory listener-checkpoint-build LISTENER_REPIN=--repin

listener-checkpoint-build:
	@if [ ! -f "$(LM_SOURCES)/disk-$(RELEASE).img.gz" ]; then \
		echo "web-checkpoint: no disk-$(RELEASE).img.gz in $(LM_SOURCES) (set LM_SOURCES)" >&2; exit 2; fi
	@mkdir -p $(LISTENER_WORK) $(WEB_DIR)/assets
	gzip -dc "$(LM_SOURCES)/disk-$(RELEASE).img.gz" > $(LISTENER_WORK)/disk.img
	$(RUBY) tools/build-listener-checkpoint --lm $(LM_BIN) --prom tests/fixtures/100/microload/promh.mcr \
		--disk $(LISTENER_WORK)/disk.img --pin $(LISTENER_PIN) --work $(LISTENER_WORK) \
		--out $(LISTENER_CHECKPOINT) $(LISTENER_REPIN)
	rm -f $(LISTENER_WORK)/disk.img

# T1's module (docs/design-ucode-compiler.md 6.5): emitted by two boots of
# the release disk, which must give the same bytes, the same as the
# control-store form gives for MCR1's committed contents, and validated
# against WebAssembly 1.0; the control-store compile also writes its
# report (T1_REPORT), the compiled words web-t1 serves. lm dev compile
# refuses a module over the bound, which fails the build.
T1_WORK   := $(BUILD)/t1
T1_MODULE := $(T1_WORK)/lm-t1.wasm
T1_REPORT := $(T1_WORK)/report.txt
T1_COMPILE = $(LM_BIN) dev compile --prom tests/fixtures/100/microload/promh.mcr

# The release disk is decompressed into a private directory that mktemp
# makes, never a predictable path, and the trap removes it whether the two
# compiles succeed, fail or are interrupted.
t1-module: $(LM_BIN)
	@if [ ! -f "$(LM_SOURCES)/disk-sys-100-0.img.gz" ]; then \
		echo "t1-module: no disk-sys-100-0.img.gz in $(LM_SOURCES) (set LM_SOURCES)" >&2; exit 2; fi
	@mkdir -p $(T1_WORK)
	rm -f $(T1_WORK)/first.wasm $(T1_WORK)/second.wasm $(T1_WORK)/mcr1.wasm $(T1_MODULE) $(T1_REPORT)
	disk=$$(mktemp -d "$(T1_WORK)/disk.XXXXXX") || exit 1; \
	trap 'rm -f "$$disk/disk.img"; rmdir "$$disk"' EXIT; \
	trap 'exit 1' HUP INT TERM; \
	gzip -dc "$(LM_SOURCES)/disk-sys-100-0.img.gz" > "$$disk/disk.img" && \
	$(T1_COMPILE) --disk "$$disk/disk.img" -o $(T1_WORK)/first.wasm && \
	$(T1_COMPILE) --disk "$$disk/disk.img" -o $(T1_WORK)/second.wasm
	$(LM_BIN) dev compile --control-store tests/fixtures/100/microload/mcr1.imem -o $(T1_WORK)/mcr1.wasm --report $(T1_REPORT)
	cmp $(T1_WORK)/first.wasm $(T1_WORK)/second.wasm
	cmp $(T1_WORK)/first.wasm $(T1_WORK)/mcr1.wasm
	$(WASM_TOOLS) validate --features=-all,wasm1 $(T1_WORK)/first.wasm
	mv $(T1_WORK)/first.wasm $(T1_MODULE)
	rm -f $(T1_WORK)/second.wasm $(T1_WORK)/mcr1.wasm

# The worker's run loop and message checks under Node, over a scripted
# core, and the bundles' check that the page never runs the core. The page
# checked has web-release's files when every one is in LM_SOURCES.
check-web: web
	@ready=1; for f in $(RELEASE_FILES); do [ -f "$(LM_SOURCES)/$$f" ] || ready=0; done; \
	if [ $$ready = 1 ]; then $(MAKE) --no-print-directory web-release-files; fi
	WEB_BUILD=$(WEB_DIR) WEB_STAGE=$(WEB_STAGE) LM_SOURCES="$(LM_SOURCES)" $(NODE) --test $(wildcard tests/web/*.test.mjs)

# The browser tests (plan.md S5.7b): the page from web-release's tree,
# served on 127.0.0.1 and driven in Playwright's headless Chromium,
# Firefox and WebKit through its test hook; the G3 subset is checked
# against lm boot from the same checkpoint. Not part of check: each test
# skips, saying what is missing, without Playwright (npm ci --prefix
# web), a browser in PLAYWRIGHT_BROWSERS_PATH or the release files and
# the Listener checkpoint (make web-release). BROWSERS picks browsers.
# With the release files present it builds T1's module (web-t1), so the
# suite runs with the module in force.
check-web-browser: web $(LM_BIN)
	@ready=1; for f in $(RELEASE_FILES); do [ -f "$(LM_SOURCES)/$$f" ] || ready=0; done; \
	if [ $$ready = 1 ]; then $(MAKE) --no-print-directory web-t1 web-release-files; fi
	@for w in $(filter-out $(WORLD),$(RELEASE_WORLDS)); do \
		if [ -f "$(LM_SOURCES)/disk-sys-$$w-0.img.gz" ] && [ -f "$(LM_SOURCES)/sys-$$w-0.tar.gz" ]; then \
			$(MAKE) --no-print-directory web-release-files WORLD=$$w || exit 2; fi; \
	done
	WEB_BUILD=$(WEB_DIR) LM=$(LM_BIN) $(NODE) --test --test-concurrency=1 $(wildcard tests/browser/*.test.mjs)

# Serves the page with the release files (web-release) on
# 127.0.0.1:$(WEB_PORT) from the browser harness's static server, which
# serves the Range requests the lazy pack needs, for a manual smoke test.
WEB_PORT   ?= 8000

serve-web: web-release
	exec $(NODE) tests/browser/static-server.mjs $(WEB_DIR) $(WEB_PORT)

check-ascii:
	$(RUBY) tools/check-ascii

# Every external symbol the core library defines carries the project
# prefix lm_ (with the leading underscore some platforms add), so the
# core's internal interface cannot collide with an embedder's names.
# Run inside check-native's sub-make, which builds the library; not in the
# asan variant, whose instrumentation adds its own globals. lm_version must be
# among the names read, so an nm whose output the filter cannot parse
# fails instead of passing.
check-symbols: $(CORE_LIB)
	@$(NM) -g --defined-only $(CORE_LIB) > $(O)/core-symbols.txt \
		2> $(O)/core-symbols.err || { cat $(O)/core-symbols.err >&2; exit 1; }
	@bad=`$(AWK) 'NF == 3 { sub(/^_/, "", $$3); if ($$3 == "lm_version") seen = 1; \
		else if ($$3 !~ /^lm_/) print $$3 } END { if (!seen) print "(no lm_version)" }' \
		$(O)/core-symbols.txt`; test -z "$$bad" || \
		{ echo "unprefixed core symbols:" $$bad >&2; exit 1; }

check-tools:
	$(RUBY) -e 'ARGV.each { require File.expand_path(_1) }' \
		$(wildcard tests/tools/test_*.rb)

# Builds everything twice from clean, in two build directories of the same
# checkout, and requires the outputs to be byte-identical. It catches
# output that depends on the build directory, not output
# that depends on the checkout's path, the host or the user. Each build's
# lm also compiles MCR1's control store, which gives the page's T1 module.
REPRO_OUTPUTS := native/lm native/lm-tests native/liblm-core.a wasm/lm-core.wasm lm-t1.wasm

check-repro:
	rm -rf $(BUILD)/repro
	$(MAKE) VARIANT=native BUILD=$(BUILD)/repro/a all
	$(MAKE) VARIANT=native BUILD=$(BUILD)/repro/b all
	for d in a b; do $(BUILD)/repro/$$d/native/lm dev compile --control-store \
		tests/fixtures/100/microload/mcr1.imem -o $(BUILD)/repro/$$d/lm-t1.wasm || exit 1; done
	@for f in $(REPRO_OUTPUTS); do \
		cmp $(BUILD)/repro/a/$$f $(BUILD)/repro/b/$$f || exit 1; \
	done
	@echo "check-repro: $(REPRO_OUTPUTS) are byte-identical"

# lm label and lm band on the unpacked release disk, checked against the
# facts in profiles/100/evidence/E11.md. Not part of check: the image is not
# in the repository. Skipped, with a message, when RELEASE_DISK does not exist.
RELEASE_DISK ?= var/ref/disk-sys-100-0.img

check-release-disk: $(LM_BIN)
	@if [ -f "$(RELEASE_DISK)" ]; then \
		LM=$(LM_BIN) RELEASE_DISK="$(RELEASE_DISK)" $(RUBY) -e \
			'ARGV.each { require File.expand_path(_1) }' \
			tests/integration/test_release_label.rb \
			tests/integration/test_release_band.rb \
			tests/integration/test_release_census.rb; \
	else \
		echo "check-release-disk: skipped: no image at $(RELEASE_DISK) (set RELEASE_DISK)"; \
	fi

# The seeded failures of the state image readers (docs/state-contract.md
# 7, Reader rules): for each reader rule, the C reader built with
# LM_STATE_SEEDED and the Ruby validator each leave out that rule's
# check, and the rule's sample test must then fail. Fails naming any
# rule whose seed the test did not catch.
SEEDED := $(BUILD)/seeded
$(SEEDED)/state-image-seeded: tests/seeded/state_image_seeded.c $(CORE_SRCS) \
		$(wildcard include/lm/*.h src/core/*.h)
	@mkdir -p $(@D)
	$(CC) $(WARNINGS) -O1 -DLM_STATE_SEEDED -Iinclude -o $@ \
		tests/seeded/state_image_seeded.c $(CORE_SRCS)

# The cut harness's seed: the writer leaves MD out, and the harness must
# find the difference within the first CUT_SEEDED_STEPS steps after power-on.
CUT_SEEDED_STEPS := 100
CUT_SEEDED_SRCS := tests/seeded/cut_seeded.c tests/unit/small_disk.c tools/lm/cut.c \
	tools/lm/micro_machine.c tools/lm/peer_host.c tools/lm/image.c tools/lm/file.c
$(SEEDED)/cut-seeded: $(CUT_SEEDED_SRCS) $(CORE_SRCS) \
		$(wildcard include/lm/*.h src/core/*.h tools/lm/*.h tests/unit/*.h)
	@mkdir -p $(@D)
	$(CC) $(WARNINGS) -O1 -DLM_STATE_SEEDED -Iinclude -o $@ $(CUT_SEEDED_SRCS) $(CORE_SRCS)

# T1's seeds (include/lm/t1_seed.h, docs/design-ucode-compiler.md 11):
# the T1 unit tests and the microprogram writer built with LM_T1_SEEDED,
# which tests/seeded/t1-seeded runs once per seed, requiring the test
# named beside it to fail. The writer's programs need the release disk in
# LM_REF; without it those seeds are reported skipped.
T1_SEEDED_TESTS := tests/unit/test_cadr_t1.c tests/unit/test_aot.c
T1_PROGRAMS_SRCS := tests/wasm/t1_programs.c tools/lm/micro_machine.c tools/lm/file.c tools/lm/image.c \
	tools/lm/micro_record.c tools/lm/lockstep.c tools/lm/peer_host.c tools/lm/peer_chudp.c $(HOST_SRCS)
T1_SEEDED_DEPS := $(CORE_SRCS) $(AOT_SRCS) $(wildcard include/lm/*.h src/core/*.h src/cadr/*.h src/aot/*.h \
	tools/lm/*.h tests/unit/*.h)
$(SEEDED)/t1/registry.h: $(T1_SEEDED_TESTS)
	@mkdir -p $(@D)
	$(AWK) -f tests/unit/registry.awk $(T1_SEEDED_TESTS) > $@
$(SEEDED)/t1-tests: tests/seeded/t1_seed.c tests/unit/runner.c $(T1_SEEDED_TESTS) $(SEEDED)/t1/registry.h \
		$(T1_SEEDED_DEPS)
	$(CC) $(WARNINGS) -O1 -DLM_T1_SEEDED -Iinclude -Itests/unit -I$(SEEDED)/t1 -o $@ \
		tests/seeded/t1_seed.c tests/unit/runner.c $(T1_SEEDED_TESTS) $(CORE_SRCS) $(AOT_SRCS)
$(SEEDED)/t1-programs: tests/seeded/t1_seed.c $(T1_PROGRAMS_SRCS) $(T1_SEEDED_DEPS)
	@mkdir -p $(@D)
	$(CC) $(WARNINGS) -O1 -DLM_T1_SEEDED -Iinclude -o $@ tests/seeded/t1_seed.c $(T1_PROGRAMS_SRCS) \
		$(CORE_SRCS) $(AOT_SRCS)

check-seeded: $(SEEDED)/state-image-seeded $(SEEDED)/cut-seeded $(SEEDED)/t1-tests $(SEEDED)/t1-programs \
		$(WASM_CORE)
	WASM_TOOLS=$(WASM_TOOLS) tests/seeded/t1-seeded $(SEEDED)/t1-tests $(SEEDED)/t1-programs $(SEEDED)/t1 \
		"$(NODE)" $(WASM_CORE) tests/fixtures/100/microload/promh.mcr tests/fixtures/100/microload/mcr1.imem \
		"$${LM_REF:+$$LM_REF/disk-sys-100-0.img}"
	@$(SEEDED)/cut-seeded tests/fixtures/100/microload/promh.mcr $(CUT_SEEDED_STEPS); \
	if [ $$? -ne 1 ]; then echo "check-seeded: the cut harness did not catch MD left out" >&2; exit 1; fi
	rm -rf $(SEEDED)/state-image-samples
	$(RUBY) tests/fuzz/state-image-seeds $(SEEDED)/state-image-samples
	@uncaught=; for rule in `cut -d' ' -f2 $(SEEDED)/state-image-samples/MANIFEST | sort -u`; do \
		$(SEEDED)/state-image-seeded $(SEEDED)/state-image-samples $$rule 2>/dev/null; status=$$?; \
		if [ $$status -eq 0 ]; then uncaught="$$uncaught $$rule"; \
		elif [ $$status -eq 2 ]; then echo "check-seeded: cannot run $$rule" >&2; exit 1; fi; \
	done; \
	if [ -n "$$uncaught" ]; then echo "check-seeded: C reader: not caught:$$uncaught" >&2; exit 1; fi; \
	echo "check-seeded: C reader: every seed caught"
	$(RUBY) tests/seeded/state_image_seeded.rb

# Gate G1p: tools/micro-lockstep records the PROM's whole run, 1,352,365
# steps from power-on, on T0 and on the reference in LM_REF, and requires
# the records to be the same. The run directory, which holds microcode
# words, is made under LM_REF and kept for a second pass. Not part of
# check: it needs the reference build. Skipped, with a message, without it.
check-micro-lockstep: $(LM_BIN)
	@if [ -n "$$LM_REF" ] && [ -x "$$LM_REF/usim/usim" ]; then \
		dir=`mktemp -d "$$LM_REF/micro-lockstep.XXXXXX"` && \
		echo "check-micro-lockstep: run in $$dir/run" && \
		LM=$(LM_BIN) tools/micro-lockstep "$$dir/run"; \
	else \
		echo "check-micro-lockstep: skipped: LM_REF holds no usim build (reference/build-usim.sh)"; \
	fi

# The cold boot's screen against the reference's at one boundary
# (tests/integration/test_boot_screen.rb). Not part of check: it needs the
# reference build and runs both machines for minutes. Skipped, with a
# message, without it.
check-boot-screen: $(LM_BIN)
	LM=$(LM_BIN) $(RUBY) tests/integration/test_boot_screen.rb

check-replay-screen: $(LM_BIN)
	LM=$(LM_BIN) $(RUBY) tests/integration/test_replay_screen.rb

# A logged TIME answer replayed on T0 to the reference screen
# (tests/integration/test_time_replay.rb). Not part of check: it needs the
# reference build. Skipped, with a message, without it.
check-time-replay: $(LM_BIN)
	LM=$(LM_BIN) $(RUBY) tests/integration/test_time_replay.rb

# Gate G2: the typed session's whole state images, T0's against the
# reference's, at four checkpoints of the boot and the session
# (tests/integration/test_g2_images.rb). Not part of check: it needs the
# reference build and runs both machines for minutes. Skipped, with a
# message, without it.
check-g2: $(LM_BIN)
	LM=$(LM_BIN) $(RUBY) tests/integration/test_g2_images.rb

# S4.1: the error-handler session (tests/integration/test_s4_errors.rb):
# three errors at the Listener, each handled in the debugger, T0's whole
# state images against the reference's at a checkpoint after each and
# the last screens equal. Not part of check: it needs the reference build
# and runs both machines for minutes. Skipped, with a message, without it.
check-s4-errors: $(LM_BIN)
	LM=$(LM_BIN) $(RUBY) tests/integration/test_s4_errors.rb

# S4.3: the collector session (tests/integration/test_s4_gc.rb): the
# incremental collector turned on at the Listener, a flip forced between
# two allocating loops, T0's whole state images against the reference's
# at checkpoints and the last screens equal. Not part of check: it needs
# the reference build and runs both machines for minutes. Skipped, with a
# message, without it.
check-s4-gc: $(LM_BIN)
	LM=$(LM_BIN) $(RUBY) tests/integration/test_s4_gc.rb

# S4.2: the window-system session (tests/integration/test_s4_windows.rb):
# the editor, Peek and the Listener selected in turn with System-key
# commands, a definition evaluated in the editor and called at the
# Listener, T0's whole state images against the reference's at a
# checkpoint on each screen shown and the last screens equal. Not part of
# check: it needs the reference build and runs both machines for minutes.
# Skipped, with a message, without it.
check-s4-windows: $(LM_BIN)
	LM=$(LM_BIN) $(RUBY) tests/integration/test_s4_windows.rb

# S4.2: the pointer session (tests/integration/test_s4_pointer.rb). At
# the Listener, mouse lines move the cursor and double-click the right
# button, which brings up the System menu. T0's whole state images must
# equal the reference's at checkpoints, and the last screens, with the
# menu, must be equal. Not part of check: it needs the reference build and runs both
# machines for minutes. Skipped, with a message, without it.
check-s4-pointer: $(LM_BIN)
	LM=$(LM_BIN) $(RUBY) tests/integration/test_s4_pointer.rb

# Mouse events in lockstep (tests/integration/test_mouse_lockstep.rb): from
# the typed session's date, four `mouse` lines at the idle Listener (a
# wrap of the counters below 0, a switch pressed and released), T0's
# whole state image against the reference's at a checkpoint after them.
# Device state only: the screen is not compared. Not part of check: it
# needs the reference build and runs both machines for minutes. Skipped,
# with a message, without it.
check-mouse-lockstep: $(LM_BIN)
	LM=$(LM_BIN) $(RUBY) tests/integration/test_mouse_lockstep.rb

# Gate G2w: the Wasm core under Node (tools/wasm-boot.mjs) replays the
# typed session and its state images and screen must equal lm boot's
# (tests/integration/test_g2w_images.rb): to boundary 2,000,000, or with
# LM_G2W_FULL=1 to check-g2's checkpoints. Not part of check: it needs the
# release disk in LM_REF. Skipped, with a message, without it or Node.
check-g2w: $(LM_BIN) $(WASM_CORE)
	LM=$(LM_BIN) LM_WASM=$(WASM_CORE) NODE=$(NODE) $(RUBY) tests/integration/test_g2w_images.rb

# T1's module on the Wasm core (plan.md S6.5, tests/wasm/t1.mjs): the
# module `make t1-module` built, offered to the core, boots the release
# disk in LM_REF to the state T0 reaches at every checkpoint and block
# exit, and a module whose key differs retires no step. Not part of check:
# it needs the module and the release disk. Skipped, with a message,
# without them.
T1_PROGRAMS := $(O)/t1-programs
$(T1_PROGRAMS): $(T1_PROGRAMS_SRCS) $(CORE_LIB) $(AOT_SRCS) $(wildcard include/lm/*.h src/aot/*.h tools/lm/*.h)
	$(CC) $(NATIVE_CFLAGS) $(NATIVE_LDFLAGS) -o $@ $(T1_PROGRAMS_SRCS) $(AOT_SRCS) $(CORE_LIB)

check-t1: $(WASM_CORE) $(T1_PROGRAMS)
	@if [ -f "$(T1_MODULE)" ] && [ -n "$$LM_REF" ] && [ -f "$$LM_REF/disk-sys-100-0.img" ]; then \
		mkdir -p "$(T1_WORK)" && programs=`mktemp -d "$(T1_WORK)/programs.XXXXXX"` || exit 2; \
		trap 'rm -rf "$$programs"' EXIT; \
		trap 'exit 2' HUP INT TERM; \
		$(T1_PROGRAMS) tests/fixtures/100/microload/promh.mcr "$$LM_REF/disk-sys-100-0.img" \
			"$$programs" && \
		$(NODE) tests/wasm/t1.mjs programs $(WASM_CORE) tests/fixtures/100/microload/promh.mcr \
			"$$LM_REF/disk-sys-100-0.img" "$$programs" && \
		$(NODE) tests/wasm/t1.mjs $(WASM_CORE) $(T1_MODULE) tests/fixtures/100/microload/promh.mcr \
			"$$LM_REF/disk-sys-100-0.img"; \
	else \
		echo "check-t1: skipped: needs $(T1_MODULE) (make t1-module) and LM_REF's disk-sys-100-0.img"; \
	fi

# The browser's display, pixel-exact (plan.md S5.2): the screen the page
# builds from the rows the worker posts, on the Wasm core under Node
# replaying the typed session's log, must equal lm boot --screen at
# boundary 2,000,000 (tests/integration/test_web_screen.rb). Not part of
# check: it needs the release disk in LM_REF. Skipped, with a message,
# without it or Node.
check-web-screen: $(LM_BIN) $(WASM_CORE)
	LM=$(LM_BIN) LM_WASM=$(WASM_CORE) NODE=$(NODE) $(RUBY) tests/integration/test_web_screen.rb

# S6.1: the boot workload of engine 11.5 timed on the reference build,
# T0 native and T0 in Wasm under Node, and the H13 profile
# (tools/measure-boot). Results go to LM_MEASURE_OUT, a new directory
# outside the repository. Not part of check: it runs for more than an
# hour. Skipped, with a message, without LM_REF or LM_MEASURE_OUT.
measure-boot: $(LM_BIN) $(WASM_CORE)
	@if [ -z "$$LM_MEASURE_OUT" ] || [ ! -x "$$LM_REF/usim/usim" ]; then \
		echo "measure-boot: skipped: set LM_MEASURE_OUT and LM_REF (a usim build)"; \
	else \
		LM=$(LM_BIN) LM_WASM=$(WASM_CORE) NODE=$(NODE) $(RUBY) tools/measure-boot $(MEASURE_BOOT_FLAGS) "$$LM_MEASURE_OUT"; \
	fi

# tools/extract-microload --check: rebuilds the PROM and MCR1 fixtures of
# tests/fixtures/100/microload from the pinned release artifacts in
# LM_SOURCES and requires them and their sources.lock entries to match the
# committed copies byte for byte. Not part of check: the artifacts are not
# in the repository. Skipped, with a message, when either is absent.

check-microload-fixtures:
	@if [ -f "$(LM_SOURCES)/sys-100-0.tar.gz" ] && \
	    [ -f "$(LM_SOURCES)/disk-sys-100-0.img.gz" ]; then \
		$(RUBY) tools/extract-microload --sources "$(LM_SOURCES)" --check; \
	else \
		echo "check-microload-fixtures: skipped: no release artifacts in $(LM_SOURCES) (set LM_SOURCES)"; \
	fi

# tools/build-pack: builds WORLD's release pack, which the Chaosnet peer
# serves (docs/chaosnet-peer.md 6.2), from the world's pinned source
# archive in LM_SOURCES into $(PACK_DIR), with its character census.
# A world whose lock pins its archive as built (System 304's) gets the
# archive from the lock's Fossil clones in LM_SOURCES (tools/fetch) by
# source-archive (tools/build-source-archive, which fails unless it has
# the lock's digest); pack builds it when it is absent. check-pack builds
# the pack a second time and requires the two to be byte-identical, opens
# it with the C reader (lm-tests pack_release_opens) and, for System 100,
# compares its tree/file/ entries with the archive
# (tests/integration/test_release_pack.rb); for a built archive it first
# builds the archive again, which checks it against the lock. Not part of
# check: the archive is not in the repository. Skipped, with a message,
# when a downloaded archive is absent; a built one fails without its
# clones. The pack is a build product and is never committed.
PACK_DIR := $(BUILD)/pack
PACK     := $(PACK_DIR)/$(RELEASE).lmpk
PACK_PIN := $(call WORLD_PIN,release-pack)
ARCHIVE  := $(LM_SOURCES)/$(RELEASE).tar.gz
# Non-empty when WORLD's lock pins its source archive as built.
ARCHIVE_BUILT := $(shell $(RUBY) -rjson -e 'puts "yes" if JSON.parse(File.read(ARGV[0]))["artifacts"].any? { _1["built_by"] }' \
	profiles/$(WORLD)/sources.lock 2>/dev/null)
# System 100's release test compares its pack with its archive.
RELEASE_PACK_TEST := $(if $(filter 100,$(WORLD)),LM_PACK="$(PACK)" LM_SOURCES="$(LM_SOURCES)" \
	$(RUBY) tests/integration/test_release_pack.rb,true)

# pin-web-pack writes the page's pin of the pack, web/release-pack.json
# (web/release-pack-WORLD.json for another world), from a fresh build
# (tools/build-pack --pin); the asset manifest takes the pack's size and
# digests from it, and web-release refuses a tree whose pack is not the
# pinned one.
pin-web-pack: $(if $(ARCHIVE_BUILT),source-archive-if-absent)
	$(RUBY) tools/build-pack --sources "$(LM_SOURCES)" --out "$(PACK)" --pin $(PACK_PIN) $(WORLD)

source-archive:
	$(RUBY) tools/build-source-archive --sources "$(LM_SOURCES)" $(WORLD)

source-archive-if-absent:
	@if [ ! -f "$(ARCHIVE)" ]; then $(MAKE) --no-print-directory source-archive; fi

pack: $(if $(ARCHIVE_BUILT),source-archive-if-absent)
	@if [ -f "$(ARCHIVE)" ]; then \
		$(RUBY) tools/build-pack --sources "$(LM_SOURCES)" --out "$(PACK)" \
			--census "$(PACK_DIR)/census$(WORLD_SUFFIX).txt" $(WORLD); \
	else \
		echo "pack: skipped: no source archive $(ARCHIVE) (set LM_SOURCES)"; \
	fi

check-pack: $(TEST_BIN)
	$(if $(ARCHIVE_BUILT),$(MAKE) --no-print-directory source-archive)
	@if [ -f "$(ARCHIVE)" ]; then \
		$(MAKE) pack && \
		$(RUBY) tools/build-pack --sources "$(LM_SOURCES)" \
			--out "$(PACK_DIR)/again.lmpk" $(WORLD) > /dev/null && \
		cmp "$(PACK)" "$(PACK_DIR)/again.lmpk" && \
		rm "$(PACK_DIR)/again.lmpk" && \
		echo "check-pack: two builds are byte-identical" && \
		LM_PACK="$(PACK)" $(TEST_BIN) pack_release_opens && \
		$(RELEASE_PACK_TEST); \
	else \
		echo "check-pack: skipped: no source archive $(ARCHIVE) (set LM_SOURCES)"; \
	fi

# The world gate (docs/worlds.md 6; tests/integration/test_world.rb): T0
# cold-boots WORLD's release disk from LM_SOURCES with the Chaosnet peer,
# a start time, WORLD's pack (make pack) and one upload, and types a
# session that logs in, probes one file under each root of the world's
# tree and copies the upload to /download/; the peer's trace and the
# files the guest wrote are checked. Not part of check: it needs the
# release files and runs T0 for minutes (about 5 for System 304, 10 for
# System 100). Skipped, with a message, without the disk or the pack.
check-world: $(LM_BIN)
	@if [ ! -f "$(LM_SOURCES)/disk-$(RELEASE).img.gz" ]; then \
		echo "check-world: skipped: no disk-$(RELEASE).img.gz in $(LM_SOURCES) (set LM_SOURCES)"; \
	else \
		$(MAKE) --no-print-directory pack && mkdir -p $(BUILD)/check-world && \
		LM=$(LM_BIN) WORLD=$(WORLD) LM_SOURCES="$(LM_SOURCES)" LM_PACK="$(PACK)" LM_WORK=$(BUILD)/check-world \
			$(RUBY) tests/integration/test_world.rb; \
	fi

# S4.4: the session test with the Chaosnet peer
# (tests/integration/test_s4_peer.rb): T0 boots with the peer attached, a
# start time and the release pack, loads LOCAL-FILE from the peer and
# formats FILE, recording its inputs; a second run replays the record
# without the peer and must leave the same machine. Not part of check: it
# needs the release disk and the source archive, and runs T0 twice for
# minutes. Skipped, with a message, without either.
check-s4-peer: $(LM_BIN)
	@if [ ! -f "$(RELEASE_DISK)" ]; then \
		echo "check-s4-peer: skipped: no image at $(RELEASE_DISK) (set RELEASE_DISK)"; \
	elif [ ! -f "$(LM_SOURCES)/sys-100-0.tar.gz" ]; then \
		echo "check-s4-peer: skipped: no source archive in $(LM_SOURCES) (set LM_SOURCES)"; \
	else \
		$(MAKE) pack && \
		LM=$(LM_BIN) RELEASE_DISK="$(RELEASE_DISK)" LM_PACK="$(PACK)" \
			$(RUBY) tests/integration/test_s4_peer.rb; \
	fi

# P10: the upload and download session (tests/integration/test_s4_peer_files.rb,
# docs/chaosnet-peer.md section 12): T0 boots with the peer, two uploads and
# a download directory whose file limit is lowered, copies one upload to
# /download/ with COPY-FILE and :CHARACTERS T, which must arrive with the
# same bytes, and copies one past the limit, which must fail; a second run
# replays the record without the peer and must leave the same machine. Not
# part of check: it needs the release disk and the source archive, and runs
# T0 twice for minutes. Skipped, with a message, without either.
check-s4-peer-files: $(LM_BIN)
	@if [ ! -f "$(RELEASE_DISK)" ]; then \
		echo "check-s4-peer-files: skipped: no image at $(RELEASE_DISK) (set RELEASE_DISK)"; \
	elif [ ! -f "$(LM_SOURCES)/sys-100-0.tar.gz" ]; then \
		echo "check-s4-peer-files: skipped: no source archive in $(LM_SOURCES) (set LM_SOURCES)"; \
	else \
		$(MAKE) pack && \
		LM=$(LM_BIN) RELEASE_DISK="$(RELEASE_DISK)" LM_PACK="$(PACK)" \
			$(RUBY) tests/integration/test_s4_peer_files.rb; \
	fi

# S4.4 in lockstep (tests/integration/test_s4_peer_lockstep.rb): the
# reference, with its udp backend, records the session against lm peer
# --chudp, with E11 part 3's file written and read back; the recording
# replayed in the reference and on T0 must give byte-identical state
# images at each checkpoint and the same last screen. Not part of check:
# it needs the reference build (LM_REF) and the source archive, and runs
# both machines for minutes. Skipped, with a message, without them.
check-s4-peer-lockstep: $(LM_BIN)
	@if [ ! -f "$(LM_SOURCES)/sys-100-0.tar.gz" ]; then \
		echo "check-s4-peer-lockstep: skipped: no source archive in $(LM_SOURCES) (set LM_SOURCES)"; \
	else \
		$(MAKE) pack && \
		LM=$(LM_BIN) LM_PACK="$(PACK)" $(RUBY) tests/integration/test_s4_peer_lockstep.rb; \
	fi

# profiles/100/extract --check: extracts every profile table from the
# pinned source archive in LM_SOURCES and requires the committed tables to
# match byte for byte. Not part of check: the archive is not in the
# repository. Skipped, with a message, when it is absent.
check-profile-tables:
	@if [ -f "$(LM_SOURCES)/sys-100-0.tar.gz" ]; then \
		$(RUBY) profiles/100/extract --sources "$(LM_SOURCES)" --check; \
	else \
		echo "check-profile-tables: skipped: no source archive in $(LM_SOURCES) (set LM_SOURCES)"; \
	fi

# libFuzzer targets, built with ASan and UBSan from the core sources. They
# are built, not run; docs/build.md gives the run command and its limits.
F := $(BUILD)/fuzz
FUZZ_CFLAGS := $(WARNINGS) -O1 -g -fno-omit-frame-pointer \
	-fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all -Iinclude
FUZZ_TARGETS := $(F)/fuzz-disk-label $(F)/fuzz-fef $(F)/fuzz-band \
	$(F)/fuzz-state-image $(F)/fuzz-objects $(F)/fuzz-trace $(F)/fuzz-events \
	$(F)/fuzz-cadr-step $(F)/fuzz-pack $(F)/fuzz-peer $(F)/fuzz-chudp $(F)/fuzz-aot \
	$(F)/fuzz-observe

fuzz: $(FUZZ_TARGETS)

$(F)/fuzz-disk-label: tests/fuzz/fuzz_disk_label.c $(CORE_SRCS) \
		$(wildcard include/lm/*.h src/core/*.h)
	@mkdir -p $(@D)
	$(FUZZ_CC) $(FUZZ_CFLAGS) -o $@ tests/fuzz/fuzz_disk_label.c $(CORE_SRCS)

$(F)/fuzz-fef: tests/fuzz/fuzz_fef.c $(CORE_SRCS) \
		$(wildcard include/lm/*.h src/core/*.h src/isa/*.h)
	@mkdir -p $(@D)
	$(FUZZ_CC) $(FUZZ_CFLAGS) -o $@ tests/fuzz/fuzz_fef.c $(CORE_SRCS)

$(F)/fuzz-observe: tests/fuzz/fuzz_observe.c $(CORE_SRCS) \
		$(wildcard include/lm/*.h src/core/*.h)
	@mkdir -p $(@D)
	$(FUZZ_CC) $(FUZZ_CFLAGS) -o $@ tests/fuzz/fuzz_observe.c $(CORE_SRCS)

$(F)/fuzz-band: tests/fuzz/fuzz_band.c $(CORE_SRCS) \
		$(wildcard include/lm/*.h src/core/*.h)
	@mkdir -p $(@D)
	$(FUZZ_CC) $(FUZZ_CFLAGS) -o $@ tests/fuzz/fuzz_band.c $(CORE_SRCS)

$(F)/fuzz-state-image: tests/fuzz/fuzz_state_image.c $(CORE_SRCS) \
		$(wildcard include/lm/*.h src/core/*.h)
	@mkdir -p $(@D)
	$(FUZZ_CC) $(FUZZ_CFLAGS) -o $@ tests/fuzz/fuzz_state_image.c $(CORE_SRCS)

$(F)/fuzz-cadr-step: tests/fuzz/fuzz_cadr_step.c $(CORE_SRCS) \
		$(wildcard include/lm/*.h src/core/*.h src/cadr/*.h)
	@mkdir -p $(@D)
	$(FUZZ_CC) $(FUZZ_CFLAGS) -o $@ tests/fuzz/fuzz_cadr_step.c $(CORE_SRCS)

$(F)/fuzz-peer: tests/fuzz/fuzz_peer.c $(wildcard src/peer/*.c src/peer/*.h) \
		src/core/sha256.c src/core/site.c \
		include/lm/peer.h include/lm/store.h include/lm/pack.h include/lm/chaos_check.h \
		include/lm/sink.h include/lm/upload.h include/lm/site.h include/lm/site_table.h
	@mkdir -p $(@D)
	$(FUZZ_CC) $(FUZZ_CFLAGS) -o $@ tests/fuzz/fuzz_peer.c $(wildcard src/peer/*.c) \
		src/core/sha256.c src/core/site.c

$(F)/fuzz-chudp: tests/fuzz/fuzz_chudp.c $(wildcard src/peer/*.c src/peer/*.h) \
		src/core/sha256.c src/core/site.c $(wildcard include/lm/*.h)
	@mkdir -p $(@D)
	$(FUZZ_CC) $(FUZZ_CFLAGS) -o $@ tests/fuzz/fuzz_chudp.c $(wildcard src/peer/*.c) \
		src/core/sha256.c src/core/site.c

$(F)/fuzz-trace: tests/fuzz/fuzz_trace.c tools/lm/lockstep.c \
		tools/lm/lockstep.h
	@mkdir -p $(@D)
	$(FUZZ_CC) $(FUZZ_CFLAGS) -Itools/lm -o $@ tests/fuzz/fuzz_trace.c \
		tools/lm/lockstep.c

$(F)/fuzz-events: tests/fuzz/fuzz_events.c src/core/events.c \
		include/lm/events.h $(wildcard include/lm/*.h)
	@mkdir -p $(@D)
	$(FUZZ_CC) $(FUZZ_CFLAGS) -o $@ tests/fuzz/fuzz_events.c \
		src/core/events.c

$(F)/fuzz-pack: tests/fuzz/fuzz_pack.c src/peer/pack.c src/peer/store.c src/core/sha256.c \
		include/lm/pack.h include/lm/store.h
	@mkdir -p $(@D)
	$(FUZZ_CC) $(FUZZ_CFLAGS) -o $@ tests/fuzz/fuzz_pack.c src/peer/pack.c \
		src/peer/store.c src/core/sha256.c

$(F)/fuzz-aot: tests/fuzz/fuzz_aot.c tests/unit/aot_module.h $(CORE_SRCS) $(AOT_SRCS) \
		$(wildcard include/lm/*.h src/core/*.h src/aot/*.h)
	@mkdir -p $(@D)
	$(FUZZ_CC) $(FUZZ_CFLAGS) -o $@ tests/fuzz/fuzz_aot.c $(CORE_SRCS) $(AOT_SRCS)

$(F)/fuzz-objects: tests/fuzz/fuzz_objects.c $(CORE_SRCS) \
		$(wildcard include/lm/*.h src/core/*.h)
	@mkdir -p $(@D)
	$(FUZZ_CC) $(FUZZ_CFLAGS) -o $@ tests/fuzz/fuzz_objects.c $(CORE_SRCS)

clean:
	rm -rf $(BUILD)

FORCE:

-include $(patsubst %.o,%.d,$(CORE_OBJS) $(LM_OBJS) $(TEST_OBJS) $(WASM_OBJS))

# tools/extract-ucode-labels --check: rebuilds profiles/100/ucode-labels.txt
# (control-store label names of microcode 323) from ucadr.sym in the
# pinned sys-100-0.tar.gz in LM_SOURCES and requires it to match the
# committed table. Not part of check-generated: its input is not in the
# repository. Skipped, with a message, when the archive is absent.
check-ucode-labels:
	@if [ -f "$(LM_SOURCES)/sys-100-0.tar.gz" ]; then \
		$(RUBY) tools/extract-ucode-labels --sources "$(LM_SOURCES)" --check; \
	else \
		echo "check-ucode-labels: skipped: no sys-100-0.tar.gz in $(LM_SOURCES) (set LM_SOURCES)"; \
	fi
