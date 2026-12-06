// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Help panel (web/index.html #help): the tour (web/tour.ts) drawn into
// the panel's body as elements and text only, never as markup. Each typed
// form is shown as code with a Type it button, which hands the form's
// characters to onType (web/main.ts types them through Page.typeText);
// keys are shown as keycaps. The buttons start disabled: the page enables
// them while the machine runs (PageView.typeButtons).

import { KEYS, KEYS_INTRO, KEYS_NOTES, type Part, TOUR, type Typed, typedText } from "./tour.ts";

/* Fills body with the tour; returns its Type it buttons. */
export function renderHelp(document: Document, body: HTMLElement, onType: (text: string) => void): HTMLButtonElement[] {
  const buttons: HTMLButtonElement[] = [];
  const element = <K extends keyof HTMLElementTagNameMap>(tag: K, text = "", className = "") => {
    const made = document.createElement(tag);
    made.textContent = text;
    if (className !== "") made.className = className;
    return made;
  };

  const typedForm = (typed: Typed) => {
    const button = element("button", "Type it");
    button.type = "button";
    button.disabled = true;
    button.title = `Types ${typed.type}${typed.enter === true ? " and RETURN" : ""} into the machine`;
    button.onclick = () => onType(typedText(typed));
    buttons.push(button);
    const form = element("span", "", "typed");
    form.append(element("code", typed.type), button);
    return form;
  };
  const paragraph = (parts: Part[], className = "") => {
    const p = element("p", "", className);
    p.append(...parts.map((part) =>
      typeof part === "string" ? part : "key" in part ? element("kbd", part.key) : typedForm(part)));
    return p;
  };

  body.replaceChildren();
  body.append(element("p", "Things to try, the show-offs first. Type it types a form into the machine " +
    "for you (it works while the machine runs); or type it yourself."));
  let number = 1;
  for (const section of TOUR) {
    const list = element("ol");
    list.start = number;
    for (const item of section.items) {
      const entry = element("li");
      entry.append(element("strong", item.title), paragraph(item.steps), paragraph(item.see, "see"));
      list.append(entry);
      number++;
    }
    body.append(element("h3", section.title), list);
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
