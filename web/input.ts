// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page's keyboard and mouse (design.md 10.2): browser events become
// the worker's key and mouse events (web/protocol.ts), one for each
// press, release, motion or button change, in the order they happen,
// never merged. The worker queues them in that order (web/machine.ts).
//
// The invariant that keeps a key from staying down: the guest holds
// exactly the Space Cadet keys some source holds now, a source being a
// browser key or a pointer on a palette button. Every way a source can
// lose its key without telling the page (focus leaving the screen, the
// page hidden, macOS withholding a release while Command is down, a
// release lost before a second press) ends in a Keyboard release, which
// sends the release word.

import type { InputEvent } from "./machine.ts";
import { CADET_KEYS, DEFAULT_KEY_MAP, PALETTE_KEYS, RELEASE_BIT, REPORTED_UNDER_COMMAND } from "./keymap.ts";
import { MOUSE_COUNT_MAX, MOUSE_COUNT_MIN } from "./protocol.ts";

export type Send = (event: InputEvent) => void;

/*
 * The Space Cadet keys held down, by source. A key is pressed when its
 * first source takes it and released when its last lets go, so two
 * browser keys mapped to one Space Cadet key (Enter and the keypad's Enter) press it once.
 */
export class Keyboard {
  private readonly send: Send;
  /* Each held press word's sources, in the order the words were pressed. */
  private readonly holders = new Map<number, Set<string>>();
  private readonly held = new Map<string, number>();

  constructor(send: Send) {
    this.send = send;
  }

  /* Source presses the key name; a source still holding a key releases it first. */
  press(source: string, name: string): void {
    const word = CADET_KEYS.get(name);
    if (word === undefined) throw new RangeError(`no Space Cadet key is named ${name}`);
    this.release(source);
    const sources = this.holders.get(word) ?? new Set<string>();
    if (sources.size === 0) {
      this.holders.set(word, sources);
      this.send({ type: "key", word });
    }
    sources.add(source);
    this.held.set(source, word);
  }

  /* Source lets go of its key, if it holds one. */
  release(source: string): void {
    const word = this.held.get(source);
    if (word === undefined) return;
    this.held.delete(source);
    const sources = this.holders.get(word)!;
    sources.delete(source);
    if (sources.size > 0) return;
    this.holders.delete(word);
    this.send({ type: "key", word: word | RELEASE_BIT });
  }

  /* Every source the test picks lets go, in the order the sources pressed. */
  releaseWhere(test: (source: string) => boolean): void {
    for (const source of [...this.held.keys()]) if (test(source)) this.release(source);
  }

  releaseAll(): void {
    this.releaseWhere(() => true);
  }

  /* The press words of the keys the guest holds down. */
  heldWords(): number[] {
    return [...this.holders.keys()];
  }
}

/* The fields of a KeyboardEvent the map reads. */
export interface KeyFields {
  code: string;
  repeat: boolean;
}

const KEY_SOURCE = "key:";
const keySource = (code: string) => KEY_SOURCE + code;

/*
 * A browser key let go when Command is seen up, as its keyup may never
 * come: macOS withholds a key's keyup while Command is down, and
 * Command's own may be lost; the other modifiers' keyups it reports.
 */
const releasedWithCommand = (source: string) =>
  source.startsWith(KEY_SOURCE) && !REPORTED_UNDER_COMMAND.has(source.slice(KEY_SOURCE.length));

/*
 * The browser's keys over a Keyboard, through a map from
 * KeyboardEvent.code to Space Cadet key names. Auto-repeat is dropped:
 * the guest sees the physical presses and releases.
 *
 * On macOS a key released while Command is down sends no keyup. The
 * page tells observeCommand whether each key and pointer event shows
 * Command down (metaKey) before it acts on the event (attachInput). When
 * one shows Command up after one showed it down, every browser key still
 * held is released except Shift, Control, Alt and Caps Lock, Command's
 * own keys included. That covers Command's own keyup, a keyup the page
 * never saw (Command's own among them, so Super is not left down), and
 * Command held before the screen had focus.
 */
export class BrowserKeys {
  private readonly keyboard: Keyboard;
  private readonly map: ReadonlyMap<string, string>;
  private command = false;

  constructor(keyboard: Keyboard, map: ReadonlyMap<string, string> = DEFAULT_KEY_MAP) {
    for (const [code, name] of map)
      if (!CADET_KEYS.has(name)) throw new RangeError(`the key map sends ${code} to ${name}, which is no Space Cadet key`);
    this.keyboard = keyboard;
    this.map = map;
  }

