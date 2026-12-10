// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page's side of the Chaosnet peer's files (docs/chaosnet-peer.md
// 6.3, 6.4, 10).
//
// Uploads: the page takes the files the user drops or picks one at a
// time, in the order given. Before reading a file it checks its name, its
// File.size against the entry size, and the upload store's count and
// total with this file added, so no file past the limits is ever read;
// a refusal is a notice naming the file and the reason. A file that
// passes is read, checked to have given exactly File.size bytes and sent
// to the worker, which adds it to the core's upload store (lm_upload),
// checking it again; the page counts it once the worker says it is in.
//
// Downloads: each file the guest completes under /download/ is a
// question, asked one at a time in order: "Save NAME (SIZE) from the
// guest?", the name shown as text only. Save has the worker send the
// file's bytes, which the page saves under the name it asked about;
// Discard, or closing the question, drops them; Refuse drops them, has
// the worker's sink refuse every later download and discards, unasked,
// the downloads still waiting for their question.

import { type DownloadAnswer, type FileMessage, NAME_MAX, UPLOAD_SIZE_MAX } from "./protocol.ts";

export const UPLOAD_FILES_MAX = 256;
export const UPLOAD_TOTAL_MAX = 64 * 1024 * 1024;

/* A file the user handed over, as the page sees it before reading it. */
export type UserFile = Pick<File, "name" | "size" | "arrayBuffer">;

/* What the page needs: the worker, its notices, the user's answer to a question and the browser's save. */
export interface TransferHost {
  post(message: FileMessage, transfer?: Transferable[]): void;
  notice(text: string): void;
  /* Asks the user about a finished download; closing the question answers discard. */
  ask(question: string): Promise<DownloadAnswer>;
  save(parts: Uint8Array<ArrayBuffer>[], name: string): void;
}

/*
 * Why name breaks the upload name rules of docs/chaosnet-peer.md 6.1 and
 * 6.3, or null: one component of 1 to NAME_MAX characters 041-176 (so no
 * space, no character outside ASCII and no '/') not starting with '.'.
 */
export function nameProblem(name: string): string | null {
  if (name.length === 0 || name.length > NAME_MAX) return `the name is not 1 to ${NAME_MAX} characters`;
  if ([...name].some((c) => c.charCodeAt(0) < 0o41 || c.charCodeAt(0) > 0o176 || c === "/"))
    return "the name holds a space, a '/' or a character outside printable ASCII";
  if (name.startsWith(".")) return "the name starts with '.'";
  return null;
}

/* The peer's comparison of names: ASCII case ignored (the name rules leave no other letters). */
const folded = (name: string) => name.toLowerCase();

/* The question the page asks about a finished download. */
export const downloadQuestion = (name: string, size: number) =>
  `Save ${name} (${size.toLocaleString("en-US")} bytes) from the guest?`;

export class Transfers {
  /* The upload store as the worker reported it: its names, folded, and its bytes. */
  private readonly uploaded = new Set<string>();
  private uploadedBytes = 0;
  /* The uploads in order: each waits for the one before it to be answered. */
  private uploads: Promise<unknown> = Promise.resolve();
  private uploadAnswer: ((refused: string | null) => void) | null = null;
  /* The downloads that await the question, in order; the one being asked; those whose bytes are wanted. */
  private readonly questions: { id: number; name: string; size: number }[] = [];
  private asking = false;
  /* The user answered Refuse: every later question is discarded unasked, as the worker's sink refuses later files. */
  private refusing = false;
  private readonly saving = new Map<number, { name: string; size: number }>();

  private readonly host: TransferHost;

  constructor(host: TransferHost) {
    this.host = host;
  }

  /*
   * Takes the user's files, each after the ones before it; resolves once
   * every one is answered, with whether each, in order, is in the upload
   * store. One whose machine ended first never resolves.
   */
  upload(files: Iterable<UserFile>): Promise<boolean[]> {
    const taken = [...files].map((file) => (this.uploads = this.uploads.then(() => this.uploadOne(file))
      .catch((error) => {
        this.host.notice(`upload ${file.name} refused: ${String(error)}`);
        return false;
      })));
    return Promise.all(taken);
  }

  /* Whether the upload store holds a file of that name, ignoring case. */
  has(name: string): boolean {
    return this.uploaded.has(folded(name));
  }

  /* Why the page refuses file before reading it, or null. */
  refusal(file: Pick<File, "name" | "size">): string | null {
    const problem = nameProblem(file.name);
    if (problem !== null) return problem;
    if (this.uploaded.has(folded(file.name))) return "a file of that name, ignoring case, is uploaded already";
    if (file.size > UPLOAD_SIZE_MAX) return `the file is over ${UPLOAD_SIZE_MAX / (1024 * 1024)} MiB`;
    if (this.uploaded.size >= UPLOAD_FILES_MAX) return `${UPLOAD_FILES_MAX} files are uploaded already`;
    if (file.size > UPLOAD_TOTAL_MAX - this.uploadedBytes)
      return `the uploads would pass ${UPLOAD_TOTAL_MAX / (1024 * 1024)} MiB in all`;
    return null;
  }

