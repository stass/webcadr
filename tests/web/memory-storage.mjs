// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// An in-memory StorageRoot (web/storage.ts) for the block store's tests,
// which can crash, run out of quota and fail a write (design.md 10.2).
//
// Each file keeps its durable bytes and the writes and truncations since
// its last flush; reads see them all. Creating and removing a file are
// durable at once, as the origin private file system's directory
// operations are. A file is open at most once, as a sync access handle
// is.
//
// Every mutating operation (creating a file, write, truncate, flush,
// removing a file or a directory, and each file a directory's removal
// removes) is one step. With crashAt = k, step k and everything after it
// throw CrashError, as if the worker died before step k; restart(mode)
// then brings the storage back as the next session finds it: "lose"
// keeps only flushed bytes, "keep" also every write since, and "torn"
// keeps them with the last write before the crash cut short: to
// `keep` bytes when restart is given it, else to half. With
// maxWrite, a write stores at most that many bytes and says so, as a
// short write.

export class CrashError extends Error {
  name = "CrashError";
}

export const CRASH_MODES = ["lose", "keep", "torn"];

class MemoryFile {
  durable = new Uint8Array(0);
  pending = [];
  isOpen = false;

  get bytes() {
    return this.pending.reduce(apply, this.durable);
  }
}

/* The bytes after one pending operation: a truncation (zero-filled when it grows) or a write. */
function apply(bytes, op) {
  if (op.truncate !== undefined) {
    const out = new Uint8Array(op.truncate);
    out.set(bytes.subarray(0, op.truncate));
    return out;
  }
  const out = new Uint8Array(Math.max(bytes.length, op.at + op.data.length));
  out.set(bytes);
  out.set(op.data, op.at);
  return out;
}

export class MemoryStorage {
  dirs = new Map();
  steps = 0;
  crashAt = Infinity;
  /* The most bytes all files may hold. */
  quota = Infinity;
  /* A write to a file whose name this accepts fails. */
  failWrite = () => false;
  maxWrite = Infinity;

  async directory(name) {
    if (!this.dirs.has(name)) this.dirs.set(name, new Map());
    return new MemoryDir(this, this.dirs.get(name));
  }

  /* Removes directory `name` a file at a time, in the order they were made, each a step, as a recursive removal may stop part way. */
  async remove(name) {
    const files = this.dirs.get(name);
    if (files === undefined) return;
    for (const [fileName, file] of files) {
      this.step();
      if (file.isOpen) throw new DOMException(`${fileName} is open`, "NoModificationAllowedError");
      files.delete(fileName);
    }
    this.step();
    this.dirs.delete(name);
  }

  /* The bytes every file holds, as reads see them. */
  get used() {
    return [...this.dirs.values()].flatMap((files) => [...files.values()]).reduce((n, f) => n + f.bytes.length, 0);
  }

  /* Counts a mutating step; throws CrashError from crashAt on. */
  step() {
    if (++this.steps >= this.crashAt) throw new CrashError(`crashed at step ${this.crashAt}`);
  }

  /* The storage the next session finds after a crash (see the top of this file). */
  restart(mode, { keep } = {}) {
    const files = [...this.dirs.values()].flatMap((dir) => [...dir.values()]);
    const lastStep = Math.max(0, ...files.flatMap((f) => f.pending.filter((op) => op.data).map((op) => op.step)));
    for (const file of files) {
      const ops = (mode === "lose" ? [] : file.pending).map((op) =>
        mode === "torn" && op.step === lastStep ? { ...op, data: op.data.subarray(0, keep ?? op.data.length >> 1) } : op);
      file.durable = ops.reduce(apply, file.durable);
      file.pending = [];
      file.isOpen = false;
    }
    this.steps = 0;
    this.crashAt = Infinity;
  }

  /* The session ends without a crash: its handles close, and every write stays. */
  endSession() {
    for (const files of this.dirs.values()) for (const file of files.values()) file.isOpen = false;
  }

  /* A copy of the storage as it stands, with nothing open and no crash due. */
  clone() {
    const copy = new MemoryStorage();
    for (const [name, files] of this.dirs)
      copy.dirs.set(name, new Map([...files].map(([n, f]) => [n, Object.assign(new MemoryFile(), {
        durable: f.durable, pending: f.pending.slice(),
      })])));
    return copy;
  }

  /* Sets file `name` of directory `dir` to bytes, durable, as a test tampering with storage. */
  put(dir, name, bytes) {
    const file = this.dirs.get(dir).get(name) ?? new MemoryFile();
    file.durable = bytes.slice();
    file.pending = [];
    this.dirs.get(dir).set(name, file);
  }

  /* A copy of directory `name`'s files as reads see them. */
  snapshot(name) {
    return new Map([...(this.dirs.get(name) ?? new Map())].map(([n, f]) => [n, f.bytes]));
  }
}

class MemoryDir {
  constructor(storage, files) {
    this.storage = storage;
    this.files = files;
  }

  async *names() {
    yield* this.files.keys();
  }

  async open(name, create) {
    let file = this.files.get(name);
    if (file === undefined) {
      if (!create) throw new DOMException(`${name} is missing`, "NotFoundError");
      this.storage.step();
      file = new MemoryFile();
      this.files.set(name, file);
    }
    if (file.isOpen) throw new DOMException(`${name} is open elsewhere`, "NoModificationAllowedError");
    file.isOpen = true;
    return new MemoryHandle(this.storage, name, file);
  }

  async remove(name) {
    this.storage.step();
    if (this.files.get(name)?.isOpen) throw new DOMException(`${name} is open`, "NoModificationAllowedError");
    this.files.delete(name);
  }
}

class MemoryHandle {
  constructor(storage, name, file) {
    this.storage = storage;
    this.name = name;
    this.file = file;
  }

  check() {
    if (!this.file.isOpen) throw new DOMException("the handle is closed", "InvalidStateError");
  }

  read(buf, { at }) {
    this.check();
    const bytes = this.file.bytes;
    const n = Math.max(0, Math.min(buf.length, bytes.length - at));
    buf.set(bytes.subarray(at, at + n));
    return n;
  }

  write(buf, { at }) {
    this.check();
    this.storage.step();
    if (this.storage.failWrite(this.name)) throw new DOMException("the write failed", "InvalidStateError");
    const data = buf.slice(0, Math.min(buf.length, this.storage.maxWrite));
    const grows = Math.max(0, at + data.length - this.file.bytes.length);
    if (this.storage.used + grows > this.storage.quota) throw new DOMException("over quota", "QuotaExceededError");
    this.file.pending.push({ at, data, step: this.storage.steps });
    return data.length;
  }

  truncate(size) {
    this.check();
    this.storage.step();
    if (size > this.file.bytes.length && this.storage.used + size - this.file.bytes.length > this.storage.quota)
      throw new DOMException("over quota", "QuotaExceededError");
    this.file.pending.push({ truncate: size });
  }

  getSize() {
    this.check();
    return this.file.bytes.length;
  }

  flush() {
    this.check();
    this.storage.step();
    this.file.durable = this.file.bytes;
    this.file.pending = [];
  }

  close() {
    this.file.isOpen = false;
  }
}
