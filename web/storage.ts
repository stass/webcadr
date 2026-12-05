// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The directory-and-file interface the disk's persistent overlay is
// written against (design.md 10.2): the subset of the origin private file
// system a dedicated worker uses (web/opfs.ts), small enough for an
// in-memory implementation to stand in for it under Node
// (tests/web/memory-storage.mjs). Plain ECMAScript with no DOM or worker
// API.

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
  /* The names of its entries. */
  list(): Promise<string[]>;
  /* Opens file `name`, creating it when `create`; rejects when it is missing and not created, or open elsewhere. */
  open(name: string, create: boolean): Promise<StorageFile>;
  /* Removes file `name`; a missing one is not an error. */
  remove(name: string): Promise<void>;
}

/* The origin's storage: a directory by name, created when missing. */
export interface StorageRoot {
  directory(name: string): Promise<StorageDir>;
}

/* An error a storage operation threw, as the page is told it. */
export function describeStorageError(error: unknown): string {
  if (!(error instanceof Error)) return String(error);
  return error.name === "QuotaExceededError" ? "the browser's storage quota is exhausted" : `${error.name}: ${error.message}`;
}
