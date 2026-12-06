// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page's keyboard and mouse (web/keymap.ts, web/input.ts): every
// keyboard word against the reference's recording of every key, press
// and release, the typed keys' legends against its recording of typed
// characters, each modifier's two hands, the macOS Command case, the
// mouse's events, and the page's wiring driven by a fake DOM, through
// which keys are typed, the screen is clicked and focus is lost with
// nothing left down.

import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { test } from "node:test";
import { attachInput, BrowserKeys, DOUBLE_TAP_MS, Keyboard, Latches, Mouse, switchesOf, TEXT_MAX, TextInput } from "../../web/input.ts";
import { CADET_SHIFTING, FUNCTION_KEYS, LOCK_KEYS } from "../../web/keymap.ts";
import { CADET_KEYS, DEFAULT_KEY_MAP, PALETTE_KEYS, RELEASE_BIT } from "../../web/keymap.ts";

/* The words of a usim event log in tests/fixtures/100, in order. */
const recording = (name) => readFileSync(new URL(`../fixtures/100/${name}`, import.meta.url), "latin1").split("\n")
  .filter((line) => line !== "" && !line.startsWith("#"))
  .map((line) => {
    const [, kind, code] = line.split(" ");
    assert.equal(kind, "key");
    return parseInt(code, 8);
  });

/*
 * cadet-all-keys.events: the reference's recording of a press and a
 * release of every key of the keyboard table, in key-number order
 * (profiles/100/strata/keyboard.dl's recording rule).
 */
const ALL_KEYS = recording("cadet-all-keys.events");

/*
 * cadet-keys.events: the reference's recording of `type TYPED` and `key
 * return` (tests/integration/peer_session.rb), a press and a release for
 * each key, the capital inside Shift's. The character each key typed
 * names it.
 */
const TYPED = "abcdefghijklmnopqrstuvwxyz():-'Y 0123456789";
const TYPED_KEYS = recording("cadet-keys.events");
const DIGITS = ["Zero", "One", "Two", "Three", "Four", "Five", "Six", "Seven", "Eight", "Nine"];
const LEGENDS = new Map([["(", "Open parenthesis"], [")", "Close parenthesis"], [":", "plus-minus"], ["-", "Minus"],
  ["'", "Apostrophe/center-dot"], [" ", "Space"], ["D", "D/delta"], ["G", "G/gamma"], ["L", "L/lambda"],
  ...DIGITS.map((legend, d) => [String(d), legend])]);
const legendOf = (c) => LEGENDS.get(c.toUpperCase()) ?? c.toUpperCase();

/* The legend of each key cadet-keys.events presses, with its press and release words. */
function typedKeys() {
  const keys = new Map();
  let at = 0;
  const take = (name) => {
    const [press, release] = [TYPED_KEYS[at], TYPED_KEYS[at + 1]];
    at += 2;
    keys.set(name, { press, release });
  };
  for (const [i, name] of [...[...TYPED].map(legendOf), "Return"].entries()) {
    if (TYPED[i] === "Y") {
      /* Shift down, y down, y up, Shift up. */
      const [shift, y, yUp, shiftUp] = TYPED_KEYS.slice(at, at + 4);
      at += 4;
      keys.set("Left Shift", { press: shift, release: shiftUp });
      assert.deepEqual({ press: y, release: yUp }, keys.get("Y"));
    } else {
      take(name);
    }
  }
  assert.equal(at, TYPED_KEYS.length, "the recording holds exactly the keys of TYPED and Return");
  return keys;
}

const recorder = () => {
  const sent = [];
  return { sent, send: (event) => sent.push(event) };
};
const word = (name) => CADET_KEYS.get(name);
const press = (name) => ({ type: "key", word: word(name) });
const release = (name) => ({ type: "key", word: word(name) | RELEASE_BIT });
const down = (code, more = {}) => ({ code, repeat: false, ...more });

test("every key's press and release words are the reference's recording of every key, in key-number order", () => {
  assert.equal(CADET_KEYS.size, ALL_KEYS.length / 2);
  assert.deepEqual([...CADET_KEYS.values()].flatMap((w) => [w, w | RELEASE_BIT]), ALL_KEYS);
});

test("each typed key's legend has the words the reference typed its character with", () => {
  for (const [name, { press, release }] of typedKeys()) {
    assert.equal(word(name), press, `${name} press`);
    assert.equal(press | RELEASE_BIT, release, `${name} release`);
  }
});

test("every Space Cadet key but the right-hand Top, Greek and Hyper is on the default map or the palette, and a map to an unknown key is refused", () => {
  const mapped = new Set(DEFAULT_KEY_MAP.values());
  for (const name of [...mapped, ...PALETTE_KEYS]) assert.ok(CADET_KEYS.has(name), name);
  /* The right-hand Top, Greek and Hyper are on neither: the left hand's one of each is enough for a chord. */
  assert.deepEqual([...CADET_KEYS.keys()].filter((name) => !mapped.has(name) && !PALETTE_KEYS.includes(name)).sort(),
    ["Right Greek", "Right Hyper", "Right Top"]);
  assert.equal(new Set(PALETTE_KEYS).size, PALETTE_KEYS.length, "no palette key twice");
  const functionKeys = new Set(FUNCTION_KEYS.map(([, name]) => name));
  assert.deepEqual(PALETTE_KEYS.filter((name) => mapped.has(name) && !functionKeys.has(name)),
    ["rubout", "Left control", "Left Meta", "Left super"],
    "the palette repeats only Rubout, the modifiers whose chords a browser may keep, and the function keys' keys");
  assert.deepEqual([...functionKeys].filter((name) => !PALETTE_KEYS.includes(name)), [], "every function key's key is a keycap");
  const { send } = recorder();
  assert.throws(() => new BrowserKeys(new Keyboard(send), new Map([["KeyA", "Escape"]])), /no Space Cadet key/);
  assert.throws(() => new Keyboard(send).press("palette", "__proto__"), /no Space Cadet key/);
});

