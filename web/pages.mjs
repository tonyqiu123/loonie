// The pages of the website that are not the playground: the documents of docs/ and the
// benchmarks. Everything is made when the site is built, so these pages need no scripts.

import { readFileSync } from "node:fs";
import { dirname, join, posix } from "node:path";
import { fileURLToPath } from "node:url";

import { renderKindsTable } from "../bench/kinds.mjs";
import { loadPasses, renderPassTable } from "../bench/passes.mjs";
import { charted, kPanel, panelHeight, renderPanel, renderTable, verdict } from "../bench/report.mjs";
import { loadKinds, loadMachines, loadReports, machineOf } from "../bench/results.mjs";
import { renderMarkdown } from "./markdown.mjs";
import { escapeHtml, highlight } from "./site/js/highlight.js";
import { pack } from "./site/js/text.js";

const root = dirname(dirname(fileURLToPath(import.meta.url)));
const kRepository = "https://github.com/tonyqiu123/loonie/blob/main";

const read = (file) => readFileSync(join(root, file), "utf8");
export const template = (name) => read(`web/templates/${name}.html`);

export function fill(text, values) {
  return text.replace(/\{\{(\w+)\}\}/g, (_, name) => {
    if (!(name in values)) throw new Error(`a template asks for {{${name}}}`);
    return values[name];
  });
}

const kNavigation = [
  { path: "index.html", title: "Playground" },
  { path: "guide/index.html", title: "Language" },
  { path: "how-it-works.html", title: "Compiler" },
  { path: "benchmarks.html", title: "Benchmarks" },
];

// Links to a folder look better than links to its index.html.
const address = (from, to) => posix.relative(posix.dirname(from), to).replace(/(^|\/)index\.html$/, "$1") || "./";

