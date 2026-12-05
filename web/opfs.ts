// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The storage interface (web/storage.ts) over the origin private file
// system, as a dedicated worker has it: files opened for synchronous I/O
// through FileSystemSyncAccessHandle, which exists only in a dedicated
// worker. Nothing here is tested under Node; the logic over it is
// (tests/web/block-store.test.mjs).

import type { StorageDir, StorageRoot } from "./storage.ts";

/* The origin's private file system; rejects where the browser offers none (private modes, insecure contexts). */
export async function opfsRoot(): Promise<StorageRoot> {
  if (typeof navigator.storage?.getDirectory !== "function" || typeof FileSystemFileHandle === "undefined" ||
      typeof FileSystemFileHandle.prototype.createSyncAccessHandle !== "function")
    throw new Error("this browser offers no origin private file system to a worker");
  const root = await navigator.storage.getDirectory();
  return {
    directory: async (name) => opfsDir(await root.getDirectoryHandle(name, { create: true })),
    remove: (name) => removeEntry(root, name, { recursive: true }),
  };
}

/* Removes entry `name` of handle; a missing one is not an error. */
async function removeEntry(handle: FileSystemDirectoryHandle, name: string, options: FileSystemRemoveOptions = {}): Promise<void> {
  try {
    await handle.removeEntry(name, options);
  } catch (error) {
    if (!(error instanceof DOMException && error.name === "NotFoundError")) throw error;
  }
}

function opfsDir(handle: FileSystemDirectoryHandle): StorageDir {
  return {
    names: () => handle.keys(),
    open: async (name, create) => {
      const file = await (await handle.getFileHandle(name, { create })).createSyncAccessHandle();
      // Early implementations returned promises from getSize, flush and truncate, which would break the flush order.
      if (typeof file.getSize() !== "number") {
        file.close();
        throw new Error("this browser's file handles are not synchronous");
      }
      return file;
    },
    remove: (name) => removeEntry(handle, name),
  };
}