  /* A keydown: whether the page took it, so the caller prevents the browser's action. */
  keyDown(event: KeyFields): boolean {
    const name = this.map.get(event.code);
    if (name === undefined) return false;
    if (!event.repeat) this.keyboard.press(keySource(event.code), name);
    return true;
  }

  /* A keyup: whether the page took it. */
  keyUp(event: KeyFields): boolean {
    if (!this.map.has(event.code)) return false;
    this.keyboard.release(keySource(event.code));
    return true;
  }

  /* An event's word on Command: down or up. */
  observeCommand(command: boolean): void {
    if (this.command && !command) this.keyboard.releaseWhere(releasedWithCommand);
    this.command = command;
  }
}

/* The fields of a PointerEvent the mouse reads. */
export interface PointerFields {
  movementX: number;
  movementY: number;
  buttons: number;
}

/*
 * PointerEvent.buttons (1 primary, 2 secondary, 4 auxiliary) as the I/O
 * board's switches (1 MOUSE-L, 2 middle, 4 MOUSE-R; device contract 7.3).
 */
export const switchesOf = (buttons: number) => (buttons & 1) | ((buttons & 4) >> 1) | ((buttons & 2) << 1);

/*
 * The mouse: each pointer event's motion and buttons as one mouse event,
 * sent when it moves the counters or changes the switches. Motion is in
 * CSS pixels; scale() gives the CSS pixels a screen pixel the screen is
 * shown at (web/screen.ts screenScale), read at each event, and the motion
 * is divided by it: counts are in screen pixels, so the cursor's speed
 * does not depend on the size the screen is shown at (the guest applies
 * its own speed table to the counts). A scale that is not a positive
 * finite number counts as 1. Motion counts are whole: the motion short of
 * a whole screen pixel carries into the next event, kept in CSS pixels so
 * rounding in the division loses nothing. One event's count is clamped to
 * what the board takes (-2048 to 2047), which a heavily reduced screen
 * can reach; a clamped motion carries nothing.
 */
export class Mouse {
  private readonly send: Send;
  private readonly scale: () => number;
  private switches = 0;
  private carryX = 0;
  private carryY = 0;

  constructor(send: Send, scale: () => number = () => 1) {
    this.send = send;
    this.scale = scale;
  }

  pointer(event: PointerFields): void {
    const switches = Number.isInteger(event.buttons) ? switchesOf(event.buttons) : this.switches;
    const given = this.scale();
    const scale = Number.isFinite(given) && given > 0 ? given : 1;
    const [dx, carryX] = whole(this.carryX + finite(event.movementX), scale);
    const [dy, carryY] = whole(this.carryY + finite(event.movementY), scale);
    this.carryX = carryX;
    this.carryY = carryY;
    if (dx === 0 && dy === 0 && switches === this.switches) return;
    this.switches = switches;
    this.send({ type: "mouse", dx, dy, switches });
  }

  /* Every button lets go. */
  releaseAll(): void {
    this.carryX = this.carryY = 0;
    if (this.switches === 0) return;
    this.switches = 0;
    this.send({ type: "mouse", dx: 0, dy: 0, switches: 0 });
  }

  heldSwitches(): number {
    return this.switches;
  }
}

const finite = (n: number) => (Number.isFinite(n) ? n : 0);

/* A motion in CSS pixels as a count of screen pixels the board takes, and the CSS pixels left over. */
function whole(motion: number, scale: number): [number, number] {
  const count = Math.trunc(motion / scale) || 0; /* never -0 */
  const clamped = Math.min(MOUSE_COUNT_MAX, Math.max(MOUSE_COUNT_MIN, count));
  return [clamped, clamped === count ? motion - count * scale : 0];
}

/* The page elements input attaches to, as far as it uses them. */
export interface InputTargets {
  screen: HTMLElement; /* focusable; the target of keys and the pointer */
  document: Document;
  window: Window; /* whose blur says the page lost focus to another window */
  palette: HTMLElement; /* receives a button for each palette key */
  scale(): number; /* CSS pixels a screen pixel the screen is shown at now (Mouse) */
}

export interface Input {
  keyboard: Keyboard;
  mouse: Mouse;
  /* Releases every key and button the guest holds. */
  releaseAll(): void;
}

/*
 * Wires the screen's keys, the pointer and the palette to send. While
 * the screen has focus every mapped key goes to the guest,
 * and the page and the browser act on it no further, Command and Control shortcuts on
 * those keys included; keys the browser keeps for itself (Command-W,
 * Command-Tab) are what the palette is for. A click on the screen
 * focuses it and asks for pointer lock, so motion is relative and
 * unbounded. The primary pointer (the mouse, or a first touch) reaches
 * the guest only while it is locked to the screen or captured by a press
 * that began there, so a drag from elsewhere presses nothing. The screen
 * or the window losing focus, or the page hidden, releases every key and
 * button.
 */
