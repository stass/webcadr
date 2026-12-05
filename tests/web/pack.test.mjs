// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The lazy pack's fetch (web/pack.ts; docs/chaosnet-peer.md 6.5, 11)
// against a server on 127.0.0.1 that serves Range requests over a
// synthetic file, and misbehaves as each test asks: a 200, a wrong
// Content-Range or validator, a short or long body, headers or a body
// that never come, a 5xx. Each is refused with its reason; the transient
// ones are retried, and a fetch that fails reaches the core as
// lm_pack_fetch_failed. The policy's deadline and delays are shortened.

import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { createServer } from "node:http";
import { after, before, test } from "node:test";
import { fetchRange, openPackIndex, PackFetchError, PackFetcher } from "../../web/pack.ts";

const FILE = new Uint8Array(4096).map((_, i) => (i * 7 + 3) & 0xff);
const INDEX = 100;
const PIN = { size: FILE.length, index: { size: INDEX, sha256: createHash("sha256").update(FILE.subarray(0, INDEX)).digest("hex") } };
const POLICY = { deadlineMs: 200, retryDelaysMs: [10, 20], inFlight: 4 };
const host = { fetch: (url, init) => fetch(url, init), now: () => performance.now() };

/* What the server does with the next requests: each request takes the first behaviour, or "ok" when none is left. */
let behaviours = [];
let requests = [];
let server;
let url;

/* Answers a request for bytes=a-b as behaviour says; "ok" is a correct 206 with an ETag. */
function answer(request, response, behaviour) {
  const [, a, b] = /^bytes=(\d+)-(\d+)$/.exec(request.headers.range ?? "") ?? [];
  const [start, end] = [Number(a), Number(b)];
  const body = Buffer.from(FILE.subarray(start, end + 1));
  const headers = { "content-range": `bytes ${start}-${end}/${FILE.length}`, etag: '"v1"' };
  switch (behaviour) {
    case "ok": return response.writeHead(206, headers).end(body);
    case "whole": return response.writeHead(200, { etag: '"v1"' }).end(Buffer.from(FILE));
    case "range": return response.writeHead(206, { ...headers, "content-range": `bytes ${start}-${end + 1}/${FILE.length}` }).end(body);
    case "total": return response.writeHead(206, { ...headers, "content-range": `bytes ${start}-${end}/${FILE.length + 1}` }).end(body);
    case "etag": return response.writeHead(206, { ...headers, etag: '"v2"' }).end(body);
    case "no-etag": return response.writeHead(206, { "content-range": headers["content-range"] }).end(body);
    case "short": return response.writeHead(206, headers).end(body.subarray(1));
    case "long": {
      /* Chunked, so the client sees the extra byte as body, not as a framing error. */
      response.writeHead(206, headers);
      response.write(body);
      return response.end(Buffer.from([0]));
    }
    case "500": return response.writeHead(503).end();
    case "404": return response.writeHead(404).end();
    case "stall-headers": return undefined;
    case "stall-body": {
      response.writeHead(206, headers);
      return response.write(body.subarray(0, 1));
    }
    default: throw new Error(`no behaviour ${behaviour}`);
  }
}

before(async () => {
  server = createServer((request, response) => {
    requests.push(request.headers.range);
    answer(request, response, behaviours.shift() ?? "ok");
  });
  await new Promise((done) => server.listen(0, "127.0.0.1", done));
  url = `http://127.0.0.1:${server.address().port}/pack`;
});
after(() => {
  server.closeAllConnections();
  return new Promise((done) => server.close(done));
});

/* Runs fetch with the server doing each of list, in order; returns the requests it saw. */
async function serving(list, fetch) {
  behaviours = [...list];
  requests = [];
  const result = await fetch();
  return { result, requests };
}

const refused = (pattern) => (error) => error instanceof PackFetchError && pattern.test(error.message);

test("the index is fetched with one Range request, checked against the pin, and its ETag kept", async () => {
  const { result, requests } = await serving([], () => openPackIndex(host, url, PIN, POLICY));
  assert.deepEqual(requests, ["bytes=0-99"]);
  assert.deepEqual(result.index, FILE.subarray(0, INDEX));
  assert.deepEqual(result.validator, { header: "etag", value: '"v1"' });
});

test("an index whose SHA-256 is not the pin's is refused", async () => {
  await assert.rejects(openPackIndex(host, url, { ...PIN, index: { ...PIN.index, sha256: "0".repeat(64) } }, POLICY),
    refused(/the pack's index has SHA-256 [0-9a-f]{64}, not the manifest's 0{64}/));
});

test("a range is the exact bytes asked for", async () => {
  const { result } = await serving([], () => fetchRange(host, url, { offset: 1000, length: 300 }, FILE.length, null, POLICY));
  assert.deepEqual(result.bytes, FILE.subarray(1000, 1300));
});

for (const [behaviour, pattern] of [
  ["whole", /the server does not serve ranges/],
  ["range", /Content-Range "bytes 1000-1300\/4096", not bytes 1000-1299\/4096/],
  ["total", /Content-Range "bytes 1000-1299\/4097", not bytes 1000-1299\/4096/],
  ["etag", /the pack changed on the server: its etag is "\\"v2\\"", not "\\"v1\\""/],
  ["short", /the response holds 299 bytes, not 300/],
  ["long", /the response is longer than the 300 bytes asked for/],
  ["404", /status 404, not 206/],
]) {
  test(`a response with ${behaviour} is refused at once, not retried`, async () => {
    const validator = { header: "etag", value: '"v1"' };
    const { requests } = await serving([behaviour], () => assert.rejects(
      fetchRange(host, url, { offset: 1000, length: 300 }, FILE.length, validator, POLICY), refused(pattern)));
    assert.equal(requests.length, 1);
  });
}

