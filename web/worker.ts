// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The machine's dedicated worker (design.md 10.3): it alone instantiates
// and runs the core, with memory shared with no one. It takes the page's
// messages through web/protocol.ts, runs the loop of web/machine.ts, and
// yields between slices through a MessageChannel, which background tabs do
// not throttle as they do timers. It holds no DOM or canvas code. It
// fetches and checks the boot PROM and the release disk (web/assets.ts),
// or takes the disk file the page read.
//
// It keeps the disk's writes in the origin's storage (design.md 10.2,
// web/block-store.ts). As it loads it claims the storage under a Web Lock
// (web/storage.ts claimStorage), held while the worker lives, so a second
// tab learns before it touches storage that its changes stay in memory.
// The saved overlay is applied to the disk before the core starts; the
// write-behind ticks after a slice (at most once a second), when the page
// is hidden and when the machine stops. The page may also export the disk
// as it stands and reset the saved overlay, and the worker tells it, by
// storage messages, whether the disk's changes are saved.
//
// The machine starts from a checkpoint when one applies (web/checkpoint.ts
// resume): the one saved with the disk's overlay, or for the release disk
// with no saved changes the shipped Listener checkpoint; else, or when the
// page asks for a cold boot, from power-on. While a saved disk runs, the
// worker checkpoints the machine when the page is hidden and periodically.
//
// Beside the disk, the worker fetches the release pack's index; after the
// load and before the first slice it attaches the Chaosnet peer, which serves the pack at MIT-OZ: /tree/;
// between slices it fetches the entries the peer's reads want
// (web/pack.ts; docs/chaosnet-peer.md 6.5). Without the index the machine
// runs with no peer and the page says why. The peer also serves the
// files the user uploads at /upload/, which the worker adds between
// slices, and writes /download/ to the worker's download sink
// (web/downloads.ts), which holds each file until the user answers the
// page's question about it (docs/chaosnet-peer.md 6.3, 6.4).

import { ASSETS } from "./asset-manifest.ts";
import { ASSET_CACHE, type AssetCache, type AssetHost, type BootImages, loadAsset, loadImages, pruneCache } from "./assets.ts";
import { BlockStore, diskImage, type DiskSource, OtherDiskError, OVERLAY_LOCK, resetOverlay, StoreError,
  WriteBehind } from "./block-store.ts";
import { CheckpointSlots, Checkpointer, resume, resumedNote, sessionOrigin, startedText, type StartPoint } from "./checkpoint.ts";
import { attachPeer, type CoreExports, coreDisk, createInteractive, declareBase, loadState, saveState,
  setOverlay, upload } from "./core.ts";
import { DownloadSink } from "./downloads.ts";
import { DEFAULT_OPTIONS, RunLoop, type RunHost } from "./machine.ts";
import { opfsRoot } from "./opfs.ts";
import { type FetchHost, openPackIndex, PackFetcher } from "./pack.ts";
import { checkPageMessage, type FileMessage, refusalAnswer, type StartMessage, type WorkerMessage } from "./protocol.ts";
import { claimStorage, describeStorageError, type StorageClaim } from "./storage.ts";

const scope = self as unknown as DedicatedWorkerGlobalScope;

function post(message: WorkerMessage, transfer: Transferable[] = []): void {
  scope.postMessage(message, transfer);
}

const notice = (text: string) => post({ type: "notice", text });
const storageState = (saved: boolean, text: string) => post({ type: "storage", saved, text });
const memoryOnly = (reason: string) => `changes are kept in memory only and are lost when this tab closes: ${reason}`;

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
  notice,
  stop: (report) => {
    writer?.tick();
    void checkpointer?.close();
    post({ type: "stop", report });
  },
  sliceEnded: () => {
    packFetcher?.pump();
    writer?.sliceEnded(performance.now());
    checkpointer?.sliceEnded(performance.now());
  },
};