export function attachInput(targets: InputTargets, send: Send,
                            map: ReadonlyMap<string, string> = DEFAULT_KEY_MAP): Input {
  const { screen, document, window, palette, scale } = targets;
  const keyboard = new Keyboard(send);
  const keys = new BrowserKeys(keyboard, map);
  const mouse = new Mouse(send, scale);
  const releaseAll = () => {
    keyboard.releaseAll();
    mouse.releaseAll();
  };

  /*
   * Every keydown, keyup, pointerdown, pointermove and pointerup, wherever
   * on the page, first tells keys whether Command is down: registered
   * before every other listener of the page and in the document's capture
   * phase, this runs before any of them acts on the event. A pointercancel
   * or a capture loss is not asked: each follows an event already asked,
   * and a wrong reading there could only release Super while it is held.
   */
  for (const type of ["keydown", "keyup", "pointerdown", "pointermove", "pointerup"] as const)
    document.addEventListener(type, (event) => keys.observeCommand(event.metaKey), true);

  /* In the capture phase, so the page's own handlers see no key the guest takes. */
  const focused = () => document.activeElement === screen;
  const take = (event: KeyboardEvent) => {
    event.preventDefault();
    event.stopPropagation();
  };
  document.addEventListener("keydown", (event) => focused() && keys.keyDown(event) && take(event), true);
  document.addEventListener("keyup", (event) => focused() && keys.keyUp(event) && take(event), true);
  screen.addEventListener("blur", releaseAll);
  window.addEventListener("blur", releaseAll);
  document.addEventListener("visibilitychange", () => document.visibilityState === "hidden" && releaseAll());

  const locked = () => document.pointerLockElement === screen;
  const active = (event: PointerEvent) => locked() || screen.hasPointerCapture(event.pointerId);
  screen.addEventListener("pointerdown", (event) => {
    if (!event.isPrimary) return;
    screen.focus({ preventScroll: true });
    /* Capture throws while a pointer is locked; locked, every event reaches the screen anyway. */
    if (!locked()) {
      screen.setPointerCapture(event.pointerId);
      requestLock(screen);
    }
    mouse.pointer(event);
  });
  screen.addEventListener("pointermove", (event) => {
    if (!event.isPrimary || !active(event)) return;
    const parts = event.getCoalescedEvents?.() ?? [];
    for (const part of parts.length > 0 ? parts : [event]) mouse.pointer(part);
  });
  screen.addEventListener("pointerup", (event) => event.isPrimary && active(event) && mouse.pointer(event));
  screen.addEventListener("pointercancel", (event) => event.isPrimary && mouse.releaseAll());
  screen.addEventListener("lostpointercapture", (event) => event.isPrimary && !locked() && mouse.releaseAll());
  document.addEventListener("pointerlockchange", () => locked() || mouse.releaseAll());
  screen.addEventListener("contextmenu", (event) => event.preventDefault());

  for (const name of PALETTE_KEYS) palette.append(paletteButton(document, keyboard, name));
  return { keyboard, mouse, releaseAll };
}

/* Asks for pointer lock; a refusal (no support, too soon after a release) leaves capture to carry the pointer. */
function requestLock(screen: HTMLElement): void {
  try {
    void Promise.resolve(screen.requestPointerLock?.()).catch(() => undefined);
  } catch {
    /* An older browser throws rather than rejects; capture still carries the pointer. */
  }
}

/*
 * A palette key: held while a pointer holds the button down with its
 * primary button (a chord's other buttons do not hold it), each pointer
 * its own source. Pressing it keeps the focus where it was, so a palette
 * modifier and a typed key combine.
 */
function paletteButton(document: Document, keyboard: Keyboard, name: string): HTMLButtonElement {
  const button = document.createElement("button");
  button.type = "button";
  button.textContent = name;
  const source = (event: PointerEvent) => `palette:${name}:${event.pointerId}`;
  button.addEventListener("mousedown", (event) => event.preventDefault());
  button.addEventListener("contextmenu", (event) => event.preventDefault());
  button.addEventListener("pointerdown", (event) => {
    if (event.button !== 0) return;
    button.setPointerCapture(event.pointerId);
    keyboard.press(source(event), name);
  });
  for (const type of ["pointerup", "pointercancel", "lostpointercapture"] as const)
    button.addEventListener(type, (event) => keyboard.release(source(event)));
  button.addEventListener("pointermove", (event) => (event.buttons & 1) === 0 && keyboard.release(source(event)));
  return button;
}
