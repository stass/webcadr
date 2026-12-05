// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page's side of the display (design.md 10.3): the screen as the
// frames from the worker have built it, one bit a pixel, expanded to the
// RGBA pixels a canvas paints, and the scale the canvas is shown at. It
// holds no DOM, so Node tests drive it as the page does.
//
// The page shows the polarity inverted from what TV mode bit 2 selects
// (device contract 8.3), as a display choice: a 1 bit is black on white
// with the bit clear and white on black with it set. The guest's state is
// not touched; only the pixels differ.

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
  /* TV mode bit 2 as the last frame gave it. */
  private modeBlackOnWhite = false;
  /* The serial the next frame must carry. */
  private serial = 1;

  constructor() {
    this.rgba.fill(this.zero);
  }

  /* The serial of the next frame, which web/protocol.ts checkFrame requires. */
  get next(): number {
    return this.serial;
  }

  /* The polarity the pixels show: a 1 bit dark on light when true; the inverse of the last frame's mode bit 2. */
  get blackOnWhiteShown(): boolean {
    return !this.modeBlackOnWhite;
  }

  /* The colours of a 1 bit and a 0 bit under the shown polarity. */
  private get one(): number {
    return this.blackOnWhiteShown ? BLACK : WHITE;
  }

  private get zero(): number {
    return this.blackOnWhiteShown ? WHITE : BLACK;
  }

  /* Applies a checked frame (checkFrame with this.next); returns the rows to repaint, null for none. */
  apply(frame: FrameMessage): RowSpan | null {
    if (frame.serial !== this.serial) throw new RangeError(`frame ${frame.serial} is not frame ${this.serial}`);
    this.serial++;
    frame.rows.forEach((row, n) =>
      this.bits.set(frame.words.subarray(n * LINE_WORDS, (n + 1) * LINE_WORDS), row * LINE_WORDS));
    if (frame.blackOnWhite !== this.modeBlackOnWhite) {
      this.modeBlackOnWhite = frame.blackOnWhite;
      for (let row = 0; row < SCREEN_HEIGHT; row++) this.paintRow(row);
      return { top: 0, bottom: SCREEN_HEIGHT };
    }
    frame.rows.forEach((row) => this.paintRow(row));
    return frame.rows.length === 0 ? null : { top: frame.rows[0], bottom: frame.rows[frame.rows.length - 1] + 1 };
  }

  /*
   * The canvas pixels as lm_cadr_tv_pbm writes the TV memory, so its bytes
   * equal what `lm boot --screen` dumps at the same boundary: a plain PBM,
   * '1' for a pixel in a 1 bit's colour under the shown polarity, a newline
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

  /* Expands one row: pixel i is bit i mod 32 of word i / 32, in the shown polarity's colours. */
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
 * The canvas's CSS size: the screen as large as the space allows. When a
 * whole number of device pixels a screen pixel fills at least CRISP_SHARE
 * of the fit, the screen is shown at that, every pixel the same size
 * (crisp). Otherwise it is shown at the exact fit: enlarged, with
 * image-rendering: pixelated, which keeps it hard-edged though some rows
 * and columns show wider than others; or, where less than one device pixel
 * a pixel fits, reduced with smoothing (smooth), since a pixelated
 * reduction drops whole rows of text. scale is CSS pixels a screen pixel;
 * web/main.ts uses the size and smooth, and crisp is there for the tests.
 */
export const CRISP_SHARE = 0.8;

export interface Scale {
  scale: number;
  crisp: boolean;
  smooth: boolean;
  cssWidth: number;
  cssHeight: number;
}

export function screenScale(cssWidth: number, cssHeight: number, devicePixelRatio: number): Scale {
  const ratio = Number.isFinite(devicePixelRatio) && devicePixelRatio > 0 ? devicePixelRatio : 1;
  const fit = Math.min(cssWidth / SCREEN_WIDTH, cssHeight / SCREEN_HEIGHT);
  const sized = (scale: number, crisp: boolean, smooth: boolean): Scale =>
    ({ scale, crisp, smooth, cssWidth: SCREEN_WIDTH * scale, cssHeight: SCREEN_HEIGHT * scale });
  /* No usable space: one device pixel a pixel. */
  if (!(Number.isFinite(fit) && fit > 0)) return sized(1 / ratio, true, false);
  /*
   * Whole device pixels a pixel, counted before dividing so 1:1 is never
   * taken for a reduction; the tolerance absorbs a ratio such as 0.9 times
   * its reciprocal coming out just under one.
   */
  const devicePixels = Math.floor(fit * ratio + 1e-9);
  const whole = devicePixels / ratio;
  return devicePixels >= 1 && whole >= CRISP_SHARE * fit ? sized(whole, true, false) : sized(fit, false, devicePixels < 1);
}
