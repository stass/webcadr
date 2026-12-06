// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page's keyboard and mouse (design.md 10.2): browser events become
// the worker's key and mouse events (web/protocol.ts), one for each
// press, release, motion or button change, in the order they happen,
// never merged. The worker queues them in that order (web/machine.ts).
// On a touch device the soft keyboard's text, the finger on the screen
// and taps on the keycaps become the same events (TextInput, TouchMouse,
// Latches).
//
// The invariant that keeps a key from staying down: the guest holds
// exactly the Space Cadet keys some source holds now, a source being a
// browser key, a pointer on a palette button, a lock key tapped down by
// touch, or a key Latches types (held only while it types it). A modifier
// latched by touch is the page's alone, never held in the guest. Every way
// a source can lose its key without telling the page (focus leaving the
// screen or the text sink, the page hidden, macOS withholding a release while Command is down, a
// release lost before a second press) ends in a Keyboard release, which
// sends the release word.

import type { InputEvent } from "./machine.ts";
import { CADET_KEYS, CADET_SHIFTING, CADET_TYPING, DEFAULT_KEY_MAP, LOCK_KEYS, PALETTE_KEYS, RELEASE_BIT,
  REPORTED_UNDER_COMMAND, TYPOGRAPHIC } from "./keymap.ts";
