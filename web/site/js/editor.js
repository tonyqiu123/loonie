// A small code editor: a transparent textarea over a colored copy of its text.
// Both have the same size and font, and only the box around them scrolls, so they
// cannot drift apart.

import { escapeHtml, highlight } from "./highlight.js";
import { cutAt } from "./text.js";

export function renderCode(source, diagnostics = []) {
  const messages = new Map(diagnostics.map((d) => [d.at[0], d.message]));
  return highlight(source)
    .split("\n")
    .map((html, i) => {
      const message = messages.get(i + 1);
      return message ? `${html}<span class="inline-error">${escapeHtml(message)}</span>` : html;
    })
    .join("\n");
}

export function renderGutter(source, diagnostics = []) {
  const bad = new Set(diagnostics.map((d) => d.at[0]));
  return source
    .split("\n")
    .map((_, i) => `<span data-line="${i + 1}"${bad.has(i + 1) ? ' class="bad"' : ""}>${i + 1}</span>`)
    .join("");
}

// A copy of the line in invisible ink with a colored part. Placing a box at a number of
// columns would be simpler, but not every font has characters of exactly one width.
export function renderMark(source, at, kind) {
  const { before, inside } = cutAt(source.split("\n")[at[0] - 1] ?? "", at);
  return `<span style="--line:${at[0] - 1}">${escapeHtml(before)}<i class="${kind}">${escapeHtml(inside)}</i></span>`;
}

export class Editor {
  constructor(root, { onChange, onLine, onRun }) {
    this.box = root;
    this.input = root.querySelector("textarea");
    this.code = root.querySelector("pre");
    this.gutter = root.querySelector(".gutter");
    this.errors = root.querySelector(".marks.errors");
    this.pointer = root.querySelector(".marks.pointer");
    this.diagnostics = [];

    this.input.addEventListener("input", () => {
      // The old errors may point anywhere now.
      this.diagnostics = [];
      this.draw();
      onChange(this.text);
    });
    this.input.addEventListener("keydown", (event) => this.key(event, onRun));
    document.addEventListener("selectionchange", () => {
      if (document.activeElement === this.input) onLine(this.caretLine(), "caret");
    });
    this.input.addEventListener("pointermove", (event) => {
      if (event.pointerType === "mouse") onLine(this.lineAt(event.clientY), "hover");
    });
    this.input.addEventListener("pointerleave", () => onLine(null, "hover"));
  }

  get text() {
    return this.input.value;
  }

  set text(text) {
    this.input.value = text;
    this.diagnostics = [];
    this.draw();
    this.box.scrollTo(0, 0);
  }

  draw() {
    this.code.innerHTML = renderCode(this.text, this.diagnostics) + "\n";
    this.gutter.innerHTML = renderGutter(this.text, this.diagnostics);
    this.errors.innerHTML = this.diagnostics
      .map((d) => renderMark(this.text, d.at, "error"))
      .join("");
  }

  showDiagnostics(diagnostics) {
    this.diagnostics = diagnostics;
    this.draw();
  }

  // Marks the part of the text a row of the explorer comes from.
  point(at, scroll = false) {
    this.pointer.innerHTML = at ? renderMark(this.text, at, "source") : "";
    if (at && scroll) this.pointer.firstChild.scrollIntoView({ block: "nearest", inline: "nearest" });
  }

  lineOf(offset) {
    return this.text.slice(0, offset).split("\n").length;
  }

  caretLine() {
    return this.lineOf(this.input.selectionStart);
  }

  lineAt(clientY) {
    const box = this.input.getBoundingClientRect();
    const height = parseFloat(getComputedStyle(this.input).lineHeight);
    const line = Math.floor((clientY - box.top) / height) + 1;
    return line >= 1 && line <= this.text.split("\n").length ? line : null;
  }

  key(event, onRun) {
    if (event.key === "Enter" && (event.metaKey || event.ctrlKey)) {
      event.preventDefault();
      onRun();
    } else if (event.key === "Escape") {
      // Tab indents here, so there has to be a way out for the keyboard.
      this.leaving = true;
      return;
    } else if (event.key === "Tab" && !event.shiftKey && !this.leaving) {
      event.preventDefault();
      insert("  ");
    } else if (event.key === "Enter") {
      event.preventDefault();
      const before = this.text.slice(0, this.input.selectionStart);
      const line = before.slice(before.lastIndexOf("\n") + 1);
      const indent = line.match(/^ */)[0] + (/[{([]\s*$/.test(line) ? "  " : "");
      insert("\n" + indent);
    } else if (event.key === "}" && /^ +$/.test(this.lineBeforeCaret())) {
      document.execCommand("delete");
      if (this.lineBeforeCaret()) document.execCommand("delete");
      insert("}");
      event.preventDefault();
    }
    this.leaving = false;
  }

  lineBeforeCaret() {
    const before = this.text.slice(0, this.input.selectionStart);
    return before.slice(before.lastIndexOf("\n") + 1);
  }
}

// Deprecated, but the only way to change a textarea that keeps undo working.
function insert(text) {
  document.execCommand("insertText", false, text);
}
