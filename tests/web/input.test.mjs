// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page's keyboard and mouse (web/keymap.ts, web/input.ts): every
// recorded keyboard word against the reference's recording, press and
// release, the macOS Command case, the mouse's events, and the page's
// wiring driven by a fake DOM, through which keys are typed, the screen
// is clicked and focus is lost with nothing left down.

import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { test } from "node:test";
import { attachInput, BrowserKeys, Keyboard, Mouse, switchesOf } from "../../web/input.ts";
import { CADET_KEYS, DEFAULT_KEY_MAP, PALETTE_KEYS, RELEASE_BIT } from "../../web/keymap.ts";

/*
 * cadet-keys.events: the reference's recording of `type TYPED` and `key
 * return` (tests/integration/peer_session.rb), a press and a release for
 * each key, the capital inside Shift's.
 */
const FIXTURE = new URL("../fixtures/100/cadet-keys.events", import.meta.url);
const TYPED = "abcdefghijklmnopqrstuvwxyz():-'Y 0123456789";
const recorded = readFileSync(FIXTURE, "latin1").split("\n")
  .filter((line) => line !== "" && !line.startsWith("#"))
  .map((line) => {
    const [, kind, code] = line.split(" ");
    assert.equal(kind, "key");
    return parseInt(code, 8);
  });

/* The Space Cadet key name of each recorded press, with its release, from the recording. */
function recordedKeys() {
  const names = [...TYPED].map((c) => (c === " " ? "Space" : c.toUpperCase()));
  const keys = new Map();
  let at = 0;
  const take = (name) => {
    const [press, release] = [recorded[at], recorded[at + 1]];
    at += 2;
    keys.set(name, { press, release });
  };
  for (const [i, name] of [...names, "Return"].entries()) {
    if (TYPED[i] === "Y") {
      /* Shift down, y down, y up, Shift up. */
      const [shift, y, yUp, shiftUp] = recorded.slice(at, at + 4);
      at += 4;
      keys.set("Shift", { press: shift, release: shiftUp });
      assert.deepEqual({ press: y, release: yUp }, keys.get("Y"));
    } else {
      take(name);
    }
  }
  assert.equal(at, recorded.length, "the recording holds exactly the keys of TYPED and Return");
  return keys;
}

const recorder = () => {
  const sent = [];
  return { sent, send: (event) => sent.push(event) };
};
const word = (name) => CADET_KEYS.get(name);
const press = (name) => ({ type: "key", word: word(name) });
const release = (name) => ({ type: "key", word: word(name) | RELEASE_BIT });
const down = (code, more = {}) => ({ code, repeat: false, metaKey: false, ...more });

test("every recorded keyboard word is the reference's, press and release, and none is uncited", () => {
  const keys = recordedKeys();
  for (const [name, { press, release }] of keys) {
    assert.equal(word(name), press, `${name} press`);
    assert.equal(press | RELEASE_BIT, release, `${name} release`);
  }
  const cited = [...CADET_KEYS].filter(([, w]) => w !== null).map(([name]) => name).sort();
  assert.deepEqual(cited, [...keys.keys()].sort());
});

test("every default mapping and palette key names a Space Cadet key, and a map to an unknown key is refused", () => {
  for (const name of [...DEFAULT_KEY_MAP.values(), ...PALETTE_KEYS]) assert.ok(CADET_KEYS.has(name), name);
  const { send } = recorder();
  assert.throws(() => new BrowserKeys(new Keyboard(send, () => {}), new Map([["KeyA", "Escape"]])), /no Space Cadet key/);
  assert.throws(() => new Keyboard(send, () => {}).press("palette", "__proto__"), /no Space Cadet key/);
});

