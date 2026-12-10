// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The development page (design.md 10.3): it finds the document's
// elements, the canvas and the machine's worker and wires them to the
// page's logic (web/page.ts), which starts a worker on the release
// disk as soon as the page is wired, which the worker fetches and checks
// with the boot PROM (web/assets.ts), and another for Reset, Cold boot or
// a disk file the user picks in Settings, and shows the
// worker's status, notices, stop report and frames, and whether the
// disk's changes are saved; it exports the disk to the browser's save
// and tells the worker when the page is hidden. It passes the session
// (web/autosuspend.ts, owned by the page) the Pause button, the Settings
// switch Suspend when hidden, visibilitychange and beforeunload.
// It takes uploads from the file picker and from files dropped anywhere on
// the page, and asks each download's question in a modal dialog
// (web/transfers.ts). It reads a shared link's fragment once as it loads,
// shows the link's code and runs it if the user agrees, and makes such
// links from the Share dialog (web/share.ts).
// It never runs the core: the worker fetches and
// runs it, and this module imports nothing that instantiates it
// (tests/web/page.test.mjs checks the bundle). The page's failure
// handlers are installed before anything else here can fail but finding
// the elements, and web/index.html shows a failure before them.

import { attachInput } from "./input.ts";
import { autoSuspendChoice, autoSuspendDelay, autoSuspendOn, isMobile, LEAVE_OFFER_MS, LEAVE_STAYED_MS } from "./autosuspend.ts";
import { Page, TEST_HOOK_GLOBAL, TEST_HOOK_PARAMETER, testHookWanted, wantsT1 } from "./page.ts";
import { type DownloadAnswer, type InsideTab, SCREEN_HEIGHT, SCREEN_WIDTH } from "./protocol.ts";
import { ACTING_KEYS, arrangeKeys, latchedLabel } from "./key-clusters.ts";
import { renderDemos, renderHelp } from "./help.ts";
import { runNotice } from "./demos.ts";
import { DOOM, DOOM_AGAIN, DOOM_ENTRY, fetchDoom, findDoom } from "./doom.ts";
import type { Asset } from "./assets.ts";
import { GC_ON_FORM } from "./inside-memory.ts";
import { InsideView, storedTab, tabAfter } from "./inside-view.ts";
import { LABELS_FILE, MicroLabels } from "./micro-labels.ts";
import { T1_SHA256, WORLDS } from "./asset-manifest.ts";
import { chosenWorld, findWorld, sourcesText, WORLD_KEY } from "./worlds.ts";
import { T1_WORDS_FILE, T1Words } from "./t1-words.ts";
import { readLoginSettings, type SettingsStore, writeLoginSetting } from "./login.ts";
import { codeProblem, type Fragment, LINK_WARN, normalized, readFragment, SHARED_FILE, shareLink } from "./share.ts";
import { railFits, screenScale, sizeInForce, storedRendering, storedScreenSize } from "./screen.ts";

const byId = <T extends HTMLElement>(id: string): T => {
  const element = document.getElementById(id);
  if (element === null) throw new Error(`the page has no #${id}`);
  return element as T;
};

const statusLine = byId<HTMLElement>("status");
const canvas = byId<HTMLCanvasElement>("screen");
const startFileButton = byId<HTMLButtonElement>("start-file");
const diskInput = byId<HTMLInputElement>("disk");
const palette = byId<HTMLElement>("palette");
const textSink = byId<HTMLTextAreaElement>("text-sink");
/*
 * The Keys command opens and closes the pop-up menu holding the palette
 * (on a window too narrow for the clusters beside the screen), and names
 * the keys latched by a tap, which show so while the pop-up is closed.
 */
const keysButton = byId<HTMLButtonElement>("keys");
const keysMenu = byId<HTMLElement>("keys-menu");
const keysLatched = byId<HTMLElement>("keys-latched");
const showKeys = (open: boolean) => {
  keysMenu.hidden = !open;
  keysButton.setAttribute("aria-expanded", String(open));
};
keysButton.onclick = () => showKeys(Boolean(keysMenu.hidden));
const exportButton = byId<HTMLButtonElement>("export");
const resetButton = byId<HTMLButtonElement>("reset");
const coldBootButton = byId<HTMLButtonElement>("cold-boot");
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
 * The login settings (web/login.ts): the Settings panel shows them as the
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

