// Puts the website together.
//
//   node web/build.mjs --out DIR (--wasm DIR | --native LOONIE) [--snapshot light|dark]
//
// The page is filled in here with the first example, so it shows real content before
// any script runs. With --wasm the compiler comes from the Emscripten build in DIR and
// is copied into the site. With --native the installed compiler fills in the page and
// nothing can run in it; that is for looking at the design without Emscripten.
//
// --snapshot also writes snapshot.html: the same page in one file without scripts,
// for tools that turn HTML into a picture. --page picks another page, such as
// benchmarks.html; --example, --stage, --version and --point pick what the playground shows.
// preview.html is the picture for links to the site, see its template.

import { spawnSync } from "node:child_process";
import { cpSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";
import { parseArgs } from "node:util";

import { renderCode, renderGutter, renderMark } from "./site/js/editor.js";
import { escapeHtml } from "./site/js/highlight.js";
import { noteOf, renderPasses, renderPipeline, renderVersion } from "./site/js/render.js";
import { fill, renderLayout, renderPages, template } from "./pages.mjs";

const web = dirname(fileURLToPath(import.meta.url));
const root = dirname(web);
const kFileName = "playground.loonie"; // the same as in worker.js

export function loadExamples() {
  return JSON.parse(readFileSync(join(web, "examples.json"), "utf8")).map(({ file, ...example }) => ({
    ...example,
    file,
    source: readFileSync(join(root, file), "utf8"),
  }));
}

// Both compilers answer the same two questions: explain(source) gives the stages, and
// run(source) gives what a terminal would show.
export async function wasmCompiler(directory) {
  const { default: createLoonie } = await import(pathToFileURL(join(resolve(directory), "loonie.js")));
  let chunks = [];
  const module = await createLoonie({ stdin: () => null, onOutput: (bytes) => chunks.push(bytes) });
  return {
    explain: (source, name) => JSON.parse(module.ccall("loonie_explain", "string", ["string", "string"], [name, source])),
    run(source, name, maxHeapMegabytes = 256) {
      chunks = [];
      const result = JSON.parse(module.ccall("loonie_run", "string", ["string", "string", "number"], [name, source, maxHeapMegabytes]));
      return { ...result, output: Buffer.concat(chunks).toString() + (result.error ?? "") };
    },
  };
}

export function nativeCompiler(command) {
  const folder = mkdtempSync(join(tmpdir(), "loonie-"));
  process.on("exit", () => rmSync(folder, { recursive: true }));
  const call = (args, source, name) => {
    writeFileSync(join(folder, name), source);
    return spawnSync(resolve(command), [...args, join(folder, name)], { encoding: "utf8", maxBuffer: 1 << 28 });
  };
  return {
    explain: (source, name) => JSON.parse(call(["explain"], source, name).stdout),
    run(source, name) {
      const { stdout, stderr, status } = call([], source, name);
      return { output: stdout + stderr, exitCode: status };
    },
  };
}

// The parts of the page that the scripts would draw, for one example.
export function renderPage(compiler, example, { stage: stageId = "bytecode", version, point } = {}) {
  const { stages, diagnostics } = compiler.explain(example.source, kFileName);
  const picked = stages.findIndex((s) => s.id === stageId);
  const stage = stages.slice(0, picked + 1).findLast((s) => s.versions.length);
  const index = version ?? stage.versions.length - 1;
  return {
    source: escapeHtml(example.source),
    code: renderCode(example.source, diagnostics),
    gutter: renderGutter(example.source, diagnostics),
    marks: point ? renderMark(example.source, point, "source") : "",
    errors: diagnostics.map((d) => renderMark(example.source, d.at, "error")).join(""),
    pipeline: renderPipeline(stages, stage.id),
    passes: renderPasses(stage, index),
    note: escapeHtml(noteOf(stage, index)),
    changes: index === 0 || stage.alternatives ? " hidden" : "",
    stage: renderVersion(stage, index, true),
    output: escapeHtml(compiler.run(example.source, kFileName).output),
    time: "Loading the compiler",
    run: "",
  };
}

function snapshot(html, scheme) {
  const file = (name) => readFileSync(join(web, "site", name));
  const css = file("style.css").toString().replace(/url\((fonts\/[\w-]+\.woff2)\)/g, (_, font) =>
    `url(data:font/woff2;base64,${file(font).toString("base64")})`);
  // A picture has no reader whose settings could choose the colors.
  const colors = scheme === "dark" ? css.replace("prefers-color-scheme: dark", "min-width: 0")
    : css.replace("prefers-color-scheme: dark", "max-width: 0").replace("light dark", "light");
  const pictures = (match, name) =>
    `src="data:image/svg+xml;base64,${readFileSync(join(root, "docs/pictures", name)).toString("base64")}"`;
  const coin = `data:image/svg+xml;base64,${file("coin.svg").toString("base64")}`;
  return html
    .replace(/<link rel="(preload|icon)"[^>]*>\n/g, "")
    .replace(/<link rel="stylesheet"[^>]*>/, () => `<style>${colors}</style>`)
    .replace(/<script[\s\S]*?<\/script>/g, "")
    .replace(/src="pictures\/([\w-]+\.svg)"/g, pictures)
    .replace(/(\.\.\/)?coin\.svg/g, coin);
}

async function main() {
  const { values: options } = parseArgs({
    options: {
      out: { type: "string" },
      wasm: { type: "string" },
      native: { type: "string" },
      snapshot: { type: "string" }, // light or dark
      page: { type: "string" },
      example: { type: "string" },
      stage: { type: "string" },
      version: { type: "string" },
      point: { type: "string" },
    },
  });
  const compiler = options.wasm ? await wasmCompiler(options.wasm) : nativeCompiler(options.native);
  const examples = loadExamples();
  const example = examples.find((e) => e.id === (options.example ?? examples[0].id));
  const page = renderPage(compiler, example, {
    stage: options.stage,
    version: options.version && Number(options.version),
    point: options.point?.split(",").map(Number),
  });

  const out = resolve(options.out);
  mkdirSync(out, { recursive: true });
  cpSync(join(web, "site"), out, { recursive: true });
  cpSync(join(root, "docs/pictures"), join(out, "pictures"), { recursive: true });
  const playground = renderLayout({
    path: "index.html",
    title: "Loonie: a programming language you can look inside",
    description: "A statically typed language with its own compiler, written in C++20 without libraries. Type a program and see what every stage makes of it.",
    main: fill(template("playground"), {
      ...page,
      options: examples.map((e) =>
        `<option value="${e.id}"${e === example ? " selected" : ""}>${escapeHtml(e.title)}</option>`).join(""),
    }),
    // "<" could end the script element early.
    scripts: `<script type="application/json" id="examples">${JSON.stringify(examples.map(({ file, ...e }) => e)).replace(/</g, "\\u003c")}</script>
<script type="module" src="js/app.js"></script>
`,
  });
  const pages = [{ path: "index.html", html: playground }, ...await renderPages()];
  for (const { path, html } of pages) {
    mkdirSync(dirname(join(out, path)), { recursive: true });
    writeFileSync(join(out, path), html);
  }
  if (options.snapshot) {
    const { html } = options.page === "preview.html" ? { html: template("preview") }
      : pages.find(({ path }) => path === (options.page ?? "index.html"));
    writeFileSync(join(out, "snapshot.html"), snapshot(html, options.snapshot));
  }
  if (options.wasm) {
    mkdirSync(join(out, "wasm"), { recursive: true });
    for (const file of ["loonie.js", "loonie.wasm"]) cpSync(join(options.wasm, file), join(out, "wasm", file));
  }
}

if (process.argv[1] === fileURLToPath(import.meta.url)) await main();