  /*
   * Why the page refuses files as one batch, before reading any, or null:
   * each as refusal says, no two of one name, and all of them within the
   * store's count and total. A batch taken whole cannot leave some of its
   * files in the store and others refused for want of room.
   */
  batchRefusal(files: readonly Pick<File, "name" | "size">[]): string | null {
    for (const file of files) {
      const problem = this.refusal(file);
      if (problem !== null) return `${file.name}: ${problem}`;
    }
    if (new Set(files.map((file) => folded(file.name))).size !== files.length) return "two files have one name, ignoring case";
    if (this.uploaded.size + files.length > UPLOAD_FILES_MAX) return `the uploads would pass ${UPLOAD_FILES_MAX} files`;
    if (files.reduce((sum, file) => sum + file.size, 0) > UPLOAD_TOTAL_MAX - this.uploadedBytes)
      return `the uploads would pass ${UPLOAD_TOTAL_MAX / (1024 * 1024)} MiB in all`;
    return null;
  }

  /* The worker's answer to the upload in flight. */
  uploadAnswered(refused: string | null): void {
    const answer = this.uploadAnswer;
    this.uploadAnswer = null;
    if (answer === null) return this.host.notice("upload answer refused: no upload is in flight");
    answer(refused);
  }

  /* The guest completed a download: ask about it after those before it. */
  downloadFinished(id: number, name: string, size: number): void {
    const problem = nameProblem(name);
    if (problem !== null || !Number.isSafeInteger(size) || size < 0) {
      this.host.notice(`download ${id} refused: ${problem ?? "its size is not a count"}`);
      /* Answered, so the worker's sink frees its place. */
      return this.host.post({ type: "download-answer", id, answer: "discard" });
    }
    this.questions.push({ id, name, size });
    void this.askNext();
  }

  /* The bytes of a download the user chose to save: saved under the name asked about when they are its size. */
  downloadBytes(id: number, parts: unknown): void {
    const asked = this.saving.get(id);
    this.saving.delete(id);
    if (asked === undefined) return this.host.notice(`download ${id} refused: the user was not asked to save it`);
    if (!Array.isArray(parts) || !parts.every((part) => part instanceof Uint8Array && part.buffer instanceof ArrayBuffer) ||
      parts.reduce((sum, part: Uint8Array) => sum + part.length, 0) !== asked.size)
      return this.host.notice(`download ${asked.name} not saved: its bytes are not the ${asked.size} asked about`);
    try {
      this.host.save(parts as Uint8Array<ArrayBuffer>[], asked.name);
    } catch (error) {
      /* Not a page failure: the machine runs on, and the user may answer the next download. */
      return this.host.notice(`download ${asked.name} not saved: the browser did not take it (${String(error)})`);
    }
    this.host.notice(`download ${asked.name}, ${asked.size.toLocaleString("en-US")} bytes, handed to the browser's save`);
  }

  /* Uploads file; answers whether it is in the upload store. */
  private async uploadOne(file: UserFile): Promise<boolean> {
    const refused = (why: string) => {
      this.host.notice(`upload ${file.name} refused: ${why}`);
      return false;
    };
    const problem = this.refusal(file);
    if (problem !== null) return refused(problem);
    let bytes: ArrayBuffer;
    try {
      bytes = await file.arrayBuffer();
    } catch (error) {
      return refused(`the browser did not read it (${String(error)})`);
    }
    if (bytes.byteLength !== file.size) return refused(`reading it gave ${bytes.byteLength} bytes, not ${file.size}`);
    const answered = new Promise<string | null>((resolve) => (this.uploadAnswer = resolve));
    this.host.post({ type: "upload", name: file.name, bytes }, [bytes]);
    const answer = await answered;
    if (answer !== null) return refused(answer);
    this.uploaded.add(folded(file.name));
    this.uploadedBytes += file.size;
    this.host.notice(`upload ${file.name}, ${file.size.toLocaleString("en-US")} bytes, is /upload/${file.name} on the file server`);
    return true;
  }

  private async askNext(): Promise<void> {
    if (this.asking) return;
    this.asking = true;
    try {
      for (let next = this.questions.shift(); next !== undefined; next = this.questions.shift()) {
        /* After Refuse, a download already waiting is discarded unasked; a question the page cannot ask is answered discard. */
        const question = downloadQuestion(next.name, next.size);
        const answer: DownloadAnswer = this.refusing ? "discard" :
          await Promise.resolve().then(() => this.host.ask(question)).catch((): DownloadAnswer => "discard");
        if (answer === "refuse") this.refusing = true;
        if (answer === "save") this.saving.set(next.id, next);
        this.host.post({ type: "download-answer", id: next.id, answer });
      }
    } finally {
      this.asking = false;
    }
  }
}
