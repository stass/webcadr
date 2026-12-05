// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The release pack fetched on demand (docs/chaosnet-peer.md 6.5). The
// worker fetches the pack's index with one Range request and checks it
// against the manifest's SHA-256 (openPackIndex); the core checks it again
// with the shared reader and opens a lazy store (lm_peer_attach). Between
// slices PackFetcher.pump takes each fetch the core wants
// (lm_pack_next_fetch) and fetches its byte range with one Range request;
// the core verifies every entry of it against the index's digests before
// the guest sees a byte (lm_pack_fetched), or fails the fetch
// (lm_pack_fetch_failed), so the read waiting on it fails and a later read
// fetches it again.
//
// Every response is untrusted. An attempt must answer 206 with exactly
// the range asked for, the manifest's total and, when both it and the
// index's response carry one, the index's validator (ETag, else
// Last-Modified); its body is read as a stream into a buffer of the
// length asked for and the request is aborted at the first byte past it.
// An attempt that has not received its last byte by the deadline is
// aborted. A network error, the deadline or a 5xx status is retried after
// each of the policy's delays; every other refusal fails at once. A 200
// means the server ignores Range and fails the request with that reason.
// Plain ECMAScript over fetch, AbortController, timers and WebCrypto, so
// Node runs it unchanged by stripping its types.

/* What a fetch may take (docs/chaosnet-peer.md 6.5, 10; the deadline is provisional, section 12). */
export type FetchPolicy = { deadlineMs: number; retryDelaysMs: readonly number[]; inFlight: number };

export const FETCH_POLICY: FetchPolicy = Object.freeze({
  deadlineMs: 30_000,
  retryDelaysMs: Object.freeze([1_000, 2_000]),
  inFlight: 4,
});

/* A request the page refuses or could not complete, with the reason as text. */
export class PackFetchError extends Error {}

/* A failure the next attempt may not repeat: a network error, the deadline, a 5xx. */
class Transient extends Error {}

/* The platform services a fetch uses; tests give a server on 127.0.0.1 and short delays. */
export interface FetchHost {
  fetch(url: string, init: RequestInit): Promise<Response>;
  now(): number;
}

/* The validator the index's response carried, which every later response must keep. */
export type Validator = { header: "etag" | "last-modified"; value: string } | null;

/* A byte range of the pack file: length (at least 1) bytes from offset. */
export type ByteRange = { offset: number; length: number };

function validatorOf(response: Response): Validator {
  const etag = response.headers.get("etag");
  if (etag !== null) return { header: "etag", value: etag };
  const modified = response.headers.get("last-modified");
  return modified === null ? null : { header: "last-modified", value: modified };
}

/* Throws unless response is the 206 of exactly range out of total, keeping validator when it has one. */
function checkResponse(response: Response, range: ByteRange, total: number, validator: Validator): void {
  const last = range.offset + range.length - 1;
  if (response.status === 200) throw new PackFetchError("the server does not serve ranges: it answered a Range request with the whole file (200)");
  if (response.status >= 500 && response.status <= 599) throw new Transient(`status ${response.status}`);
  if (response.status !== 206) throw new PackFetchError(`status ${response.status}, not 206`);
  const range206 = response.headers.get("content-range");
  if (range206 !== `bytes ${range.offset}-${last}/${total}`)
    throw new PackFetchError(`Content-Range ${JSON.stringify(range206)}, not bytes ${range.offset}-${last}/${total}`);
  const carried = validator === null ? null : response.headers.get(validator.header);
  if (validator !== null && carried !== null && carried !== validator.value)
    throw new PackFetchError(`the pack changed on the server: its ${validator.header} is ${JSON.stringify(carried)}, not ${JSON.stringify(validator.value)}`);
}

/* The body's bytes, exactly length of them; aborts at the first byte past length. */
async function readExactly(response: Response, length: number, controller: AbortController,
  deadline: () => string): Promise<Uint8Array> {
  const reader = response.body?.getReader();
  if (reader === undefined) throw new PackFetchError("the response has no body");
  const bytes = new Uint8Array(length);
  let got = 0;
  for (;;) {
    let chunk: ReadableStreamReadResult<Uint8Array>;
    try {
      chunk = await reader.read();
    } catch (error) {
      throw new Transient(controller.signal.aborted ? deadline() : `the body failed: ${String(error)}`);
    }
    if (chunk.done) break;
    if (chunk.value.length > length - got) {
      controller.abort();
      throw new PackFetchError(`the response is longer than the ${length} bytes asked for`);
    }
    bytes.set(chunk.value, got);
    got += chunk.value.length;
  }
  if (got !== length) throw new PackFetchError(`the response holds ${got} bytes, not ${length}`);
  return bytes;
}

/* One attempt at range, aborted at the policy's deadline from its start to the body's last byte. */
async function attempt(host: FetchHost, url: string, range: ByteRange, total: number, validator: Validator,
  deadlineMs: number): Promise<{ bytes: Uint8Array; response: Response }> {
  const controller = new AbortController();
  const deadline = () => `no complete answer within ${deadlineMs} ms`;
  const timer = setTimeout(() => controller.abort(), deadlineMs);
  try {
    let response: Response;
    try {
      response = await host.fetch(url, { headers: { range: `bytes=${range.offset}-${range.offset + range.length - 1}` },
        signal: controller.signal });
    } catch (error) {
      throw new Transient(controller.signal.aborted ? deadline() : `the request failed: ${String(error)}`);
    }
    try {
      checkResponse(response, range, total, validator);
    } catch (error) {
      controller.abort();
      throw error;
    }
    return { bytes: await readExactly(response, range.length, controller, deadline), response };
  } finally {
    clearTimeout(timer);
  }
}