/* Another setting kept in settingsStore, or null when absent or the browser refuses the storage. */
function readSetting(key: string): string | null {
  try {
    return settingsStore?.getItem(key) ?? null;
  } catch (error) {
    if (error instanceof DOMException) return null;
    throw error;
  }
}
/* Keeps a setting for the next load; answers the words that say whether it was kept. */
function keepSetting(key: string, value: string): string {
  try {
    if (settingsStore === undefined) return "Not kept: this browser keeps no page storage here.";
    settingsStore.setItem(key, value);
    return "Kept.";
  } catch (error) {
    if (!(error instanceof DOMException)) throw error;
    return `Not kept: ${error.message}.`;
  }
}

/*
 * The Help and Demos panels (web/help.ts): a Type it button types its
 * form through the page, then closes the panel and gives the screen the
 * focus, so the user sees the machine take it. A demo's Run does the same
 * with the demo's form and adds a notice saying how to stop it. The
 * buttons go into the page's view below; a click, which can only come
 * after, reaches the page then made.
 */
const typeAndShow = (text: string) => {
  page.typeText(text);
  location.hash = "";
  canvas.focus({ preventScroll: true });
};
/*
 * Doom (web/doom.ts), a demo only some builds serve: its files, once the
 * page has found them (offerDoom). Its Run fetches and checks them, telling
 * each in the status line, uploads them and types the form that loads them.
 */
let doomFiles: readonly Asset[] = [];
let doomFetching = false;
const doomHost = { fetch: (url: string, init: RequestInit) => fetch(url, init), base: location.href };
async function runDoom(): Promise<void> {
  location.hash = "";
  canvas.focus({ preventScroll: true });
  /* The upload store keeps a name for the machine's life, so a second Run could only be refused. */
  if (page.uploadedAlready(DOOM_ENTRY))
    return page.notice(`Doom was not run: its files are uploaded already; once loaded, ${DOOM_AGAIN} plays again`);
  if (doomFetching || doomFiles.length === 0) return;
  doomFetching = true;
  try {
    const files = await fetchDoom(doomFiles, doomHost, (file, done) => page.notice(`Doom: fetching ${file}, ${done + 1} of ${doomFiles.length}`));
    if (await page.uploadAndType(files, DOOM.form, "Doom"))
      page.notice(`Doom: loading, which takes a few minutes. ${runNotice(DOOM) ?? ""}`);
  } catch (error) {
    page.notice(`Doom was not run: ${error instanceof Error ? error.message : String(error)}`);
  } finally {
    doomFetching = false;
  }
}
/* Shows Doom under Demos when the build serves its files; a build without them shows nothing, and says nothing. */
async function offerDoom(): Promise<void> {
  try {
    const found = await findDoom(doomHost);
    if (found === null) return;
    doomFiles = found;
    for (const entry of document.querySelectorAll<HTMLElement>(`#demos-body li[data-optional="${CSS.escape(DOOM.title)}"]`)) entry.hidden = false;
  } catch (error) {
    page.notice(`Doom is not offered: ${error instanceof Error ? error.message : String(error)}`);
  }
}
/*
 * A shared link (web/share.ts): the fragment is read once, here, and taken
 * off the address at once, so neither a reload nor a bookmark made later
 * offers it again. A fragment that is no shared link (a panel's) stays.
 */
const shared = readFragment(location.hash);
if (shared.kind !== "none") history.replaceState(history.state, "", location.pathname + location.search);
const sharedDialog = byId<HTMLDialogElement>("shared");
const sharedRun = byId<HTMLButtonElement>("shared-run");
const typeButtons = [
  ...renderHelp(document, byId<HTMLElement>("help-body"), WORLDS.map((world) => world.name), typeAndShow),
  ...renderDemos(document, byId<HTMLElement>("demos-body"), WORLDS.map((world) => world.name), (demo) => {
    if (demo === DOOM) return void runDoom();
    typeAndShow(demo.form);
    const stop = runNotice(demo);
    if (stop !== undefined) page.notice(stop);
  }, typeAndShow, [DOOM]),
  /* The Inside view's Type it for (si:gc-on) (web/inside-memory.ts), which the view wires to typeAndShow. */
  byId<HTMLButtonElement>("gc-type"),
  /* A shared link's Run, enabled while the machine runs, as the panels' buttons are. */
  sharedRun,
];

/*
 * The World setting (docs/worlds.md 3.6), the picker at the left of the
 * command bar: which world's release disk the page starts, kept in the
 * browser. Choosing another starts it at once (Page.bootWorld).
 */
const worldPicker = byId<HTMLSelectElement>("world");
const pickedWorld = chosenWorld(readSetting(WORLD_KEY));
/* A shared link that names a system starts it, without keeping it as the user's choice. */
const startWorld = shared.kind === "run" && shared.system !== null ? chosenWorld(shared.system) : pickedWorld;
const worldOptions = () => WORLDS.map((world) =>
  Object.assign(document.createElement("option"), { value: world.name, textContent: world.title }));