import { onSheet, type SheetPoint } from "./pointer.ts";
import { MOUSE_COUNT_MAX, MOUSE_COUNT_MIN, SCREEN_WIDTH } from "./protocol.ts";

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
  /* The last place sent, null before one. */
  private placed: SheetPoint | null = null;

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

  /*
   * A mouse's or a pen's pointer at (x, y) in screen pixels, which the
   * worker moves the guest's arrow to (web/pointer.ts): the place, its
   * whole pixel clamped to the mouse sheet, sent when it changes and
   * before every change of the buttons, then the buttons, sent when they
   * change. The worker holds a button change back until the arrow reaches
   * the place sent before it, so a click lands where the pointer clicked,
   * even when an earlier place never reached the worker (the page sends
   * input only while the machine runs). A place that is not finite moves
   * nothing.
   */
  place(x: number, y: number, buttons: number): void {
    const switches = Number.isInteger(buttons) ? switchesOf(buttons) : this.switches;
    if (Number.isFinite(x) && Number.isFinite(y)) {
      const at = onSheet(Math.floor(x), Math.floor(y));
      if (at.x !== this.placed?.x || at.y !== this.placed?.y || switches !== this.switches) {
        this.placed = at;
        this.send({ type: "pointer", x: at.x, y: at.y });
      }
    }
    if (switches === this.switches) return;
    this.switches = switches;
    this.send({ type: "mouse", dx: 0, dy: 0, switches });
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

/* A latching key's state: let go, latched for the next key typed, or locked for every key until a tap lets it go. */
export type Latch = "off" | "latched" | "locked";

/* Two taps on a shifting keycap this close together (milliseconds) lock it. */
export const DOUBLE_TAP_MS = 400;

const TAPPED = "tap";
const latchSource = (name: string) => `latch:${name}`;

/* Whether a tap on the key latches or locks it (Latches) rather than typing it. */
export const latching = (name: string): boolean => LOCK_KEYS.has(name) || CADET_SHIFTING.has(name);

/*
 * The palette by touch, and the keys typed as characters (TextInput): a
 * finger cannot hold a keycap while the soft keyboard types, so a tap
 * on a keycap acts at once. A tap on a shifting key latches it; the next
 * key typed, a character or a keycap, is typed inside every latched and
 * locked key, and then the latched ones let go. A second tap on a latched
 * key lets it go, or locks it if it comes within DOUBLE_TAP_MS of the
 * first; a tap on a locked key lets it go. A latched or locked key is the
 * page's alone until a key is typed inside it: the guest sees its press
 * just before the key's and its release just after, so letting one go
 * sends nothing. A lock key (LOCK_KEYS) is the exception, as on the Space
 * Cadet: one tap presses it in the guest and the next releases it, and it
 * shows locked meanwhile. A tap on any other key presses and releases it.
 * show(name, latch) is told each change, for the keycap to show.
 */
export class Latches {
  private readonly keyboard: Keyboard;
  private readonly show: (name: string, latch: Latch) => void;
  private readonly now: () => number;
  private readonly latches = new Map<string, Latch>();
  private readonly latchedAt = new Map<string, number>();

  constructor(keyboard: Keyboard, show: (name: string, latch: Latch) => void = () => undefined,
              now: () => number = () => performance.now()) {
    this.keyboard = keyboard;
    this.show = show;
    this.now = now;
  }

  tap(name: string): void {
    if (LOCK_KEYS.has(name)) this.tapLock(name);
    else if (CADET_SHIFTING.has(name)) this.tapShift(name);
    else this.type(name);
  }

  /* Presses and releases the key name, with Shift if shifted, inside the latched and locked keys, which the latched then let go. */
  type(name: string, shifted = false): void {
    const inside = [...this.latches].filter(([held, latch]) => latch !== "off" && !LOCK_KEYS.has(held)).map(([held]) => held);
    const around = [...new Set(shifted ? [...inside, "Left Shift"] : inside)];
    for (const held of around) this.keyboard.press(latchSource(held), held);
    this.keyboard.press(TAPPED, name);
    this.keyboard.release(TAPPED);
    for (const held of around.reverse()) this.keyboard.release(latchSource(held));
    for (const held of inside) if (this.latches.get(held) === "latched") this.set(held, "off");
  }

  /* The lock keys let go, as the keyboard released them (focus loss). */
  releaseLocks(): void {
    for (const [held, latch] of this.latches) if (LOCK_KEYS.has(held) && latch !== "off") this.set(held, "off");
  }

  latch(name: string): Latch {
    return this.latches.get(name) ?? "off";
  }

  /* The keys latched or locked, in the order first tapped. */
  held(): string[] {
    return [...this.latches].filter(([, latch]) => latch !== "off").map(([name]) => name);
  }

  private tapShift(name: string): void {
    const latch = this.latch(name);
    if (latch === "off") {
      this.latchedAt.set(name, this.now());
      this.set(name, "latched");
    } else if (latch === "latched" && this.now() - this.latchedAt.get(name)! < DOUBLE_TAP_MS) {
      this.set(name, "locked");
    } else {
      this.set(name, "off");
    }
  }

  private tapLock(name: string): void {
    if (this.latch(name) === "off") {
      this.keyboard.press(latchSource(name), name);
      this.set(name, "locked");
    } else {
      this.keyboard.release(latchSource(name));
      this.set(name, "off");
    }
  }

  private set(name: string, latch: Latch): void {
    this.latches.set(name, latch);
    this.show(name, latch);
  }
}

/* The fields of a KeyboardEvent at the text sink TextInput reads. */
export interface SinkKeyFields extends KeyFields {
  key: string;
  keyCode: number;
  isComposing: boolean;
}

/* The fields of an InputEvent TextInput reads. */
export interface InputFields {
  inputType: string;
  data: string | null;
  cancelable: boolean;
}

/* The characters and named keys a soft keyboard types that are Space Cadet keys of their own. */
const NAMED_CHARACTERS: ReadonlyMap<string, string> = new Map([
  [" ", "Space"], ["\n", "Return"], ["\r", "Return"], ["\t", "tab"],
]);

/* The keys a soft keyboard's keydown may name without a position. */
const NAMED_KEYS: ReadonlyMap<string, string> = new Map([["Enter", "Return"], ["Backspace", "rubout"]]);

/* The most characters one input types: more (a long paste or dictation) would overrun the worker's queue. */
export const TEXT_MAX = 256;

/*
 * The text sink: a hidden textarea that holds the focus on a touch
 * device, so the soft keyboard opens, and whose typing becomes Space
 * Cadet keys. A keydown whose key position the map knows (a hardware
 * keyboard) goes through BrowserKeys as at the screen. A keydown that
 * says nothing of its key (key "Unidentified", keyCode 229, or composing:
 * a soft keyboard's usual report) is left to the input events that
 * follow. Any other keydown of Enter or Backspace (a soft keyboard's,
 * with no position) is typed as Return or Rubout. A keydown the page
 * takes is prevented, so no input event follows it: each key reaches the
 * guest one way only. Of the input events, a cancelable beforeinput that
 * inserts text, a line break or deletes backward is typed and prevented,
 * so the textarea stays empty; text that reaches the textarea anyway (an
 * IME's composition, an autocorrection's replacement, any input the
 * browser will not let the page cancel) is typed when the input
 * or the composition ends, and the textarea emptied (attachInput).
 * Characters are typed through Latches as the keys that type them
 * (CADET_TYPING), capitals and other shifted characters inside Shift; a
 * character no Space Cadet key types is dropped (an emoji, or iOS's
 * smart dash and ellipsis; its curly quotes are typed as straight ones),
 * as is a paste or a drop, and past TEXT_MAX characters an input's rest.
 * A latched modifier applies to keys typed here and to keycaps, not to a
 * hardware keyboard's keys, which carry their own modifiers.
 */
export class TextInput {
  private readonly keys: BrowserKeys;
  private readonly latches: Latches;

  constructor(keys: BrowserKeys, latches: Latches) {
    this.keys = keys;
    this.latches = latches;
  }

  /* A keydown at the sink: whether the page took it. */
  keyDown(event: SinkKeyFields): boolean {
    if (event.isComposing || event.keyCode === 229 || event.key === "Unidentified") return false;
    if (this.keys.keyDown(event)) return true;
    const name = NAMED_KEYS.get(event.key);
    if (name === undefined) return false;
    if (!event.repeat) this.latches.type(name);
    return true;
  }

  /* A beforeinput at the sink: whether the page took it, so the caller prevents it. */
  beforeInput(event: InputFields): boolean {
    if (!event.cancelable) return false;
    switch (event.inputType) {
      case "insertText": this.text(event.data ?? ""); return true;
      case "insertLineBreak": case "insertParagraph": this.latches.type("Return"); return true;
      case "deleteContentBackward": this.latches.type("rubout"); return true;
      /* Refused: a paste or a drop is not typing, and a long one would overrun the worker's queue. */
      case "insertFromPaste": case "insertFromDrop": return true;
      default: return false;
    }
  }

  /* Types each character of text, up to TEXT_MAX of them. */
  text(text: string): void {
    for (const typed of [...text].slice(0, TEXT_MAX)) {
      const char = TYPOGRAPHIC.get(typed) ?? typed;
      const name = NAMED_CHARACTERS.get(char);
      if (name !== undefined) {
        this.latches.type(name);
        continue;
      }
      const key = CADET_TYPING.get(char);
      if (key !== undefined) this.latches.type(key[0], key[1]);
    }
  }
}

/* The fields of a PointerEvent TouchMouse reads. */
export interface TouchFields {
  pointerId: number;
  isPrimary: boolean; /* the first finger of a touch: no other was down as it landed */
  clientX: number;
  clientY: number;
}

/* A touch that moves less than this far in all (CSS pixels) is a tap. */
export const TAP_SLOP = 8;

/* The DOM buttons a tap of one, two or three fingers clicks: MOUSE-L, MOUSE-R and MOUSE-M (switchesOf). */
const TAP_BUTTONS: readonly number[] = [1, 2, 4];

/*
 * Fingers on the screen as the mouse. A touch is every finger from the
 * first one down (the browser's primary touch pointer) to the last one
 * up. One finger's drag moves the cursor by the finger's motion, as
 * relative motion through Mouse (so scaled as the mouse's is); once a
 * second finger lands the touch moves the cursor no further. A tap, a
 * touch none of whose fingers moved TAP_SLOP or more, clicks when the
 * last finger lifts: MOUSE-L for one finger, MOUSE-R for two, MOUSE-M for
 * three (the most down at once); four or more click nothing. A touch
 * presses no button while it moves, so a drag never drags in the guest.
 * A primary finger always begins a fresh touch, so a finger whose lift
 * never arrived is forgotten then rather than counted as still down.
 */
export class TouchMouse {
  private readonly mouse: Mouse;
  /* Each finger down, by pointer id: where it was last seen and how far it has moved. */
  private readonly fingers = new Map<number, { clientX: number; clientY: number; travel: number }>();
  /* The most fingers down at once in this touch, which picks the button its tap clicks. */
  private mostDown = 0;
  /* Whether this touch may click: false for the touch that only opens the soft keyboard. */
  private click = true;

  constructor(mouse: Mouse) {
    this.mouse = mouse;
  }

  /* A finger lands; the primary one begins a touch, which clicks nothing when it ends if click is false. */
  down(event: TouchFields, click = true): void {
    if (event.isPrimary) {
      this.fingers.clear();
      this.mostDown = 0;
      this.click = click;
    }
    this.fingers.set(event.pointerId, { clientX: finite(event.clientX), clientY: finite(event.clientY), travel: 0 });
    this.mostDown = Math.max(this.mostDown, this.fingers.size);
  }

  move(event: TouchFields): void {
    const last = this.fingers.get(event.pointerId);
    if (last === undefined) return;
    const [x, y] = [finite(event.clientX), finite(event.clientY)];
    const [dx, dy] = [x - last.clientX, y - last.clientY];
    this.fingers.set(event.pointerId, { clientX: x, clientY: y, travel: last.travel + Math.hypot(dx, dy) });
    if (this.mostDown === 1) this.mouse.pointer({ movementX: dx, movementY: dy, buttons: 0 });
  }

  up(event: TouchFields): void {
    if (!this.fingers.has(event.pointerId)) return;
    this.move(event);
    const { travel } = this.fingers.get(event.pointerId)!;
    this.fingers.delete(event.pointerId);
    if (travel >= TAP_SLOP) this.click = false;
    if (this.fingers.size > 0 || !this.click) return;
    const buttons = TAP_BUTTONS[this.mostDown - 1];
    if (buttons === undefined) return;
    this.mouse.pointer({ movementX: 0, movementY: 0, buttons });
    this.mouse.pointer({ movementX: 0, movementY: 0, buttons: 0 });
  }

  /* The touch ends without a click: every finger is forgotten. */
  cancel(): void {
    this.fingers.clear();
  }
}

/* The page elements input attaches to, as far as it uses them. */
export interface InputTargets {
  screen: HTMLElement; /* focusable; the target of keys and the pointer */
  sink: HTMLTextAreaElement; /* the text sink a touch on the screen focuses (TextInput) */
  document: Document;
  window: Window; /* whose blur says the page lost focus to another window */
  palette: HTMLElement; /* receives a button for each palette key */
  scale(): number; /* CSS pixels a screen pixel the screen is shown at now (Mouse) */
  /* Told the keys latched or locked (Latches.held) after each change, to name them while the keycaps are hidden. */
  latched?(names: readonly string[]): void;
  /* Told the key a touch's tap on a keycap typed (one not latching), so the page can show the screen's answer. */
  tappedKey?(name: string): void;
}

export interface Input {
  keyboard: Keyboard;
  mouse: Mouse;
  latches: Latches;
  /* Releases every key and button the guest holds. */
  releaseAll(): void;
  /*
   * Types text as the text sink types it (TextInput.text), but through its
   * own Latches, so a modifier the user latched on a keycap does not apply
   * (a lock key or a key the user holds still does): the page's own typing
   * (web/typing.ts).
   */
  type(text: string): void;
}

/*
 * Wires the screen's keys, the pointer and the palette to send. While
 * the screen has focus every mapped key goes to the guest,
 * and the page and the browser act on it no further, Command and Control shortcuts on
 * those keys included; keys the browser keeps for itself (Command-W,
 * Command-Tab) are what the palette is for. The pointer is never locked,
 * so it can leave the screen for the keycaps beside it. The primary
 * pointer (the mouse, or a pen) brings the guest's arrow to its place
 * while it is over the screen (Mouse.place), and leaving the screen
 * brings the arrow to the edge it left by (clamped per axis), as the
 * last move over the screen can stop short of the edge: a fast motion's
 * last move lands anywhere, and Chromium was seen to hit-test a
 * fractional canvas box's last column as its parent. A press on the screen focuses it and captures the
 * pointer until the last button lets go, so a drag that leaves the screen
 * still moves and releases in the guest; only a captured pointer presses
 * buttons, so a drag from elsewhere presses nothing. A touch on
 * the screen instead focuses the text sink, so the soft keyboard opens,
 * and drives the mouse through TouchMouse; the sink's typing goes
 * through TextInput, and a touch on a keycap through Latches. The screen,
 * the sink or the window losing focus, or the page hidden, releases every
 * key and button.
 */
export function attachInput(targets: InputTargets, send: Send,
                            map: ReadonlyMap<string, string> = DEFAULT_KEY_MAP): Input {
  const { screen, sink, document, window, palette, scale } = targets;
  const keyboard = new Keyboard(send);
  const keys = new BrowserKeys(keyboard, map);
  const mouse = new Mouse(send, scale);
  const touchMouse = new TouchMouse(mouse);
  const buttons = new Map<string, HTMLButtonElement>();
  const latches: Latches = new Latches(keyboard, (name, latch) => {
    showLatch(buttons.get(name), latch);
    targets.latched?.(latches.held());
  });
  const text = new TextInput(keys, latches);
  const releaseAll = () => {
    keyboard.releaseAll();
    latches.releaseLocks();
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
  const take = (event: KeyboardEvent) => {
    event.preventDefault();
    event.stopPropagation();
  };
  document.addEventListener("keydown", (event) => {
    const at = document.activeElement;
    if (at === screen ? keys.keyDown(event) : at === sink && text.keyDown(event)) take(event);
  }, true);
  document.addEventListener("keyup", (event) => {
    const at = document.activeElement;
    if ((at === screen || at === sink) && keys.keyUp(event)) take(event);
  }, true);
  sink.addEventListener("beforeinput", (event) => text.beforeInput(event) && event.preventDefault());
  /* What reached the textarea all the same (an IME's composition, once it ends) is typed, and the textarea emptied. */
  const flush = () => {
    const typed = sink.value;
    sink.value = "";
    text.text(typed);
  };
  sink.addEventListener("input", (event) => (event as globalThis.InputEvent).isComposing || flush());
  sink.addEventListener("compositionend", flush);
  for (const target of [screen, sink, window]) target.addEventListener("blur", releaseAll);
  document.addEventListener("visibilitychange", () => document.visibilityState === "hidden" && releaseAll());

  /*
   * A mouse's or pen's event as a place on the screen in screen pixels:
   * its offset from the canvas, whose box is the screen alone, over the
   * CSS pixels a screen pixel is shown at now.
   */
  const place = (event: PointerEvent, buttons: number) => {
    const box = screen.getBoundingClientRect();
    const per = box.width / SCREEN_WIDTH;
    mouse.place((event.clientX - box.left) / per, (event.clientY - box.top) / per, buttons);
  };
  const captured = (event: PointerEvent) => screen.hasPointerCapture(event.pointerId);
  /* The pointer whose press holds the screen captured, if any. */
  let holder: number | undefined;
  const touch = (event: PointerEvent) => event.pointerType === "touch";
  /* A mouse's or pen's primary pointer, or any finger: a touch counts its fingers (TouchMouse). */
  const followed = (event: PointerEvent) => event.isPrimary || touch(event);
  screen.addEventListener("pointerdown", (event) => {
    if (!followed(event)) return;
    if (touch(event)) {
      /*
       * Focused inside the touch's own handlers (here and again at its
       * pointerup), as a browser opens a soft keyboard only for a focus a
       * user's gesture makes; which of the two iOS and Android honour is
       * not verified on a device. Prevented, so no mouse event moves the
       * focus back. The touch that opens the keyboard clicks nothing.
       */
      event.preventDefault();
      const opening = document.activeElement !== sink;
      sink.focus({ preventScroll: true });
      screen.setPointerCapture(event.pointerId);
      holder ??= event.pointerId;
      touchMouse.down(event, !opening);
      return;
    }
    /* Prevented, so a drag selects no page text and a middle press starts no autoscroll. */
    event.preventDefault();
    screen.focus({ preventScroll: true });
    screen.setPointerCapture(event.pointerId);
    holder = event.pointerId;
    place(event, event.buttons);
  });
  /*
   * Uncaptured, a pointer only hovers: it moves the guest's mouse and
   * presses nothing, unless another pointer's press holds the screen. A
   * mouse's or pen's place is absolute, so its latest event is the whole
   * of its motion; a finger's motion is relative, every part of it.
   */
  screen.addEventListener("pointermove", (event) => {
    if (!followed(event)) return;
    const held = captured(event);
    if (!held && (touch(event) || holder !== undefined)) return;
    if (!touch(event)) return place(event, held ? event.buttons : 0);
    const parts = event.getCoalescedEvents?.() ?? [];
    for (const part of parts.length > 0 ? parts : [event]) touchMouse.move(part);
  });
  /*
   * A hovering mouse's or pen's leave carries its place, inside or past
   * the edge; the sheet's clamp brings a place past the edge back to it.
   * Skipped where pointermove skips: a captured pointer still moves the
   * arrow by its own moves, another pointer's press holds the screen,
   * and a finger's motion is relative.
   */
  screen.addEventListener("pointerleave", (event) => {
    if (followed(event) && !touch(event) && !captured(event) && holder === undefined) place(event, 0);
  });
  screen.addEventListener("pointerup", (event) => {
    if (!followed(event) || !captured(event)) return;
    if (touch(event)) {
      if (document.activeElement !== sink) sink.focus({ preventScroll: true });
      touchMouse.up(event);
    }
    else place(event, event.buttons);
  });
  screen.addEventListener("pointercancel", (event) => {
    if (touch(event)) touchMouse.cancel();
    if (event.isPrimary) mouse.releaseAll();
  });
  screen.addEventListener("lostpointercapture", (event) => {
    if (event.pointerId === holder) holder = undefined;
    if (event.isPrimary) mouse.releaseAll();
  });
  screen.addEventListener("contextmenu", (event) => event.preventDefault());
  /*
   * A touch's end is prevented, and so is a mouse press's default: iOS
   * WebKit is taken to make a tap's mouse press and click when the finger
   * lifts, the prevented pointerdown notwithstanding (a tap closes the
   * soft keyboard there and a drag does not; not verified on a device),
   * and that press would move the focus from the text sink to the screen,
   * closing the soft keyboard the touch opened. A prevented touchend makes no mouse events; a prevented
   * mousedown moves no focus. A mouse's own press is unchanged: its
   * pointerdown focuses the screen and, prevented, makes no mousedown.
   */
  screen.addEventListener("touchend", (event) => event.cancelable && event.preventDefault(), { passive: false });
  screen.addEventListener("mousedown", (event) => event.preventDefault());

  for (const name of PALETTE_KEYS) {
    /* A tap types after any text an IME still holds, so the keys reach the guest in the order typed. */
    const button = paletteButton(document, keyboard, () => {
      flush();
      latches.tap(name);
      if (!latching(name)) targets.tappedKey?.(name);
    }, name);
    buttons.set(name, button);
    palette.append(button);
  }
  const typist = new TextInput(keys, new Latches(keyboard));
  return { keyboard, mouse, latches, releaseAll, type: (typed) => typist.text(typed) };
}

/* A keycap shows its key latched or locked as held down, and says it is pressed. */
function showLatch(button: HTMLButtonElement | undefined, latch: Latch): void {
  if (button === undefined) return;
  if (latch === "off") {
    button.removeAttribute("aria-pressed");
    delete button.dataset.latch;
  } else {
    button.setAttribute("aria-pressed", "true");
    button.dataset.latch = latch;
  }
}

/*
 * A palette key: held while a pointer holds the button down with its
 * primary button (a chord's other buttons do not hold it), each pointer
 * its own source. Pressing it keeps the focus where it was, so a palette
 * modifier and a typed key combine. A touch instead taps it (Latches),
 * prevented, so it neither moves the focus nor closes the soft keyboard.
 */
function paletteButton(document: Document, keyboard: Keyboard, tap: () => void, name: string): HTMLButtonElement {
  const button = document.createElement("button");
  button.type = "button";
  button.textContent = name;
  const source = (event: PointerEvent) => `palette:${name}:${event.pointerId}`;
  button.addEventListener("mousedown", (event) => event.preventDefault());
  button.addEventListener("touchstart", (event) => event.preventDefault(), { passive: false });
  button.addEventListener("contextmenu", (event) => event.preventDefault());
  button.addEventListener("pointerdown", (event) => {
    if (event.button !== 0) return;
    if (event.pointerType === "touch") {
      event.preventDefault();
      tap();
      return;
    }
    button.setPointerCapture(event.pointerId);
    keyboard.press(source(event), name);
  });
  for (const type of ["pointerup", "pointercancel", "lostpointercapture"] as const)
    button.addEventListener(type, (event) => keyboard.release(source(event)));
  button.addEventListener("pointermove", (event) => (event.buttons & 1) === 0 && keyboard.release(source(event)));
  return button;
}
