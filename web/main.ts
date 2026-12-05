// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The development page (design.md 10.3): it shows each asset's licence
// notice and source link from the manifest (web/asset-manifest.ts), starts
// the machine's worker on the release disk, which the worker fetches and
// checks with the boot PROM (web/assets.ts), or on a disk file the user
// picks, and shows the worker's status, notices, stop report and frames.
// It never runs the core: the worker fetches and runs it, and this module
// imports nothing that instantiates it (tests/web/page.test.mjs checks the
// bundle).

import { ASSETS } from "./asset-manifest.ts";
import { attachInput } from "./input.ts";
import type { InputEvent } from "./machine.ts";
import { checkFrame, DISK_MAX_BYTES, type DiskChoice, SCREEN_HEIGHT, SCREEN_WIDTH, type ShownMessage,
  type StartMessage, type WorkerMessage } from "./protocol.ts";
import { integerScale, Screen, type RowSpan } from "./screen.ts";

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
const startFileButton = byId<HTMLButtonElement>("start-file");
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
  startFileButton.disabled = true;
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

addEventListener("unhandledrejection", (event) => fail(`page error: ${String(event.reason)}`));
addEventListener("error", (event) => fail(`page error: ${event.message}`));

const worker = new Worker(new URL("worker.js", import.meta.url), { type: "module" });
worker.onmessage = (event: MessageEvent<WorkerMessage>) => show(event.data);
worker.onmessageerror = () => fail("a message from the worker could not be read");
worker.onerror = (event) => fail(`the worker failed: ${event.message}`);

/* Hands the disk choice to the worker, which takes a user disk's buffer, fetches the assets and starts the machine. */
async function start(choose: () => Promise<DiskChoice>): Promise<void> {
  startButton.disabled = true;
  startFileButton.disabled = true;
  statusLine.textContent = "loading";
  const disk = await choose();
  const message: StartMessage = { type: "start", disk, stepLimit: 0 };
  worker.postMessage(message, disk.kind === "user" ? [disk.bytes] : []);
  statusLine.textContent = "loading the assets and starting";
}

/* Each asset's name, file, size and digest, its licence notice, and links to its licence and corresponding source. */
function showAssets(list: HTMLUListElement): void {
  for (const asset of [ASSETS.disk, ASSETS.prom]) {
    const item = document.createElement("li");
    const link = (href: string, text: string) => Object.assign(document.createElement("a"), { href, textContent: text });
    item.append(`${asset.name}: ${asset.file}, ${asset.size} bytes, SHA-256 ${asset.sha256}. ${asset.notice} `,
      link(asset.licenseText, asset.license), " ", link(asset.source, "corresponding source"));
    list.append(item);
  }
}

/* Keys, the pointer and the palette (web/input.ts), each event posted as it happens. */
const input = attachInput({ screen: canvas, document, window, palette: byId<HTMLElement>("palette") },
  (event: InputEvent) => {
    if (running) worker.postMessage(event);
  }, notice);

const notStarted = (error: unknown) => fail(`not started: ${String(error)}`);

notice("Not built yet: the Space Cadet keys a PC keyboard lacks have no recorded words.");
showAssets(byId<HTMLUListElement>("assets"));

fit();
addEventListener("resize", fit);

startButton.onclick = () => start(async () => ({ kind: "release" })).catch(notStarted);

startFileButton.onclick = () => {
  const disk = diskInput.files?.[0];
  if (disk === undefined) {
    statusLine.textContent = "pick a disk image first";
    return;
  }
  start(async () => ({ kind: "user", bytes: await fileBytes(disk, DISK_MAX_BYTES) })).catch(notStarted);
};

statusLine.textContent = "start with the release disk, or pick a disk image";
startButton.disabled = false;
startFileButton.disabled = false;