worldPicker.replaceChildren(...worldOptions());
worldPicker.value = startWorld.name;

/*
 * The page's texts follow the running disk's world, by its image (the
 * worker's started message): which sources the file server serves, and the
 * world's own tour and Demos (web/help.ts), which a disk that is no world's
 * release disk has none of. Before the first start they name the chosen
 * world.
 */
let shownWorld = startWorld.name;
function showWorld(name: string | null): void {
  const world = findWorld(name);
  if (world !== undefined) shownWorld = world.name;
  const served = world === undefined ? "no system's sources (the disk is no release disk)" : sourcesText(world);
  for (const span of document.querySelectorAll<HTMLElement>(".world-sources")) span.textContent = served;
  byId<HTMLElement>("badge-world").textContent = world === undefined ? "/ disk image" : `/ system ${world.name}`;
  const tour = world !== undefined;
  byId<HTMLElement>("help-body").hidden = !tour;
  byId<HTMLElement>("help-elsewhere").hidden = tour;
  byId<HTMLElement>("demos-link").hidden = !tour;
  for (const body of ["help-body", "demos-body"])
    for (const block of byId<HTMLElement>(body).querySelectorAll<HTMLElement>("[data-world]"))
      block.hidden = block.dataset.world !== world?.name;
}
showWorld(startWorld.name);

/* Suspend when hidden, the Settings switch: its stored choice, once the user set it, wins over the device's default. */
const SUSPEND_KEY = "webcadr-suspend-hidden";
const mobile = isMobile(matchMedia("(pointer: coarse)").matches, navigator.userAgent);
let suspendChoice = autoSuspendChoice(readSetting(SUSPEND_KEY));

/* The Inside view's rail and view (web/inside-view.ts); web/page.ts feeds it, and the code by fit() below lays it out. */
const insideView = new InsideView(document, { labels: loadLabels, t1Words: loadT1Words }, () => typeAndShow(GC_ON_FORM),
  () => showInside());

/*
 * The microcode's routine names, page material beside the page (web/micro-labels.ts), fetched the first time the
 * Microcode tab or the rail's map is shown on the release disk's machine, and checked whole before any use.
 */
async function loadLabels(): Promise<MicroLabels> {
  const response = await fetch(new URL(LABELS_FILE, location.href), { mode: "same-origin", cache: "no-cache" });
  if (!response.ok) throw new Error(`${LABELS_FILE}: ${response.status} ${response.statusText}`);
  return MicroLabels.parse(new Uint8Array(await response.arrayBuffer()));
}

/* The words T1's module compiles (docs/inside-view.md 7.2), checked against the module's pinned SHA-256. */
async function loadT1Words(): Promise<T1Words> {
  const response = await fetch(new URL(T1_WORDS_FILE, location.href), { mode: "same-origin", cache: "no-cache" });
  if (!response.ok) throw new Error(`${T1_WORDS_FILE}: ${response.status} ${response.statusText}`);
  return T1Words.parse(new Uint8Array(await response.arrayBuffer()), T1_SHA256);
}

const page = new Page({
  status: statusLine,
  notices: byId<HTMLUListElement>("notices"),
  restartButtons: [resetButton, coldBootButton, startFileButton],
  newWorker: () => new Worker(new URL("worker.js", import.meta.url), { type: "module" }),
  offerT1: wantsT1(location.search),
  document,
  requestFrame: (paint) => requestAnimationFrame(paint),
  /* Called for a frame and by a restart, both only once ready() below runs, which it does only when both 2D contexts exist. */
  draw: (span) => paintRows(span.top, span.bottom),
  storage: byId<HTMLElement>("storage"),
  exportButton,
  light: byId<HTMLElement>("run-light"),
  speed: byId<HTMLElement>("speed"),
  screen: canvas,
  confirm: (text) => confirm(text),
  ask,
  save: saveFile,
  persistence: navigator.storage,
  login: () => readLoginSettings(settingsStore),
  typeButtons,
  pauseButton: byId<HTMLButtonElement>("pause"),
  suspendDelay: () => autoSuspendDelay(suspendChoice, mobile),
  inside: insideView,
  world: showWorld,
}, (send) => attachInput({ screen: canvas, sink: textSink, document, window, palette,
  scale: () => shownScale,
  latched: (names) => { keysLatched.textContent = latchedLabel(names); },
  /* A tapped key that acts on the machine (ACTING_KEYS) closes the pop-up over the monitor, so the user sees the machine answer it. */
  tappedKey: (name) => { if (ACTING_KEYS.has(name)) showKeys(false); } }, send));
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