test("a browser key sends its press and its release; a capital is typed inside Shift", () => {
  const { sent, send } = recorder();
  const keys = new BrowserKeys(new Keyboard(send, () => {}));
  for (const [kind, code] of [["d", "KeyA"], ["u", "KeyA"], ["d", "ShiftLeft"], ["d", "KeyY"], ["u", "KeyY"],
    ["u", "ShiftLeft"], ["d", "Enter"], ["u", "Enter"]])
    assert.equal(kind === "d" ? keys.keyDown(down(code)) : keys.keyUp(down(code)), true);
  assert.deepEqual(sent, [press("A"), release("A"), press("Shift"), press("Y"), release("Y"), release("Shift"),
    press("Return"), release("Return")]);
});

test("auto-repeat sends nothing and an unmapped key is left to the browser", () => {
  const { sent, send } = recorder();
  const keys = new BrowserKeys(new Keyboard(send, () => {}));
  keys.keyDown(down("KeyQ"));
  assert.equal(keys.keyDown(down("KeyQ", { repeat: true })), true);
  assert.equal(keys.keyDown(down("F5")), false);
  assert.equal(keys.keyUp(down("F5")), false);
  assert.deepEqual(sent, [press("Q")]);
});

test("two browser keys on one Space Cadet key press it once and release it when the last lets go", () => {
  const { sent, send } = recorder();
  const keys = new BrowserKeys(new Keyboard(send, () => {}));
  keys.keyDown(down("ShiftLeft"));
  keys.keyDown(down("ShiftRight"));
  keys.keyUp(down("ShiftLeft"));
  assert.deepEqual(sent, [press("Shift")]);
  keys.keyUp(down("ShiftRight"));
  assert.deepEqual(sent, [press("Shift"), release("Shift")]);
});

test("a second press with no release between releases the key first", () => {
  const { sent, send } = recorder();
  const keys = new BrowserKeys(new Keyboard(send, () => {}));
  keys.keyDown(down("KeyB"));
  keys.keyDown(down("KeyB"));
  assert.deepEqual(sent, [press("B"), release("B"), press("B")]);
});

test("macOS Command: keys whose release is withheld are released with Command, modifiers stay", () => {
  const { sent, send } = recorder();
  const unrecorded = [];
  const keyboard = new Keyboard(send, (name) => unrecorded.push(name));
  const keys = new BrowserKeys(keyboard);
  keys.keyDown(down("ShiftLeft"));
  keys.keyDown(down("MetaLeft", { metaKey: true }));
  keys.keyDown(down("KeyC", { metaKey: true }));
  keys.keyDown(down("KeyV", { metaKey: true }));
  /* No keyup for C or V: macOS withholds it while Command is down. */
  keys.keyUp(down("MetaLeft"));
  assert.deepEqual(unrecorded, ["Super"]);
  assert.deepEqual(sent, [press("Shift"), press("C"), press("V"), release("C"), release("V")]);
  assert.deepEqual(keyboard.heldWords(), [word("Shift")]);
  /* The withheld keyup that never came, arriving late, sends nothing. */
  keys.keyUp(down("KeyC"));
  assert.equal(sent.length, 5);
});

test("Command held before the screen had focus still releases the keys pressed under it", () => {
  const { sent, send } = recorder();
  const keyboard = new Keyboard(send, () => {});
  const keys = new BrowserKeys(keyboard);
  keys.keyDown(down("KeyA", { metaKey: true }));
  keys.keyUp(down("MetaLeft"));
  assert.deepEqual(sent, [press("A"), release("A")]);
  assert.deepEqual(keyboard.heldWords(), []);
});

test("an event showing Command up releases the keys held under it, when Command's own keyup was lost", () => {
  const { sent, send } = recorder();
  const keys = new BrowserKeys(new Keyboard(send, () => {}));
  keys.keyDown(down("MetaRight", { metaKey: true }));
  keys.keyDown(down("KeyX", { metaKey: true }));
  keys.keyDown(down("KeyZ"));
  assert.deepEqual(sent, [press("X"), release("X"), press("Z")]);
});