/* The core beside this worker, which the page never handles; its digest is not verified. */
const MODULE_URL = new URL("lm-core.wasm", import.meta.url);

async function fetchModule(): Promise<Uint8Array<ArrayBuffer>> {
  const response = await fetch(MODULE_URL, { mode: "same-origin" });
  if (!response.ok) throw new Error(`lm-core.wasm: ${response.status} ${response.statusText}`);
  return new Uint8Array(await response.arrayBuffer());
}

/* The origin's storage, claimed as the worker loads; a session that has none says so at once. */
const claimed = claimStorage(navigator.locks, OVERLAY_LOCK, opfsRoot);
void claimed.then((claim) => {
  if (claim.root === null) storageState(false, memoryOnly(claim.reason));
});

/*
 * Storage work runs one task at a time, in the order the page asked for
 * it: a start, from fetching its images until its machine runs (so a reset
 * asked for during the release disk's download waits for it), and a
 * reset. So a reset never removes files a starting store is reading, and
 * finds the write-behind of any store that opened before it.
 */
let storageTurn: Promise<void> = Promise.resolve();
function withStorage(task: (claim: StorageClaim) => Promise<void>): void {
  storageTurn = storageTurn.then(() => claimed).then(task)
    .catch((error: unknown) => notice(`a storage task failed: ${String(error)}`));
}

let loop: RunLoop | undefined;
/* A start is accepted and not yet failed: the worker holds one machine. */
let startAccepted = false;
/* The running machine's disk, which an export reads; undefined until a machine runs. */
let machineDisk: DiskSource | undefined;
/*
 * The overlay directory of the disk a start chose, which a reset removes;
 * set once its images load, so Reset also reaches a saved overlay that
 * keeps the machine from being built.
 */
let overlayDirectory: string | undefined;
/*
 * The write-behind of the running machine's saved disk; undefined when the
 * session has none or a reset closed it. One that is present may have
 * stopped after a failed pass, which it reported.
 */
let writer: WriteBehind | undefined;
/* The running machine's checkpoints, beside its saved disk; undefined when there is none or a reset closed it. */
let checkpointer: Checkpointer | undefined;

/* The Cache API's asset cache; undefined, with the page told why, where the browser offers none. */
async function assetCache(): Promise<AssetCache | undefined> {
  const notKept = "the assets are not kept for offline use";
  if (typeof caches === "undefined") {
    notice(`${notKept}: this browser offers no Cache API here`);
    return undefined;
  }
  try {
    return await caches.open(ASSET_CACHE);
  } catch (error) {
    notice(`${notKept}: ${describeStorageError(error)}`);
    return undefined;
  }
}

/*
 * Applies the disk's saved overlay to it and returns its store;
 * undefined, with the page told why, when the disk's changes cannot be
 * saved this session.
 */
async function openSavedDisk(claim: StorageClaim, images: BootImages): Promise<BlockStore | undefined> {
  if (claim.root === null) return undefined;
  try {
    return await BlockStore.open(claim.root, images.disk, images.digest, images.overlay);
  } catch (error) {
    storageState(false, memoryOnly(error instanceof OtherDiskError
      ? "the saved changes were made for another disk image; start with that image to use them, or Reset discards them"
      : error instanceof StoreError
        ? `the saved disk is refused (${error.message}); Reset discards it`
        : `the saved disk did not open: ${describeStorageError(error)}`));
    return undefined;
  }
}