/* The Settings panel's login settings: each change is checked and kept for the next start, and the panel says whether it was. */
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
 * Shows the screen as large as its area of the console allows, and under
 * Actual size no smaller than one CSS pixel a screen pixel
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
 * the Settings panel's choice, kept in the origin's local storage. Storage
 * the browser refuses (a SecurityError, a full quota) or lacks (null, as
 * in a WebView with it off) leaves the default and the choice unsaved.
 */
const RENDERING_KEY = "webcadr-rendering";
let rendering = storedRendering(readSetting(RENDERING_KEY));
for (const choice of document.querySelectorAll<HTMLInputElement>('input[name="rendering"]')) {
  choice.checked = choice.value === rendering;
  choice.onchange = () => {
    rendering = storedRendering(choice.value);
    keepSetting(RENDERING_KEY, rendering);
    layOut();
  };
}

/*
 * The user's screen size, Fit the window or Actual size (web/screen.ts
 * screenScale), from the Settings panel's choice, kept as the rendering is.
 */
const SIZE_KEY = "webcadr-screen-size";
let screenSize = storedScreenSize(readSetting(SIZE_KEY));
for (const choice of document.querySelectorAll<HTMLInputElement>('input[name="screen-size"]')) {
  choice.checked = choice.value === screenSize;
  choice.onchange = () => {
    screenSize = storedScreenSize(choice.value);
    keepSetting(SIZE_KEY, screenSize);
    layOut();
  };
}

/*
 * The Monitor (docs/inside-view.md 5, 6, 9). The rail stands right of
 * the screen's housing when the window has spare room for it (web/screen.ts
 * railFits, measured from the window alone, so showing it cannot change
 * the answer) and the user has not hidden it; the view is the #inside
 * panel, open while the address names it. Whether the rail is hidden and
 * the open tab are kept in the origin's local storage. Whatever changes
 * what is shown (the room, Hide, the view's switch and tabs, the address,
 * the document's visibility, the motion preference) ends in showInside,
 * which tells the view what to draw and the page what to watch.
 */
const consoleBox = byId<HTMLElement>("console");
/* Whether the page is in full screen, as the last fullscreenchange marked the console (showFullScreen below). */
const inFullScreen = () => consoleBox.hasAttribute("data-full-screen");
const rail = byId<HTMLElement>("rail");
const insidePanel = byId<HTMLElement>("inside");
const insideBody = byId<HTMLElement>("inside-panel");
const railSwitch = byId<HTMLInputElement>("rail-switch");
const insideTabs = [...insidePanel.querySelectorAll<HTMLButtonElement>('[role="tab"]')];
const RAIL_KEY = "webcadr-inside-rail";
const TAB_KEY = "webcadr-inside-tab";
let railWanted = readSetting(RAIL_KEY) !== "hidden";
let insideTab = storedTab(readSetting(TAB_KEY));
const reducedMotion = matchMedia("(prefers-reduced-motion: reduce)");

function showInside(): void {
  for (const tab of insideTabs) {
    const selected = tab.dataset.tab === insideTab;
    tab.setAttribute("aria-selected", String(selected));
    tab.tabIndex = selected ? 0 : -1;
    byId<HTMLElement>(`inside-${tab.dataset.tab}`).hidden = !selected;
  }
  insideBody.setAttribute("aria-labelledby", `inside-tab-${insideTab}`);
  railSwitch.checked = railWanted;
  const shown = { rail: consoleBox.hasAttribute("data-rail"), view: location.hash === "#inside" ? insideTab : null,
    slow: reducedMotion.matches };
  insideView.show(shown);
  page.showInside(shown);
}

/*
 * Shows or removes the rail as the room and the user's choice say, and
 * never in full screen, which shows the screen alone. It runs
 * from the console's own ResizeObserver, which the rail cannot resize, and
 * the screen area it narrows is then fitted by the area's observer: run
 * from the area's observer, it would resize the area it was called for,
 * and the browser reports that as a loop.
 */
function placeRail(): void {
  const box = getComputedStyle(consoleBox);
  const area = getComputedStyle(screenArea);
  const room = railFits({
    consoleWidth: consoleBox.clientWidth - parseFloat(box.paddingLeft) - parseFloat(box.paddingRight),
    areaHeight: screenArea.clientHeight - parseFloat(area.paddingTop) - parseFloat(area.paddingBottom),
    sideRoom: parseFloat(area.paddingLeft),
    housingX: monitor.offsetWidth - canvas.offsetWidth,
    housingY: monitor.offsetHeight - canvas.offsetHeight,
    devicePixelRatio,
    rendering,
    size: sizeInForce(screenSize, inFullScreen()),
    railWidth: parseFloat(box.getPropertyValue("--rail-width")),
    gap: parseFloat(box.columnGap),
    railMinHeight: parseFloat(box.getPropertyValue("--rail-min-height")),
  });
  const shown = room && railWanted && !inFullScreen();
  if (shown === consoleBox.hasAttribute("data-rail")) return;
  consoleBox.toggleAttribute("data-rail", shown);
  showInside();
}

