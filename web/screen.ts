// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page's side of the display (design.md 10.3): the screen as the
// frames from the worker have built it, one bit a pixel, expanded to the
// RGBA pixels a canvas paints, and the scale the canvas is shown at. It
// holds no DOM, so Node tests drive it as the page does.
//
// The pixels show the polarity TV mode bit 2 selects, as the CADR's
// monitor does (device contract 8.3): a 1 bit white on black with the bit
// clear, black on white with it set.

import { LINE_WORDS, SCREEN_HEIGHT, SCREEN_WIDTH, SCREEN_WORDS, type FrameMessage } from "./protocol.ts";

/* An RGBA pixel as a little-endian word, as ImageData lays it out on every browser's platform. */
export const BLACK = 0xff000000;
export const WHITE = 0xffffffff;

/* The rows a frame changed on the canvas, from top up to bottom exclusive. */
export interface RowSpan {
  top: number;
  bottom: number;
}

export class Screen {
  /* The canvas pixels, SCREEN_WIDTH by SCREEN_HEIGHT, RGBA, for an ImageData over this buffer. */
  readonly pixels = new Uint8ClampedArray(SCREEN_WIDTH * SCREEN_HEIGHT * 4);
  private readonly rgba = new Uint32Array(this.pixels.buffer);
  /* The screen's bits as the frames gave them, kept so a change of polarity repaints every row. */
  private readonly bits = new Uint32Array(SCREEN_WORDS);
  /* TV mode bit 2 as the last frame gave it, clear before the first frame as at power-on. */
  private bit2 = false;
  /* The serial the next frame must carry. */
  private serial = 1;

  constructor() {
    this.clear();
  }

  /*
   * The screen as before a machine's first frame: every bit clear, the
   * polarity of power-on and the first serial next, so the frames of a
   * machine started in a new worker apply from the start.
   */
  clear(): void {
    this.bits.fill(0);
    this.bit2 = false;
    this.serial = 1;
    this.rgba.fill(this.zero);
  }

  /* The serial of the next frame, which web/protocol.ts checkFrame requires. */
  get next(): number {
    return this.serial;
  }

  /* The polarity the pixels show, the last frame's mode bit 2: a 1 bit black on white when true. */
  get blackOnWhite(): boolean {
    return this.bit2;
  }

  /* The colours of a 1 bit and a 0 bit under the polarity. */
  private get one(): number {
    return this.bit2 ? BLACK : WHITE;
  }

  private get zero(): number {
    return this.bit2 ? WHITE : BLACK;
  }

  /* Applies a checked frame (checkFrame with this.next); returns the rows to repaint, null for none. */
  apply(frame: FrameMessage): RowSpan | null {
    if (frame.serial !== this.serial) throw new RangeError(`frame ${frame.serial} is not frame ${this.serial}`);
    this.serial++;
    frame.rows.forEach((row, n) =>
      this.bits.set(frame.words.subarray(n * LINE_WORDS, (n + 1) * LINE_WORDS), row * LINE_WORDS));
    if (frame.blackOnWhite !== this.bit2) {
      this.bit2 = frame.blackOnWhite;
      for (let row = 0; row < SCREEN_HEIGHT; row++) this.paintRow(row);
      return { top: 0, bottom: SCREEN_HEIGHT };
    }
    frame.rows.forEach((row) => this.paintRow(row));
    return frame.rows.length === 0 ? null : { top: frame.rows[0], bottom: frame.rows[frame.rows.length - 1] + 1 };
  }

  /*
   * The canvas pixels as lm_cadr_tv_pbm writes the TV memory, so its bytes
   * equal what `lm boot --screen` dumps at the same boundary: a plain PBM,
   * '1' for a pixel in a 1 bit's colour under the polarity, a newline
   * after pixel i whenever i is a positive multiple of 70, none after the
   * last. It reads the pixels, not the bits, so a fault in the expansion
   * shows in it.
   */
  pbm(): Uint8Array<ArrayBuffer> {
    const header = `P1\n${SCREEN_WIDTH} ${SCREEN_HEIGHT}\n`;
    const pixels = SCREEN_WIDTH * SCREEN_HEIGHT;
    const out = new Uint8Array(header.length + pixels + Math.floor((pixels - 1) / 70));
    const one = this.one;
    let n = 0;
    for (const c of header) out[n++] = c.charCodeAt(0);
    for (let i = 0; i < pixels; i++) {
      out[n++] = this.rgba[i] === one ? 0x31 : 0x30;
      if (i !== 0 && i % 70 === 0) out[n++] = 0x0a;
    }
    return out;
  }

