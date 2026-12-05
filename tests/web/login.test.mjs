// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page's automatic login (web/login.ts): when it types, the user
// name's check and storage, the pacing of its pieces, and that the keys it
// types are the reference recording's keys for the same text
// (tests/web/peer-session.mjs KEY_WORDS, from cadet-keys.events).

import assert from "node:assert/strict";
import { test } from "node:test";
import { Keyboard, Latches, TextInput } from "../../web/input.ts";
import { AUTO_LOGIN_KEY, AutoLogin, FIRST_AFTER, loginForm, readLoginSettings, shouldLogIn,
  USER_NAME_DEFAULT, USER_NAME_KEY, validUserName, writeLoginSetting } from "../../web/login.ts";
import { PacedTyping, PIECE, SPACING } from "../../web/typing.ts";
import { KEY_WORDS } from "./peer-session.mjs";

/* A Storage over a Map. */
const memoryStore = (entries = []) => {
  const map = new Map(entries);
  return { map, getItem: (key) => map.get(key) ?? null, setItem: (key, value) => map.set(key, String(value)) };
};

/* An AutoLogin over settings and a typing queue that records what it types; its notices recorded too. */
const recording = (settings = { userName: USER_NAME_DEFAULT, autoLogin: true }) => {
  const typed = [];
  const notices = [];
  const typing = new PacedTyping((text) => typed.push(text));
  const login = new AutoLogin(() => settings, typing, (text) => notices.push(text));
  return { login, typing, typed, notices };
};

test("the page logs in only from the shipped Listener checkpoint with the peer attached", () => {
  assert.equal(shouldLogIn("listener", true), true);
  assert.equal(shouldLogIn("listener", false), false);
  assert.equal(shouldLogIn("power-on", true), false);
  assert.equal(shouldLogIn("checkpoint", true), false);
});

