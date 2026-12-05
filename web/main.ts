// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The development page (design.md 10.3): it finds the document's
// elements, the canvas and the machine's worker and wires them to the
// page's logic (web/page.ts), which starts the worker on the release
// disk, which the worker fetches and checks with the boot PROM
// (web/assets.ts), or on a disk file the user picks, and shows the
// worker's status, notices, stop report and frames, and whether the
// disk's changes are saved; it exports the disk to the browser's save,
// resets the saved disk and tells the worker when the page is hidden.
// It takes uploads from the file picker and from files dropped anywhere on
// the page, and asks each download's question in a modal dialog
// (web/transfers.ts).
// It also shows each
// asset's licence notice and source link from the manifest
// (web/asset-manifest.ts). It never runs the core: the worker fetches and
// runs it, and this module imports nothing that instantiates it
// (tests/web/page.test.mjs checks the bundle). The page's failure
// handlers are installed before anything else here can fail but finding
// the elements, and web/index.html shows a failure before them.

import { ASSETS, SOURCE_ARCHIVE } from "./asset-manifest.ts";
import { attachInput } from "./input.ts";
import { Page, TEST_HOOK_GLOBAL, TEST_HOOK_PARAMETER, testHookWanted } from "./page.ts";
import { type DownloadAnswer, SCREEN_HEIGHT, SCREEN_WIDTH } from "./protocol.ts";
import { arrangeKeys } from "./key-clusters.ts";
import { readLoginSettings, type SettingsStore, writeLoginSetting } from "./login.ts";
import { type Rendering, screenScale, storedRendering } from "./screen.ts";

const byId = <T extends HTMLElement>(id: string): T => {
  const element = document.getElementById(id);
  if (element === null) throw new Error(`the page has no #${id}`);
  return element as T;
};

const statusLine = byId<HTMLElement>("status");
const canvas = byId<HTMLCanvasElement>("screen");
const startButton = byId<HTMLButtonElement>("start");
const startFileButton = byId<HTMLButtonElement>("start-file");
const diskInput = byId<HTMLInputElement>("disk");
const coldBoot = byId<HTMLInputElement>("cold-boot");
const palette = byId<HTMLElement>("palette");
const assets = byId<HTMLUListElement>("assets");
const exportButton = byId<HTMLButtonElement>("export");
const resetButton = byId<HTMLButtonElement>("reset");
const uploadInput = byId<HTMLInputElement>("upload");
const question = byId<HTMLDialogElement>("download-question");
const questionText = byId<HTMLElement>("download-text");

/*
 * Asks a download's question in the modal dialog, the question as text
 * only; its buttons answer, and Escape or any other close answers discard.
 * Discard has the focus (autofocus), so a key the user meant for the
 * machine, which the guest can prompt for, never answers Save.
 * web/transfers.ts asks one question at a time.
 */
function ask(text: string): Promise<DownloadAnswer> {
  questionText.textContent = text;
  question.returnValue = "";
  /* The canvas may hold pointer lock, which hides the pointer and keeps it from the question's buttons. */
  if (document.pointerLockElement !== null) document.exitPointerLock();
  question.showModal();
  return new Promise((resolve) => question.addEventListener("close", () => {
    const answer = question.returnValue;
    resolve(answer === "save" || answer === "refuse" ? answer : "discard");
  }, { once: true }));
}

/* Hands bytes, the parts in order, to the browser's save through a download link. */
function saveFile(parts: (ArrayBuffer | Uint8Array<ArrayBuffer>)[], name: string): void {
  const url = URL.createObjectURL(new Blob(parts, { type: "application/octet-stream" }));
  const link = document.createElement("a");
  link.href = url;
  link.download = name;
  link.click();
  /* Revoked later rather than at once: a browser may still be reading the blob when click returns. */
  setTimeout(() => URL.revokeObjectURL(url), 60_000);
}

/*
 * The login settings (web/login.ts): the About panel shows them as the
 * page loads and changes them; the page reads them again when the machine
 * starts. A browser that refuses the
 * page storage throws on the property itself, and the page then logs in
 * with the defaults and keeps no change.
 */
const settingsStore: SettingsStore = (() => {
  try {
    return localStorage;
  } catch {
    return undefined;
  }
})();
const loginSettings = readLoginSettings(settingsStore);

const page = new Page({
  status: statusLine,
  tier: byId<HTMLElement>("tier"),
  notices: byId<HTMLUListElement>("notices"),
  startButtons: [startButton, startFileButton],
  document,
  requestFrame: (paint) => requestAnimationFrame(paint),
  /* Called only for a frame, so after the worker below, which is created only when both 2D contexts exist. */
  draw: (span) => paintRows(span.top, span.bottom),
  storage: byId<HTMLElement>("storage"),
  exportButton,
  confirm: (text) => confirm(text),
  ask,
  save: saveFile,
  persistence: navigator.storage,
  login: () => readLoginSettings(settingsStore),
}, (send) => attachInput({ screen: canvas, sink: byId<HTMLTextAreaElement>("text-sink"), document, window, palette,
  scale: () => shownScale }, send));