  /* The rows from top up to bottom as pbm() writes their pixels, '0' or '1' each, with no header and no newlines. */
  rowPixels(top: number, bottom: number): Uint8Array<ArrayBuffer> {
    if (!Number.isInteger(top) || !Number.isInteger(bottom) || top < 0 || top >= bottom || bottom > SCREEN_HEIGHT)
      throw new RangeError(`rows ${top} to ${bottom} are not a range of the screen's ${SCREEN_HEIGHT}`);
    const one = this.one;
    return Uint8Array.from(this.rgba.subarray(top * SCREEN_WIDTH, bottom * SCREEN_WIDTH), (p) => (p === one ? 0x31 : 0x30));
  }

  /* Expands one row: pixel i is bit i mod 32 of word i / 32, in the polarity's colours. */
  private paintRow(row: number): void {
    const { one, zero } = this;
    const base = row * LINE_WORDS;
    let pixel = row * SCREEN_WIDTH;
    for (let w = base; w < base + LINE_WORDS; w++) {
      const word = this.bits[w];
      for (let bit = 0; bit < 32; bit++) this.rgba[pixel++] = (word >>> bit) & 1 ? one : zero;
    }
  }
}

/*
 * How the screen is shown (web/main.ts fit), from the space its area of
 * the console leaves, the device pixel ratio and the user's rendering.
 *
 * scale is CSS pixels a screen pixel, which the mouse divides motion by;
 * cssWidth and cssHeight are the canvas's CSS size; backing is the whole
 * number of canvas pixels a screen pixel is drawn as, each screen pixel a
 * backing by backing block (nearest neighbour), so the canvas holds
 * SCREEN_WIDTH * backing by SCREEN_HEIGHT * backing pixels; smooth says
 * whether the browser resamples that canvas to its CSS size smoothly
 * (image-rendering: auto) rather than by nearest neighbour (pixelated).
 *
 * A whole number of device pixels a screen pixel is shown as it is: every
 * pixel the same size, hard-edged. Any other scale shown pixelated makes
 * some rows and columns of pixels one device pixel wider than the rest,
 * so strokes of text differ in weight; instead the screen is drawn at the
 * next whole multiple above the scale and reduced smoothly, which keeps
 * strokes even and softens only their edges. "smooth" rendering shows the
 * screen as large as the space allows that way; "sharp" shows it at the
 * most whole device pixels a pixel that fit, though it then may not fill
 * the space, and smoothly only where not even one device pixel a pixel
 * fits, since a pixelated reduction drops whole rows of text.
 *
 * The user's screen size floors the scale. "fit" (Fit the window) has no
 * floor: the screen fits the space, however small. "actual" (Actual size)
 * never shows it under one CSS pixel a screen pixel, so the browser's
 * zoom, which shrinks the CSS viewport, enlarges the screen with it, and a
 * screen larger than its area makes the page scroll (web/main.ts
 * setLeastScreenArea); sharp rendering then shows at least
 * ceil(devicePixelRatio) device pixels a screen pixel.
 */
export type Rendering = "sharp" | "smooth";
export type ScreenSize = "fit" | "actual";

/* The rendering a stored choice names: smooth, the default, unless it is exactly "sharp". */
export const storedRendering = (value: string | null): Rendering => (value === "sharp" ? "sharp" : "smooth");

/* The screen size a stored choice names: fit, the default, unless it is exactly "actual". */
export const storedScreenSize = (value: string | null): ScreenSize => (value === "actual" ? "actual" : "fit");

/*
 * The screen size in force: the user's, except in full screen (web/main.ts
 * showFullScreen), where the whole display is the screen's area and the
 * screen fits it whatever the setting, so the page never scrolls there.
 */
export const sizeInForce = (size: ScreenSize, fullScreen: boolean): ScreenSize => (fullScreen ? "fit" : size);

/*
 * The largest backing: 3072 by 3852 canvas pixels, 47 MB, under the 16.7
 * million pixels Safari on iOS allows a canvas. A scale above
 * it, which only a display over 3852 device pixels tall reaches, is drawn
 * at it and enlarged smoothly, which blurs edges by under a device pixel.
 */
export const MAX_BACKING = 4;

