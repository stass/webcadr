// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page never runs the core (design.md 10.3): the page's bundle, built
// by `make web` into WEB_BUILD (default build/web), draws on none of the
// modules that instantiate or drive it and holds no WebAssembly or core
// export reference, while the worker's bundle does.

import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { join } from "node:path";
import { test } from "node:test";
import { codeFile } from "./code-names.mjs";

const dir = process.env.WEB_BUILD ?? "build/web";
const inputs = (name) => Object.keys(JSON.parse(readFileSync(join(process.env.WEB_STAGE ?? "build/web-stage", `${name}.meta.json`), "utf8")).inputs);
const bundle = (name) => readFileSync(codeFile(dir, `${name}.js`), "utf8");

test("the page's bundle draws on neither the core binding nor the run loop", () => {
  const sources = inputs("main");
  assert.ok(sources.some((s) => s.endsWith("web/main.ts")));
  for (const module of ["web/core.ts", "web/machine.ts", "web/worker.ts", "web/block-store.ts", "web/opfs.ts"])
    assert.ok(!sources.some((s) => s.endsWith(module)), `the page bundles ${module}`);
});

test("the page's bundle names no WebAssembly API and no core export", () => {
  const text = bundle("main");
  assert.doesNotMatch(text, /WebAssembly|lm_run|lm_create|lm_advance_time/);
});

test("the worker's bundle is the one that runs the core", () => {
  const text = bundle("worker");
  assert.match(text, /WebAssembly\.instantiate/);
  assert.match(text, /lm_run/);
  assert.ok(inputs("worker").some((s) => s.endsWith("web/machine.ts")));
});