test("a browser key sends its press and its release; a capital is typed inside Shift", () => {
  const { sent, send } = recorder();
  const keys = new BrowserKeys(new Keyboard(send));
  for (const [kind, code] of [["d", "KeyA"], ["u", "KeyA"], ["d", "ShiftLeft"], ["d", "KeyY"], ["u", "KeyY"],
    ["u", "ShiftLeft"], ["d", "Enter"], ["u", "Enter"]])
    assert.equal(kind === "d" ? keys.keyDown(down(code)) : keys.keyUp(down(code)), true);
  assert.deepEqual(sent, [press("A"), release("A"), press("Left Shift"), press("Y"), release("Y"), release("Left Shift"),
    press("Return"), release("Return")]);
});

test("each modifier's left and right browser keys press the Space Cadet key of their own hand", () => {
  const { sent, send } = recorder();
  const keys = new BrowserKeys(new Keyboard(send));
  const hands = [["ShiftLeft", "Left Shift"], ["ShiftRight", "Right Shift"], ["ControlLeft", "Left control"],
    ["ControlRight", "Right control"], ["AltLeft", "Left Meta"], ["AltRight", "Right Meta"],
    ["MetaLeft", "Left super"], ["MetaRight", "Right Super"]];
  assert.equal(new Set(hands.map(([, name]) => word(name))).size, hands.length, "eight keys, eight words");
  for (const [code] of hands) keys.keyDown(down(code));
  for (const [code] of hands) keys.keyUp(down(code));
  assert.deepEqual(sent, [...hands.map(([, name]) => press(name)), ...hands.map(([, name]) => release(name))]);
});

test("F1 to F11 press SYSTEM, NETWORK, TERMINAL, HELP, ABORT, RESUME, END, LINE, CLEAR INPUT, BREAK and CALL", () => {
  const { sent, send } = recorder();
  const keys = new BrowserKeys(new Keyboard(send));
  const names = ["system", "network", "terminal", "Help", "Abort", "resume", "End", "Line", "Clear Input", "Break", "Call"];
  names.forEach((name, i) => {
    assert.equal(keys.keyDown(down(`F${i + 1}`)), true);
    assert.equal(keys.keyUp(down(`F${i + 1}`)), true);
  });
  assert.deepEqual(sent, names.flatMap((name) => [press(name), release(name)]));
});

test("auto-repeat sends nothing and an unmapped key is left to the browser", () => {
  const { sent, send } = recorder();
  const keys = new BrowserKeys(new Keyboard(send));
  keys.keyDown(down("KeyQ"));
  assert.equal(keys.keyDown(down("KeyQ", { repeat: true })), true);
  for (const code of ["F12", "BracketLeft", "BracketRight"]) {
    assert.equal(keys.keyDown(down(code)), false, code);
    assert.equal(keys.keyUp(down(code)), false, code);
  }
  assert.deepEqual(sent, [press("Q")]);
});

test("two browser keys on one Space Cadet key press it once and release it when the last lets go", () => {
  const { sent, send } = recorder();
  const keys = new BrowserKeys(new Keyboard(send));
  keys.keyDown(down("Enter"));
  keys.keyDown(down("NumpadEnter"));
  keys.keyUp(down("Enter"));
  assert.deepEqual(sent, [press("Return")]);
  keys.keyUp(down("NumpadEnter"));
  assert.deepEqual(sent, [press("Return"), release("Return")]);
});

test("a second press with no release between releases the key first", () => {
  const { sent, send } = recorder();
  const keys = new BrowserKeys(new Keyboard(send));
  keys.keyDown(down("KeyB"));
  keys.keyDown(down("KeyB"));
  assert.deepEqual(sent, [press("B"), release("B"), press("B")]);
});

test("macOS Command: keys whose release is withheld are released with Command, the other modifiers stay", () => {
  const { sent, send } = recorder();
  const keyboard = new Keyboard(send);
  const keys = new BrowserKeys(keyboard);
  keys.keyDown(down("ShiftLeft"));
  keys.observeCommand(true);
  keys.keyDown(down("MetaLeft"));
  keys.keyDown(down("KeyC"));
  keys.keyDown(down("KeyV"));
  /* No keyup for C or V: macOS withholds it while Command is down. */
  keys.observeCommand(false);
  keys.keyUp(down("MetaLeft"));
  assert.deepEqual(sent, [press("Left Shift"), press("Left super"), press("C"), press("V"),
    release("Left super"), release("C"), release("V")]);
  assert.deepEqual(keyboard.heldWords(), [word("Left Shift")]);
  /* The withheld keyup that never came, arriving late, sends nothing. */
  keys.keyUp(down("KeyC"));
  assert.equal(sent.length, 7);
});

test("Command held before the screen had focus still releases the keys pressed under it", () => {
  const { sent, send } = recorder();
  const keyboard = new Keyboard(send);
  const keys = new BrowserKeys(keyboard);
  keys.observeCommand(true);
  keys.keyDown(down("KeyA"));
  keys.observeCommand(false);
  keys.keyUp(down("MetaLeft"));
  assert.deepEqual(sent, [press("A"), release("A")]);
  assert.deepEqual(keyboard.heldWords(), []);
});