function selectTab(tab: InsideTab, focus: boolean): void {
  insideTab = tab;
  keepSetting(TAB_KEY, tab);
  showInside();
  if (focus) insideTabs.find((button) => button.dataset.tab === tab)?.focus();
}

function closeInside(): void {
  location.hash = "";
  canvas.focus({ preventScroll: true });
}

/* Tabs: a click selects one; Left and Right move between them, Home and End go to the ends. */
for (const tab of insideTabs) tab.onclick = () => selectTab(storedTab(tab.dataset.tab ?? null), false);
byId<HTMLElement>("inside-tabs").addEventListener("keydown", (event) => {
  const next = tabAfter(insideTab, event.key);
  if (next === null) return;
  event.preventDefault();
  selectTab(next, true);
});
/* Escape, while the focus is in the view, and Close give the screen the focus. */
insidePanel.addEventListener("keydown", (event) => {
  if (event.key !== "Escape") return;
  event.preventDefault();
  closeInside();
});
insidePanel.querySelector<HTMLAnchorElement>(".close")!.onclick = (event) => {
  event.preventDefault();
  closeInside();
};
/* Opening the view puts the focus on the selected tab. */
addEventListener("hashchange", () => {
  showInside();
  if (location.hash === "#inside") insideTabs.find((button) => button.dataset.tab === insideTab)?.focus();
});
/* Each of the rail's instruments opens the view on its tab; Hide removes the rail and gives the screen the focus. */
for (const instrument of rail.querySelectorAll<HTMLButtonElement>("button[data-tab]")) {
  instrument.onclick = () => {
    selectTab(storedTab(instrument.dataset.tab ?? null), false);
    location.hash = "#inside";
  };
}
const keepRail = (wanted: boolean) => {
  railWanted = wanted;
  keepSetting(RAIL_KEY, wanted ? "shown" : "hidden");
  placeRail();
};
byId<HTMLButtonElement>("rail-hide").onclick = () => {
  keepRail(false);
  canvas.focus({ preventScroll: true });
};
railSwitch.onchange = () => keepRail(railSwitch.checked);
document.addEventListener("visibilitychange", showInside);
reducedMotion.addEventListener("change", showInside);

function fit(): void {
  const area = getComputedStyle(screenArea);
  const width = screenArea.clientWidth - parseFloat(area.paddingLeft) - parseFloat(area.paddingRight);
  const height = screenArea.clientHeight - parseFloat(area.paddingTop) - parseFloat(area.paddingBottom);
  const housingX = monitor.offsetWidth - canvas.offsetWidth;
  const housingY = monitor.offsetHeight - canvas.offsetHeight;
  const scale = screenScale(width - housingX, height - housingY, devicePixelRatio, rendering,
    sizeInForce(screenSize, inFullScreen()));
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
  /* The rail stands as tall as the monitor beside it. */
  rail.style.height = `${monitor.offsetHeight}px`;
}

/*
 * Marks the console with the screen size in force (data-actual; in full
 * screen it is Fit, web/screen.ts sizeInForce) and, under Actual size,
 * sets the least room the screen area takes: the monitor around the
 * screen at the scale screenScale gives with no space at all (the floor
 * alone, one CSS pixel a screen pixel or more), and the area's padding,
 * which holds the key clusters' room when they stand. web/style.css makes
 * these the least width of the console's column and the least height of
 * its screen row, so the grid outgrows a window too small for them and the
 * page scrolls. Under Fit the window the properties are unset and the grid
 * is the window's, as without them.
 *
 * Every input is the window's, the stylesheet's or a setting's, none the
 * screen fit() last drew, so the area's size never depends on what fit()
 * draws in it: were it the screen's, fit() would resize the area it is
 * observing, which the browser reports as a loop, and a screen fitted
 * to a taller window would hold the area at its height once the window
 * shrank. It runs before placeRail from the console's observer (the window
 * changed, and with it the stylesheet's housing and side room), when the
 * ratio or a setting changes, and once at the start. It never resizes the
 * console, which that observer watches: the console's box is the window's
 * height (100dvh, which no scrollbar changes) and its width, and under
 * Actual size web/style.css keeps the vertical scrollbar shown, so the
 * page starting or stopping to scroll does not narrow it either.
 */
