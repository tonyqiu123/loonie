// The playground: connects the editor, the compiler and the stage explorer.

import { Editor } from "./editor.js";
import { noteOf, renderPasses, renderPipeline, renderVersion } from "./render.js";
import { pack, unpack } from "./text.js";

const find = (selector) => document.querySelector(selector);
const examples = JSON.parse(find("#examples").textContent);

const page = {
  pipeline: find("#pipeline"),
  passes: find("#passes"),
  note: find("#pass-note"),
  changes: find("#show-changes"),
  stage: find("#stage"),
  peek: find("#peek"),
  time: find("#compile-time"),
  output: find("#output"),
  runState: find("#run-state"),
  run: find("#run"),
  share: find("#share"),
  linkBox: find("#link-box"),
  link: find("#link-box input"),
  example: find("#example"),
};

const state = {
  stages: [], // of the last program that compiled that far
  stage: "bytecode",
  versions: {}, // stage id to the version on show; the last one by default
};

// --- The compiler, in two workers: one follows the typing, one runs programs ---

function startWorker() {
  return new Worker(new URL("./worker.js", import.meta.url), { type: "module" });
}

let explainer = startWorker();
let explainId = 0;

function explain(source) {
  const id = ++explainId;
  explainer.onmessage = ({ data }) => {
    if (data.id === explainId) show(data.result, data.milliseconds);
  };
  explainer.onerror = (event) => {
    event.preventDefault();
    page.time.textContent = `The compiler stopped: ${event.message}`;
    explainer.terminate();
    explainer = startWorker();
  };
  explainer.postMessage({ type: "explain", id, source });
}

function show(result, milliseconds) {
  editor.showDiagnostics(result.diagnostics);
  const errors = result.diagnostics.length;
  // After an error, the stages it stopped keep their last content and are dimmed.
  const old = new Map(state.stages.map((stage) => [stage.id, stage]));
  state.stages = result.stages.map((stage) =>
    stage.versions.length || !errors || !old.has(stage.id) ? stage : { ...old.get(stage.id), stale: true });
  if (errors) {
    page.time.textContent = errorSummary(result.diagnostics);
  } else if (result.refused) {
    page.time.textContent = `No SSA form and no assembly: ${result.refused}. The program runs in the virtual machine.`;
  } else {
    page.time.textContent = `All stages took ${milliseconds.toFixed(1)} ms`;
  }
  page.time.classList.toggle("bad", errors > 0);
  drawStage();
}

function errorSummary(diagnostics) {
  const { at, code, message, help } = diagnostics[0];
  const more = diagnostics.length > 1 ? ` (and ${diagnostics.length - 1} more)` : "";
  return `Line ${at[0]}, ${code}: ${message}${help ? `. Help: ${help}` : ""}${more}`;
}

// --- The explorer ---

// The stage the reader picked, or the last one before it that the program reached.
function currentStage() {
  const picked = state.stages.findIndex((stage) => stage.id === state.stage);
  return state.stages.slice(0, picked + 1).findLast((stage) => stage.versions.length);
}

function currentVersion(stage) {
  return Math.min(state.versions[stage.id] ?? Infinity, stage.versions.length - 1);
}

function drawStage() {
  const stage = currentStage();
  if (!stage) {
    page.pipeline.innerHTML = renderPipeline(state.stages, null);
    page.passes.innerHTML = page.note.textContent = page.stage.innerHTML = "";
    return;
  }
  const version = currentVersion(stage);
  page.pipeline.innerHTML = renderPipeline(state.stages, stage.id);
  page.passes.innerHTML = renderPasses(stage, version);
  const pass = page.passes.querySelector("[aria-pressed=true]");
  if (pass) page.passes.scrollLeft = pass.offsetLeft - page.passes.clientWidth / 2; // on phones
  page.note.textContent = noteOf(stage, version);
  page.changes.closest("label").hidden = version === 0 || stage.alternatives;
  page.stage.innerHTML = renderVersion(stage, version, page.changes.checked);
  page.stage.setAttribute("aria-labelledby", `tab-${stage.id}`);
  page.stage.classList.toggle("stale", Boolean(stage.stale));
  lineOnShow = null;
  highlightLine(editor.caretLine(), "caret");
}

page.pipeline.addEventListener("click", (event) => {
  const tab = event.target.closest("[data-stage]:not(:disabled)");
  if (tab) selectStage(tab.dataset.stage);
});

page.pipeline.addEventListener("keydown", (event) => {
  const step = { ArrowRight: 1, ArrowLeft: -1 }[event.key];
  if (!step) return;
  const index = state.stages.indexOf(currentStage()) + step;
  if (!state.stages[index]?.versions.length) return;
  selectStage(state.stages[index].id);
  page.pipeline.querySelector("[aria-selected=true]").focus();
});

function selectStage(id) {
  state.stage = id;
  drawStage();
  page.stage.scrollTo(0, 0);
}

page.passes.addEventListener("click", (event) => {
  const button = event.target.closest("[data-version]");
  if (!button) return;
  state.versions[currentStage().id] = Number(button.dataset.version);
  drawStage();
  page.passes.querySelector("[aria-pressed=true]").focus({ preventScroll: true });
  const change = page.stage.querySelector(".row.new, .row.gone");
  if (change) scrollIntoBox(change, page.stage);
});

page.changes.addEventListener("change", drawStage);

// --- Links between a source line and everything made from it ---

let lineOnShow = null;

