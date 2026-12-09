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
// web/block-store.ts). A start that saves claims the storage under a Web Lock
// (web/storage.ts claimStorage), held while the worker lives, so a second
// tab learns before it touches storage that its changes stay in memory.
// The saved overlay is applied to the disk before the core starts; the
// write-behind ticks after a slice (at most once a second), when the page
// is hidden and when the machine stops. The page may also export the disk
// as it stands, and the worker tells it, by storage messages, whether the
// disk's changes are saved. A start the page marks discard (the user's
// Reset) removes the disk's saved overlay, its checkpoints with it, before
// the overlay is opened; the page ends a machine by terminating its
// worker, which releases the lock, and starts the next in a new one. A
// start the page marks unsaved (a shared link's session, web/share.ts)
// opens no overlay: the machine starts as on a disk with nothing saved,
// keeps its changes in memory and takes no checkpoints, so the saved disk
// and session stay as they were; its worker never claims the lock.
//
// The machine starts from a checkpoint when one applies (web/checkpoint.ts
// resume): the one saved with the disk's overlay, or for the release disk
// with no saved changes the shipped Listener checkpoint; else, or when the
// page asks for a cold boot, from power-on. While a saved disk runs, the
// worker checkpoints the machine periodically, once a written disk has
// stayed still for a few seconds, and when the page saves
// the session, holding the machine meanwhile (suspend below).
//
// Once the machine runs, the worker fetches T1's module, the microload
// compiled to Wasm, checks it and offers it to the core (web/t1.ts;
// docs/design-ucode-compiler.md 7), unless the page's URL carries tier=0;
// until then, and for good if the load fails, the machine runs T0.
//
// The disk's world (web/worlds.ts) is the one the page asked for when it
// starts a release disk, else the one whose release image a picked disk
// is byte for byte; a disk with no world runs with no peer and no
// function-name table. Beside the disk, the worker fetches the world's
// release pack's index; after the load and before the first slice it
// attaches the Chaosnet peer, which serves the pack at the world's tree;
// between slices it fetches the entries the peer's reads want
// (web/pack.ts; docs/chaosnet-peer.md 6.5). Without the index the machine
// runs with no peer and the page says why. The peer also serves the
// files the user uploads at /upload/, which the worker adds between
// slices, and writes /download/ to the worker's download sink
// (web/downloads.ts), which holds each file until the user answers the
// page's question about it (docs/chaosnet-peer.md 6.3, 6.4).

import { ASSETS } from "./asset-manifest.ts";
import { ASSET_CACHE, type AssetCache, type AssetHost, type BootImages, hex, loadAsset, loadImages,
  pruneCache, releaseOverlay, type WorldAssets } from "./assets.ts";
import { BlockStore, diskImage, type DiskSource, OtherDiskError, OVERLAY_LOCK, resetOverlay, StoreError,
  WriteBehind } from "./block-store.ts";
import { type CheckpointResult, CheckpointSlots, Checkpointer, holdAndTake, resume, resumedNote, sessionOrigin, startedText, type StartPoint } from "./checkpoint.ts";
import { attachPeer, type CoreExports, coreDisk, createInteractive, declareBase, loadState, saveState,
  setOverlay, upload } from "./core.ts";
import { DownloadSink } from "./downloads.ts";
import { FunctionNames } from "./function-names.ts";
import { DEFAULT_OPTIONS, RunLoop, type RunHost } from "./machine.ts";
import { opfsRoot } from "./opfs.ts";
import { type FetchHost, openPackIndex, PackFetcher } from "./pack.ts";
import { checkPageMessage, type FileMessage, refusalAnswer, type StartMessage, type WorkerMessage } from "./protocol.ts";
import { claimStorage, describeStorageError, type StorageClaim } from "./storage.ts";
import { offerT1, T1Error } from "./t1.ts";
import { InsideSampler } from "./inside.ts";
import { askedWorld, DEFAULT_WORLD, diskWorld, sourcesText, worldManifest } from "./worlds.ts";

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
    checkpointer?.sliceEnded();
  },
};

/* The core beside this worker, which the page never handles; its digest is not verified. */
const MODULE_URL = new URL("lm-core.wasm", import.meta.url);

/*
 * The Inside view's function-name table of a world (docs/inside-view.md
 * 3.4), page material beside the page rather than a manifest asset: it is
 * checked whole, against the world's release disk's digest it records,
 * before any use.
 */
async function fetchNames(world: WorldAssets): Promise<FunctionNames> {
  const file = world.functionNames;
  const response = await fetch(new URL(file, scope.location.href), { mode: "same-origin", cache: "no-cache" });
  if (!response.ok) throw new Error(`${file}: ${response.status} ${response.statusText}`);
  return FunctionNames.parse(new Uint8Array(await response.arrayBuffer()), world.disk.sha256);
}


async function fetchModule(): Promise<Uint8Array<ArrayBuffer>> {
  const response = await fetch(MODULE_URL, { mode: "same-origin" });
  if (!response.ok) throw new Error(`lm-core.wasm: ${response.status} ${response.statusText}`);
  return new Uint8Array(await response.arrayBuffer());
}

