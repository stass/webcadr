// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page's static server on 127.0.0.1, part of the browser harness
// (harness.mjs) and also run by make serve-web: GET and HEAD of files
// under a root, with the single Range requests the lazy release pack
// needs (docs/chaosnet-peer.md 6.5), which Python's http.server does not
// serve. It is Node, not Ruby or shell, because the harness that starts
// it in-process is Node by necessity (Playwright).
//
//   node tests/browser/static-server.mjs ROOT PORT

import { createServer } from "node:http";
import { readFile, realpath, stat } from "node:fs/promises";
import { extname, join, normalize, resolve, sep } from "node:path";

const TYPES = {
  ".html": "text/html", ".css": "text/css", ".js": "text/javascript", ".wasm": "application/wasm", ".json": "application/json",
  ".txt": "text/plain", ".woff2": "font/woff2",
};

/*
 * A static server for root on 127.0.0.1 at an ephemeral port: GET and
 * HEAD of regular files whose real path (symbolic links resolved) lies
 * under root's real path, anything else 404, with an ETag, and a single Range
 * (bytes=A-B within the file) answered 206 as the lazy pack's fetch needs
 * (docs/chaosnet-peer.md 6.5). Resolves to its origin and close().
 */
export async function serve(root, port = 0) {
  const realRoot = await realpath(root);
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
      /* The name is confined lexically above; a link under the root could still lead out of it. */
      const real = await realpath(file);
      if (!real.startsWith(realRoot + sep) || !(await stat(real)).isFile()) {
        response.writeHead(404).end();
        return;
      }
      const whole = await readFile(real);
      const headers = { "content-type": TYPES[extname(file)] ?? "application/octet-stream", "cache-control": "no-store",
        etag: `"${whole.length}"` };
      const range = /^bytes=(\d+)-(\d+)$/.exec(request.headers.range ?? "");
      if (request.headers.range !== undefined &&
          (range === null || Number(range[1]) > Number(range[2]) || Number(range[2]) >= whole.length)) {
        response.writeHead(416, { "content-range": `bytes */${whole.length}` }).end();
        return;
      }
      const body = range === null ? whole : whole.subarray(Number(range[1]), Number(range[2]) + 1);
      response.writeHead(range === null ? 200 : 206, { ...headers, "content-length": body.length,
        ...(range === null ? {} : { "content-range": `bytes ${range[1]}-${range[2]}/${whole.length}` }) });
      response.end(request.method === "HEAD" ? undefined : body);
    } catch (error) {
      response.writeHead(error.code === "ENOENT" || error.code === "ENOTDIR" ? 404 : 500).end();
    }
  });
  await new Promise((done) => server.listen(port, "127.0.0.1", done));
  return {
    origin: `http://127.0.0.1:${server.address().port}`,
    close: () => new Promise((done) => server.close(done)),
  };
}


if (import.meta.main) {
  const [root, port] = process.argv.slice(2);
  if (root === undefined || !/^\d+$/.test(port ?? "")) {
    console.error("usage: node tests/browser/static-server.mjs ROOT PORT");
    process.exit(2);
  }
  const { origin } = await serve(resolve(root), Number(port));
  console.log(`serving ${resolve(root)} at ${origin}/`);
}