/*
 * range of the file at url, whose size is total, with the policy's
 * retries: the bytes and the response's validator. Throws PackFetchError
 * with the reason, and how many attempts were made when it was transient.
 */
export async function fetchRange(host: FetchHost, url: string, range: ByteRange, total: number,
  validator: Validator, policy: FetchPolicy = FETCH_POLICY): Promise<{ bytes: Uint8Array; validator: Validator }> {
  if (!(Number.isSafeInteger(range.offset) && range.offset >= 0 && Number.isSafeInteger(range.length) &&
      range.length >= 1 && range.offset + range.length <= total))
    throw new PackFetchError(`bytes ${range.offset}+${range.length} are not within the pack's ${total}`);
  for (let tried = 0; ; tried++) {
    try {
      const { bytes, response } = await attempt(host, url, range, total, validator, policy.deadlineMs);
      return { bytes, validator: validatorOf(response) };
    } catch (error) {
      if (!(error instanceof Transient)) throw error;
      if (tried >= policy.retryDelaysMs.length)
        throw new PackFetchError(`${error.message}, after ${tried + 1} attempts`);
      await new Promise((done) => setTimeout(done, policy.retryDelaysMs[tried]));
    }
  }
}

async function sha256Hex(bytes: Uint8Array<ArrayBuffer>): Promise<string> {
  const digest = new Uint8Array(await crypto.subtle.digest("SHA-256", bytes));
  return [...digest].map((b) => b.toString(16).padStart(2, "0")).join("");
}

/* The manifest's view of the pack: its whole size and its index's length and SHA-256. */
export type PackPin = { size: number; index: { size: number; sha256: string } };

/*
 * The pack's index, bytes 0 to index.size - 1 of the file at url, checked
 * against pin's SHA-256, and the validator its response carried. Throws
 * PackFetchError with the reason.
 */
export async function openPackIndex(host: FetchHost, url: string, pin: PackPin,
  policy: FetchPolicy = FETCH_POLICY): Promise<{ index: Uint8Array<ArrayBuffer>; validator: Validator }> {
  const { bytes, validator } = await fetchRange(host, url, { offset: 0, length: pin.index.size }, pin.size, null, policy);
  const index = new Uint8Array(bytes);
  const digest = await sha256Hex(index);
  if (digest !== pin.index.sha256)
    throw new PackFetchError(`the pack's index has SHA-256 ${digest}, not the manifest's ${pin.index.sha256}`);
  return { index, validator };
}

/* The core's lazy-store exports (src/host/wasm.c). */
export interface PackCore {
  memory: WebAssembly.Memory;
  lm_pack_next_fetch(): number;
  lm_pack_fetched(first: number): number;
  lm_pack_fetch_failed(first: number): number;
}

/* One fetch the core handed out: its entries, its byte range and where its bytes are staged. */
type Fetch = { first: number; last: number; offset: number; length: number; stage: number };

/* What the session's fetches came to, which the page reports (docs/chaosnet-peer.md 12). */
export type PackStats = { requests: number; bytes: number; slowestMs: number; failedRequests: number; failedEntries: number };

/*
 * Serves the core's fetches over HTTP: pump(), between slices, starts a
 * request for each fetch the core wants while fewer than the policy's
 * requests are in flight; each request ends, between slices too, by
 * staging the bytes and calling lm_pack_fetched, or with
 * lm_pack_fetch_failed. report gets a line for each request.
 */
export class PackFetcher {
  readonly stats: PackStats = { requests: 0, bytes: 0, slowestMs: 0, failedRequests: 0, failedEntries: 0 };
  private inFlight = 0;

  private readonly core: PackCore;
  private readonly host: FetchHost;
  private readonly url: string;
  private readonly total: number;
  private readonly validator: Validator;
  private readonly report: (text: string) => void;
  private readonly policy: FetchPolicy;
  
  constructor(core: PackCore, host: FetchHost, url: string, total: number, validator: Validator,
    report: (text: string) => void, policy: FetchPolicy = FETCH_POLICY) {
    this.core = core;
    this.host = host;
    this.url = url;
    this.total = total;
    this.validator = validator;
    this.report = report;
    this.policy = policy;
  }

  pump(): void {
    while (this.inFlight < this.policy.inFlight) {
      const at = this.core.lm_pack_next_fetch() >>> 0;
      if (at === 0) return;
      const [first, last, offset, length, stage] = new Uint32Array(this.core.memory.buffer, at, 5);
      this.inFlight++;
      void this.serve({ first, last, offset, length, stage });
    }
  }

  private async serve(f: Fetch): Promise<void> {
    const start = this.host.now();
    const entries = f.first === f.last ? `entry ${f.first}` : `entries ${f.first}-${f.last}`;
    try {
      const { bytes } = await fetchRange(this.host, this.url, f, this.total, this.validator, this.policy);
      /* The memory may have grown since the fetch was handed out: a fresh view each time. */
      new Uint8Array(this.core.memory.buffer, f.stage, f.length).set(bytes);
      const failed = this.core.lm_pack_fetched(f.first);
      const ms = Math.round(this.host.now() - start);
      this.stats.requests++;
      this.stats.bytes += f.length;
      this.stats.slowestMs = Math.max(this.stats.slowestMs, ms);
      this.stats.failedEntries += Math.max(failed, 0);
      this.report(`release pack: ${entries}, ${f.length} bytes in ${ms} ms` +
        (failed > 0 ? `; ${failed} failed verification` : failed < 0 ? "; the core refused the fetch" : ""));
    } catch (error) {
      this.core.lm_pack_fetch_failed(f.first);
      this.stats.failedRequests++;
      this.report(`release pack: ${entries} not fetched: ${error instanceof Error ? error.message : String(error)}`);
    } finally {
      this.inFlight--;
    }
  }
}