test("a key with no recorded word sends nothing, says so and keeps the browser's action", () => {
  const { sent, send } = recorder();
  const unrecorded = [];
  const keys = new BrowserKeys(new Keyboard(send, (name) => unrecorded.push(name)));
  assert.equal(keys.keyDown(down("Backspace")), false);
  assert.equal(keys.keyDown(down("Backspace", { repeat: true })), false);
  assert.equal(keys.keyUp(down("Backspace")), false);
  assert.deepEqual(sent, []);
  assert.deepEqual(unrecorded, ["Rubout"]);
});

test("the browser's buttons become the board's switches: primary MOUSE-L, auxiliary middle, secondary MOUSE-R", () => {
  assert.deepEqual([0, 1, 2, 4, 7, 8].map(switchesOf), [0, 1, 4, 2, 7, 0]);
});

test("each pointer event that moves or changes buttons is one mouse event, fractions carried, counts clamped", () => {
  const { sent, send } = recorder();
  const mouse = new Mouse(send);
  mouse.pointer({ movementX: 0.5, movementY: -0.5, buttons: 0 });
  mouse.pointer({ movementX: 0.75, movementY: -0.75, buttons: 0 });
  mouse.pointer({ movementX: 0.25, movementY: 0, buttons: 1 });
  mouse.pointer({ movementX: 5000, movementY: -5000, buttons: 1 });
  mouse.pointer({ movementX: NaN, movementY: Infinity, buttons: 1.5 });
  mouse.pointer({ movementX: 0, movementY: 0, buttons: 0 });
  assert.deepEqual(sent, [
    { type: "mouse", dx: 1, dy: -1, switches: 0 },
    { type: "mouse", dx: 0, dy: 0, switches: 1 },
    { type: "mouse", dx: 2047, dy: -2048, switches: 1 },
    { type: "mouse", dx: 0, dy: 0, switches: 0 },
  ]);
});

test("releasing the mouse lets go of held buttons and sends nothing when none is held", () => {
  const { sent, send } = recorder();
  const mouse = new Mouse(send);
  mouse.releaseAll();
  mouse.pointer({ movementX: 0, movementY: 0, buttons: 2 });
  mouse.releaseAll();
  assert.deepEqual(sent, [{ type: "mouse", dx: 0, dy: 0, switches: 4 }, { type: "mouse", dx: 0, dy: 0, switches: 0 }]);
});

/* A fake DOM element: an EventTarget with the methods input.ts calls. */
class FakeElement extends EventTarget {
  constructor(tag = "canvas") {
    super();
    this.tag = tag;
    this.children = [];
    this.captured = new Set();
    this.focused = 0;
    this.lockRequests = 0;
    this.disabled = false;
  }
  focus(options) {
    assert.deepEqual(options, { preventScroll: true });
    this.focused++;
    this.owner.activeElement = this;
  }
  setPointerCapture(id) { this.captured.add(id); }
  hasPointerCapture(id) { return this.captured.has(id); }
  requestPointerLock() { this.lockRequests++; return Promise.reject(new Error("no lock in Node")); }
  append(child) { this.children.push(child); }
}

class FakeDocument extends EventTarget {
  activeElement = null;
  visibilityState = "visible";
  pointerLockElement = null;
  createElement(tag) { return new FakeElement(tag); }
}

const event = (type, fields = {}) => Object.assign(new Event(type, { cancelable: true }), fields);
const pointer = (type, fields = {}) => event(type, { isPrimary: true, metaKey: false, ...fields });
const key = (type, code, more = {}) => event(type, { code, repeat: false, metaKey: false, ...more });

function page() {
  const document = new FakeDocument();
  const screen = new FakeElement();
  screen.owner = document;
  document.activeElement = screen;
  const palette = new FakeElement("p");
  const window = new EventTarget();
  const { sent, send } = recorder();
  const notices = [];
  const input = attachInput({ screen, document, window, palette }, send, (text) => notices.push(text));
  /* Keys reach the document's capture listeners; the fake has no tree to propagate through. */
  const type = (code) => {
    const d = key("keydown", code);
    document.dispatchEvent(d);
    document.dispatchEvent(key("keyup", code));
    return d.defaultPrevented;
  };
  return { screen, document, window, palette, sent, notices, input, type };
}

