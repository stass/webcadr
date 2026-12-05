// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The messages between the page and the machine's worker (design.md 10.3).
// The worker checks every message from the page here before acting on it:
// a message is structured-clone data of any shape, so each field's type,
// range and size is checked, and a message that fails says why.

import type { InputEvent, RunStatus, StopReport } from "./machine.ts";

/* The bounds of what the page may hand the worker. */
export const PROM_MAX_BYTES = 20480; /* LM_CADR_PROM_IMAGE_BYTES; the core checks the size and digest exactly */
export const DISK_MAX_BYTES = 2 * 1024 * 1024 * 1024 - 1024; /* the largest whole-block disk an ArrayBuffer holds everywhere */
export const KEY_WORD_MAX = 0xffffff; /* a keyboard word is 24 bits (device contract 7.2) */
export const MOUSE_COUNT_MIN = -2048; /* LM_CADR_IOB_MOUSE_COUNT_MIN and _MAX (device contract 7.3) */
export const MOUSE_COUNT_MAX = 2047;
export const MOUSE_SWITCHES_MAX = 7;

/*
 * A frame is the TV memory (lm_framebuffer): pixel i in display order is
 * bit i mod 32 of word i / 32, SCREEN_WIDTH pixels a line; the page shows
 * the reference's SCREEN_HEIGHT lines (LM_CADR_TV_REFERENCE_HEIGHT).
 */
export const SCREEN_WIDTH = 768;
export const SCREEN_HEIGHT = 963;

/* Page to worker: power the machine on from the PROM and disk images, then input. */
export type StartMessage = {
  type: "start";
  prom: ArrayBuffer;
  disk: ArrayBuffer;
  stepLimit: number; /* 0 for none */
};
export type PageMessage = StartMessage | InputEvent;

/* Worker to page. */
export type WorkerMessage =
  | { type: "started" }
  | { type: "status"; status: RunStatus }
  | { type: "frame"; words: Uint32Array }
  | { type: "notice"; text: string }
  | { type: "stop"; report: StopReport };

/* The checked message, or the reason it is refused. */
export type Checked = { ok: true; message: PageMessage } | { ok: false; reason: string };

const refuse = (reason: string): Checked => ({ ok: false, reason });

function isRecord(data: unknown): data is Record<string, unknown> {
  return typeof data === "object" && data !== null && !Array.isArray(data);
}

function intIn(value: unknown, min: number, max: number): value is number {
  return typeof value === "number" && Number.isInteger(value) && value >= min && value <= max;
}

function bufferWithin(value: unknown, max: number): value is ArrayBuffer {
  return value instanceof ArrayBuffer && value.byteLength > 0 && value.byteLength <= max;
}

export function checkPageMessage(data: unknown): Checked {
  if (!isRecord(data)) return refuse("a message is not an object");
  switch (data.type) {
    case "start":
      if (!bufferWithin(data.prom, PROM_MAX_BYTES)) return refuse(`the PROM image is empty or larger than ${PROM_MAX_BYTES} bytes`);
      if (!bufferWithin(data.disk, DISK_MAX_BYTES)) return refuse(`the disk image is empty or larger than ${DISK_MAX_BYTES} bytes`);
      if (!intIn(data.stepLimit, 0, Number.MAX_SAFE_INTEGER)) return refuse("the step limit is not a count");
      return { ok: true, message: { type: "start", prom: data.prom, disk: data.disk, stepLimit: data.stepLimit } };
    case "key":
      if (!intIn(data.word, 0, KEY_WORD_MAX)) return refuse("a key event's word is not a 24-bit count");
      return { ok: true, message: { type: "key", word: data.word } };
    case "mouse":
      if (!intIn(data.dx, MOUSE_COUNT_MIN, MOUSE_COUNT_MAX) || !intIn(data.dy, MOUSE_COUNT_MIN, MOUSE_COUNT_MAX))
        return refuse(`a mouse event's counts are not integers from ${MOUSE_COUNT_MIN} to ${MOUSE_COUNT_MAX}`);
      if (!intIn(data.switches, 0, MOUSE_SWITCHES_MAX)) return refuse("a mouse event's switches are not 0 to 7");
      return { ok: true, message: { type: "mouse", dx: data.dx, dy: data.dy, switches: data.switches } };
    default:
      return refuse("a message of unknown type");
  }
}
