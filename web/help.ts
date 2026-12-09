// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Help and Demos panels (web/index.html #help, #demos), drawn into
// their bodies as elements and text only, never as markup. Help holds the
// tour (web/tour.ts): each typed form is shown as code with a Type it
// button, which hands the form's characters to onType (web/main.ts types
// them through Page.typeText); keys are shown as keycaps. Demos holds the
// show-offs (web/demos.ts), each with a Run button that hands its demo to
// onRun. Every button starts disabled: the page enables them while the
// machine runs (PageView.typeButtons). Each panel holds one block per
// world, marked data-world with the world's name and drawn from that
// world's tour or demos; the page shows the running world's block
// (web/main.ts showWorld).

import { type Demo, demosFor } from "./demos.ts";
import { KEYS, KEYS_INTRO, KEYS_NOTES, type Part, tourFor, type Typed, typedText } from "./tour.ts";

/* The makers both panels share; buttons collects every button made, for the page to enable while the machine runs. */
function writer(document: Document, onType: (text: string) => void, buttons: HTMLButtonElement[]) {
  const element = <K extends keyof HTMLElementTagNameMap>(tag: K, text = "", className = "") => {
    const made = document.createElement(tag);
    made.textContent = text;
    if (className !== "") made.className = className;
    return made;
  };
  /* A form shown as code beside its button, which starts disabled. */
  const formButton = (form: string, label: string, title: string, onclick: () => void) => {
    const button = element("button", label);
    button.type = "button";
    button.disabled = true;
    button.title = title;
    button.onclick = onclick;
    buttons.push(button);
    const shown = element("span", "", "typed");
    shown.append(element("code", form), button);
    return shown;
  };
  const typedForm = (typed: Typed) => formButton(typed.type, "Type it",
    `Types ${typed.type}${typed.enter === true ? " and RETURN" : ""} into the machine`, () => onType(typedText(typed)));
  /* Parts as nodes: words as text, a key as a keycap, a typed form with its Type it button. */
  const nodes = (parts: readonly Part[]) =>
    parts.map((part) => typeof part === "string" ? part : "key" in part ? element("kbd", part.key) : typedForm(part));
  const paragraph = (parts: readonly Part[], className = "") => {
    const p = element("p", "", className);
    p.append(...nodes(parts));
    return p;
  };
  /* A block for the world, marked with its name, hidden until the page shows it. */
  const worldBlock = (world: string) => {
    const block = element("div");
    block.dataset.world = world;
    block.hidden = true;
    return block;
  };
  return { element, formButton, nodes, paragraph, worldBlock };
}

/* Fills body with each world's tour; returns their Type it buttons. */
export function renderHelp(document: Document, body: HTMLElement, worlds: readonly string[],
  onType: (text: string) => void): HTMLButtonElement[] {
  const buttons: HTMLButtonElement[] = [];
  const { element, paragraph, worldBlock } = writer(document, onType, buttons);

  body.replaceChildren(element("p", "Things to try, the show-offs first (Demos runs them with one button). Type it " +
    "types a form into the machine for you (it works while the machine runs); or type it yourself."));
  for (const world of worlds) {
    const block = worldBlock(world);
    let number = 1;
    for (const section of tourFor(world)) {
      const list = element("ol");
      list.start = number;
      for (const item of section.items) {
        const entry = element("li");
        entry.append(element("strong", item.title), paragraph(item.steps), paragraph(item.see, "see"));
        list.append(entry);
        number++;
      }
      block.append(element("h3", section.title), list);
    }
    body.append(block);
  }

  body.append(element("h3", "Keys"), element("p", KEYS_INTRO));
  const table = element("table", "", "keys");
  for (const row of KEYS) {
    const line = element("tr");
    const keycap = element("td");
    keycap.append(element("kbd", row.keycap));
    const pc = element("td");
    if (row.pc !== "") pc.append(element("kbd", row.pc));
    line.append(element("th", row.key), keycap, pc, element("td", row.does));
    table.append(line);
  }
  body.append(table, ...KEYS_NOTES.map((note) => element("p", note)));
  return buttons;
}

/*
 * Fills body with each world's demos; returns their buttons. Each demo shows its
 * form with a Run button, which hands the demo to onRun, then what follows
 * it (a key, or a setup form with a Type it button for onType, as in
 * Help), what you see and how to stop it, where the doc records one.
 * The optional demos, which only some builds have (web/doom.ts), follow
 * their worlds' others, each hidden and marked data-optional, for the page
 * to show once it finds the build has the demo.
 */
export function renderDemos(document: Document, body: HTMLElement, worlds: readonly string[],
  onRun: (demo: Demo) => void, onType: (text: string) => void, optional: readonly Demo[] = []): HTMLButtonElement[] {
  const buttons: HTMLButtonElement[] = [];
  const { element, formButton, nodes, paragraph, worldBlock } = writer(document, onType, buttons);

  body.replaceChildren(element("p", "Run types a demo into the Lisp Listener and shows you the screen (it works " +
    "while the machine runs). It types into the window that has the keyboard, so stop the last demo first. " +
    "Help lists the same demos with the rest of the tour."));
  for (const world of worlds) {
    const list = element("ul", "", "demos");
    const entry = (demo: Demo) => {
      const made = element("li");
      const steps = element("p");
      steps.append(formButton(demo.form, "Run", `Types ${demo.form} into the machine`, () => onRun(demo)),
        ...demo.then === undefined ? [] : nodes([...demo.then, "."]));
      made.append(element("strong", demo.title), steps, paragraph([demo.shows], "see"),
        ...demo.stop === undefined ? [] : [paragraph(demo.stop)]);
      return made;
    };
    list.append(...demosFor(world).map(entry));
    for (const demo of optional.filter((demo) => demo.worlds?.includes(world) ?? true)) {
      const made = entry(demo);
      made.hidden = true;
      made.dataset.optional = demo.title;
      list.append(made);
    }
    const block = worldBlock(world);
    block.append(list);
    body.append(block);
  }
  return buttons;
}
