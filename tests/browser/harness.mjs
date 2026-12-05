// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The browser tests' harness (plan.md S5.7b; docs/build.md
// check-web-browser). It serves web-release's tree from 127.0.0.1 and
// drives the page in a Playwright browser through the page's test hook
// (?test-hook, web/page.ts TestHook). The page's HTTP stays on
// 127.0.0.1: the server binds it; every HTTP request to another origin,
// and every WebSocket the page's frames open, is aborted and recorded, and
// each test asserts that none was made; service workers are blocked; and
// any other HTTP or WebSocket connection the browser makes (its own
// background traffic, a worker's socket) goes to a proxy on 127.0.0.1
// that closes it. A connection to another port of 127.0.0.1 from a worker,
// and UDP (WebRTC), are not confined: the page has no code that opens
// either, and confining them would take the operating system's sandbox,
// not the browser's settings.
//
// Each test skips, saying why, when Playwright (web/package.json), a
// browser or a release file is missing. BROWSERS (comma-separated,
// default chromium,firefox,webkit) names the browsers to run;
// PLAYWRIGHT_BROWSERS_PATH names Playwright's browser cache as usual.

import { createServer } from "node:http";
import { createServer as createTcpServer } from "node:net";
import { existsSync } from "node:fs";
import { readFile } from "node:fs/promises";
import { createRequire } from "node:module";
import { extname, join, normalize, resolve, sep } from "node:path";

const ROOT = resolve(import.meta.dirname, "../..");
export const WEB_BUILD = resolve(ROOT, process.env.WEB_BUILD ?? "build/web");
export const BROWSERS = (process.env.BROWSERS ?? "chromium,firefox,webkit").split(",").filter(Boolean);

/* The release tree's files the tests need beyond `make web`'s (web-release, web-checkpoint). */
const RELEASE_FILES = ["assets/disk-sys-100-0.img.gz", "assets/listener-sys-100-0.state"];

/* The pinned Listener checkpoint: its screen is the first one a clean origin shows. */
export const LISTENER = JSON.parse(await readFile(join(ROOT, "web/listener-checkpoint.json"), "utf8"));

/* Playwright from web/node_modules, or null when `npm ci --prefix web` has not run. */
const playwright = (() => {
  try {
    return createRequire(join(ROOT, "web/package.json"))("playwright-core");
  } catch (error) {
    if (error.code === "MODULE_NOT_FOUND") return null;
    throw error;
  }
})();

/*
 * Why the browser cannot run here, or undefined when it can: the value
 * node:test's skip option takes.
 */
export function skipReason(name) {
  if (playwright === null) return "no Playwright: run npm ci --prefix web";
  const missing = RELEASE_FILES.filter((file) => !existsSync(join(WEB_BUILD, file)));
  if (missing.length > 0) return `no ${missing.join(", ")} in ${WEB_BUILD}: run make web-release`;
  if (!BROWSERS.includes(name)) return `${name} is not in BROWSERS`;
  if (!Object.hasOwn(LAUNCH, name)) return `${name} is not a browser this harness launches`;
  if (!existsSync(playwright[name].executablePath()))
    return `no ${name} in Playwright's browser cache: run PLAYWRIGHT_BROWSERS_PATH=... npx --prefix web playwright-core install ${name}`;
  return undefined;
}

const TYPES = {
  ".html": "text/html", ".js": "text/javascript", ".wasm": "application/wasm", ".json": "application/json",
  ".txt": "text/plain",
};

/*
 * A static server for root on 127.0.0.1 at an ephemeral port: GET and
 * HEAD of files under root only. Resolves to its origin and close().
 */