test("from the Listener checkpoint with the peer the form is typed once, after the first boundaries pass", () => {
  const r = recording();
  r.login.started("listener", true);
  r.typing.status(5n);
  r.typing.status(5n + FIRST_AFTER - 1n);
  assert.deepEqual(r.typed, []);
  r.typing.status(5n + FIRST_AFTER);
  assert.deepEqual(r.typed, ["(login 'lispm)"]);
  assert.match(r.notices[0], /^logged in as LISPM: the page typed \(login 'lispm\) into the Listener/);
  r.typing.status(5n + 10n * FIRST_AFTER);
  assert.equal(r.typed.length, 1);
});

test("a cold boot, a saved checkpoint, no peer or the setting off types nothing", () => {
  for (const [from, peer, autoLogin] of [["power-on", true, true], ["checkpoint", true, true],
    ["listener", false, true], ["listener", true, false]]) {
    const r = recording({ userName: "LISPM", autoLogin });
    r.login.started(from, peer);
    r.typing.status(0n);
    r.typing.status(100n * FIRST_AFTER);
    assert.deepEqual(r.typed, [], `${from}, peer ${peer}, autoLogin ${autoLogin}`);
    assert.deepEqual(r.notices, []);
  }
});

test("a second start in the same machine's life types nothing more", () => {
  const r = recording();
  r.login.started("listener", true);
  r.typing.status(0n);
  r.typing.status(FIRST_AFTER);
  r.login.started("listener", true);
  r.typing.status(10n * FIRST_AFTER);
  r.typing.status(20n * FIRST_AFTER);
  assert.deepEqual(r.typed, ["(login 'lispm)"]);
});

test("a long form is typed in pieces, one a status, SPACING boundaries apart", () => {
  const name = "A23456789-123456789B";
  const r = recording({ userName: name, autoLogin: true });
  r.login.started("listener", true);
  r.typing.status(0n);
  /* The count jumps past both boundaries at once: still one piece at this status. */
  r.typing.status(FIRST_AFTER + 5n * SPACING);
  assert.deepEqual(r.typed, [loginForm(name).slice(0, PIECE)]);
  r.typing.status(FIRST_AFTER + 6n * SPACING - 1n);
  assert.equal(r.typed.length, 1);
  r.typing.status(FIRST_AFTER + 6n * SPACING);
  assert.deepEqual(r.typed, [loginForm(name).slice(0, PIECE), loginForm(name).slice(PIECE)]);
  assert.equal(r.typed.join(""), "(login 'a23456789-123456789b)");
  assert.equal(r.notices.length, 1);
});

test("a key the user types before the form cancels what is not yet typed; the login's own keys do not", () => {
  const typed = [];
  const notices = [];
  const typing = new PacedTyping((text) => (typed.push(text), typing.cancel()));
  const login = new AutoLogin(() => ({ userName: "A23456789-123456789B", autoLogin: true }), typing,
    (text) => notices.push(text));
  login.started("listener", true);
  typing.status(0n);
  typing.status(FIRST_AFTER);
  assert.equal(typed.length, 1, "the login's own keys do not cancel it");
  typing.cancel();
  typing.status(FIRST_AFTER + 10n * SPACING);
  assert.equal(typed.length, 1);
  assert.match(notices.at(-1), /^the page did not log in/);
  assert.throws(() => loginForm("x) (evil"), RangeError);
});

test("a user name is a letter, then letters, digits or hyphens, 1 to 20 characters", () => {
  for (const good of ["LISPM", "a", "rms", "Lisp-Machine-2", "A".repeat(20)]) assert.equal(validUserName(good), true, good);
  for (const bad of ["", "A".repeat(21), "123", "-x", "lisp m", "lisp.m", "lisp'm", "x)", "\u00e9t\u00e9", "x\n"])
    assert.equal(validUserName(bad), false, JSON.stringify(bad));
});

test("the settings default to LISPM and logging in, and keep a valid name in capitals", () => {
  assert.deepEqual(readLoginSettings(undefined), { userName: "LISPM", autoLogin: true });
  const store = memoryStore();
  assert.deepEqual(readLoginSettings(store), { userName: "LISPM", autoLogin: true });
  writeLoginSetting(store, { userName: "rms" });
  writeLoginSetting(store, { autoLogin: false });
  assert.equal(store.map.get(USER_NAME_KEY), "RMS");
  assert.deepEqual(readLoginSettings(store), { userName: "RMS", autoLogin: false });
  writeLoginSetting(store, { autoLogin: true });
  assert.equal(readLoginSettings(store).autoLogin, true);
  assert.throws(() => writeLoginSetting(store, { userName: "1x" }), RangeError);
  assert.equal(store.map.get(USER_NAME_KEY), "RMS", "a refused name is not kept");
  assert.throws(() => writeLoginSetting(undefined, { userName: "rms" }), /no storage/);
});

test("a stored name that is not valid, or a store that throws, gives the defaults", () => {
  assert.equal(readLoginSettings(memoryStore([[USER_NAME_KEY, "(evil)"]])).userName, "LISPM");
  assert.equal(readLoginSettings(memoryStore([[AUTO_LOGIN_KEY, "maybe"]])).autoLogin, true);
  const refusing = { getItem: () => { throw new Error("SecurityError"); }, setItem() {} };
  assert.deepEqual(readLoginSettings(refusing), { userName: "LISPM", autoLogin: true });
});

test("the keys typed for the form are the reference recording's keys for that text", () => {
  for (const name of ["LISPM", "A23456789-123456789B"]) {
    const words = [];
    const keyboard = new Keyboard((event) => words.push(event.word));
    const typist = new TextInput(null, new Latches(keyboard));
    const r = recording({ userName: name, autoLogin: true });
    r.login.started("listener", true);
    for (let at = 0n; r.notices.length === 0; at += FIRST_AFTER) r.typing.status(at);
    r.typed.forEach((piece) => typist.text(piece));
    const form = loginForm(name);
    assert.deepEqual(words, [...form].flatMap((c) => KEY_WORDS.get(c) ?? assert.fail(`no recorded key types ${c}`)), form);
  }
});