test("an event showing Command up releases Command's key and the keys held under it, when Command's keyup was lost", () => {
  const { sent, send } = recorder();
  const keyboard = new Keyboard(send);
  const keys = new BrowserKeys(keyboard);
  keys.observeCommand(true);
  keys.keyDown(down("MetaRight"));
  keys.keyDown(down("KeyX"));
  keys.observeCommand(false);
  keys.keyDown(down("KeyZ"));
  assert.deepEqual(sent, [press("Right Super"), press("X"), release("Right Super"), release("X"), press("Z")]);
  assert.deepEqual(keyboard.heldWords(), [word("Z")]);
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

test("motion is divided by the scale the screen is shown at, fractions carried, so counts are screen pixels", () => {
  const moved = (scale, moves) => {
    const { sent, send } = recorder();
    const mouse = new Mouse(send, () => scale);
    moves.forEach(([movementX, movementY]) => mouse.pointer({ movementX, movementY, buttons: 0 }));
    return sent.reduce(([x, y], e) => [x + e.dx, y + e.dy], [0, 0]);
  };
  assert.deepEqual(moved(2, [[10, -10]]), [5, -5]);
  assert.deepEqual(moved(1.5, [[1, -1], [1, -1], [1, -1]]), [2, -2], "the remainder carries");
  assert.deepEqual(moved(1, [[3, 4], [0.5, 0], [0.5, 0]]), [4, 4]);
  assert.deepEqual(moved(0.5, [[3, 0]]), [6, 0], "a reduced screen moves the cursor further");
  for (const bad of [0, -2, NaN, Infinity]) assert.deepEqual(moved(bad, [[3, 4]]), [3, 4], `scale ${bad} counts as 1`);
});

test("the mouse reads the scale at each event, so a refit takes effect at once", () => {
  const { sent, send } = recorder();
  let scale = 1;
  const mouse = new Mouse(send, () => scale);
  mouse.pointer({ movementX: 4, movementY: 0, buttons: 0 });
  scale = 4;
  mouse.pointer({ movementX: 4, movementY: 0, buttons: 0 });
  assert.deepEqual(sent.map((e) => e.dx), [4, 1]);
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
    this.attributes = new Map();
    this.dataset = {};
    this.value = "";
  }
  setAttribute(name, value) { this.attributes.set(name, String(value)); }
  removeAttribute(name) { this.attributes.delete(name); }
  getAttribute(name) { return this.attributes.get(name) ?? null; }
  focus(options) {
    assert.deepEqual(options, { preventScroll: true });
    this.focused++;
    this.owner.activeElement = this;
  }
  setPointerCapture(id) { this.captured.add(id); }
  hasPointerCapture(id) { return this.captured.has(id); }
  /* The screen's box: at (10, 20), shown at the scale page() gives, 2 CSS pixels a screen pixel. */
  getBoundingClientRect() { return { left: 10, top: 20, width: 768 * 2, height: 963 * 2 }; }
  /* Pointer lock would hide the pointer from the keycaps beside the screen; input.ts never asks for it. */
  requestPointerLock() { this.lockRequests++; return Promise.reject(new Error("no lock in Node")); }
  append(child) { this.children.push(child); }
  /* As in a browser, with no tree between: the document's capture phase, the target, the document's bubble phase. */
  dispatchEvent(event) {
    if (this.owner === undefined) return super.dispatchEvent(event);
    this.owner.capturing.dispatchEvent(event);
    if (!event.cancelBubble) super.dispatchEvent(event);
    if (!event.cancelBubble) this.owner.bubbling(event);
    /* As a browser does, a pointerup ends the pointer's capture. */
    if ((event.type === "pointerup" || event.type === "pointercancel") && this.captured.delete(event.pointerId))
      this.dispatchEvent(Object.assign(new Event("lostpointercapture"), { pointerId: event.pointerId, isPrimary: event.isPrimary }));
    return !event.defaultPrevented;
  }
}

/*
 * A fake document. Its capture-phase listeners are kept apart and run
 * first, and stopPropagation in one keeps an event from its target and
 * from the bubble phase, so the tests see what the order of input.ts's
 * listeners does in a browser.
 */
class FakeDocument extends EventTarget {
  activeElement = null;
  visibilityState = "visible";
  capturing = new EventTarget();
  createElement(tag) { return Object.assign(new FakeElement(tag), { owner: this }); }
  addEventListener(type, listener, capture = false) {
    if (capture === true || capture?.capture === true) this.capturing.addEventListener(type, listener);
    else super.addEventListener(type, listener, capture);
  }
  bubbling(event) { return super.dispatchEvent(event); }
  dispatchEvent(event) {
    this.capturing.dispatchEvent(event);
    if (!event.cancelBubble) super.dispatchEvent(event);
    return !event.defaultPrevented;
  }
}

const event = (type, fields = {}) => Object.assign(new Event(type, { cancelable: true }), fields);
const pointer = (type, fields = {}) => event(type, { isPrimary: true, metaKey: false, ...fields });
const key = (type, code, more = {}) => event(type, { code, repeat: false, metaKey: false, ...more });

function page(callbacks = {}) {
  const document = new FakeDocument();
  const screen = new FakeElement();
  screen.owner = document;
  document.activeElement = screen;
  const sink = Object.assign(new FakeElement("textarea"), { owner: document });
  const palette = new FakeElement("p");
  const window = new EventTarget();
  const { sent, send } = recorder();
  const input = attachInput({ screen, sink, document, window, palette, scale: () => 2, ...callbacks }, send);
  /* Keys reach the document's capture listeners; the fake has no tree to propagate through. */
  const type = (code) => {
    const d = key("keydown", code);
    document.dispatchEvent(d);
    document.dispatchEvent(key("keyup", code));
    return d.defaultPrevented;
  };
  return { screen, sink, document, window, palette, sent, input, type };
}

test("through the page, typed keys and clicks reach the worker in order, and focus loss leaves nothing down", () => {
  const { screen, document, sent, input, type } = page();
  assert.equal(type("KeyH"), true);
  type("KeyI");
  type("Enter");
  assert.equal(type("F12"), false, "an unmapped key keeps the browser's action");
  assert.equal(type("F5"), true, "F5 is ABORT's, so the browser does not reload");
  sent.splice(-2);
  assert.equal(type("Backspace"), true, "Backspace is Rubout's, so the browser's action is prevented");
  /* A mouse's place is absolute, its offset from the screen's box over the scale, 2; the place goes before the press. */
  screen.dispatchEvent(pointer("pointerdown", { pointerId: 1, buttons: 1, clientX: 210, clientY: 120 }));
  /* Of a move's coalesced parts only the event's own place counts. */
  const parts = [{ clientX: 214, clientY: 120, buttons: 1 }, { clientX: 230, clientY: 124, buttons: 1 }];
  screen.dispatchEvent(pointer("pointermove", { pointerId: 1, buttons: 1, clientX: 231, clientY: 125,
    getCoalescedEvents: () => parts }));
  screen.dispatchEvent(pointer("pointerup", { pointerId: 1, buttons: 0, clientX: 231, clientY: 125 }));
  assert.equal(screen.focused, 1);
  assert.equal(screen.lockRequests, 0, "the pointer is never locked");
  assert.deepEqual(sent, [press("H"), release("H"), press("I"), release("I"), press("Return"), release("Return"),
    press("rubout"), release("rubout"), { type: "pointer", x: 100, y: 50 }, { type: "mouse", dx: 0, dy: 0, switches: 1 },
    { type: "pointer", x: 110, y: 52 }, { type: "pointer", x: 110, y: 52 }, { type: "mouse", dx: 0, dy: 0, switches: 0 }]);

  sent.length = 0;
  document.dispatchEvent(key("keydown", "ShiftLeft"));
  document.dispatchEvent(key("keydown", "KeyQ"));
  screen.dispatchEvent(pointer("pointerdown", { pointerId: 1, buttons: 2, movementX: 0, movementY: 0 }));
  screen.dispatchEvent(event("blur"));
  assert.deepEqual(sent, [press("Left Shift"), press("Q"), { type: "mouse", dx: 0, dy: 0, switches: 4 },
    release("Left Shift"), release("Q"), { type: "mouse", dx: 0, dy: 0, switches: 0 }]);
  assert.deepEqual(input.keyboard.heldWords(), []);
  assert.equal(input.mouse.heldSwitches(), 0);
});

test("hiding the page releases every key, and a drag from elsewhere moves the mouse but presses nothing", () => {
  const { screen, document, sent, input } = page();
  document.activeElement = null;
  const elsewhere = key("keydown", "KeyE");
  document.dispatchEvent(elsewhere);
  assert.equal(elsewhere.defaultPrevented, false, "a key typed with the focus elsewhere is the page's");
  document.activeElement = screen;
  screen.dispatchEvent(pointer("pointermove", { pointerId: 2, buttons: 1, clientX: 28, clientY: 38 }));
  screen.dispatchEvent(pointer("pointerup", { pointerId: 2, buttons: 0, clientX: 28, clientY: 38 }));
  document.dispatchEvent(key("keydown", "KeyW"));
  document.visibilityState = "hidden";
  document.dispatchEvent(event("visibilitychange"));
  const f1 = key("keydown", "F1");
  document.activeElement = null;
  document.dispatchEvent(f1);
  assert.equal(f1.defaultPrevented, false, "a function key with the focus elsewhere keeps the browser's action");
  assert.deepEqual(sent, [{ type: "pointer", x: 9, y: 9 }, press("W"), release("W")]);
  assert.deepEqual(input.keyboard.heldWords(), []);
});

test("a hover moves the guest's mouse; a press captures the pointer and its release frees it; nothing locks", () => {
  const { screen, sent, input } = page();
  screen.dispatchEvent(pointer("pointermove", { pointerId: 1, buttons: 0, clientX: 16.5, clientY: 28 }));
  assert.deepEqual(sent, [{ type: "pointer", x: 3, y: 4 }], "a hover places the arrow at its screen pixel, the scale 2");
  assert.equal(screen.hasPointerCapture(1), false, "a hover captures nothing");
  sent.length = 0;
  const down = pointer("pointerdown", { pointerId: 1, buttons: 1, movementX: 0, movementY: 0 });
  screen.dispatchEvent(down);
  assert.equal(down.defaultPrevented, true, "a press selects no page text");
  assert.equal(screen.hasPointerCapture(1), true, "a press captures the pointer");
  /* Captured, a drag past the screen's edge still reaches it, clamped to the mouse sheet, with the button held. */
  screen.dispatchEvent(pointer("pointermove", { pointerId: 1, buttons: 1, clientX: 1610, clientY: 4000 }));
  screen.dispatchEvent(pointer("pointerup", { pointerId: 1, buttons: 0, clientX: 1610, clientY: 4000 }));
  assert.equal(screen.hasPointerCapture(1), false, "the release frees the capture");
  assert.deepEqual(sent, [{ type: "mouse", dx: 0, dy: 0, switches: 1 }, { type: "pointer", x: 767, y: 938 },
    { type: "pointer", x: 767, y: 938 }, { type: "mouse", dx: 0, dy: 0, switches: 0 }], "a button change carries its place before it");
  assert.equal(screen.lockRequests, 0, "the pointer is never locked");
  assert.equal(input.mouse.heldSwitches(), 0);
});

test("the palette holds its key while the pointer holds the button, keeps focus, and lets go on focus loss", () => {
  const { screen, palette, sent } = page();
  const buttons = new Map(palette.children.map((b) => [b.textContent, b]));
  assert.deepEqual([...buttons.keys()], PALETTE_KEYS);
  const open = buttons.get("Open parenthesis");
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
  assert.deepEqual(sent, [press("Open parenthesis")]);
  open.dispatchEvent(pointer("pointerup", { pointerId: 4 }));
  buttons.get("plus-minus").dispatchEvent(pointer("pointerdown", { pointerId: 3, button: 0 }));
  screen.dispatchEvent(event("blur"));
  assert.deepEqual(sent, [press("Open parenthesis"), release("Open parenthesis"), press("plus-minus"),
    release("plus-minus")]);
  sent.length = 0;
  /* Keys no browser key reaches, modifiers among them. */
  buttons.get("Left Hyper").dispatchEvent(pointer("pointerdown", { pointerId: 3, button: 0 }));
  buttons.get("Left Top").dispatchEvent(pointer("pointerdown", { pointerId: 5, button: 0 }));
  buttons.get("system").dispatchEvent(pointer("pointerdown", { pointerId: 6, button: 0 }));
  screen.dispatchEvent(event("blur"));
  assert.deepEqual(sent, [press("Left Hyper"), press("Left Top"), press("system"),
    release("Left Hyper"), release("Left Top"), release("system")]);
});

test("the window losing focus releases every key and button", () => {
  const { screen, document, window, sent, input } = page();
  document.dispatchEvent(key("keydown", "ShiftRight"));
  screen.dispatchEvent(pointer("pointerdown", { pointerId: 1, buttons: 1, movementX: 0, movementY: 0 }));
  window.dispatchEvent(event("blur"));
  assert.deepEqual(sent, [press("Right Shift"), { type: "mouse", dx: 0, dy: 0, switches: 1 }, release("Right Shift"),
    { type: "mouse", dx: 0, dy: 0, switches: 0 }]);
  assert.deepEqual(input.keyboard.heldWords(), []);
});

test("a pointer event showing Command up releases the keys held under it", () => {
  const { screen, document, sent } = page();
  document.dispatchEvent(key("keydown", "KeyK", { metaKey: true }));
  screen.dispatchEvent(pointer("pointerdown", { pointerId: 1, buttons: 0, movementX: 0, movementY: 0 }));
  assert.deepEqual(sent, [press("K"), release("K")]);
});

test("a palette press showing Command up first releases Command's key, whose keyup was lost", () => {
  const { document, palette, sent } = page();
  document.dispatchEvent(key("keydown", "MetaLeft", { metaKey: true }));
  const abort = palette.children.find((b) => b.textContent === "Abort");
  abort.dispatchEvent(pointer("pointerdown", { pointerId: 1, button: 0 }));
  assert.deepEqual(sent, [press("Left super"), release("Left super"), press("Abort")]);
});

test("a palette key let go with Command seen up releases Command's key, whose keyup was lost", () => {
  const { document, palette, sent } = page();
  document.dispatchEvent(key("keydown", "MetaLeft", { metaKey: true }));
  const abort = palette.children.find((b) => b.textContent === "Abort");
  abort.dispatchEvent(pointer("pointerdown", { pointerId: 1, button: 0, metaKey: true }));
  abort.dispatchEvent(pointer("pointerup", { pointerId: 1, button: 0 }));
  assert.deepEqual(sent, [press("Left super"), press("Abort"), release("Left super"), release("Abort")]);
});

test("a captured screen click let go with Command seen up releases Command's key, whose keyup was lost", () => {
  const { screen, document, sent, input } = page();
  document.dispatchEvent(key("keydown", "MetaLeft", { metaKey: true }));
  screen.dispatchEvent(pointer("pointerdown", { pointerId: 1, buttons: 1, movementX: 0, movementY: 0, metaKey: true }));
  screen.dispatchEvent(pointer("pointerup", { pointerId: 1, buttons: 0, movementX: 0, movementY: 0 }));
  assert.deepEqual(sent, [press("Left super"), { type: "mouse", dx: 0, dy: 0, switches: 1 }, release("Left super"),
    { type: "mouse", dx: 0, dy: 0, switches: 0 }]);
  assert.deepEqual(input.keyboard.heldWords(), []);
});

test("a key typed with Command seen up first releases Command's key, whose keyup was lost, and stays down", () => {
  const { document, sent, input } = page();
  document.dispatchEvent(key("keydown", "MetaLeft", { metaKey: true }));
  document.dispatchEvent(key("keydown", "KeyA"));
  assert.deepEqual(sent, [press("Left super"), release("Left super"), press("A")]);
  assert.deepEqual(input.keyboard.heldWords(), [word("A")]);
});

test("a hover leaving the screen brings the arrow to the edge it left by, clamped to the mouse sheet", () => {
  const { screen, sent } = page();
  /* A fast motion's last event over the screen can be far from its edge; the leave carries where the pointer went. */
  screen.dispatchEvent(pointer("pointermove", { pointerId: 1, buttons: 0, clientX: 1162, clientY: 1462 }));
  screen.dispatchEvent(pointer("pointerleave", { pointerId: 1, buttons: 0, clientX: 1557, clientY: 1945 }));
  assert.deepEqual(sent, [{ type: "pointer", x: 576, y: 721 }, { type: "pointer", x: 767, y: 938 }]);
  sent.length = 0;
  /* A finger's leave places nothing: its motion is relative. */
  screen.dispatchEvent(pointer("pointerleave", { pointerId: 2, pointerType: "touch", buttons: 0, clientX: 10, clientY: 20 }));
  assert.deepEqual(sent, []);
  /* Nor does the captured pointer's own leave. */
  screen.dispatchEvent(pointer("pointerdown", { pointerId: 1, buttons: 1, clientX: 1162, clientY: 1462 }));
  sent.length = 0;
  screen.dispatchEvent(pointer("pointerleave", { pointerId: 1, buttons: 1, clientX: 10, clientY: 20 }));
  assert.deepEqual(sent, []);
  /* Nor another pointer's leave while that press holds the screen. */
  screen.dispatchEvent(pointer("pointerleave", { pointerId: 3, pointerType: "pen", buttons: 0, clientX: 10, clientY: 20 }));
  assert.deepEqual(sent, []);
  /* A drag let go past the edge: the release places it, and the leave after the capture's loss sends nothing more. */
  screen.dispatchEvent(pointer("pointerup", { pointerId: 1, buttons: 0, clientX: 1557, clientY: 1945 }));
  screen.dispatchEvent(pointer("pointerleave", { pointerId: 1, buttons: 0, clientX: 1557, clientY: 1945 }));
  assert.deepEqual(sent, [{ type: "pointer", x: 767, y: 938 }, { type: "mouse", dx: 0, dy: 0, switches: 0 }]);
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
  const open = palette.children.find((b) => b.textContent === "Open parenthesis");
  open.dispatchEvent(pointer("pointerdown", { pointerId: 1, button: 0, buttons: 1 }));
  open.dispatchEvent(pointer("pointermove", { pointerId: 1, buttons: 3 }));
  open.dispatchEvent(pointer("pointermove", { pointerId: 1, buttons: 2 }));
  assert.deepEqual(sent, [press("Open parenthesis"), release("Open parenthesis")]);
});

/* Each key name's press and release, in turn: what typing a key alone sends. */
const tapped = (...names) => names.flatMap((name) => [press(name), release(name)]);
const text = (sent, now = () => 0) => {
  const keyboard = new Keyboard(sent.send);
  const shown = [];
  const latches = new Latches(keyboard, (name, latch) => shown.push([name, latch]), now);
  return { latches, shown, input: new TextInput(new BrowserKeys(keyboard), latches) };
};
const inserted = (data, more = {}) => ({ inputType: "insertText", data, cancelable: true, ...more });
const sinkKey = (code, key, more = {}) => ({ code, key, keyCode: 0, isComposing: false, repeat: false, ...more });

test("a soft keyboard's text is typed as the keys that type it, shifted characters inside Shift", () => {
  const sent = recorder();
  const { input } = text(sent);
  assert.equal(input.beforeInput(inserted("a")), true);
  assert.equal(input.beforeInput(inserted("A")), true);
  assert.equal(input.beforeInput(inserted("(+ 1")), true);
  assert.deepEqual(sent.sent, [
    ...tapped("A"),
    press("Left Shift"), ...tapped("A"), release("Left Shift"),
    ...tapped("Open parenthesis"),
    press("Left Shift"), ...tapped("Equals"), release("Left Shift"),
    ...tapped("Space", "One"),
  ]);
});

test("a line break or paragraph types Return, a backward delete Rubout, and curly quotes their straight keys", () => {
  const sent = recorder();
  const { input } = text(sent);
  for (const inputType of ["insertLineBreak", "insertParagraph", "deleteContentBackward"])
    assert.equal(input.beforeInput({ inputType, data: null, cancelable: true }), true);
  input.text("\u2019\u201c");
  assert.deepEqual(sent.sent, [...tapped("Return", "Return", "rubout"),
    ...tapped("Apostrophe/center-dot"), press("Left Shift"), ...tapped("Apostrophe/center-dot"), release("Left Shift")]);
});

test("an input the browser will not let the page cancel, or of another kind, is left to the browser", () => {
  const sent = recorder();
  const { input } = text(sent);
  assert.equal(input.beforeInput(inserted("a", { cancelable: false })), false);
  assert.equal(input.beforeInput({ inputType: "insertReplacementText", data: null, cancelable: true }), false);
  assert.equal(input.beforeInput({ inputType: "insertFromPaste", data: "a", cancelable: true }), true, "a paste is refused");
  input.text("a".repeat(TEXT_MAX + 1));
  assert.equal(sent.sent.length, 2 * TEXT_MAX, "an input types at most TEXT_MAX characters");
  sent.sent.length = 0;
  input.text("\u00e9\u{1f600}");
  assert.deepEqual(sent.sent, [], "a character no Space Cadet key types is dropped");
});

test("a keydown that says nothing of its key (229, Unidentified, composing) is left to the input events", () => {
  const sent = recorder();
  const { input } = text(sent);
  assert.equal(input.keyDown(sinkKey("", "Unidentified", { keyCode: 229 })), false);
  assert.equal(input.keyDown(sinkKey("KeyA", "a", { keyCode: 229 })), false);
  assert.equal(input.keyDown(sinkKey("KeyA", "a", { isComposing: true })), false);
  assert.equal(input.keyDown(sinkKey("", "a")), false, "a soft keyboard's character keydown waits for its input event");
  assert.deepEqual(sent.sent, []);
  /* The 229 keydown and the input event it precedes type the character once. */
  input.beforeInput(inserted("a"));
  assert.deepEqual(sent.sent, tapped("A"));
});

test("at the sink a hardware key goes by position, and a soft Enter or Backspace types Return or Rubout", () => {
  const sent = recorder();
  const { input } = text(sent);
  assert.equal(input.keyDown(sinkKey("KeyB", "b")), true);
  assert.equal(input.keyDown(sinkKey("", "Enter")), true);
  assert.equal(input.keyDown(sinkKey("", "Backspace")), true);
  assert.equal(input.keyDown(sinkKey("", "Backspace", { repeat: true })), true);
  assert.deepEqual(sent.sent, [press("B"), ...tapped("Return", "rubout")]);
});

test("a tapped modifier latches, applies to the next key, and lets go; a second tap lets it go unsent", () => {
  const sent = recorder();
  let clock = 0;
  const { latches, input, shown } = text(sent, () => clock);
  latches.tap("Left control");
  assert.equal(latches.latch("Left control"), "latched");
  assert.deepEqual(sent.sent, [], "a latched key is the page's alone");
  input.text("x");
  input.text("y");
  assert.deepEqual(sent.sent, [press("Left control"), ...tapped("X"), release("Left control"), ...tapped("Y")]);
  assert.equal(latches.latch("Left control"), "off");
  sent.sent.length = 0;
  latches.tap("Left Meta");
  clock += DOUBLE_TAP_MS;
  latches.tap("Left Meta");
  assert.equal(latches.latch("Left Meta"), "off");
  latches.tap("rubout");
  assert.deepEqual(sent.sent, tapped("rubout"), "the let-go modifier sent nothing");
  assert.deepEqual(shown, [["Left control", "latched"], ["Left control", "off"], ["Left Meta", "latched"], ["Left Meta", "off"]]);
});

test("two latched modifiers apply together to a keycap, which consumes them", () => {
  const sent = recorder();
  const { latches } = text(sent);
  latches.tap("Left control");
  latches.tap("Left Meta");
  latches.tap("Abort");
  latches.tap("Abort");
  assert.deepEqual(sent.sent, [press("Left control"), press("Left Meta"), ...tapped("Abort"),
    release("Left Meta"), release("Left control"), ...tapped("Abort")]);
});

test("a double tap locks a modifier for every key until a tap lets it go; a lock key stays down between taps", () => {
  const sent = recorder();
  let clock = 0;
  const { latches, input } = text(sent, () => clock);
  latches.tap("Left Hyper");
  clock += DOUBLE_TAP_MS - 1;
  latches.tap("Left Hyper");
  assert.equal(latches.latch("Left Hyper"), "locked");
  input.text("ab");
  latches.tap("Left Hyper");
  input.text("c");
  assert.deepEqual(sent.sent, [press("Left Hyper"), ...tapped("A"), release("Left Hyper"),
    press("Left Hyper"), ...tapped("B"), release("Left Hyper"), ...tapped("C")]);
  sent.sent.length = 0;
  latches.tap("Caps Lock");
  input.text("d");
  latches.tap("Caps Lock");
  assert.deepEqual(sent.sent, [press("Caps Lock"), ...tapped("D/delta"), release("Caps Lock")]);
});

test("a Shift latched and a shifted character press Shift once", () => {
  const sent = recorder();
  const { latches, input } = text(sent);
  latches.tap("Left Shift");
  input.text("A");
  assert.deepEqual(sent.sent, [press("Left Shift"), ...tapped("A"), release("Left Shift")]);
});

test("through the page, a touch on the screen focuses the sink, which types, empties and is the keys' target", () => {
  const { screen, sink, document, sent, type } = page();
  screen.dispatchEvent(pointer("pointerdown", { pointerId: 1, pointerType: "touch", clientX: 10, clientY: 10 }));
  assert.equal(document.activeElement, sink);
  assert.equal(screen.lockRequests, 0, "a touch asks for no pointer lock");
  const before = event("beforeinput", { inputType: "insertText", data: "a" });
  sink.dispatchEvent(before);
  assert.equal(before.defaultPrevented, true, "the textarea is never written");
  /* An IME's text reaches the textarea; it is typed when its composition ends, and the textarea emptied. */
  sink.value = "b";
  sink.dispatchEvent(event("input", { isComposing: true }));
  assert.equal(sink.value, "b");
  sink.dispatchEvent(event("compositionend"));
  assert.equal(sink.value, "");
  sink.value = "c";
  sink.dispatchEvent(event("input", { isComposing: false }));
  assert.equal(sink.value, "");
  assert.equal(type("KeyD"), true, "a hardware key at the sink goes by position");
  assert.deepEqual(sent, tapped("A", "B", "C", "D/delta"));
  sent.length = 0;
  document.dispatchEvent(key("keydown", "KeyE"));
  sink.dispatchEvent(event("blur"));
  assert.deepEqual(sent, [press("E"), release("E")], "the sink losing focus releases every key");
});

test("a finger's drag moves the mouse by the screen's scale, a tap clicks MOUSE-L, a drag clicks nothing", () => {
  const { screen, sent } = page();
  const touch = (type, x, y) => screen.dispatchEvent(pointer(type, { pointerId: 7, pointerType: "touch", clientX: x, clientY: y }));
  touch("pointerdown", 1, 1);
  touch("pointerup", 1, 1);
  assert.deepEqual(sent, [], "the tap that opens the soft keyboard clicks nothing");
  touch("pointerdown", 100, 100);
  touch("pointermove", 110, 96);
  touch("pointerup", 111, 96);
  assert.deepEqual(sent, [{ type: "mouse", dx: 5, dy: -2, switches: 0 }]);
  sent.length = 0;
  touch("pointerdown", 50, 50);
  touch("pointermove", 52, 51);
  touch("pointerup", 52, 51);
  assert.deepEqual(sent, [{ type: "mouse", dx: 1, dy: 0, switches: 0 },
    { type: "mouse", dx: 0, dy: 0, switches: 1 }, { type: "mouse", dx: 0, dy: 0, switches: 0 }]);
});

test("a touch taps a keycap, which shows latched and pressed, and keeps the focus where it was", () => {
  const { sink, document, palette, sent, screen } = page();
  screen.dispatchEvent(pointer("pointerdown", { pointerId: 1, pointerType: "touch", clientX: 0, clientY: 0 }));
  screen.dispatchEvent(pointer("pointerup", { pointerId: 1, pointerType: "touch", clientX: 0, clientY: 0 }));
  sent.length = 0;
  const control = palette.children.find((b) => b.textContent === "Left control");
  const touchstart = event("touchstart");
  control.dispatchEvent(touchstart);
  assert.equal(touchstart.defaultPrevented, true, "the soft keyboard stays open");
  const down = pointer("pointerdown", { pointerId: 2, pointerType: "touch", button: 0 });
  control.dispatchEvent(down);
  assert.equal(down.defaultPrevented, true);
  control.dispatchEvent(pointer("pointerup", { pointerId: 2, pointerType: "touch" }));
  assert.equal(control.getAttribute("aria-pressed"), "true");
  assert.equal(control.dataset.latch, "latched");
  assert.equal(document.activeElement, sink);
  sink.dispatchEvent(event("beforeinput", { inputType: "insertText", data: "x" }));
  assert.deepEqual(sent, [press("Left control"), ...tapped("X"), release("Left control")]);
  assert.equal(control.getAttribute("aria-pressed"), null);
  assert.equal(control.dataset.latch, undefined);
});

test("a tap's end on the screen is prevented and a mouse press there moves no focus, both prevented, so iOS makes no mouse press to take the focus", () => {
  const { screen, sink, document, sent } = page();
  const touch = (type) => screen.dispatchEvent(pointer(type, { pointerId: 3, pointerType: "touch", clientX: 5, clientY: 5 }));
  for (let tap = 0; tap < 2; tap++) {
    touch("pointerdown");
    touch("pointerup");
    /* What iOS WebKit sends after a tap's pointerup: the touch's end, then, unless that was prevented, a mouse press. */
    const end = event("touchend");
    screen.dispatchEvent(end);
    assert.equal(end.defaultPrevented, true, "the tap makes no mouse press or click");
    const press = event("mousedown");
    screen.dispatchEvent(press);
    assert.equal(press.defaultPrevented, true, "a mouse press that comes all the same moves no focus");
    assert.equal(document.activeElement, sink);
  }
  /* The sink kept the focus, so only the first tap was the one that opens the soft keyboard: the second clicked MOUSE-L. */
  assert.deepEqual(sent, [{ type: "mouse", dx: 0, dy: 0, switches: 1 }, { type: "mouse", dx: 0, dy: 0, switches: 0 }]);
});

test("a touch's tap on a keycap that types its key tells the page, one that latches does not; the page is told the latched keys", () => {
  const told = [];
  const { screen, palette, sent } = page({ latched: (names) => told.push(["latched", [...names]]), tappedKey: (name) => told.push(["tapped", name]) });
  screen.dispatchEvent(pointer("pointerdown", { pointerId: 1, pointerType: "touch", clientX: 0, clientY: 0 }));
  const tap = (name) => palette.children.find((b) => b.textContent === name)
    .dispatchEvent(pointer("pointerdown", { pointerId: 2, pointerType: "touch", button: 0 }));
  tap("Left control");
  tap("Left Meta");
  tap("Caps Lock");
  assert.deepEqual(told, [["latched", ["Left control"]], ["latched", ["Left control", "Left Meta"]],
    ["latched", ["Left control", "Left Meta", "Caps Lock"]]], "a shifting or lock key only latches");
  told.length = 0;
  sent.length = 0;
  tap("Abort");
  assert.deepEqual(sent, [press("Left control"), press("Left Meta"), ...tapped("Abort"), release("Left Meta"), release("Left control")],
    "ABORT reaches the guest inside the latched keys");
  assert.deepEqual(told, [["latched", ["Left Meta", "Caps Lock"]], ["latched", ["Caps Lock"]], ["tapped", "Abort"]],
    "the latched keys let go after ABORT, the locked one stays, and the page is told the key typed");
  told.length = 0;
  tap("Open parenthesis");
  tap("rubout");
  assert.deepEqual(told, [["tapped", "Open parenthesis"], ["tapped", "rubout"]], "a character or editing key is told by name too");
});

test("a two-finger tap clicks MOUSE-R, a three-finger tap MOUSE-M, whichever finger lifts first; a multi-finger touch never moves the cursor", () => {
  const { screen, sent } = page();
  const finger = (type, id, x, y) => screen.dispatchEvent(pointer(type, { pointerId: id, isPrimary: id === 1,
    pointerType: "touch", clientX: x, clientY: y }));
  finger("pointerdown", 1, 0, 0);
  finger("pointerup", 1, 0, 0);
  assert.deepEqual(sent, [], "the tap that opens the soft keyboard clicks nothing");
  const click = (switches) => [{ type: "mouse", dx: 0, dy: 0, switches }, { type: "mouse", dx: 0, dy: 0, switches: 0 }];

  finger("pointerdown", 1, 50, 50);
  finger("pointerdown", 2, 80, 50);
  finger("pointermove", 1, 53, 51);
  finger("pointerup", 1, 53, 51);
  assert.deepEqual(sent, [], "no click while a finger is still down, and no motion");
  finger("pointerup", 2, 80, 50);
  assert.deepEqual(sent, click(4), "two fingers click MOUSE-R");
  sent.length = 0;

  finger("pointerdown", 1, 50, 50);
  finger("pointerdown", 2, 80, 50);
  finger("pointerdown", 3, 110, 50);
  finger("pointerup", 3, 110, 50);
  finger("pointerup", 2, 80, 50);
  finger("pointerup", 1, 50, 50);
  assert.deepEqual(sent, click(2), "three fingers click MOUSE-M, however many remain at the end");
  sent.length = 0;

  finger("pointerdown", 1, 50, 50);
  finger("pointerdown", 2, 80, 50);
  finger("pointermove", 2, 120, 50);
  finger("pointerup", 2, 120, 50);
  finger("pointerup", 1, 50, 50);
  assert.deepEqual(sent, [], "a two-finger drag clicks nothing and moves nothing");

  finger("pointerdown", 1, 50, 50);
  finger("pointerdown", 2, 80, 50);
  finger("pointercancel", 2, 80, 50);
  finger("pointerup", 1, 50, 50);
  assert.deepEqual(sent, [], "a cancelled touch clicks nothing");
  for (let id = 1; id <= 4; id++) finger("pointerdown", id, 10 * id, 10);
  for (let id = 1; id <= 4; id++) finger("pointerup", id, 10 * id, 10);
  assert.deepEqual(sent, [], "four fingers click nothing");
  finger("pointerdown", 1, 50, 50);
  finger("pointerup", 1, 50, 50);
  assert.deepEqual(sent, click(1), "one finger, after them, clicks MOUSE-L");
});

test("a touch's fingers each keep within the tap slop, a lost lift is forgotten at the next touch, and the keyboard-opening touch clicks with no finger", () => {
  const { screen, sent } = page();
  const finger = (type, id, x, y) => screen.dispatchEvent(pointer(type, { pointerId: id, isPrimary: id === 1,
    pointerType: "touch", clientX: x, clientY: y }));
  const click = (switches) => [{ type: "mouse", dx: 0, dy: 0, switches }, { type: "mouse", dx: 0, dy: 0, switches: 0 }];
  /* The touch that opens the soft keyboard, a second finger landing in it. */
  finger("pointerdown", 1, 0, 0);
  finger("pointerdown", 2, 30, 0);
  finger("pointerup", 2, 30, 0);
  finger("pointerup", 1, 0, 0);
  assert.deepEqual(sent, [], "a second finger does not make the opening touch click");

  /* Three fingers each 3px astray: under the slop each, over it together. */
  for (const id of [1, 2, 3]) finger("pointerdown", id, 40 * id, 50);
  for (const id of [1, 2, 3]) finger("pointerup", id, 40 * id + 3, 50);
  assert.deepEqual(sent, click(2), "three fingers each within the slop click MOUSE-M");
  sent.length = 0;

  /* A second finger whose lift never comes: the next primary finger begins a fresh touch. */
  finger("pointerdown", 1, 50, 50);
  finger("pointerdown", 2, 80, 50);
  finger("pointerup", 1, 50, 50);
  finger("pointerdown", 1, 50, 50);
  finger("pointerup", 1, 50, 50);
  assert.deepEqual(sent, click(1), "a single tap after a lost lift clicks MOUSE-L");
});

test("each lock key is a shifting key, and focus loss releases a lock tapped down and shows it up", () => {
  assert.ok([...LOCK_KEYS].every((name) => CADET_SHIFTING.has(name)));
  const { screen, sink, palette, sent } = page();
  screen.dispatchEvent(pointer("pointerdown", { pointerId: 1, pointerType: "touch", clientX: 0, clientY: 0 }));
  const caps = palette.children.find((b) => b.textContent === "Caps Lock");
  caps.dispatchEvent(pointer("pointerdown", { pointerId: 2, pointerType: "touch", button: 0 }));
  assert.equal(caps.dataset.latch, "locked");
  sink.dispatchEvent(event("blur"));
  assert.deepEqual(sent, [press("Caps Lock"), release("Caps Lock")]);
  assert.equal(caps.getAttribute("aria-pressed"), null);
});

test("while a pen's press holds the screen, a mouse's hover neither moves nor lets go of the button", () => {
  const { screen, sent } = page();
  screen.dispatchEvent(pointer("pointerdown", { pointerId: 5, pointerType: "pen", buttons: 1, movementX: 0, movementY: 0 }));
  screen.dispatchEvent(pointer("pointermove", { pointerId: 1, pointerType: "mouse", buttons: 0, clientX: 18, clientY: 20 }));
  assert.deepEqual(sent, [{ type: "mouse", dx: 0, dy: 0, switches: 1 }]);
  screen.dispatchEvent(pointer("pointerup", { pointerId: 5, pointerType: "pen", buttons: 0, movementX: 0, movementY: 0 }));
  screen.dispatchEvent(pointer("pointermove", { pointerId: 1, pointerType: "mouse", buttons: 0, clientX: 18, clientY: 20 }));
  assert.deepEqual(sent.slice(1), [{ type: "mouse", dx: 0, dy: 0, switches: 0 }, { type: "pointer", x: 4, y: 0 }]);
});