function setLeastScreenArea(): void {
  const actual = sizeInForce(screenSize, inFullScreen()) === "actual";
  consoleBox.toggleAttribute("data-actual", actual);
  if (!actual) {
    consoleBox.style.removeProperty("--least-area-width");
    consoleBox.style.removeProperty("--least-area-height");
    return;
  }
  const area = getComputedStyle(screenArea);
  const least = screenScale(0, 0, devicePixelRatio, rendering, "actual");
  const width = least.cssWidth + monitor.offsetWidth - canvas.offsetWidth +
    parseFloat(area.paddingLeft) + parseFloat(area.paddingRight);
  const height = least.cssHeight + monitor.offsetHeight - canvas.offsetHeight +
    parseFloat(area.paddingTop) + parseFloat(area.paddingBottom);
  consoleBox.style.setProperty("--least-area-width", `${width}px`);
  consoleBox.style.setProperty("--least-area-height", `${height}px`);
}

/*
 * Lays the page out again from the window, the settings and full screen:
 * the least screen area first, then the rail beside it, then the screen.
 */
function layOut(): void {
  setLeastScreenArea();
  placeRail();
  fit();
}

/* A media query on the present ratio, asked again each time it stops matching (a zoom, another display). */
function watchRatio(): void {
  matchMedia(`(resolution: ${devicePixelRatio}dppx)`).addEventListener("change", () => {
    layOut();
    watchRatio();
  }, { once: true });
}

/*
 * Full screen. The Full screen command asks the browser to show the
 * page's root element on the whole display, so the panels and the
 * download question still open over it; the browser's own exit (Esc, its
 * gesture or menu) or the Exit full screen control leaves it. The page
 * binds no key to either: a key the browser does not keep for itself goes
 * to the machine, in full screen as out of it. A browser that offers the
 * page no full screen (iPhone Safari) shows no command.
 *
 * Each fullscreenchange, however full screen came or went, marks the
 * console (data-full-screen) and lays the page out again. Marked,
 * web/style.css hides the command bar, the key clusters, the who-line and
 * the rail, shows the exit control, and shows the screen without its
 * housing on black; placeRail stands no rail; and fit and
 * setLeastScreenArea set the Actual size setting aside (web/screen.ts
 * sizeInForce), so the screen fits the display in the rendering chosen.
 * Unmarked, the same functions lay the page out from the window as they
 * do out of full screen, so it comes back as it was (under Actual size,
 * scrolled to the top). The handler runs from an event, not from an
 * observer, so the layout it changes is no loop: the observers then fire
 * once more, recompute the same answer and resize nothing they observe.
 */
const fullScreenButton = byId<HTMLButtonElement>("full-screen");
const leaveFullScreenButton = byId<HTMLButtonElement>("leave-full-screen");
const fullScreenFailed = (error: unknown) =>
  page.notice(`Full screen failed: ${error instanceof Error ? error.message : String(error)}.`);
fullScreenButton.hidden = !document.fullscreenEnabled;
fullScreenButton.onclick = () => void document.documentElement.requestFullscreen().catch(fullScreenFailed);
leaveFullScreenButton.onclick = () => {
  if (document.fullscreenElement !== null) void document.exitFullscreen().catch(fullScreenFailed);
  canvas.focus({ preventScroll: true });
};

function showFullScreen(): void {
  const full = document.fullscreenElement !== null;
  if (full === inFullScreen()) return;
  consoleBox.toggleAttribute("data-full-screen", full);
  if (full) {
    /* The keys' pop-up closes, and keys typed in full screen go to the machine, not to the hidden command. */
    showKeys(false);
    canvas.focus({ preventScroll: true });
  }
  layOut();
}
document.addEventListener("fullscreenchange", showFullScreen);

layOut();
showInside();
new ResizeObserver(() => {
  setLeastScreenArea();
  placeRail();
}).observe(consoleBox);
new ResizeObserver(fit).observe(screenArea);
watchRatio();

/* The disk image chosen in Settings, named beside its command. */
const diskName = byId<HTMLElement>("disk-name");
diskInput.onchange = () => {
  diskName.textContent = diskInput.files?.[0]?.name ?? "";
};

/*
 * On a phone's width, Menu opens the command bar as a sheet holding the
 * commands its one row has no room for (web/style.css), with the storage
 * line as it reads at the moment. Choosing a command, Menu again, Escape,
 * a touch on the shade around the sheet (whose target is the bar itself)
 * or a window widened past a phone's width closes it; a command's own
 * action runs first, as on the bar.
 */
