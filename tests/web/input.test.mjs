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
import { attachInput, BrowserKeys, Keyboard, Mouse, switchesOf } from "../../web/input.ts";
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

test("every Space Cadet key is on the default map or the palette, and a map to an unknown key is refused", () => {
  const mapped = new Set(DEFAULT_KEY_MAP.values());
  for (const name of [...mapped, ...PALETTE_KEYS]) assert.ok(CADET_KEYS.has(name), name);
  assert.deepEqual([...CADET_KEYS.keys()].filter((name) => !mapped.has(name) && !PALETTE_KEYS.includes(name)), []);
  assert.equal(new Set(PALETTE_KEYS).size, PALETTE_KEYS.length, "no palette key twice");
  assert.deepEqual(PALETTE_KEYS.filter((name) => mapped.has(name)), ["rubout", "Left control", "Left Meta", "Left super"],
    "the palette repeats only Rubout and the modifiers whose chords a browser may keep");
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

test("auto-repeat sends nothing and an unmapped key is left to the browser", () => {
  const { sent, send } = recorder();
  const keys = new BrowserKeys(new Keyboard(send));
  keys.keyDown(down("KeyQ"));
  assert.equal(keys.keyDown(down("KeyQ", { repeat: true })), true);
  for (const code of ["F5", "BracketLeft", "BracketRight"]) {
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
  /* As in a browser, with no tree between: the document's capture phase, the target, the document's bubble phase. */
  dispatchEvent(event) {
    if (this.owner === undefined) return super.dispatchEvent(event);
    this.owner.capturing.dispatchEvent(event);
    if (!event.cancelBubble) super.dispatchEvent(event);
    if (!event.cancelBubble) this.owner.bubbling(event);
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
  pointerLockElement = null;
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

function page() {
  const document = new FakeDocument();
  const screen = new FakeElement();
  screen.owner = document;
  document.activeElement = screen;
  const palette = new FakeElement("p");
  const window = new EventTarget();
  const { sent, send } = recorder();
  const input = attachInput({ screen, document, window, palette, scale: () => 2 }, send);
  /* Keys reach the document's capture listeners; the fake has no tree to propagate through. */
  const type = (code) => {
    const d = key("keydown", code);
    document.dispatchEvent(d);
    document.dispatchEvent(key("keyup", code));
    return d.defaultPrevented;
  };
  return { screen, document, window, palette, sent, input, type };
}

test("through the page, typed keys and clicks reach the worker in order, and focus loss leaves nothing down", () => {
  const { screen, document, sent, input, type } = page();
  assert.equal(type("KeyH"), true);
  type("KeyI");
  type("Enter");
  assert.equal(type("F12"), false, "an unmapped key keeps the browser's action");
  assert.equal(type("Backspace"), true, "Backspace is Rubout's, so the browser's action is prevented");
  screen.dispatchEvent(pointer("pointerdown", { pointerId: 1, buttons: 1, movementX: 0, movementY: 0 }));
  /* The coalesced moves are sent one by one, never merged, each divided by the screen's scale, 2. */
  const parts = [{ movementX: 4, movementY: 0, buttons: 1 }, { movementX: 6, movementY: 2, buttons: 1 }];
  screen.dispatchEvent(pointer("pointermove", { pointerId: 1, buttons: 1, movementX: 10, movementY: 2,
    getCoalescedEvents: () => parts }));
  screen.dispatchEvent(pointer("pointerup", { pointerId: 1, buttons: 0, movementX: 0, movementY: 0 }));
  assert.equal(screen.focused, 1);
  assert.equal(screen.lockRequests, 1);
  assert.deepEqual(sent, [press("H"), release("H"), press("I"), release("I"), press("Return"), release("Return"),
    press("rubout"), release("rubout"), { type: "mouse", dx: 0, dy: 0, switches: 1 }, { type: "mouse", dx: 2, dy: 0, switches: 1 },
    { type: "mouse", dx: 3, dy: 1, switches: 1 }, { type: "mouse", dx: 0, dy: 0, switches: 0 }]);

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
  /* Keys no browser key reaches, modifiers of both hands among them. */
  buttons.get("Left Hyper").dispatchEvent(pointer("pointerdown", { pointerId: 3, button: 0 }));
  buttons.get("Right Top").dispatchEvent(pointer("pointerdown", { pointerId: 5, button: 0 }));
  buttons.get("system").dispatchEvent(pointer("pointerdown", { pointerId: 6, button: 0 }));
  screen.dispatchEvent(event("blur"));
  assert.deepEqual(sent, [press("Left Hyper"), press("Right Top"), press("system"),
    release("Left Hyper"), release("Right Top"), release("system")]);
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
