// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The development page (design.md 10.3): it reads the PROM and the disk,
// from local files the user picks or from the URLs a dev config names,
// hands them to the machine's worker, and shows the worker's status,
// notices, stop report and frames. It never runs the core: the worker
// fetches and runs it, and this module imports nothing that instantiates
// it (tests/web/page.test.mjs checks the bundle).

import { attachInput } from "./input.ts";
import type { InputEvent } from "./machine.ts";
import { checkFrame, DISK_MAX_BYTES, PROM_MAX_BYTES, SCREEN_HEIGHT, SCREEN_WIDTH, type ShownMessage, type StartMessage,
  type WorkerMessage } from "./protocol.ts";
import { integerScale, Screen, type RowSpan } from "./screen.ts";

/* dev-config.json, served beside the page when present (make serve-web). */
interface DevConfig {
  prom: string;
  disk: string;
  stepLimit: number;
}

/* The notices the page keeps; older ones are dropped, and the count says how many. */
const NOTICES_KEPT = 50;

const byId = <T extends HTMLElement>(id: string): T => {
  const element = document.getElementById(id);
  if (element === null) throw new Error(`the page has no #${id}`);
  return element as T;
};

const statusLine = byId<HTMLElement>("status");
const notices = byId<HTMLUListElement>("notices");
const startButton = byId<HTMLButtonElement>("start");
const promInput = byId<HTMLInputElement>("prom");
const diskInput = byId<HTMLInputElement>("disk");
const canvas = byId<HTMLCanvasElement>("screen");
const context = canvas.getContext("2d");
if (context === null) throw new Error("the page has no 2D canvas");
const screen = new Screen();
const image = new ImageData(screen.pixels, SCREEN_WIDTH, SCREEN_HEIGHT);
/* The rows applied and not yet painted, and the frame to acknowledge once they are; null when none waits. */
let unpainted: { span: RowSpan | null; serial: number } | null = null;
let frames = 0;
let noticesDropped = 0;
/* Input reaches the worker only while its machine runs. */
let running = false;

/* Every failure, in the page or the worker, ends here: it says what happened and how to go on. */
function fail(text: string): void {
  running = false;
  statusLine.textContent = `${text} (reload the page to start again)`;
  startButton.disabled = true;
}

function notice(text: string): void {
  const item = document.createElement("li");
  item.textContent = text;
  notices.append(item);
  if (notices.children.length > NOTICES_KEPT) {
    notices.firstElementChild?.remove();
    noticesDropped++;
  }
  notices.title = noticesDropped > 0 ? `${noticesDropped} older notices dropped` : "";
}

/*
 * Takes a frame from the worker: checked, applied to the screen, then
 * painted at the next animation frame, which acknowledges it so the
 * worker may post the next (one frame of credit). A frame that fails its
 * check fails the page and is not acknowledged, so no more arrive. A
 * stop does not: the frames that follow it carry the screen the stop left.
 */
function takeFrame(data: WorkerMessage): void {
  const checked = checkFrame(data, screen.next);
  if (!checked.ok) return fail(`the worker sent a bad frame: ${checked.reason}`);
  if (unpainted !== null) return fail(`the worker sent frame ${checked.frame.serial} before frame ${unpainted.serial} was shown`);
  unpainted = { span: screen.apply(checked.frame), serial: checked.frame.serial };
  requestAnimationFrame(paint);
}

/* Paints the rows the last frame changed and acknowledges it. */
function paint(): void {
  if (unpainted === null) return;
  const { span, serial } = unpainted;
  unpainted = null;
  if (span !== null) context!.putImageData(image, 0, 0, 0, span.top, SCREEN_WIDTH, span.bottom - span.top);
  frames++;
  worker.postMessage({ type: "shown", serial } satisfies ShownMessage);
}

/* Shows the screen at the largest whole number of device pixels a pixel that fits below the canvas's top. */
function fit(): void {
  const margin = 16;
  const top = canvas.getBoundingClientRect().top + scrollY;
  const scale = integerScale(document.documentElement.clientWidth - 2 * margin, innerHeight - top - margin, devicePixelRatio);
  canvas.style.width = `${scale.cssWidth}px`;
  canvas.style.height = `${scale.cssHeight}px`;
}

function show(message: WorkerMessage): void {
  switch (message.type) {
    case "started":
      /* A key or button held before the machine ran was never pressed in it. */
      input.releaseAll();
      running = true;
      statusLine.textContent = "running";
      return;
    case "status": {
      const s = message.status;
      statusLine.textContent = `steps ${s.steps}, macroinstructions ${s.icount}, vtime ${s.vtime} us, ` +
        `${Math.round(s.stepsPerSecond).toLocaleString()} steps/s, frames ${frames}${s.idle ? ", idle" : ""}`;
      return;
    }
    case "frame":
      takeFrame(message);
      return;
    case "notice":
      notice(message.text);
      return;
    case "stop": {
      const r = message.report;
      const what = r.kind === "halt" ? `halted at micro-PC ${r.upc.toString(8)}` :
        r.kind === "error" ? r.message : "the step limit is reached";
      fail(`stopped after ${r.steps} steps: ${what}`);
      return;
    }
    default:
      fail(`the worker sent an unknown message ${String((message as { type?: unknown }).type)}`);
  }
}