page.watch(window);
/* web/input.ts filled the palette above; its keys go to their clusters as keycaps (web/key-clusters.ts). */
arrangeKeys<HTMLButtonElement>(palette.querySelectorAll<HTMLButtonElement>(":scope > button"), byId("keys-shift"), byId("keys-command"));
/* The page's handlers own the status line from here on; web/index.html's early handler stands down. */
statusLine.setAttribute("data-page", "");

/*
 * unscaled is the screen at one canvas pixel a screen pixel: each frame's
 * changed rows are put into it, then drawn from it onto the shown canvas, which holds
 * every screen pixel as a backing by backing block (web/screen.ts
 * screenScale), with smoothing off so each block is exactly one pixel's
 * colour. Without a 2D canvas the page fails here, shows why, and starts
 * no worker.
 */
const unscaled = Object.assign(document.createElement("canvas"), { width: SCREEN_WIDTH, height: SCREEN_HEIGHT });
const unscaledContext = unscaled.getContext("2d");
const context = canvas.getContext("2d");
if (context === null || unscaledContext === null) page.fail("the page has no 2D canvas, so it cannot show the screen");
const image = new ImageData(page.screen.pixels, SCREEN_WIDTH, SCREEN_HEIGHT);
/* Canvas pixels a screen pixel on the shown canvas, which keeps 768 by 963 until fit() changes it. */
let backing = 1;
if (context !== null) context.imageSmoothingEnabled = false;

/* Puts the rows from top up to bottom into unscaled and shows them. */
function paintRows(top: number, bottom: number): void {
  unscaledContext?.putImageData(image, 0, 0, 0, top, SCREEN_WIDTH, bottom - top);
  showRows(top, bottom);
}

/* Draws unscaled's rows from top up to bottom onto the shown canvas, each pixel a backing by backing block. */
function showRows(top: number, bottom: number): void {
  context?.drawImage(unscaled, 0, top, SCREEN_WIDTH, bottom - top,
    0, top * backing, SCREEN_WIDTH * backing, (bottom - top) * backing);
}

/*
 * The test hook, for browser tests (plan.md S5.7b), only when the URL
 * carries the test-hook query parameter. It is a property of this window,
 * so only script on the page's origin reaches it, and such script can
 * already read the canvas and dispatch input events to it: the hook
 * grants no new capability, reaches no network or storage, and does
 * nothing until called.
 */
if (testHookWanted(location.search)) {
  Object.defineProperty(window, TEST_HOOK_GLOBAL, { value: Object.freeze(page.testHook()) });
  page.notice(`The test hook is exposed as ${TEST_HOOK_GLOBAL} (the ${TEST_HOOK_PARAMETER} query parameter).`);
}

/*
 * Each asset's name, file, size and digest, its licence notice, and links to
 * its licence and corresponding source; then the source archive those links
 * reach, with its digest and the upstream URL it was pinned from.
 */
function showAssets(list: HTMLUListElement): void {
  const link = (href: string, text: string) => Object.assign(document.createElement("a"), { href, textContent: text });
  const described = (file: { name: string; file: string; size: number; sha256: string }) =>
    `${file.name}: ${file.file}, ${file.size} bytes, SHA-256 ${file.sha256}. `;
  for (const asset of [ASSETS.disk, ASSETS.prom, ASSETS.checkpoint, ASSETS.pack]) {
    const item = document.createElement("li");
    item.append(described(asset), `${asset.notice} `,
      link(asset.licenseText, asset.license), " ", link(asset.source, "corresponding source"));
    list.append(item);
  }
  const archive = document.createElement("li");
  archive.append(described(SOURCE_ARCHIVE), link(SOURCE_ARCHIVE.path, "download"), ", ",
    link(SOURCE_ARCHIVE.licenseText, SOURCE_ARCHIVE.license), `; a copy of ${SOURCE_ARCHIVE.upstream}.`);
  list.append(archive);
}

showAssets(assets);

/* The About panel's login settings: each change is checked and kept for the next start, and the panel says whether it was. */
const userName = byId<HTMLInputElement>("user-name");
const autoLogin = byId<HTMLInputElement>("auto-login");
const loginKept = byId<HTMLElement>("login-kept");
userName.value = loginSettings.userName;
autoLogin.checked = loginSettings.autoLogin;
const keepLogin = (setting: { userName: string } | { autoLogin: boolean }) => {
  try {
    writeLoginSetting(settingsStore, setting);
    loginKept.textContent = "Kept; it takes effect on the next start.";
  } catch (error) {
    loginKept.textContent = `Not kept: ${error instanceof Error ? error.message : String(error)}.`;
  }
};
userName.onchange = () => keepLogin({ userName: userName.value });
autoLogin.onchange = () => keepLogin({ autoLogin: autoLogin.checked });

/*
 * Shows the screen as large as its area of the console allows
 * (web/screen.ts screenScale), less the room web/style.css keeps at its
 * sides for the key clusters and the monitor housing it draws around
 * the screen (both measured, so the two files never disagree);
 * again whenever the area's size (the window, or the bars above and
 * below it wrapping) or the device pixel ratio changes.
 */
