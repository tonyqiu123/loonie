// Draws the stages as HTML text. Nothing here touches the page, so the site build
// and the tests can run it in Node. The data comes from tools/explain.h.

import { diff } from "./diff.js";
import { escapeHtml } from "./highlight.js";

const kRowHeight = 22;
const kLaneWidth = 11;

const position = (at) => (at ? ` data-at="${at.join(",")}"` : "");

const stateOf = { same: "", new: " new", gone: " gone" };

export function countOf(stage, version = stage.versions.length - 1) {
  return stage.versions[version].count;
}

// "87 to 64 nodes", or "112 tokens" when no pass changes the number. Small screens hide
// the unit. The versions of some stages are to choose from: "arm64, x86-64".
function summary(stage) {
  if (stage.alternatives) return stage.versions.map((version) => version.title).join(", ");
  const first = countOf(stage, 0);
  const last = countOf(stage);
  return `${first === last ? last : `${first} to ${last}`}<span class="unit"> ${stage.unit}</span>`;
}

// The map of stages. After the tree it forks: one line leads to the bytecode of the
// virtual machine, the other to native code. The style sheet draws the lines.
export function renderPipeline(stages, current) {
  return stages
    .map(
      (stage) => `<button type="button" role="tab" id="tab-${stage.id}" data-stage="${stage.id}"
        aria-controls="stage" aria-selected="${stage.id === current}"
        tabindex="${stage.id === current ? 0 : -1}"${stage.stale ? " class=stale" : ""}${stage.versions.length ? "" : " disabled"}>
        <strong>${stage.title}</strong>
        <small>${stage.versions.length ? summary(stage) : "not reached"}</small></button>`,
    )
    .join("");
}

// The passes of one stage. Only shown when there is more than one version.
export function renderPasses(stage, current) {
  if (stage.versions.length < 2) return "";
  return stage.versions
    .map((version, index) => {
      const badge = stage.alternatives ? ` <small>${version.count} ${stage.unit}</small>` : changeOf(stage, index);
      return `<button type="button" data-version="${index}" aria-pressed="${index === current}">${
        escapeHtml(version.title)
      }${badge}</button>`;
    })
    .join("");
}

// How much bigger or smaller a pass made the program.
function changeOf(stage, index) {
  if (index === 0) return "";
  const change = stage.versions[index].count - stage.versions[index - 1].count;
  return ` <small>${change > 0 ? "+" : ""}${change || "same size"}</small>`;
}

// What the pass did, in words. Some programs give it nothing to do.
export function noteOf(stage, index) {
  const { note, ...version } = stage.versions[index];
  if (index === 0 || stage.alternatives) return note;
  const { tree, functions } = stage.versions[index - 1];
  const same = JSON.stringify(tree ?? functions) === JSON.stringify(version.tree ?? version.functions);
  return same ? `${note} In this program there is nothing to do.` : note;
}

export function renderVersion(stage, index, showChanges) {
  const version = stage.versions[index];
  const previous = showChanges && index > 0 && !stage.alternatives ? stage.versions[index - 1] : null;
  if (version.tokens) return renderTokens(version.tokens);
  if (version.tree) return renderTree(version.tree, previous?.tree);
  return version.functions
    .map((fn, i) => renderFunction(fn, previous?.functions[i]))
    .join("") + idlePasses(stage, index);
}

// Below the last version, so that nobody looks for the missing passes.
function idlePasses(stage, index) {
  if (!stage.idle?.length || index < stage.versions.length - 1) return "";
  const names = [...new Set(stage.idle)].join(", ");
  return `<p class="idle">Runs that changed nothing in this program are not shown: ${escapeHtml(names)}.</p>`;
}

// --- Tokens: one block per token, on the line where it stands in the source ---

function renderTokens(tokens) {
  const lines = new Map();
  for (const token of tokens) {
    const line = token.at[0];
    if (!lines.has(line)) lines.set(line, []);
    lines.get(line).push(token);
  }
  const rows = [...lines].map(([line, items]) => {
    const blocks = items.map((token) => {
      const text = token.kind === "end" ? "end of file" : escapeHtml(token.text);
      return `<span class="token ${token.kind}"${position(token.at)} title="${token.kind}">${text}</span>`;
    });
    return `<div class="row tokens" data-line="${line}"><span class="ln">${line}</span><span>${blocks.join("")}</span></div>`;
  });
  return `<div class="listing">${rows.join("")}</div>`;
}

// --- Tree: one row per node ---

const treeKey = (row) => `${row.depth} ${row.text} ${row.type} ${row.at}`;

function renderTree(tree, previous) {
  const rows = previous ? diff(previous, tree, treeKey) : tree.map((row) => ({ row, state: "same" }));
  let line = 0;
  const html = rows.map(({ row, state }) => {
    const [name, ...rest] = row.text.split(" ");
    const number = row.at[0] === line ? "" : row.at[0];
    line = row.at[0];
    return `<div class="row${stateOf[state]}" data-line="${row.at[0]}"${position(row.at)}><span class="ln">${number}</span>` +
      `<span class="node" style="--depth:${row.depth}"><b>${name}</b> ${escapeHtml(rest.join(" "))}` +
      `${row.type ? `<span class="type"> ${escapeHtml(row.type)}</span>` : ""}</span></div>`;
  });
  return `<div class="listing">${html.join("")}</div>`;
}

// --- Functions: one row per instruction, with a chart of the registers ---

