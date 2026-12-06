// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The directory-and-file interface the disk's persistent overlay is
// written against (design.md 10.2): the subset of the origin private file
// system a dedicated worker uses (web/opfs.ts), small enough for an
// in-memory implementation to stand in for it under Node
// (tests/web/memory-storage.mjs). Also the claim a session makes on that
// storage under a Web Lock, and the page's request that the browser keep
// it. Plain ECMAScript with no DOM or worker API: the lock manager, the
// file system and the storage manager are passed in, so Node tests them
// with fakes (tests/web/storage.test.mjs).

/* A file open for synchronous I/O: FileSystemSyncAccessHandle's operations the store uses. */
export interface StorageFile {
  /* Reads into buf from byte `at`; returns the bytes read, fewer at the end of the file. */
  read(buf: Uint8Array, options: { at: number }): number;
  /* Writes buf at byte `at`, extending the file; returns the bytes written. Throws QuotaExceededError when storage is full. */
  write(buf: Uint8Array, options: { at: number }): number;
  truncate(size: number): void;
  getSize(): number;
  /* Makes every write before it durable. */
  flush(): void;
  close(): void;
}

/* A directory of files. */
export interface StorageDir {
  /* The names of its entries, one at a time, so a reader can stop at a bound. */
  names(): AsyncIterable<string>;
  /* Opens file `name`, creating it when `create`; rejects when it is missing and not created, or open elsewhere. */
  open(name: string, create: boolean): Promise<StorageFile>;
  /* Removes file `name`; a missing one is not an error. */
  remove(name: string): Promise<void>;
}

/* The origin's storage: directories by name. */
export interface StorageRoot {
  /* Directory `name`, created when missing. */
  directory(name: string): Promise<StorageDir>;
  /*
   * Removes directory `name` and everything in it; a missing one is not an
   * error. Rejects when a file in it is open; a removal that fails or is
   * interrupted may have removed any of its entries, in any order.
   */
  remove(name: string): Promise<void>;
}

/* An error a storage operation threw, as the page is told it. */
export function describeStorageError(error: unknown): string {
  if (!(error instanceof Error)) return String(error);
  return error.name === "QuotaExceededError" ? "the browser's storage quota is exhausted" : `${error.name}: ${error.message}`;
}

/*
 * The storage a session may keep the disk's changes in: the origin's
 * storage, under the lock the session holds; or none, with the reason the
 * session keeps its disk in memory only.
 */
export type StorageClaim = { root: StorageRoot } | { root: null; reason: string };

/* The part of the Web Locks API (navigator.locks) a claim uses. */
export interface StorageLocks {
  request(name: string, options: { signal: AbortSignal }, callback: (lock: unknown) => Promise<void>): Promise<unknown>;
}

/*
 * How long a claim waits for the lock, in ms: a reloaded page's new worker
 * may ask for it before the old page's worker has ended and let it go.
 */
export const LOCK_WAIT_MS = 3000;

/*
 * Claims the origin's storage for this session (design.md 10.2): takes the
 * Web Lock `name`, waiting at most waitMs for another holder to let it go,
 * holds it for as long as this worker lives, and only then opens the
 * storage. A session that cannot take the lock (another tab holds it, or
 * the page has no Web Locks) never opens the storage, so it reads and
 * removes nothing another tab owns. Every failure is a claim of no storage
 * with its reason, never a throw.
 */
export async function claimStorage(locks: StorageLocks | undefined, name: string,
  openRoot: () => Promise<StorageRoot>, waitMs = LOCK_WAIT_MS): Promise<StorageClaim> {
  if (locks === undefined)
    return { root: null, reason: "this page has no Web Locks, which need a secure context (HTTPS or localhost)" };
  try {
    if (!(await holdLock(locks, name, waitMs)))
      return { root: null, reason: "another page holds the saved disk, or a closed one or an ended machine has not let it go yet (reload to try again)" };
    return { root: await openRoot() };
  } catch (error) {
    return { root: null, reason: describeStorageError(error) };
  }
}

/*
 * Takes lock `name`, waiting at most waitMs, and never lets it go (the
 * browser frees it when the worker ends): true once held, false when the
 * wait ran out.
 */
function holdLock(locks: StorageLocks, name: string, waitMs: number): Promise<boolean> {
  const signal = AbortSignal.timeout(waitMs);
  return new Promise((resolve, reject) => {
    locks.request(name, { signal }, () => {
      resolve(true);
      return new Promise<void>(() => {});
    }).catch((error: unknown) => (signal.aborted ? resolve(false) : reject(error)));
  });
}

/* The part of the storage manager (navigator.storage) the page's request uses. */
export interface PersistenceManager {
  persist?(): Promise<boolean>;
}

/*
 * Asks the browser to keep the origin's storage when space runs low
 * (navigator.storage.persist, which only a page may call), and says what
 * the answer means for the saved disk.
 */
export async function requestPersistence(manager: PersistenceManager | undefined):
  Promise<{ persisted: boolean; text: string }> {
  const evictable = "it may be cleared when space runs low";
  if (typeof manager?.persist !== "function")
    return { persisted: false, text: `this browser offers no persistent storage, so ${evictable}` };
  try {
    return await manager.persist()
      ? { persisted: true, text: "the browser keeps it until this site's data is cleared" }
      : { persisted: false, text: `the browser refused persistent storage, so ${evictable}` };
  } catch (error) {
    return { persisted: false, text: `the request for persistent storage failed (${describeStorageError(error)}), so ${evictable}` };
  }
}