/*
 * The origin's storage, claimed by the first start that saves, which says
 * so at once when the session has none. An unsaved start (a shared
 * link's) never claims it, so it holds no lock that the user's own tab,
 * opened meanwhile, would wait for and lose.
 */
let claimed: Promise<StorageClaim> | undefined;
const claim = (): Promise<StorageClaim> => claimed ??= claimStorage(navigator.locks, OVERLAY_LOCK, opfsRoot).then((got) => {
  if (got.root === null) storageState(false, memoryOnly(got.reason));
  return got;
});
const UNCLAIMED: StorageClaim = { root: null, reason: "the session is unsaved" };

/*
 * Storage work runs one task at a time, in the order the page asked for
 * it: the start, from fetching its images until its machine runs.
 */
let storageTurn: Promise<void> = Promise.resolve();
function withStorage(task: (claim: StorageClaim) => Promise<void>, { unsaved }: { unsaved: boolean }): void {
  storageTurn = storageTurn.then(() => (unsaved ? UNCLAIMED : claim())).then(task)
    .catch((error: unknown) => notice(`a storage task failed: ${String(error)}`));
}

let loop: RunLoop | undefined;
/* The Inside view's sampler over the machine's core: idle until the page's first watch that is not null. */
let sampler: InsideSampler | undefined;
/* A start is accepted and not yet failed: the worker holds one machine. */
let startAccepted = false;
/* The running machine's disk, which an export reads; undefined until a machine runs. */
let machineDisk: DiskSource | undefined;
/*
 * The write-behind of the running machine's saved disk; undefined when the
 * session has none. One that is present may have stopped after a failed
 * pass, which it reported.
 */
let writer: WriteBehind | undefined;
/* The running machine's checkpoints, beside its saved disk; undefined when there is none. */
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

/* The storage line of an unsaved start. */
const UNSAVED_TEXT = memoryOnly("this shared link's session leaves your saved session as it was, " +
  "and reloading the page returns to it");

async function start(message: StartMessage, claim: StorageClaim): Promise<void> {
  let store: BlockStore | undefined;
  try {
    /* A release disk's world is the one asked for; a picked disk's is found from its image below. */
    const asked = askedWorld(message.disk);
    const assets: AssetHost = {
      manifest: worldManifest(asked ?? DEFAULT_WORLD), fetch: (url, init) => fetch(url, init), cache: await assetCache(),
      base: scope.location.href, notice,
    };
    /* A release disk's pack index is fetched beside the disk; the peer attaches after the load, before the first slice. */
    const early = asked === undefined ? undefined : openPack(asked);
    const images = await loadImages(message.disk, assets, releaseOverlay((asked ?? DEFAULT_WORLD).name));
    const world = diskWorld(asked, hex(images.base));
    const index = early ?? (world === undefined ? undefined : openPack(world));
    await pruneCache(assets);
    if (message.discard) await discardSaved(claim, images.overlay);
    if (message.unsaved) storageState(false, UNSAVED_TEXT);
    else store = await openSavedDisk(claim, images);
    const core = await createInteractive(await fetchModule(), images.prom, images.disk, store?.generation,
      (memory) => downloads.imports(memory));
    const slots = store !== undefined && claim.root !== null
      ? new CheckpointSlots(await claim.root.directory(images.overlay)) : undefined;
    const started = await startPoint(core, images, store, slots, message.coldBoot, assets);
    /* A resumed session is named on the page's status line, with when and how it was saved. */
    const resumed = started === "checkpoint" && slots !== undefined ? await slots.record() : null;
    const shipped = assets.manifest.checkpoint?.sha256 ?? "";
    const date = (ms: number) => new Date(ms).toLocaleString(undefined, { dateStyle: "medium", timeStyle: "short" });
    notice(startedText(started ?? "power-on", resumed, shipped, date));
    const note = started === "checkpoint" ? resumedNote(resumed, shipped, date) : "";
    const source = coreDisk(core, images.disk);
    /* A world's names table holds its release band's FEFs, so only a machine on that world's disk reads it. */
    const names = world === undefined ? undefined : () => fetchNames(world);
    sampler = new InsideSampler(core, () => performance.now(), (inside) => post(inside, [inside.micro.buffer]), notice, names);
    loop = new RunLoop(core, host, { ...DEFAULT_OPTIONS, stepLimit: BigInt(message.stepLimit) }, sampler);
    machineDisk = source;
    if (store !== undefined) {
      writer = new WriteBehind(store, source, (text) => storageState(false, text));
      if (started !== null && slots !== undefined)
        checkpointer = new Checkpointer({ writer, slots, save: () => saveState(core), report: notice,
          origin: sessionOrigin(started, resumed, shipped), clock: () => performance.now() });
      storageState(true, "changes are saved in this browser");
    }
    await servePack(core, world, index);
    post({ type: "started", from: started ?? "power-on", peer: peerCore !== undefined, note,
      checkpoints: checkpointer !== undefined, world: world?.name ?? null });
    /* Before the first slice, so the shipped Listener's blocks are saved with a checkpoint beside them. */
    checkpointer?.started();
    loop.start();
    if (message.offerT1) void tierUp(core, loop, assets);
  } catch (error) {
    /* A machine that was built stays the worker's one machine, even stopped. */
    startAccepted = loop !== undefined;
    post({ type: "stop", report: { kind: "error", message: `the machine did not start: ${String(error)}`, steps: 0n } });
    if (loop === undefined) await store?.close();
  }
}