test("a response without the validator is accepted: only one both carry is compared", async () => {
  const { result } = await serving(["no-etag"], () =>
    fetchRange(host, url, { offset: 0, length: 10 }, FILE.length, { header: "etag", value: '"v1"' }, POLICY));
  assert.deepEqual(result.bytes, FILE.subarray(0, 10));
});

test("a 5xx is retried after each delay and then succeeds", async () => {
  const { result, requests } = await serving(["500", "500"], () =>
    fetchRange(host, url, { offset: 0, length: 10 }, FILE.length, null, POLICY));
  assert.deepEqual(result.bytes, FILE.subarray(0, 10));
  assert.equal(requests.length, 3);
});

test("a status past 599 is refused without a retry: only 500 to 599 are transient", async () => {
  /* Response's constructor refuses a status past 599, so the host answers with the fields checkResponse reads. */
  let calls = 0;
  const odd = { fetch: async () => { calls++; return { status: 600, headers: new Headers() }; }, now: host.now };
  await assert.rejects(fetchRange(odd, url, { offset: 0, length: 10 }, FILE.length, null, POLICY),
    refused(/^status 600, not 206$/));
  assert.equal(calls, 1);
});

for (const [behaviour, what] of [["stall-headers", "headers never come"], ["stall-body", "body never completes"]]) {
  test(`a request whose ${what} is aborted at the deadline, retried twice and fails`, async () => {
    const start = performance.now();
    const { requests } = await serving([behaviour, behaviour, behaviour], () => assert.rejects(
      fetchRange(host, url, { offset: 0, length: 10 }, FILE.length, null, POLICY),
      refused(/no complete answer within 200 ms, after 3 attempts/)));
    assert.equal(requests.length, 3);
    assert.ok(performance.now() - start >= 3 * 200 + 10 + 20);
  });
}

test("a stalled index request ends in a refusal, so the page attaches no peer", async () => {
  await serving(["stall-headers", "stall-headers", "stall-headers"], () =>
    assert.rejects(openPackIndex(host, url, PIN, POLICY), refused(/after 3 attempts/)));
});

test("a range outside the file is refused without a request", async () => {
  const { requests } = await serving([], () => assert.rejects(
    fetchRange(host, url, { offset: 4000, length: 100 }, FILE.length, null, POLICY), refused(/not within the pack's 4096/)));
  assert.deepEqual(requests, []);
});

/*
 * A scripted core: lm_pack_next_fetch hands out the fetches given, its
 * words at address 16 and the stage at 64; lm_pack_fetched and
 * lm_pack_fetch_failed record their calls and what was staged.
 */
function scriptedCore(fetches) {
  const memory = new WebAssembly.Memory({ initial: 1 });
  const calls = [];
  return {
    calls,
    memory,
    lm_pack_next_fetch() {
      const f = fetches.shift();
      if (f === undefined) return 0;
      new Uint32Array(memory.buffer, 16, 5).set([f.first, f.last, f.offset, f.length, 64 + f.offset]);
      return 16;
    },
    lm_pack_fetched(first) {
      calls.push(["fetched", first]);
      return 0;
    },
    lm_pack_fetch_failed(first) {
      calls.push(["failed", first]);
      return 1;
    },
  };
}

/* Waits until the fetcher has no request in flight. */
const settled = (core, n) => new Promise((done) => {
  const poll = () => (core.calls.length >= n ? done() : setTimeout(poll, 5));
  poll();
});

test("the fetcher stages each range at its address and reports it; a failure reaches the core as fetch_failed", async () => {
  const core = scriptedCore([{ first: 3, last: 5, offset: 200, length: 300 }, { first: 9, last: 9, offset: 600, length: 50 }]);
  const lines = [];
  behaviours = ["ok", "404"];
  const fetcher = new PackFetcher(core, host, url, FILE.length, null, (t) => lines.push(t), POLICY);
  fetcher.pump();
  await settled(core, 2);
  assert.deepEqual(core.calls.toSorted(), [["failed", 9], ["fetched", 3]]);
  assert.deepEqual(new Uint8Array(core.memory.buffer, 264, 300), FILE.subarray(200, 500));
  assert.deepEqual({ ...fetcher.stats, slowestMs: 0 }, { requests: 1, bytes: 300, slowestMs: 0, failedRequests: 1, failedEntries: 0 });
  assert.ok(lines.some((t) => /^release pack: entries 3-5, 300 bytes in \d+ ms$/.test(t)), lines.join("; "));
  assert.ok(lines.some((t) => /^release pack: entry 9 not fetched: status 404, not 206$/.test(t)), lines.join("; "));
});

test("the fetcher keeps at most the policy's requests in flight", async () => {
  const fetches = Array.from({ length: 6 }, (_, i) => ({ first: i, last: i, offset: i * 10, length: 10 }));
  const core = scriptedCore(fetches);
  behaviours = Array(6).fill("ok");
  const fetcher = new PackFetcher(core, host, url, FILE.length, null, () => {}, POLICY);
  fetcher.pump();
  assert.equal(fetches.length, 2, "four handed out, two still wanted");
  await settled(core, 4);
  fetcher.pump();
  await settled(core, 6);
  assert.equal(fetches.length, 0);
});