test("through the page, typed keys and clicks reach the worker in order, and focus loss leaves nothing down", () => {
  const { screen, document, sent, input, type } = page();
  assert.equal(type("KeyH"), true);
  type("KeyI");
  type("Enter");
  assert.equal(type("F12"), false, "an unmapped key keeps the browser's action");
  assert.equal(type("Tab"), false, "a key with no recorded word keeps the browser's action");
  screen.dispatchEvent(pointer("pointerdown", { pointerId: 1, buttons: 1, movementX: 0, movementY: 0 }));
  /* The coalesced moves are sent one by one, never merged. */
  const parts = [{ movementX: 2, movementY: 0, buttons: 1 }, { movementX: 3, movementY: 1, buttons: 1 }];
  screen.dispatchEvent(pointer("pointermove", { pointerId: 1, buttons: 1, movementX: 5, movementY: 1,
    getCoalescedEvents: () => parts }));
  screen.dispatchEvent(pointer("pointerup", { pointerId: 1, buttons: 0, movementX: 0, movementY: 0 }));
  assert.equal(screen.focused, 1);
  assert.equal(screen.lockRequests, 1);
  assert.deepEqual(sent, [press("H"), release("H"), press("I"), release("I"), press("Return"), release("Return"),
    { type: "mouse", dx: 0, dy: 0, switches: 1 }, { type: "mouse", dx: 2, dy: 0, switches: 1 },
    { type: "mouse", dx: 3, dy: 1, switches: 1 }, { type: "mouse", dx: 0, dy: 0, switches: 0 }]);

  sent.length = 0;
  document.dispatchEvent(key("keydown", "ShiftLeft"));
  document.dispatchEvent(key("keydown", "KeyQ"));
  screen.dispatchEvent(pointer("pointerdown", { pointerId: 1, buttons: 2, movementX: 0, movementY: 0 }));
  screen.dispatchEvent(event("blur"));
  assert.deepEqual(sent, [press("Shift"), press("Q"), { type: "mouse", dx: 0, dy: 0, switches: 4 },
    release("Shift"), release("Q"), { type: "mouse", dx: 0, dy: 0, switches: 0 }]);
  assert.deepEqual(input.keyboard.heldWords(), []);
  assert.equal(input.mouse.heldSwitches(), 0);
});

test("hiding the page releases every key, and a drag from elsewhere with neither lock nor capture sends nothing", () => {
  const { screen, document, sent, input } = page();
  document.activeElement = null;
  const elsewhere = key("keydown", "KeyE");
  document.dispatchEvent(elsewhere);
  assert.equal(elsewhere.defaultPrevented, false, "a key typed with the focus elsewhere is the page's");
  document.activeElement = screen;
  screen.dispatchEvent(pointer("pointermove", { pointerId: 2, buttons: 1, movementX: 9, movementY: 9 }));
  screen.dispatchEvent(pointer("pointerup", { pointerId: 2, buttons: 0, movementX: 0, movementY: 0 }));
  document.dispatchEvent(key("keydown", "KeyW"));
  document.visibilityState = "hidden";
  document.dispatchEvent(event("visibilitychange"));
  assert.deepEqual(sent, [press("W"), release("W")]);
  assert.deepEqual(input.keyboard.heldWords(), []);
});