const menu = byId<HTMLElement>("menu");
const menuToggle = byId<HTMLButtonElement>("menu-toggle");
const showSheet = (open: boolean) => {
  if (open) byId<HTMLElement>("menu-storage").textContent = byId<HTMLElement>("storage").textContent;
  menu.toggleAttribute("data-open", open);
  menuToggle.setAttribute("aria-expanded", String(open));
};
menuToggle.onclick = () => showSheet(!menu.hasAttribute("data-open"));
menu.addEventListener("click", (event) => {
  const target = event.target;
  if (!(target instanceof Element) || menuToggle.contains(target)) return;
  if (target === menu || target.closest("button, .item") !== null) {
    /* After the click's own default action, so a file command's picker opens while its label still shows. */
    setTimeout(() => showSheet(false));
  }
});
/*
 * Escape closes the open sheet wherever the focus is, and the page's
 * handlers after this one do not see it (the machine's own, registered
 * earlier, still takes a key typed with the focus on the screen).
 */
document.addEventListener("keydown", (event) => {
  if (event.key === "Escape" && menu.hasAttribute("data-open")) {
    event.stopPropagation();
    event.preventDefault();
    showSheet(false);
    menuToggle.focus();
  }
}, true);
/* A window widened past a phone's width has no sheet; one narrowed again starts with it closed. */
matchMedia("(max-width: 560px)").addEventListener("change", () => showSheet(false));

if (context !== null && unscaledContext !== null) {
  startFileButton.onclick = () => void page.bootPicked(diskInput.files?.[0]);
  worldPicker.onchange = () => {
    const world = chosenWorld(worldPicker.value);
    keepSetting(WORLD_KEY, world.name);
    /* The keys typed next are the machine's, not the picker's, which a letter would switch again. */
    worldPicker.blur();
    canvas.focus({ preventScroll: true });
    void page.bootWorld(world.name);
  };
  exportButton.onclick = () => page.exportDisk();
  resetButton.onclick = () => void page.reset();
  coldBootButton.onclick = () => void page.coldBoot();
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
  wireSession();
  void offerDoom();
  /* The machine starts by itself, once everything above is wired: a shared link's in a session that saves nothing. */
  if (shared.kind === "run") {
    page.ready(startWorld.name, { unsaved: true });
    offerShared(shared);
  } else {
    page.ready(pickedWorld.name);
    if (shared.kind === "refused") refuseShared(shared);
  }
}

/*
 * A shared link's dialog (web/index.html #shared), shown once a load, by
 * offerShared or refuseShared, never both, shows its code as text
 * only. Run is one of the typeButtons, enabled while the machine runs: it
 * has the page type or load the code (Page.runShared) and gives the screen
 * the focus. Cancel, which has the focus, Escape or any other close starts
 * the user's own session on the stored system instead, as the page does
 * when opened without the link. A refused link's dialog says why and
 * offers only Close; the page has started the user's own session.
 */
function showShared(intro: string, code: string | null, note: string): void {
  byId<HTMLElement>("shared-intro").textContent = intro;
  const shown = byId<HTMLElement>("shared-code");
  shown.textContent = code ?? "";
  shown.hidden = code === null;
  byId<HTMLElement>("shared-note").textContent = note;
  sharedDialog.returnValue = "";
  sharedDialog.showModal();
}
function offerShared(link: Extract<Fragment, { kind: "run" }>): void {
  sharedDialog.addEventListener("close", () => {
    if (sharedDialog.returnValue === "run") {
      canvas.focus({ preventScroll: true });
      return void page.runShared(link.run);
    }
    page.notice("the shared code was not run; the page starts your own session");
    worldPicker.value = pickedWorld.name;
    void page.bootWorld(pickedWorld.name);
  }, { once: true });
  const how = link.run.kind === "type" ? "types it into the Listener, which prints its value" :
    `uploads it as ${SHARED_FILE} and types ${link.run.text}, which shows only what the code prints`;
  const lines = link.code.trimEnd().split("\n").length;
  showShared(`This link will run the following Lisp code (${lines} ${lines === 1 ? "line" : "lines"}, ` +
    `${link.code.length.toLocaleString("en-US")} characters):`, link.code,
    `Run is ready once the machine is running: after the page's login, the page ${how}. It runs in a fresh ` +
    "session that leaves your saved one as it is; Cancel starts your own session instead.");
}
function refuseShared(link: Extract<Fragment, { kind: "refused" }>): void {
  sharedRun.hidden = true;
  byId<HTMLButtonElement>("shared-cancel").textContent = "Close";
  showShared(`The page will not run this link's code: ${link.reason}.`, link.code, "");
}

/*
 * Share (web/index.html #share) makes a shared link (web/share.ts) from
 * the code the user writes, for the system chosen, at first the running
 * one. Copy link checks the code, shows the link and puts it on the
 * clipboard where the browser lets the page, warning of a long one.
 */