// Jump targets move when instructions disappear. That is not a change.
const instructionKey = (row) =>
  `${row.block ?? ""} ${row.result ?? ""} ${row.text} ${(row.operands ?? "").replace(/-> \d+/, "->")} ${row.note ?? ""}`;

// SSA values, and the names of blocks and labels. The page marks all the places where
// the one under the mouse appears.
const kName = /%\d+|\bb\d+\b|\.?\bL[a-z]+_\d+_\d+/g;

function renderNames(text) {
  let html = "";
  let end = 0;
  for (const match of text.matchAll(kName)) {
    html += `${escapeHtml(text.slice(end, match.index))}<i data-name="${match[0]}">${match[0]}</i>`;
    end = match.index + match[0].length;
  }
  return html + escapeHtml(text.slice(end));
}

function renderBlock(row, state) {
  const note = row.note ? ` <span class="note">${renderNames(row.note)}</span>` : "";
  return `<div class="row block${stateOf[state]}"><span class="ln"></span><span class="block-name">${renderNames(row.block)}${note}</span></div>`;
}

function renderFunction(fn, previous) {
  const rows = previous
    ? diff(previous.rows, fn.rows, instructionKey)
    : fn.rows.map((row) => ({ row, state: "same" }));
  const references = new Set(fn.references);
  const ssa = fn.rows.some((row) => row.result);
  // The lanes of the row before, to know which lines continue.
  let live = new Set();
  let line = 0;
  const html = rows.map(({ row, state }) => {
    if (row.block) return renderBlock(row, state);
    let chart = "";
    if (fn.registers) {
      // A removed instruction has no part in the new code. The lines pass it by.
      const shown = state === "gone" ? { live: [...live] } : row;
      chart = renderLanes(fn, shown, live, references);
      live = new Set(shown.live);
    }
    const number = row.at && row.at[0] !== line ? row.at[0] : "";
    if (row.at) line = row.at[0];
    const operands = row.operands ? ` <span class="operands">${renderNames(row.operands)}</span>` : "";
    const result = ssa ? `<span class="result">${renderNames(row.result ?? "")}</span>` : "";
    const note = row.note ? ` <span class="note">${escapeHtml(row.note)}</span>` : "";
    return `<div class="row${stateOf[state]}"${row.at ? ` data-line="${row.at[0]}"` : ""}${position(row.at)}` +
      `${registersOf(row)}><span class="ln">${number}</span>` +
      `${row.label ? `<span class="pc">${row.label}</span>` : ""}${chart}` +
      `<span class="instr">${result}<span class="op">${escapeHtml(row.text)}</span>${operands}${note}</span></div>`;
  });
  // Two digits are as wide as a lane, so every second one stays empty.
  const names = Array.from({ length: fn.registers ?? 0 }, (_, i) =>
    i < 10 || i % 2 === 0 ? `<text x="${(i + 0.5) * kLaneWidth}" y="15">${i}</text>` : "");
  const head = fn.registers
    ? `<div class="row lanes-head"><span class="ln"></span><span class="pc"></span>${lanes(fn.registers, names.join(""))}<span class="instr">registers</span></div>`
    : "";
  const title = `${escapeHtml(fn.name)}<small>${escapeHtml(fn.note ?? "")}</small>`;
  const listing = `<div class="listing${ssa ? " ssa" : ""}">${head}${html.join("")}</div>`;
  // Nobody wrote these functions here, so they stay folded until somebody asks.
  if (fn.imported) {
    return `<details class="function"><summary>${title} <small>from the standard library</small></summary>${listing}</details>`;
  }
  return `<section class="function"><h3>${title}</h3>${listing}</section>`;
}

function registersOf(row) {
  const list = (label, registers) => (registers?.length ? `${label} ${registers.map((r) => `r${r}`).join(", ")}` : "");
  const text = [list("reads", row.reads), list("writes", row.writes)].filter(Boolean).join(", ");
  return text ? ` data-use="${text}"` : "";
}

const lanes = (count, marks) =>
  `<svg class="lanes" width="${count * kLaneWidth}" height="${kRowHeight}" aria-hidden="true">${marks}</svg>`;

// A line runs through a register while its value is still needed. A square is a
// write, a ring is a read.
function renderLanes(fn, row, liveBefore, references) {
  const reads = new Set(row.reads);
  const writes = new Set(row.writes);
  const live = new Set(row.live);
  const middle = kRowHeight / 2;
  let marks = "";
  for (let reg = 0; reg < fn.registers; ++reg) {
    const x = (reg + 0.5) * kLaneWidth;
    const kind = references.has(reg) ? "ref" : "val";
    const above = (liveBefore.has(reg) || reads.has(reg)) && !(writes.has(reg) && !reads.has(reg));
    const below = live.has(reg);
    if (above || below) {
      const from = above ? 0 : middle;
      const to = below ? kRowHeight : middle;
      marks += `<path class="${kind}" d="M${x} ${from}V${to}"/>`;
    }
    if (reads.has(reg)) marks += `<circle class="${kind}" cx="${x}" cy="${middle}" r="3.2"/>`;
    if (writes.has(reg)) {
      const size = reads.has(reg) ? 4 : 7;
      marks += `<rect class="${kind}" x="${x - size / 2}" y="${middle - size / 2}" width="${size}" height="${size}"/>`;
    }
  }
  return lanes(fn.registers, marks);
}