test("the palette holds its key while the pointer holds the button, keeps focus, and lets go on focus loss", () => {
  const { screen, palette, sent, notices } = page();
  const buttons = new Map(palette.children.map((b) => [b.textContent, b]));
  assert.deepEqual([...buttons.keys()], PALETTE_KEYS);
  assert.equal(buttons.get("Rubout").disabled, true);
  assert.equal(buttons.get("(").disabled, false);
  const open = buttons.get("(");
  const mousedown = event("mousedown");
  open.dispatchEvent(mousedown);
  assert.equal(mousedown.defaultPrevented, true, "pressing a palette key keeps the screen's focus");
  open.dispatchEvent(pointer("pointerdown", { pointerId: 3, button: 2 }));
  assert.deepEqual(sent, [], "only the primary button presses a palette key");
  open.dispatchEvent(pointer("pointerdown", { pointerId: 3, button: 0 }));
  /* A second touch on the same key holds it too: the first touch's release leaves it down. */
  open.dispatchEvent(pointer("pointerdown", { pointerId: 4, button: 0 }));
  open.dispatchEvent(pointer("pointerup", { pointerId: 3 }));
  open.dispatchEvent(pointer("lostpointercapture", { pointerId: 3 }));
  assert.deepEqual(sent, [press("(")]);
  open.dispatchEvent(pointer("pointerup", { pointerId: 4 }));
  buttons.get(":").dispatchEvent(pointer("pointerdown", { pointerId: 3, button: 0 }));
  screen.dispatchEvent(event("blur"));
  assert.deepEqual(sent, [press("("), release("("), press(":"), release(":")]);
  buttons.get("Meta").dispatchEvent(pointer("pointerdown", { pointerId: 3, button: 0 }));
  buttons.get("Meta").dispatchEvent(pointer("pointerdown", { pointerId: 3, button: 0 }));
  assert.equal(notices.length, 1, "an unrecorded key is reported once");
  assert.match(notices[0], /Meta has no recorded keyboard word/);
});

test("the window losing focus releases every key and button", () => {
  const { screen, document, window, sent, input } = page();
  document.dispatchEvent(key("keydown", "ShiftRight"));
  screen.dispatchEvent(pointer("pointerdown", { pointerId: 1, buttons: 1, movementX: 0, movementY: 0 }));
  window.dispatchEvent(event("blur"));
  assert.deepEqual(sent, [press("Shift"), { type: "mouse", dx: 0, dy: 0, switches: 1 }, release("Shift"),
    { type: "mouse", dx: 0, dy: 0, switches: 0 }]);
  assert.deepEqual(input.keyboard.heldWords(), []);
});

test("a pointer event showing Command up releases the keys held under it", () => {
  const { screen, document, sent } = page();
  document.dispatchEvent(key("keydown", "KeyK", { metaKey: true }));
  screen.dispatchEvent(pointer("pointerdown", { pointerId: 1, buttons: 0, movementX: 0, movementY: 0 }));
  assert.deepEqual(sent, [press("K"), release("K")]);
});

test("only the primary pointer drives the mouse", () => {
  const { screen, sent } = page();
  screen.dispatchEvent(pointer("pointerdown", { pointerId: 1, buttons: 1, movementX: 0, movementY: 0 }));
  screen.dispatchEvent(pointer("pointerdown", { pointerId: 2, isPrimary: false, buttons: 1, movementX: 0, movementY: 0 }));
  screen.dispatchEvent(pointer("pointerup", { pointerId: 2, isPrimary: false, buttons: 0, movementX: 0, movementY: 0 }));
  screen.dispatchEvent(pointer("pointercancel", { pointerId: 2, isPrimary: false }));
  assert.deepEqual(sent, [{ type: "mouse", dx: 0, dy: 0, switches: 1 }]);
});

test("a palette key is let go when its primary button is, though another button of a chord stays down", () => {
  const { palette, sent } = page();
  const open = palette.children.find((b) => b.textContent === "(");
  open.dispatchEvent(pointer("pointerdown", { pointerId: 1, button: 0, buttons: 1 }));
  open.dispatchEvent(pointer("pointermove", { pointerId: 1, buttons: 3 }));
  open.dispatchEvent(pointer("pointermove", { pointerId: 1, buttons: 2 }));
  assert.deepEqual(sent, [press("("), release("(")]);
});