/*
 * Loads T1's module beside the running machine and offers it to the
 * core; the loop then reports tier 1. A failure leaves the machine on
 * T0 and is told to the page.
 */
async function tierUp(core: CoreExports, run: RunLoop, assets: AssetHost): Promise<void> {
  try {
    await offerT1(core, ASSETS.t1, assets);
    run.tier = 1;
  } catch (error) {
    notice(error instanceof T1Error ? error.message : String(error));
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
const packUrl = (world: WorldAssets) => new URL(world.pack.path, scope.location.href).href;

/* Opens the world's pack index; a failure is reported when the peer would attach (servePack). */
function openPack(world: WorldAssets): ReturnType<typeof openPackIndex> {
  const opened = openPackIndex(packHost, packUrl(world), world.pack);
  opened.catch(() => undefined);
  return opened;
}

/*
 * Attaches the peer over the world's release pack's index, fetched and checked
 * (opened), after the machine's load and before its first slice, so a
 * cold boot's TIME request finds it; the run loop's slices then pump the
 * pack's fetches. On any failure, the index's last attempt included, the
 * machine runs without a peer and the page is told why.
 */
async function servePack(core: CoreExports, world: WorldAssets | undefined,
  opened: ReturnType<typeof openPackIndex> | undefined): Promise<void> {
  if (world === undefined || opened === undefined) {
    notice("the disk is no release disk, so no system files are served: the machine has no Chaosnet peer, " +
      "so it reads no files from the page and a cold boot asks for the date");
    return;
  }
  try {
    const { index, validator } = await opened;
    attachPeer(core, index, world.pack.size);
    packFetcher = new PackFetcher(core, packHost, packUrl(world), world.pack.size, validator, notice);
    peerCore = core;
    notice(`the file server is ready: it serves ${sourcesText(world)}`);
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
  const checkpoint = assets.manifest.checkpoint;
  return resume({
    core: { setOverlay: (id) => setOverlay(core, id), loadState: (image) => loadState(core, image) },
    saved: store !== undefined && slots !== undefined ? { id: store.id, generation: store.generation, slots } : undefined,
    listener: images.release && checkpoint !== null ? () => loadAsset(checkpoint, assets) : undefined,
    coldBoot,
    notice,
  });
}

/*
 * Discards the disk's saved overlay, the user having confirmed Reset,
 * before any store opens it: the lock is this worker's, so no other store
 * holds it. A removal that fails fails the start, rather than resume what
 * the user asked to discard; the next Reset finishes the job
 * (web/block-store.ts).
 */
async function discardSaved(claim: StorageClaim, directory: string): Promise<void> {
  /* Never a start that looks like a Reset when nothing was discarded. */
  if (claim.root === null) throw new Error(`the saved changes were not discarded: ${claim.reason}`);
  try {
    await resetOverlay(claim.root, directory);
  } catch (error) {
    throw new Error(`the saved changes were not discarded: ${describeStorageError(error)}`);
  }
  notice("Reset: the disk's saved changes and session are discarded");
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
        withStorage((claim) => start(message, claim), message);
      }
      return;
    case "hidden":
      writer?.tick();
      return;
    case "export":
      exportDisk();
      return;
    case "upload":
    case "download-answer":
      takeFile(message);
      return;
    case "suspend":
      void suspend().then((answer) => post({ type: "suspended", ...answer }));
      return;
  }
  if (loop === undefined) notice(`message refused: no machine runs yet for the ${message.type} message`);
  else if (message.type === "continue") loop.release();
  else if (message.type === "shown") loop.shown(message.serial);
  else if (message.type === "watch") sampler!.setWatch(message.watch);
  else loop.input(message);
};

/*
 * Saves the session for the page (web/autosuspend.ts Session) and holds
 * the machine while it does (web/checkpoint.ts holdAndTake), answered by a
 * suspended message. One at a time: a second would release the hold the
 * first keeps, so it is refused.
 */
let suspending = false;
async function suspend(): Promise<CheckpointResult> {
  if (loop === undefined) return { saved: false, refused: true, reason: "no machine runs yet" };
  if (checkpointer === undefined)
    return { saved: false, refused: false, reason: "this machine's session cannot be saved in this browser" };
  if (suspending) return { saved: false, refused: true, reason: "a save is under way" };
  suspending = true;
  try {
    return await holdAndTake(loop, checkpointer);
  } finally {
    suspending = false;
  }
}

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
