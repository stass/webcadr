// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// A session's claim on the origin's storage and the page's request that
// the browser keep it (web/storage.ts; design.md 10.2), over fakes of the
// Web Locks API, the origin private file system and the storage manager:
// a second tab is refused before it opens storage, and a reloaded tab
// gets the lock its old worker lets go; a page without locks, a private
// mode's file system that will not open and an exhausted quota are
// reported with their messages; persistent storage granted, refused,
// missing or failing is reported.
//
//   node --test tests/web/

import assert from "node:assert/strict";
import { test } from "node:test";
import { claimStorage, requestPersistence } from "../../web/storage.ts";
import { MemoryStorage } from "./memory-storage.mjs";

const LOCK = "disk-overlay-v1";
/* The claims' wait for a held lock, in ms: short, so a refused claim does not slow the tests. */
const WAIT_MS = 20;

// navigator.locks for the workers of one origin: an exclusive lock is
// held until the promise its callback returns settles or its holder ends;
// a request for a held lock waits in line until then, or until its signal
// aborts, when it rejects with the signal's reason.
class FakeLocks {
  /* Each held lock's release. */
  held = new Map();
  queues = new Map();

  request(name, options, callback) {
    assert.deepEqual(Object.keys(options), ["signal"]);
    const { signal } = options;
    return new Promise((resolve, reject) => {
      const grant = () => {
        signal.removeEventListener("abort", abort);
        const release = () => {
          this.held.delete(name);
          this.queues.get(name)?.shift()?.();
        };
        this.held.set(name, release);
        callback({ name, mode: "exclusive" }).then(resolve, reject).finally(release);
      };
      const abort = () => {
        this.queues.set(name, this.queues.get(name).filter((waiting) => waiting !== grant));
        reject(signal.reason);
      };
      if (!this.held.has(name)) return grant();
      this.queues.set(name, [...(this.queues.get(name) ?? []), grant]);
      signal.addEventListener("abort", abort, { once: true });
    });
  }

  /* The holder of lock `name` ends, as a worker does when its tab closes or reloads. */
  end(name) {
    this.held.get(name)();
  }
}

// The origin private file system, counting how often it is opened.
function fileSystem(open = async () => new MemoryStorage()) {
  const fs = { opened: 0, open: () => (fs.opened++, open()) };
  return fs;
}

test("the first tab claims the storage and keeps the lock; a second is refused before it opens storage", async () => {
  const locks = new FakeLocks();
  const root = new MemoryStorage();
  const fs = fileSystem(async () => root);
  const first = await claimStorage(locks, LOCK, fs.open, WAIT_MS);
  assert.equal(first.root, root);
  const second = await claimStorage(locks, LOCK, fs.open, WAIT_MS);
  assert.deepEqual(second, { root: null, reason: "another page holds the saved disk, or a closed one or an ended machine has not let it go yet (reload to try again)" });
  assert.equal(fs.opened, 1, "the second tab never opened the storage");
  assert.ok(locks.held.has(LOCK), "the first tab still holds the lock");
  assert.deepEqual(locks.queues.get(LOCK), [], "the refused claim waits no longer");
});

test("a reloaded tab gets the lock once the old tab's worker ends within the wait", async () => {
  const locks = new FakeLocks();
  const fs = fileSystem();
  assert.notEqual((await claimStorage(locks, LOCK, fs.open, WAIT_MS)).root, null);
  const reloaded = claimStorage(locks, LOCK, fs.open, 10 * WAIT_MS);
  setTimeout(() => locks.end(LOCK), WAIT_MS);
  assert.notEqual((await reloaded).root, null);
  assert.equal(fs.opened, 2);
});

test("a page without Web Locks, or whose lock request throws, keeps its disk in memory and says why", async () => {
  const fs = fileSystem();
  const none = await claimStorage(undefined, LOCK, fs.open, WAIT_MS);
  assert.equal(none.root, null);
  assert.match(none.reason, /no Web Locks.*secure context/);
  const throwing = { request: () => Promise.reject(new DOMException("the origin is opaque", "SecurityError")) };
  assert.deepEqual(await claimStorage(throwing, LOCK, fs.open, WAIT_MS),
    { root: null, reason: "SecurityError: the origin is opaque" });
  assert.equal(fs.opened, 0);
});

test("a private mode's file system that will not open, and an exhausted quota, are reported with their messages", async () => {
  const privateMode = fileSystem(async () => {
    throw new DOMException("The operation is insecure.", "SecurityError");
  });
  assert.deepEqual(await claimStorage(new FakeLocks(), LOCK, privateMode.open, WAIT_MS),
    { root: null, reason: "SecurityError: The operation is insecure." });
  const full = fileSystem(async () => {
    throw new DOMException("over quota", "QuotaExceededError");
  });
  assert.deepEqual(await claimStorage(new FakeLocks(), LOCK, full.open, WAIT_MS),
    { root: null, reason: "the browser's storage quota is exhausted" });
});

test("persistent storage granted, refused, missing or failing is reported", async () => {
  assert.deepEqual(await requestPersistence({ persist: async () => true }),
    { persisted: true, text: "the browser keeps it until this site's data is cleared" });
  assert.deepEqual(await requestPersistence({ persist: async () => false }),
    { persisted: false, text: "the browser refused persistent storage, so it may be cleared when space runs low" });
  for (const manager of [undefined, {}])
    assert.match((await requestPersistence(manager)).text, /^this browser offers no persistent storage/);
  const failing = await requestPersistence({ persist: async () => { throw new DOMException("denied", "NotAllowedError"); } });
  assert.equal(failing.persisted, false);
  assert.match(failing.text, /request for persistent storage failed \(NotAllowedError: denied\)/);
});
