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
// (web/transfers.ts).
// It never runs the core: the worker fetches and
// runs it, and this module imports nothing that instantiates it
// (tests/web/page.test.mjs checks the bundle). The page's failure
// handlers are installed before anything else here can fail but finding
// the elements, and web/index.html shows a failure before them.

import { attachInput } from "./input.ts";
import { autoSuspendChoice, autoSuspendDelay, autoSuspendOn, isMobile, LEAVE_OFFER_MS, LEAVE_STAYED_MS } from "./autosuspend.ts";
import { Page, TEST_HOOK_GLOBAL, TEST_HOOK_PARAMETER, testHookWanted, wantsT1 } from "./page.ts";
import { type DownloadAnswer, SCREEN_HEIGHT, SCREEN_WIDTH } from "./protocol.ts";
import { ACTING_KEYS, arrangeKeys, latchedLabel } from "./key-clusters.ts";
import { renderDemos, renderHelp } from "./help.ts";
import { runNotice } from "./demos.ts";
import { readLoginSettings, type SettingsStore, writeLoginSetting } from "./login.ts";
import { screenScale, storedRendering } from "./screen.ts";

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
  canvas.focus();
};
const typeButtons = [
  ...renderHelp(document, byId<HTMLElement>("help-body"), typeAndShow),
  ...renderDemos(document, byId<HTMLElement>("demos-body"), (demo) => {
    typeAndShow(demo.form);
    const stop = runNotice(demo);
    if (stop !== undefined) page.notice(stop);
  }, typeAndShow),
];

/* Suspend when hidden, the Settings switch: its stored choice, once the user set it, wins over the device's default. */
const SUSPEND_KEY = "webcadr-suspend-hidden";
const mobile = isMobile(matchMedia("(pointer: coarse)").matches, navigator.userAgent);
let suspendChoice = autoSuspendChoice(readSetting(SUSPEND_KEY));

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
  /* The machine starts by itself, once everything above is wired. */
  page.ready();
}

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
