// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The machine's dedicated worker (design.md 10.3): it alone instantiates
// and runs the core, with memory shared with no one. It takes the page's
// messages through web/protocol.ts, runs the loop of web/machine.ts, and
// yields between slices through a MessageChannel, which background tabs do
// not throttle as they do timers. It holds no DOM or canvas code. It
// fetches and checks the boot PROM and the release disk (web/assets.ts),
// or takes the disk file the page read, and it
// keeps the disk's writes in the origin's storage (web/block-store.ts):
// the saved overlay is applied to the disk before the core starts, and the
// write-behind ticks after a slice, at most once a second, and when the
// machine stops.

import { ASSETS } from "./asset-manifest.ts";
import { ASSET_CACHE, type AssetCache, type AssetHost, type BootImages, loadImages, pruneCache } from "./assets.ts";
import { BlockStore, StoreError, writeBehind } from "./block-store.ts";
import { coreDisk, createInteractive } from "./core.ts";
import { DEFAULT_OPTIONS, RunLoop, type RunHost } from "./machine.ts";
import { opfsRoot } from "./opfs.ts";
import { checkPageMessage, type StartMessage, type WorkerMessage } from "./protocol.ts";
import { describeStorageError } from "./storage.ts";

const scope = self as unknown as DedicatedWorkerGlobalScope;

function post(message: WorkerMessage, transfer: Transferable[] = []): void {
  scope.postMessage(message, transfer);
}

/* Yields to the event loop and runs the callbacks in order: a message to ourselves through a channel. */
const channel = new MessageChannel();
const yielded: Array<() => void> = [];
channel.port1.onmessage = () => yielded.shift()?.();

const host: RunHost = {
  now: () => performance.now(),
  schedule: (delayMs, fn) => {
    if (delayMs > 0) {
      setTimeout(fn, delayMs);
      return;
    }
    yielded.push(fn);
    channel.port2.postMessage(null);
  },
  status: (status) => post({ type: "status", status }),
  frame: (frame) => post(frame, [frame.rows.buffer, frame.words.buffer]),
  notice: (text) => post({ type: "notice", text }),
  stop: (report) => {
    persist?.();
    post({ type: "stop", report });
  },
  sliceEnded: () => {
    const now = performance.now();
    if (now - lastPersist < WRITE_BEHIND_MS) return;
    lastPersist = now;
    persist?.();
  },
};

/* The core beside this worker, which the page never handles; its digest is not verified. */
const MODULE_URL = new URL("lm-core.wasm", import.meta.url);

async function fetchModule(): Promise<Uint8Array<ArrayBuffer>> {
  const response = await fetch(MODULE_URL, { mode: "same-origin" });
  if (!response.ok) throw new Error(`lm-core.wasm: ${response.status} ${response.statusText}`);
  return new Uint8Array(await response.arrayBuffer());
}

/* The least time between two of the write-behind's ticks, in ms: after a slice, a pass starts at most this long after a write. */
const WRITE_BEHIND_MS = 1000;
/* The write-behind's tick once a machine runs over a saved disk, and when it last ran. */
let persist: (() => void) | undefined;
let lastPersist = -Infinity;

/* The Cache API's asset cache; undefined, with the page told why, where the browser offers none. */
async function assetCache(): Promise<AssetCache | undefined> {
  const notKept = "the assets are not kept for offline use";
  if (typeof caches === "undefined") {
    post({ type: "notice", text: `${notKept}: this browser offers no Cache API here` });
    return undefined;
  }
  try {
    return await caches.open(ASSET_CACHE);
  } catch (error) {
    post({ type: "notice", text: `${notKept}: ${describeStorageError(error)}` });
    return undefined;
  }
}

/*
 * Applies the disk's saved overlay to it and returns its store;
 * undefined, with the page told why, when the disk's changes cannot be
 * saved this session.
 */
async function openSavedDisk(images: BootImages): Promise<BlockStore | undefined> {
  try {
    return await BlockStore.open(await opfsRoot(), images.disk, images.digest, images.overlay);
  } catch (error) {
    const reason = error instanceof StoreError ? error.message : describeStorageError(error);
    post({ type: "notice", text: `disk changes are not saved this session: ${reason}` });
    return undefined;
  }
}

let loop: RunLoop | undefined;
/* A start is accepted and not yet failed: the worker holds one machine. */
let startAccepted = false;

async function start(message: StartMessage): Promise<void> {
  let store: BlockStore | undefined;
  startAccepted = true;
  try {
    const assets: AssetHost = {
      manifest: ASSETS, fetch: (url, init) => fetch(url, init), cache: await assetCache(), base: scope.location.href,
      notice: (text) => post({ type: "notice", text }),
    };
    const images = await loadImages(message.disk, assets);
    await pruneCache(assets);
    store = await openSavedDisk(images);
    const core = await createInteractive(await fetchModule(), images.prom, images.disk, store?.generation);
    if (store !== undefined)
      persist = writeBehind(store, coreDisk(core, images.disk), (text) => post({ type: "notice", text }));
    loop = new RunLoop(core, host, { ...DEFAULT_OPTIONS, stepLimit: BigInt(message.stepLimit) });
    post({ type: "started" });
    loop.start();
  } catch (error) {
    if (loop === undefined) store?.close();
    startAccepted = loop !== undefined;
    post({ type: "stop", report: { kind: "error", message: `the machine did not start: ${String(error)}`, steps: 0n } });
  }
}

scope.onmessage = (event: MessageEvent) => {
  const checked = checkPageMessage(event.data);
  if (!checked.ok) {
    post({ type: "notice", text: `message refused: ${checked.reason}` });
    return;
  }
  const message = checked.message;
  if (message.type === "start") {
    if (startAccepted) post({ type: "notice", text: "message refused: the worker holds one machine" });
    else void start(message);
  } else if (loop === undefined) {
    post({ type: "notice", text: `message refused: no machine runs yet for the ${message.type} message` });
  } else if (message.type === "shown") {
    loop.shown(message.serial);
  } else {
    loop.input(message);
  }
};

scope.onmessageerror = () => post({ type: "notice", text: "message refused: it could not be deserialised" });

/*
 * A rejection nothing handles is reported as an uncaught error, which the
 * page's worker error handler shows as it fails (web/page.ts
 * Page.connect); an unhandled rejection in a worker would otherwise reach
 * no one.
 */
scope.addEventListener("unhandledrejection", (event) => {
  event.preventDefault();
  reportError(event.reason);
});