function highlightLine(line, reason) {
  if (line === null) line = editor.caretLine();
  if (line === lineOnShow) return;
  lineOnShow = line;
  for (const row of page.stage.querySelectorAll(".row.on")) row.classList.remove("on");
  const rows = page.stage.querySelectorAll(`.row[data-line="${line}"]`);
  for (const row of rows) row.classList.add("on");
  for (const number of editor.gutter.querySelectorAll(".on")) number.classList.remove("on");
  editor.gutter.children[line - 1]?.classList.add("on");
  // Following the mouse would make the listing jump around.
  if (reason === "caret" && rows.length && document.activeElement === editor.input) {
    scrollIntoBox(rows[0], page.stage);
  }
}

// Like scrollIntoView, but it never moves the page itself.
function scrollIntoBox(element, box) {
  const top = element.getBoundingClientRect().top - box.getBoundingClientRect().top;
  if (top < 0 || top > box.clientHeight - 60) box.scrollTop += top - box.clientHeight / 4;
}

// Marks every place where an SSA value or a label appears: the one under the mouse, or
// else the one that the row under the mouse defines.
function markName(target) {
  for (const mark of page.stage.querySelectorAll(".named")) mark.classList.remove("named");
  const name = target?.closest("[data-name]") ?? target?.closest(".row")?.querySelector(".result [data-name], .block-name [data-name]");
  if (!name) return;
  for (const mark of name.closest(".function").querySelectorAll(`[data-name="${name.dataset.name}"]`)) {
    mark.classList.add("named");
  }
}

function pointAt(target, scroll) {
  markName(target);
  const row = target?.closest("[data-at]");
  if (!row) {
    editor.point(null);
    page.peek.textContent = "Point at a row or tap it to see the source it comes from.";
    return;
  }
  const at = row.dataset.at.split(",").map(Number);
  editor.point(at, scroll);
  highlightLine(at[0], "hover");
  const source = editor.text.split("\n")[at[0] - 1]?.trim() ?? "";
  const use = row.dataset.use ? `, ${row.dataset.use}` : "";
  page.peek.textContent = `Line ${at[0]}${use}: ${source}`;
}

page.stage.addEventListener("pointermove", (event) => {
  if (event.pointerType === "mouse") pointAt(event.target, false);
});
page.stage.addEventListener("pointerleave", (event) => {
  if (event.pointerType === "mouse") pointAt(null);
});
page.stage.addEventListener("click", (event) => pointAt(event.target, false));

// --- Running ---

const kMaxOutput = 200_000; // characters; more would slow the page down
let runner = null;

function finishRun(message, bad = false) {
  page.run.textContent = "Run";
  page.runState.textContent = message;
  page.runState.classList.toggle("bad", bad);
}

function stop(message) {
  runner?.terminate();
  runner = null;
  finishRun(message, true);
}

function run() {
  if (page.run.textContent === "Stop") {
    stop("Stopped");
    return;
  }
  page.run.textContent = "Stop";
  page.runState.textContent = "Running";
  page.runState.classList.remove("bad");
  page.output.textContent = "";
  runner ??= startWorker();
  const decoder = new TextDecoder();
  let written = 0;
  runner.onmessage = ({ data }) => {
    if (data.type === "output") {
      const text = decoder.decode(data.bytes, { stream: true });
      written += text.length;
      page.output.append(text);
      if (written > kMaxOutput) stop("Stopped after 200,000 characters of output");
      return;
    }
    const { error, collections, peakBytes } = data.result;
    if (error) page.output.append(Object.assign(document.createElement("span"), { className: "bad", textContent: error }));
    const memory = `${(peakBytes / 1024).toFixed(peakBytes < 10240 ? 1 : 0)} KB at most, ${collections} garbage collection${collections === 1 ? "" : "s"}`;
    finishRun(error ? "Ended with an error" : `Finished in ${data.milliseconds.toFixed(1)} ms, ${memory}`, Boolean(error));
  };
  runner.onerror = (event) => {
    event.preventDefault();
    stop(`The virtual machine stopped: ${event.message}`);
  };
  runner.postMessage({ type: "run", source: editor.text });
}

page.run.addEventListener("click", run);

// --- Examples and links ---

let typing = 0;
const editor = new Editor(find("#editor"), {
  onRun: run,
  onLine: highlightLine,
  onChange(source) {
    clearTimeout(typing);
    typing = setTimeout(() => explain(source), 120);
    page.example.value = "";
  },
});

function open(source) {
  editor.text = source;
  state.stages = [];
  explain(source);
}

page.example.addEventListener("change", () => {
  const example = examples.find((e) => e.id === page.example.value);
  if (!example) return;
  if (example.stage) state.stage = example.stage;
  open(example.source);
  history.replaceState(null, "", `#${example.id}`);
  run();
});

page.share.addEventListener("click", async () => {
  const example = examples.find((e) => e.source === editor.text);
  history.replaceState(null, "", example ? `#${example.id}` : `#code=${await pack(editor.text)}`);
  try {
    await navigator.clipboard.writeText(location.href);
    page.linkBox.hidden = true;
    page.share.textContent = "Link copied";
    setTimeout(() => (page.share.textContent = "Copy link"), 1500);
  } catch {
    // The browser refused, or has no clipboard to offer. The reader can still copy it.
    page.linkBox.hidden = false;
    page.link.value = location.href;
    page.link.select();
  }
});

page.link.addEventListener("keydown", (event) => {
  if (event.key === "Escape") page.linkBox.hidden = true;
});

async function openFromLink() {
  const link = location.hash.slice(1);
  if (link.startsWith("code=")) {
    page.example.value = "";
    return unpack(link.slice(5)).catch(() => examples[0].source);
  }
  const example = examples.find((e) => e.id === link) ?? examples[0];
  page.example.value = example.id;
  return example.source;
}

open(await openFromLink());
pointAt(null);
run();
