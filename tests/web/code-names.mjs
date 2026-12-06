// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page's code files in a built tree carry content-hashed names
// (tools/name-web-code); codeFile finds one by its unhashed name.

import { readdirSync } from "node:fs";
import { join } from "node:path";

/* STEM.HASH.EXT, the hashed form of a code file's name STEM.EXT; the hash is the match's group 1. */
export function hashedName(name) {
  const dot = name.indexOf(".");
  return new RegExp(`^${name.slice(0, dot)}\\.([0-9a-f]{16})\\.${name.slice(dot + 1)}$`);
}

/* The path of the one file in dir that is name under a hashed name; throws unless there is exactly one. */
export function codeFile(dir, name) {
  const found = readdirSync(dir).filter((entry) => hashedName(name).test(entry));
  if (found.length !== 1) throw new Error(`${dir}: ${found.length} hashed files for ${name}, not one`);
  return join(dir, found[0]);
}