// A browser may break a line behind any hyphen, also in clang -O2 and 6975P-C. So flags and names
// with a digit stay whole. Tags are left alone, and so is everything with line breaks of its own.
export const keepWhole = (html) => html.replace(
  /<(pre|svg|script|textarea)\b[^]*?<\/\1>|<[^>]*>|(?<=[\s(>])((?:(?:clang|gcc) )?--?[a-z][\w=-]*|\w*\d\w*-[\w-]*\w)/gi,
  (match) => (match[0] === "<" ? match : `<span class="whole">${match}</span>`));

export function renderLayout({ path, title, description, main, scripts = "" }) {
  const section = path.startsWith("guide/") ? "guide/index.html"
    : ["walkthrough.html", "ir.html"].includes(path) ? "how-it-works.html" : path;
  const navigation = kNavigation.map((page) =>
    `<a href="${address(path, page.path)}"${page.path === section ? ' aria-current="page"' : ""}>${page.title}</a>`);
  navigation.push('<a href="https://github.com/tonyqiu123/loonie">GitHub</a>');
  return fill(template("layout"), {
    title: escapeHtml(title),
    description: escapeHtml(description),
    root: path.includes("/") ? "../" : "",
    address: address("index.html", path).replace("./", ""),
    home: address(path, "index.html"),
    navigation: navigation.join(""),
    main: keepWhole(main),
    scripts,
  });
}

// --- Documents ---

// Each file of docs/ that has a page, with the path of that page.
const kGuide = ["README", "basics", "control-flow", "functions", "data", "generics", "enums", "methods", "errors"];
const kDocuments = new Map([
  ...kGuide.map((name) => [`docs/language/${name}.md`, `guide/${name === "README" ? "index" : name}.html`]),
  ["docs/ARCHITECTURE.md", "how-it-works.html"],
  ["docs/WALKTHROUGH.md", "walkthrough.html"],
  ["docs/internals/ir-contract.md", "ir.html"],
]);

// Where a link of a document leads on the website: to a page if there is one, or to GitHub.
function resolveLink(file, target) {
  if (/^(https?:|#)/.test(target)) return target;
  const [path, anchor] = target.split("#");
  const wanted = posix.join(posix.dirname(file), path);
  if (wanted.startsWith("docs/pictures/")) return address(kDocuments.get(file), wanted.replace("docs/", ""));
  const page = kDocuments.get(wanted);
  const hash = anchor ? `#${anchor}` : "";
  return page ? address(kDocuments.get(file), page) + hash : `${kRepository}/${wanted}${hash}`;
}

// Loonie programs are colored and lead to the playground. The guide has what a program
// prints in a block of its own right behind it, and both are drawn as one.
function renderCode(links) {
  return (language, text, next) => {
    if (language !== "loonie") return { html: `<pre class="listing-text" tabindex="0">${escapeHtml(text)}</pre>` };
    const output = next?.language === "output" ? next.text : null;
    const isError = output?.startsWith("error[");
    return {
      used: output !== null,
      html: `<figure class="example"><pre class="program" tabindex="0">${highlight(text)}</pre>` +
        `<a class="open" href="${links.get(text)}">Open in the playground</a>` +
        (output === null ? "" : `<pre class="printed${isError ? " is-error" : ""}" tabindex="0">${escapeHtml(output)}</pre>`) +
        "</figure>",
    };
  };
}

const programs = (source) => [...source.matchAll(/^```loonie\n([\s\S]*?)^```$/gm)].map((match) => match[1]);

async function documentPage(file, path) {
  const source = read(file);
  const links = new Map();
  for (const program of programs(source)) links.set(program, `${address(path, "index.html")}#code=${await pack(program)}`);
  const { html, headings } = renderMarkdown(source, { link: (target) => resolveLink(file, target), code: renderCode(links) });
  const title = headings[0].text.replaceAll("`", "");
  const chapters = kGuide.map((name) => `docs/language/${name}.md`);
  const isGuide = chapters.includes(file);
  // The chapters of the guide, or the parts of a document that stands alone.
  const contents = isGuide
    ? chapters.map((chapter) => {
      const name = chapter.endsWith("README.md") ? "Overview" : read(chapter).match(/^# (.*)$/m)[1];
      return `<li><a href="${address(path, kDocuments.get(chapter))}"${chapter === file ? ' aria-current="page"' : ""}>${escapeHtml(name)}</a></li>`;
    })
    : headings.filter((heading) => heading.level <= 2).slice(1)
      .map((heading) => `<li><a href="#${heading.id}">${escapeHtml(heading.text.replaceAll("`", ""))}</a></li>`);
  const following = kDocuments.get(chapters[chapters.indexOf(file) + 1]);
  const next = isGuide && following
    ? `<p class="next">Next: <a href="${address(path, following)}">${escapeHtml(read(chapters[chapters.indexOf(file) + 1]).match(/^# (.*)$/m)[1])}</a></p>` : "";
  return {
    path,
    html: renderLayout({
      path,
      title: `${title} - Loonie`,
      description: `${title}: part of the documentation of the Loonie programming language.`,
      main: `<div class="documents"><nav class="contents" aria-label="Contents"><ul>${contents.join("")}</ul></nav>` +
        `<article class="document">${html}${next}</article></div>`,
    }),
  };
}

// --- Benchmarks ---

function benchmarkPage() {
  const reports = loadReports();
  const kinds = loadKinds();
  const charts = reports.map((report) => {
    const height = panelHeight(charted(report).length);
    const panels = report.benchmarks.map((benchmark) =>
      `<svg viewBox="0 0 ${kPanel.width} ${height}" role="img" aria-label="${benchmark.name}: run times as multiples of C. The table below has the numbers.">${renderPanel(report, benchmark)}</svg>`);
    const versions = report.columns.filter((column) => column.version)
      .map((column) => `${column.name}: ${escapeHtml(column.version.replace(/ -- Copyright.*/, ""))}`);
    return `<h2>${machineOf(report)}</h2>
<p class="reading">Run time as a multiple of C. Further left is faster, and the scale is logarithmic. Point at a row for the times.</p>
<div class="panels">${panels.join("")}</div>
<details class="numbers"><summary>All times in milliseconds</summary><div class="table" tabindex="0">${renderTable(report)}</div>
<p>The time on average, then the fastest and the slowest of ${report.runs} runs. Measured on ${report.date} at commit <code>${report.commit}</code>. ${versions.join(". ")}. <a href="${kRepository}/bench/results/${report.file}">Every single time</a>.</p></details>`;
  });
  const passes = loadPasses().map((report) => `<h3>${machineOf(report)}</h3>
<div class="table passes" tabindex="0">${renderPassTable(report)}</div>
<p class="reading">${report.runs} runs of each at ${report.places} places in memory, at commit <code>${report.commit}</code>. <a href="${kRepository}/bench/results/passes/${report.file}">Every single time</a>.</p>`);
  const path = "benchmarks.html";
  return {
    path,
    html: renderLayout({
      path,
      title: "Benchmarks - Loonie",
      description: "Loonie's native code and its virtual machine next to C, Go, LuaJIT, Node.js and CPython, with the losses and the method.",
      main: fill(template("benchmarks"), {
        verdict: verdict(reports, loadMachines(), kinds).join("</p>\n<p>"), charts: charts.join("\n"), kinds: renderKindsTable(kinds),
        passes: passes.join("\n"), runs: reports[0].runs,
      }),
    }),
  };
}

export async function renderPages() {
  const documents = [...kDocuments].map(([file, path]) => documentPage(file, path));
  return [...await Promise.all(documents), benchmarkPage()];
}