const screenArea = byId<HTMLElement>("screen-area");
const monitor = byId<HTMLElement>("monitor");
/* The CSS pixels a screen pixel fit() last applied, which the mouse divides motion by (web/input.ts Mouse). */
let shownScale = 1;

/*
 * The user's rendering, Smooth or Sharp (web/screen.ts screenScale), from
 * the About panel's choice, kept in the origin's local storage. Storage
 * the browser refuses (a SecurityError, a full quota) or lacks (null, as
 * in a WebView with it off) leaves the default and the choice unsaved.
 */
const RENDERING_KEY = "webcadr-rendering";
function loadRendering(): Rendering {
  try {
    return storedRendering(globalThis.localStorage?.getItem(RENDERING_KEY) ?? null);
  } catch (error) {
    if (error instanceof DOMException) return storedRendering(null);
    throw error;
  }
}
function saveRendering(value: Rendering): void {
  try {
    globalThis.localStorage?.setItem(RENDERING_KEY, value);
  } catch (error) {
    if (!(error instanceof DOMException)) throw error;
  }
}
let rendering = loadRendering();
for (const choice of document.querySelectorAll<HTMLInputElement>('input[name="rendering"]')) {
  choice.checked = choice.value === rendering;
  choice.onchange = () => {
    rendering = storedRendering(choice.value);
    saveRendering(rendering);
    fit();
  };
}

function fit(): void {
  const area = getComputedStyle(screenArea);
  const width = screenArea.clientWidth - parseFloat(area.paddingLeft) - parseFloat(area.paddingRight);
  const height = screenArea.clientHeight - parseFloat(area.paddingTop) - parseFloat(area.paddingBottom);
  const housingX = monitor.offsetWidth - canvas.offsetWidth;
  const housingY = monitor.offsetHeight - canvas.offsetHeight;
  const scale = screenScale(width - housingX, height - housingY, devicePixelRatio, rendering);
  shownScale = scale.scale;
  canvas.style.width = `${scale.cssWidth}px`;
  canvas.style.height = `${scale.cssHeight}px`;
  canvas.style.imageRendering = scale.smooth ? "auto" : "pixelated";
  if (scale.backing !== backing) {
    /* Resizing clears the canvas and resets its context's state: smoothing goes off again and every row is drawn anew. */
    backing = scale.backing;
    canvas.width = SCREEN_WIDTH * backing;
    canvas.height = SCREEN_HEIGHT * backing;
    if (context !== null) context.imageSmoothingEnabled = false;
    showRows(0, SCREEN_HEIGHT);
  }
}

/* A media query on the present ratio, asked again each time it stops matching (a zoom, another display). */
function watchRatio(): void {
  matchMedia(`(resolution: ${devicePixelRatio}dppx)`).addEventListener("change", () => {
    fit();
    watchRatio();
  }, { once: true });
}

fit();
new ResizeObserver(fit).observe(screenArea);
watchRatio();

/* The disk image chosen, named beside its command. */
const diskName = byId<HTMLElement>("disk-name");
diskInput.onchange = () => {
  diskName.textContent = diskInput.files?.[0]?.name ?? "";
};

/* The Keys command opens and closes the pop-up menu holding the palette (on a window too narrow for the clusters beside the screen). */
const keysButton = byId<HTMLButtonElement>("keys");
const keysMenu = byId<HTMLElement>("keys-menu");
keysButton.onclick = () => {
  keysMenu.hidden = !keysMenu.hidden;
  keysButton.setAttribute("aria-expanded", String(!keysMenu.hidden));
};

if (context !== null && unscaledContext !== null) {
  page.connect(new Worker(new URL("worker.js", import.meta.url), { type: "module" }));
  startButton.onclick = () => void page.startRelease(coldBoot.checked);
  startFileButton.onclick = () => void page.startPicked(diskInput.files?.[0], coldBoot.checked);
  exportButton.onclick = () => page.exportDisk();
  resetButton.onclick = () => page.resetDisk();
  uploadInput.onchange = () => {
    const files = [...(uploadInput.files ?? [])];
    /* Cleared so that picking the same file again is a change. */
    uploadInput.value = "";
    void page.upload(files);
  };
  /*
   * Files dropped on Disk image... choose the disk image, as its picker
   * does, when they are one file; files dropped anywhere else on the page
   * are uploads. Anything else dropped is left to the browser.
   */
  const carriesFiles = (event: DragEvent) => event.dataTransfer?.types.includes("Files") === true;
  document.addEventListener("dragover", (event) => {
    if (carriesFiles(event)) event.preventDefault();
  });
  document.addEventListener("drop", (event) => {
    if (!carriesFiles(event)) return;
    event.preventDefault();
    const files = event.dataTransfer?.files;
    if (event.target instanceof Node && diskInput.labels?.[0]?.contains(event.target) === true) {
      if (files?.length !== 1) return;
      diskInput.files = files;
      diskInput.dispatchEvent(new Event("change"));
      return;
    }
    void page.upload([...(files ?? [])]);
  });
  document.addEventListener("visibilitychange", () => {
    if (document.visibilityState === "hidden") page.hidden();
  });
  addEventListener("pagehide", () => page.hidden());
  page.ready();
}