export async function serve(root = WEB_BUILD) {
  const server = createServer(async (request, response) => {
    let file;
    try {
      const path = normalize(join(root, decodeURIComponent(new URL(request.url, "http://x").pathname)));
      file = path.endsWith(sep) ? join(path, "index.html") : path;
    } catch {
      /* A malformed escape (URIError) or path (TypeError, as for "//"). */
      response.writeHead(400).end();
      return;
    }
    if (!["GET", "HEAD"].includes(request.method) || !file.startsWith(root + sep)) {
      response.writeHead(403).end();
      return;
    }
    try {
      const body = await readFile(file);
      response.writeHead(200, { "content-type": TYPES[extname(file)] ?? "application/octet-stream",
        "content-length": body.length, "cache-control": "no-store" });
      response.end(request.method === "HEAD" ? undefined : body);
    } catch (error) {
      response.writeHead(error.code === "ENOENT" || error.code === "EISDIR" ? 404 : 500).end();
    }
  });
  await new Promise((done) => server.listen(0, "127.0.0.1", done));
  return {
    origin: `http://127.0.0.1:${server.address().port}`,
    close: () => new Promise((done) => server.close(done)),
  };
}

/*
 * Each browser's launch options. Chromium is the full browser in its
 * headless mode (channel "chromium"), not Playwright's default headless
 * shell, which on macOS 26 never runs a requestAnimationFrame callback, so
 * the page would paint nothing; and it resolves no host name but
 * 127.0.0.1's.
 */
const LAUNCH = {
  chromium: { channel: "chromium", args: ["--host-resolver-rules=MAP * ~NOTFOUND, EXCLUDE 127.0.0.1"] },
  firefox: {},
  webkit: {},
};

/*
 * Launches the named browser headless with a clean profile and opens the
 * page with the test hook. offsite collects every request to another
 * origin, each aborted; errors collects the page's uncaught errors.
 */
export async function openPage(name, origin) {
  const proxy = await blackHole();
  let browser;
  try {
    browser = await playwright[name].launch({ headless: true, ...LAUNCH[name],
      proxy: { server: `http://127.0.0.1:${proxy.address().port}`, bypass: "127.0.0.1" } });
    const context = await browser.newContext({ viewport: { width: 1024, height: 1400 }, serviceWorkers: "block" });
    const offsite = [];
    await context.route("**/*", (route) => {
      const url = route.request().url();
      if (new URL(url).origin === origin) return route.continue();
      offsite.push(url);
      return route.abort();
    });
    /* The page opens no WebSocket; any, to whatever origin, is recorded and closed. */
    await context.routeWebSocket(() => true, (socket) => {
      offsite.push(socket.url());
      return socket.close();
    });
    const page = await context.newPage();
    const errors = [];
    page.on("pageerror", (error) => errors.push(String(error)));
    await page.goto(`${origin}/?test-hook`);
    const close = async () => {
      await browser.close();
      proxy.close();
    };
    return { page, offsite, errors, close };
  } catch (error) {
    await browser?.close();
    proxy.close();
    throw error;
  }
}

/* A TCP server on 127.0.0.1 at an ephemeral port that closes every connection it is offered. */
async function blackHole() {
  const server = createTcpServer((socket) => socket.destroy());
  await new Promise((listening) => server.listen(0, "127.0.0.1", listening));
  return server;
}

/* Calls the test hook's method in the page and returns its JSON result. */
export const hook = (page, method, ...args) =>
  page.evaluate(([method, args]) => window.webcadrTestHook[method](...args), [method, args]);

/*
 * Polls probe() every interval ms until it returns a value other than
 * undefined, and returns that value; throws, naming what, after timeout ms.
 */
export async function waitFor(what, probe, { timeout = 60_000, interval = 250 } = {}) {
  const deadline = Date.now() + timeout;
  for (;;) {
    const value = await probe();
    if (value !== undefined) return value;
    if (Date.now() > deadline) throw new Error(`timed out after ${timeout} ms waiting for ${what}`);
    await new Promise((done) => setTimeout(done, interval));
  }
}

/* Starts the release disk with Start and waits until the machine runs; returns the hook's status then. */
export async function startRelease(page) {
  await page.click("#start:not([disabled])");
  return waitFor("the machine to run", async () => {
    const status = await hook(page, "status");
    if (status.phase === "failed") throw new Error(`the page failed: ${status.failure}`);
    return status.phase === "running" && status.frames > 0 ? status : undefined;
  });
}