const shareDialog = byId<HTMLDialogElement>("share");
const shareCode = byId<HTMLTextAreaElement>("share-code");
const shareSystem = byId<HTMLSelectElement>("share-system");
const shareLinkShown = byId<HTMLInputElement>("share-link");
const shareSaid = byId<HTMLElement>("share-said");
shareSystem.replaceChildren(...worldOptions());
byId<HTMLButtonElement>("share-open").onclick = () => {
  shareSystem.value = shownWorld;
  shareLinkShown.value = "";
  shareSaid.textContent = "";
  shareDialog.showModal();
};
byId<HTMLButtonElement>("share-copy").onclick = () => {
  const code = normalized(shareCode.value);
  const problem = codeProblem(code);
  shareLinkShown.value = "";
  if (problem !== null) {
    shareSaid.textContent = `No link: ${problem}.`;
    return;
  }
  /* The page's own address, without the sharer's query (a test hook, a tier) or fragment. */
  const link = shareLink(location.origin + location.pathname, code, shareSystem.value);
  shareLinkShown.value = link;
  const long = link.length <= LINK_WARN ? "" : ` The link is ${link.length.toLocaleString("en-US")} characters ` +
    `long: some mail and chat programs cut links longer than ${LINK_WARN.toLocaleString("en-US")}.`;
  const said = (text: string) => { shareSaid.textContent = text + long; };
  /* Undefined where the page is not a secure context (plain HTTP away from this computer). */
  const clipboard: Clipboard | undefined = navigator.clipboard;
  if (clipboard === undefined) return said("Copy the link above: the browser gives this page no clipboard.");
  clipboard.writeText(link).then(() => said("Copied."),
    (error: unknown) => said(`Copy the link above: the browser did not let the page copy it (${String(error)}).`));
};

/*
 * The session (web/autosuspend.ts, owned by the page) wired to the
 * browser: visibilitychange, the Pause button, the Settings switch, and
 * the question on closing a machine worth keeping that runs or is being
 * saved (the browser's own text, after the user interacted; mostly not on
 * phones). Nothing can be saved from inside the question, and a user who
 * stays may go on working, so nothing happens by itself: a notice offers
 * Pause for a moment. Timers wait while Chrome and Safari ask; Firefox
 * asks from its parent process, so the page also waits to have the focus
 * back.
 */
function wireSession(): void {
  const { session } = page;
  /* Hidden, the disk's changes are saved at once, and the session as the Settings switch says. */
  document.addEventListener("visibilitychange", () => {
    if (document.visibilityState === "hidden") {
      page.hidden();
      session.hidden();
    } else {
      session.shown();
    }
  });
  byId<HTMLButtonElement>("pause").onclick = () => (session.paused ? session.continue() : session.pause());

  const suspendHidden = byId<HTMLInputElement>("suspend-hidden");
  const suspendKept = byId<HTMLElement>("suspend-kept");
  suspendHidden.checked = autoSuspendOn(suspendChoice, mobile);
  suspendHidden.onchange = () => {
    suspendChoice = suspendHidden.checked;
    suspendKept.textContent = keepSetting(SUSPEND_KEY, String(suspendChoice));
  };

  const leaveOffer = byId<HTMLElement>("leave-offer");
  let stayedTimer: ReturnType<typeof setTimeout> | undefined;
  let offerTimer: ReturnType<typeof setTimeout> | undefined;
  let onFocus: (() => void) | null = null;
  const stopWaiting = () => {
    clearTimeout(stayedTimer);
    if (onFocus !== null) removeEventListener("focus", onFocus);
    onFocus = null;
  };
  /* The user stayed: Pause is offered for a moment; doing nothing keeps the machine running. */
  const stayed = () => {
    if (!session.canPause || session.state.kind !== "idle") return;
    leaveOffer.hidden = false;
    clearTimeout(offerTimer);
    offerTimer = setTimeout(() => { leaveOffer.hidden = true; }, LEAVE_OFFER_MS);
  };
  addEventListener("beforeunload", (event) => {
    if (!session.asksOnLeaving) return;
    event.preventDefault();
    event.returnValue = ""; /* engines before the preventDefault() form */
    stopWaiting();
    stayedTimer = setTimeout(() => {
      if (document.hasFocus()) return stayed();
      onFocus = () => {
        stopWaiting();
        stayed();
      };
      addEventListener("focus", onFocus);
    }, LEAVE_STAYED_MS);
  });
  byId<HTMLButtonElement>("leave-pause").onclick = () => {
    leaveOffer.hidden = true;
    session.pause();
  };
  addEventListener("pagehide", () => {
    page.hidden();
    stopWaiting();
  });
}