async function start(message: StartMessage, claim: StorageClaim): Promise<void> {
  let store: BlockStore | undefined;
  try {
    const assets: AssetHost = {
      manifest: ASSETS, fetch: (url, init) => fetch(url, init), cache: await assetCache(), base: scope.location.href,
      notice,
    };
    /* The pack's index is fetched beside the disk; the peer attaches after the load, before the first slice. */
    const index = openPackIndex(packHost, packUrl(), ASSETS.pack);
    index.catch(() => undefined);
    const images = await loadImages(message.disk, assets);
    await pruneCache(assets);
    overlayDirectory = images.overlay;
    store = await openSavedDisk(claim, images);
    const core = await createInteractive(await fetchModule(), images.prom, images.disk, store?.generation,
      (memory) => downloads.imports(memory));
    const slots = store !== undefined && claim.root !== null
      ? new CheckpointSlots(await claim.root.directory(images.overlay)) : undefined;
    const started = await startPoint(core, images, store, slots, message.coldBoot, assets);
    /* A resumed session is named on the page's status line, with when and how it was saved. */
    const resumed = started === "checkpoint" && slots !== undefined ? await slots.record() : null;
    const shipped = ASSETS.checkpoint.sha256;
    const date = (ms: number) => new Date(ms).toLocaleString(undefined, { dateStyle: "medium", timeStyle: "short" });
    notice(startedText(started ?? "power-on", resumed, shipped, date));
    const note = started === "checkpoint" ? resumedNote(resumed, shipped, date) : "";
    const source = coreDisk(core, images.disk);
    loop = new RunLoop(core, host, { ...DEFAULT_OPTIONS, stepLimit: BigInt(message.stepLimit) });
    machineDisk = source;
    if (store !== undefined) {
      writer = new WriteBehind(store, source, (text) => storageState(false, text));
      if (started !== null && slots !== undefined)
        checkpointer = new Checkpointer({ writer, slots, save: () => saveState(core), report: notice,
          origin: sessionOrigin(started, resumed, shipped), now: performance.now() });
      storageState(true, "changes are saved in this browser");
    }
    await servePack(core, index);
    post({ type: "started", from: started ?? "power-on", peer: peerCore !== undefined, note });
    loop.start();
  } catch (error) {
    /* A machine that was built stays the worker's one machine, even stopped. */
    startAccepted = loop !== undefined;
    post({ type: "stop", report: { kind: "error", message: `the machine did not start: ${String(error)}`, steps: 0n } });
    if (loop === undefined) await store?.close();
  }
}

/* The release pack's fetches, and the core whose peer serves uploads, once the peer is attached. */
let packFetcher: PackFetcher | undefined;
let peerCore: CoreExports | undefined;

/* The guest's downloads, each held until the user answers the page's question about it. */
const downloads = new DownloadSink((download) => post({ type: "download", ...download }));

/*
 * A file message, taken between slices: an upload is added to the peer's
 * upload store and answered; a save answer sends the file's bytes to the
 * page, moving them, so the sink keeps no copy.
 */
function takeFile(message: FileMessage): void {
  if (message.type === "download-answer") {
    const parts = downloads.answer(message.id, message.answer);
    if (parts === null) return notice(`download answer refused: no finished download ${message.id} awaits one`);
    if (message.answer === "save") post({ type: "download-file", id: message.id, parts }, parts.map((part) => part.buffer));
    return;
  }
  let refused: string | null = null;
  try {
    if (peerCore === undefined) throw new Error("no Chaosnet peer is attached");
    upload(peerCore, message.name, new Uint8Array(message.bytes));
  } catch (error) {
    refused = error instanceof Error ? error.message : String(error);
  }
  post({ type: "uploaded", name: message.name, refused });
}

const packHost: FetchHost = { fetch: (url, init) => fetch(url, init), now: () => performance.now() };
const packUrl = () => new URL(ASSETS.pack.path, scope.location.href).href;

/*
 * Attaches the peer over the release pack's index, fetched and checked
 * (opened), after the machine's load and before its first slice, so a
 * cold boot's TIME request finds it; the run loop's slices then pump the
 * pack's fetches. On any failure, the index's last attempt included, the
 * machine runs without a peer and the page is told why.
 */