export interface Scale {
  scale: number;
  backing: number;
  smooth: boolean;
  cssWidth: number;
  cssHeight: number;
}

/* The tolerance a whole number of device pixels is taken within: a zoom's ratio such as 0.9 times its reciprocal comes out just under one. */
const WHOLE = 1e-9;

export function screenScale(cssWidth: number, cssHeight: number, devicePixelRatio: number, rendering: Rendering,
  size: ScreenSize = "fit"): Scale {
  const ratio = Number.isFinite(devicePixelRatio) && devicePixelRatio > 0 ? devicePixelRatio : 1;
  const space = Math.min(cssWidth / SCREEN_WIDTH, cssHeight / SCREEN_HEIGHT);
  const usable = Number.isFinite(space) && space > 0;
  /* The scale wanted: the space's, but under Actual size never under one CSS pixel a pixel, whatever the space. */
  const fit = size === "actual" ? Math.max(usable ? space : 0, 1) : space;
  const sized = (scale: number, backing: number, smooth: boolean): Scale =>
    ({ scale, backing, smooth, cssWidth: SCREEN_WIDTH * scale, cssHeight: SCREEN_HEIGHT * scale });
  /* No usable space: one device pixel a pixel. */
  if (!(Number.isFinite(fit) && fit > 0)) return sized(1 / ratio, 1, false);
  const devicePixels = fit * ratio;
  const whole = Math.floor(devicePixels + WHOLE);
  /* The fewest whole device pixels sharp rendering shows a pixel as: under Actual size, those one CSS pixel spans. */
  const fewest = size === "actual" ? Math.ceil(ratio - WHOLE) : 1;
  if (whole >= 1 && devicePixels - whole < WHOLE) return sized(whole / ratio, 1, false);
  if (whole >= 1 && rendering === "sharp") return sized(Math.max(whole, fewest) / ratio, 1, false);
  /*
   * The next whole multiple up: the smallest drawing the browser only ever
   * reduces, and by less than half, so its smoothing drops no pixel.
   */
  const backing = Math.min(Math.max(Math.ceil(devicePixels), 1), MAX_BACKING);
  return sized(fit, backing, true);
}

/*
 * What the spare room is measured from (docs/inside-view.md 5.2), all of
 * them properties of the window and the stylesheet, none of the rail, so
 * showing the rail cannot change the answer: the console's content width,
 * the screen area's content height, the room web/style.css keeps each side
 * of the monitor for a key cluster (0 when the clusters do not stand), the
 * housing around the screen, the device pixel ratio, the rendering and the
 * screen size, and the rail's width with the console's gap before it, and
 * the least height that holds its instruments.
 */
export interface RailRoom {
  consoleWidth: number;
  areaHeight: number;
  sideRoom: number;
  housingX: number;
  housingY: number;
  devicePixelRatio: number;
  rendering: Rendering;
  size: ScreenSize;
  railWidth: number;
  gap: number;
  /* The least monitor height that holds the rail's instruments whole: the rail is as tall as the monitor. */
  railMinHeight: number;
}

/* The width the key clusters leave, and the screen at the size that width and the area's height give it. */
const clearWidth = (room: RailRoom): number => room.consoleWidth - 2 * room.sideRoom;
const fullScreen = (room: RailRoom): Scale =>
  screenScale(clearWidth(room) - room.housingX, room.areaHeight - room.housingY, room.devicePixelRatio, room.rendering,
    room.size);

/*
 * The spare room: the console's content width, less the room the key
 * clusters take when they stand, less the width of the monitor at the size
 * that full width gives it. The rail fits when the spare room holds it and
 * the gap; the monitor is then limited by the height alone, so the narrower
 * area the rail leaves gives it the same size.
 */
export function spareRoom(room: RailRoom): number {
  return clearWidth(room) - (fullScreen(room).cssWidth + room.housingX);
}

/*
 * The rail fits when the spare room holds it and the gap, and the monitor,
 * whose height the rail takes, holds its instruments. Sharp rendering can
 * leave the monitor well short of the area, so the area's height is not
 * enough. Under Actual size a screen wider than the console leaves no
 * spare room, so the rail never stands where the page scrolls sideways.
 */
export const railFits = (room: RailRoom): boolean =>
  fullScreen(room).cssHeight + room.housingY >= room.railMinHeight && spareRoom(room) >= room.railWidth + room.gap;