/* The bytes of a picked file of at most max bytes, refused by its size before it is read. */
function fileBytes(file: File, max: number): Promise<ArrayBuffer> {
  if (file.size > max) return Promise.reject(new Error(`${file.name}: larger than ${max} bytes`));
  return file.arrayBuffer();
}

/*
 * The bytes at url, which must be on this page's origin, redirects
 * included; at most max bytes, the read cancelled once it passes them.
 */
async function fetchBytes(url: string, max: number): Promise<ArrayBuffer> {
  const resolved = new URL(url, location.href);
  if (resolved.origin !== location.origin) throw new Error(`${url}: not on this page's origin`);
  const response = await fetch(resolved, { mode: "same-origin" });
  if (!response.ok || response.body === null) throw new Error(`${url}: ${response.status} ${response.statusText}`);
  const chunks: Uint8Array[] = [];
  let size = 0;
  const reader = response.body.getReader();
  for (let part = await reader.read(); !part.done; part = await reader.read()) {
    size += part.value.length;
    if (size > max) {
      await reader.cancel();
      throw new Error(`${url}: larger than ${max} bytes`);
    }
    chunks.push(part.value);
  }
  const bytes = new Uint8Array(size);
  chunks.reduce((at, chunk) => (bytes.set(chunk, at), at + chunk.length), 0);
  return bytes.buffer;
}

/* The dev config, or null when the server has none. */
async function devConfig(): Promise<DevConfig | null> {
  const response = await fetch("dev-config.json", { mode: "same-origin" });
  if (response.status === 404) return null;
  if (!response.ok) throw new Error(`dev-config.json: ${response.status} ${response.statusText}`);
  const c = (await response.json()) as Partial<DevConfig> | null;
  if (c === null || typeof c !== "object" || typeof c.prom !== "string" || typeof c.disk !== "string" ||
      !(c.stepLimit === undefined || (Number.isSafeInteger(c.stepLimit) && c.stepLimit >= 0)))
    throw new Error("dev-config.json: expected {\"prom\": URL, \"disk\": URL, \"stepLimit\"?: count}");
  return { prom: c.prom, disk: c.disk, stepLimit: c.stepLimit ?? 0 };
}

addEventListener("unhandledrejection", (event) => fail(`page error: ${String(event.reason)}`));
addEventListener("error", (event) => fail(`page error: ${event.message}`));

const worker = new Worker(new URL("worker.js", import.meta.url), { type: "module" });
worker.onmessage = (event: MessageEvent<WorkerMessage>) => show(event.data);
worker.onmessageerror = () => fail("a message from the worker could not be read");
worker.onerror = (event) => fail(`the worker failed: ${event.message}`);

/* Reads both images, then hands them to the worker, which takes their buffers. */
async function start(load: () => [Promise<ArrayBuffer>, Promise<ArrayBuffer>], stepLimit: number): Promise<void> {
  startButton.disabled = true;
  statusLine.textContent = "loading";
  const [prom, disk] = await Promise.all(load());
  const message: StartMessage = { type: "start", prom, disk, stepLimit };
  worker.postMessage(message, [prom, disk]);
  statusLine.textContent = "starting";
}

/* Keys, the pointer and the palette (web/input.ts), each event posted as it happens. */
const input = attachInput({ screen: canvas, document, window, palette: byId<HTMLElement>("palette") },
  (event: InputEvent) => {
    if (running) worker.postMessage(event);
  }, notice);

const notStarted = (error: unknown) => fail(`not started: ${String(error)}`);

notice("Not built yet: the images are not digest-verified, " +
  "and the Space Cadet keys a PC keyboard lacks have no recorded words.");

fit();
addEventListener("resize", fit);

startButton.onclick = () => {
  const prom = promInput.files?.[0];
  const disk = diskInput.files?.[0];
  if (prom === undefined || disk === undefined) {
    statusLine.textContent = "pick the PROM image and the disk image first";
    return;
  }
  start(() => [fileBytes(prom, PROM_MAX_BYTES), fileBytes(disk, DISK_MAX_BYTES)], 0).catch(notStarted);
};

devConfig().then((config) => {
  if (config === null) {
    statusLine.textContent = "no dev-config.json: pick the PROM image and the disk image";
    startButton.disabled = false;
    return;
  }
  notice(`dev-config.json: PROM ${config.prom}, disk ${config.disk}`);
  return start(() => [fetchBytes(config.prom, PROM_MAX_BYTES), fetchBytes(config.disk, DISK_MAX_BYTES)], config.stepLimit);
}).catch(notStarted);
