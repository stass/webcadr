// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The machine's dedicated worker (design.md 10.3): it alone instantiates
// and runs the core, with memory shared with no one. It takes the page's
// messages through web/protocol.ts, runs the loop of web/machine.ts, and
// yields between slices through a MessageChannel, which background tabs do
// not throttle as they do timers. It holds no DOM or canvas code.

import { createInteractive } from "./core.ts";
import { DEFAULT_OPTIONS, RunLoop, type RunHost } from "./machine.ts";
import { checkPageMessage, type StartMessage, type WorkerMessage } from "./protocol.ts";

const scope = self as unknown as DedicatedWorkerGlobalScope;

function post(message: WorkerMessage, transfer: Transferable[] = []): void {
  scope.postMessage(message, transfer);
}

/* Yields to the event loop and runs the callbacks in order: a message to ourselves through a channel. */
const channel = new MessageChannel();
const yielded: Array<() => void> = [];
channel.port1.onmessage = () => yielded.shift()?.();

const host: RunHost = {
  now: () => performance.now(),
  schedule: (delayMs, fn) => {
    if (delayMs > 0) {
      setTimeout(fn, delayMs);
      return;
    }
    yielded.push(fn);
    channel.port2.postMessage(null);
  },
  status: (status) => post({ type: "status", status }),
  frame: (frame) => post(frame, [frame.rows.buffer, frame.words.buffer]),
  notice: (text) => post({ type: "notice", text }),
  stop: (report) => post({ type: "stop", report }),
};

/* The core beside this worker, which the page never handles; its digest is not verified. */
const MODULE_URL = new URL("lm-core.wasm", import.meta.url);

async function fetchModule(): Promise<Uint8Array<ArrayBuffer>> {
  const response = await fetch(MODULE_URL, { mode: "same-origin" });
  if (!response.ok) throw new Error(`lm-core.wasm: ${response.status} ${response.statusText}`);
  return new Uint8Array(await response.arrayBuffer());
}

let loop: RunLoop | undefined;
/* A start is accepted and not yet failed: the worker holds one machine. */
let startAccepted = false;

async function start(message: StartMessage): Promise<void> {
  startAccepted = true;
  try {
    const core = await createInteractive(await fetchModule(), new Uint8Array(message.prom), new Uint8Array(message.disk));
    loop = new RunLoop(core, host, { ...DEFAULT_OPTIONS, stepLimit: BigInt(message.stepLimit) });
    post({ type: "started" });
    loop.start();
  } catch (error) {
    startAccepted = loop !== undefined;
    post({ type: "stop", report: { kind: "error", message: `the machine did not start: ${String(error)}`, steps: 0n } });
  }
}

scope.onmessage = (event: MessageEvent) => {
  const checked = checkPageMessage(event.data);
  if (!checked.ok) {
    post({ type: "notice", text: `message refused: ${checked.reason}` });
    return;
  }
  const message = checked.message;
  if (message.type === "start") {
    if (startAccepted) post({ type: "notice", text: "message refused: the worker holds one machine" });
    else void start(message);
  } else if (loop === undefined) {
    post({ type: "notice", text: `message refused: no machine runs yet for the ${message.type} message` });
  } else if (message.type === "shown") {
    loop.shown(message.serial);
  } else {
    loop.input(message);
  }
};

scope.onmessageerror = () => post({ type: "notice", text: "message refused: it could not be deserialised" });