async function servePack(core: CoreExports, opened: ReturnType<typeof openPackIndex>): Promise<void> {
  try {
    const { index, validator } = await opened;
    attachPeer(core, index, ASSETS.pack.size);
    packFetcher = new PackFetcher(core, packHost, packUrl(), ASSETS.pack.size, validator, notice);
    peerCore = core;
    notice("MIT-OZ is ready: the System 100 sources are under /tree/");
  } catch (error) {
    notice(`no Chaosnet peer: ${error instanceof Error ? error.message : String(error)}; ` +
      "the machine cannot load LOCAL-FILE, and a cold boot asks for the date");
  }
}

/*
 * Declares the disk to the core and starts the machine from a checkpoint
 * when one applies (web/checkpoint.ts resume); returns what it started
 * from. null, with the page told why, when the core cannot name the disk
 * in a state image: the machine then cold boots and takes no checkpoints.
 */
async function startPoint(core: CoreExports, images: BootImages, store: BlockStore | undefined,
  slots: CheckpointSlots | undefined, coldBoot: boolean, assets: AssetHost): Promise<StartPoint | null> {
  try {
    declareBase(core, images.base);
  } catch (error) {
    notice(`checkpoints are off for this disk: ${String(error)}`);
    return null;
  }
  return resume({
    core: { setOverlay: (id) => setOverlay(core, id), loadState: (image) => loadState(core, image) },
    saved: store !== undefined && slots !== undefined ? { id: store.id, generation: store.generation, slots } : undefined,
    listener: images.release ? () => loadAsset(ASSETS.checkpoint, assets) : undefined,
    coldBoot,
    notice,
  });
}

/*
 * Discards the saved overlay, the user having confirmed: the write-behind
 * stops (its running pass ends first), then the overlay's files go. A
 * running machine keeps its disk, now in memory only; the next session
 * starts from the release disk.
 */
async function reset(claim: StorageClaim): Promise<void> {
  if (claim.root === null) {
    notice(`reset refused: ${claim.reason}`);
    return;
  }
  if (overlayDirectory === undefined) {
    notice("reset refused: no disk has started, so the page has not said whose saved changes to discard");
    return;
  }
  const closing = [checkpointer?.close(), writer?.close()];
  [checkpointer, writer] = [undefined, undefined];
  try {
    await Promise.all(closing);
    await resetOverlay(claim.root, overlayDirectory);
    storageState(false, memoryOnly("the saved changes are discarded, and the unchanged disk returns when the page reloads"));
  } catch (error) {
    storageState(false, `the reset did not finish, so the saved disk may be refused until Reset runs again: ${
      describeStorageError(error)}`);
  }
}

/* Posts the running machine's disk as it stands between slices (as if powered off there), or why it cannot. */
function exportDisk(): void {
  if (machineDisk === undefined) {
    post({ type: "disk-image", image: null, reason: "no machine runs" });
    return;
  }
  try {
    const image = diskImage(machineDisk);
    post({ type: "disk-image", image: image.buffer }, [image.buffer]);
  } catch (error) {
    post({ type: "disk-image", image: null, reason: String(error) });
  }
}

scope.onmessage = (event: MessageEvent) => {
  const checked = checkPageMessage(event.data);
  if (!checked.ok) {
    notice(`message refused: ${checked.reason}`);
    const answer = refusalAnswer(event.data, checked.reason);
    if (answer !== null) post(answer);
    return;
  }
  const message = checked.message;
  switch (message.type) {
    case "start":
      if (startAccepted) {
        notice("message refused: the worker holds one machine");
      } else {
        startAccepted = true;
        withStorage((claim) => start(message, claim));
      }
      return;
    case "hidden":
      writer?.tick();
      void checkpointer?.take();
      return;
    case "export":
      exportDisk();
      return;
    case "reset":
      withStorage(reset);
      return;
    case "upload":
    case "download-answer":
      takeFile(message);
      return;
  }
  if (loop === undefined) notice(`message refused: no machine runs yet for the ${message.type} message`);
  else if (message.type === "shown") loop.shown(message.serial);
  else loop.input(message);
};

scope.onmessageerror = () => notice("message refused: it could not be deserialised");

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
