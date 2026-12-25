// Turns the results of bench/run.py into charts and tables.
//
//   node bench/report.mjs [--check]
//
// writes the pictures of the README next to the newest results of each machine. --check
// only says whether they fit the results. The website imports the functions, so its numbers
// come from the same files.
//
// Charts use wall time, the time somebody waits. Go and Node.js collect garbage in extra
// threads, so their CPU time would look worse than they are. The tables have it, too.

import { existsSync, readFileSync, readdirSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const results = join(dirname(fileURLToPath(import.meta.url)), "results");

const kAbout = {
  fib: "function calls",
  nbody: "float arithmetic and fields",
  spectral_norm: "float loops over arrays",
  sieve: "integer loops, 20 million flags",
  binary_trees: "allocation and garbage collection",
  strings: "building and scanning a string",
  matrix: "float loops over two arrays",
  maximum: "loops over ints with an if",
};

const byValue = (a, b) => a - b;

export function median(times) {
  const sorted = times.toSorted(byValue);
  const middle = sorted.length >> 1;
  return sorted.length % 2 ? sorted[middle] : (sorted[middle - 1] + sorted[middle]) / 2;
}

// The median at each place in memory: bench/run.py goes through the places in turn.
export function medians(times, places) {
  return Array.from({ length: places }, (_, place) =>
    median(times.filter((_, run) => run % places === place)));
}

// The columns of the chart. C without vector instructions tells how good clang's are, and is not
// one more language, so it is only in the table.
export const charted = (report) => report.columns.filter(({ id }) => id !== "scalar");

export const mean = (values) => values.reduce((sum, value) => sum + value, 0) / values.length;

const jsonFiles = (folder) => readdirSync(folder).filter((name) => name.endsWith(".json")).sort();

// The newest results of each kind of machine. Files are named by date and architecture.
export function loadReports() {
  const newest = new Map();
  for (const file of jsonFiles(results)) newest.set(file.slice("2026-12-24-".length, -".json".length), file);
  return [...newest].sort().reverse().map(([arch, file]) => {
    const report = JSON.parse(readFileSync(join(results, file), "utf8"));
    // An older version of Loonie says something about a change, not about the languages.
    const columns = report.columns.filter(({ id }) => id !== "before");
    return { ...report, columns, arch, file };
  });
}

// The same commit on more machines. They have no charts, but they count for the worst value.
export function loadMachines() {
  const folder = join(results, "machines");
  const machines = [...loadReports(), ...jsonFiles(folder).map((file) => JSON.parse(readFileSync(join(folder, file), "utf8")))];
  const commits = new Set(machines.map(({ commit }) => commit));
  if (commits.size > 1) throw new Error(`the results are from different commits: ${[...commits].join(", ")}`);
  return machines;
}

// "INTEL(R) XEON(R) PLATINUM 8573C, Linux 7.0" shouts, others add "CPU @ 2.80GHz" or "64-Core
// Processor". Older results do not tell the name of an arm64 processor.
function processorOf(report) {
  return report.machine.split(",")[0].replace(/\((R|TM)\)| CPU @ .*| \d+-Core Processor/g, "")
    .replace(/\b(INTEL|XEON|PLATINUM|GOLD)\b/g, (word) => word[0] + word.slice(1).toLowerCase());
}

export function machineOf(report) {
  const cpu = processorOf(report);
  const known = cpu !== "aarch64" ? `${cpu}, ` : "";
  return `${known}${report.arch}${report.ci ? ", a shared GitHub runner" : ""}`;
}

// One row per column of the report: { id, name, wall, cpu, low, high, ratio }, times in ms.
export function rowsOf(report, benchmark) {
  const typical = (times) => mean(medians(times, report.places));
  const c = typical(benchmark.wall.c);
  return report.columns.map(({ id, name }) => {
    const wall = benchmark.wall[id];
    return {
      id,
      name,
      wall: typical(wall) * 1000,
      cpu: typical(benchmark.cpu[id]) * 1000,
      low: Math.min(...wall) * 1000,
      high: Math.max(...wall) * 1000,
      ratio: typical(wall) / c,
    };
  });
}

const milliseconds = (value) => (value < 10 ? value.toFixed(1) : Math.round(value).toLocaleString("en"));
const times = (ratio) => (ratio < 10 ? ratio.toFixed(2) : ratio < 100 ? ratio.toFixed(1) : ratio.toFixed(0));

// --- The chart: a panel per program, a row per language ---

export const kPanel = { width: 290, top: 44, row: 19, left: 88, right: 46, bottom: 24 };
const kLow = 0.4;
const kHigh = 300;
const plotWidth = kPanel.width - kPanel.left - kPanel.right;

export const panelHeight = (rows) => kPanel.top + rows * kPanel.row + kPanel.bottom;

// How many times as long as C, on a logarithmic scale: twice as long is the same step
// everywhere, whether from 1 to 2 or from 50 to 100.
const place = (ratio) => kPanel.left + (plotWidth * Math.log(ratio / kLow)) / Math.log(kHigh / kLow);
const px = (value) => value.toFixed(1);

export function renderPanel(report, benchmark) {
  const rows = rowsOf({ ...report, columns: charted(report) }, benchmark);
  const bottom = kPanel.top + rows.length * kPanel.row;
  const ticks = [1, 10, 100].map((ratio) =>
    `<path class="${ratio === 1 ? "base" : "grid"}" d="M${px(place(ratio))} ${kPanel.top - 4}V${bottom + 2}"/>` +
    `<text class="tick" x="${px(place(ratio))}" y="${bottom + 16}">${ratio === 1 ? "C" : `${ratio}x`}</text>`);
  const marks = rows.map((row, i) => {
    const y = kPanel.top + (i + 0.5) * kPanel.row;
    const x = px(place(row.ratio));
    const kind = { native: " native", vm: " vm" }[row.id] ?? "";
    const cpu = row.cpu > row.wall * 1.15 ? `, ${milliseconds(row.cpu)} ms of CPU time in several threads` : "";
    return `<g class="mark${kind}"><title>${row.name}: ${milliseconds(row.wall)} ms ` +
      `(${milliseconds(row.low)} to ${milliseconds(row.high)})${cpu}</title>` +
      `<rect class="hit" x="0" y="${y - kPanel.row / 2}" width="${kPanel.width}" height="${kPanel.row}"/>` +
      `<text class="name" x="0" y="${y + 4}">${row.name}</text>` +
      `<path class="stem" d="M${px(place(1))} ${y}H${x}"/><circle cx="${x}" cy="${y}" r="4.5"/>` +
      `<text class="value" x="${kPanel.width}" y="${y + 4}">${times(row.ratio)}</text></g>`;
  });
  return `<text class="title" x="0" y="14">${benchmark.name}</text>` +
    `<text class="about" x="0" y="30">${kAbout[benchmark.name] ?? ""}</text>${ticks.join("")}${marks.join("")}`;
}

// The same rules are in web/site/style.css, with the colors of the site.
const kStyle = `
text { font: 13px system-ui, -apple-system, "Segoe UI", sans-serif; fill: var(--ink); }
.title { font-weight: 700; font-size: 14px; }
.about, .tick, .note { fill: var(--slate); font-size: 12px; }
.tick { text-anchor: middle; }
.value { text-anchor: end; font-variant-numeric: tabular-nums; }
.native text { font-weight: 700; }
.grid { stroke: var(--grid); }
.base { stroke: var(--slate); }
.stem { stroke: var(--stem); stroke-width: 2; }
circle { fill: var(--other); stroke: var(--paper); stroke-width: 2; }
.native circle, .native .stem { fill: var(--brass); }
.native .stem, .vm .stem { stroke: var(--brass); }
.vm circle { fill: var(--paper); stroke: var(--brass); }
.hit { fill: transparent; }`;

const kColors = {
  light: { ink: "#12302f", slate: "#46605f", paper: "#fafcfb", grid: "#d3dfe0", stem: "#a9bdc0", other: "#46605f", brass: "#986700" },
  dark: { ink: "#e6efed", slate: "#a3bbba", paper: "#112a2d", grid: "#234448", stem: "#3f666b", other: "#a3bbba", brass: "#efc25a" },
};

// All panels in one picture, for places that cannot style it.
export function renderPicture(report, scheme) {
  const gap = 34;
  const margin = 20;
  const across = 3;
  const height = panelHeight(charted(report).length);
  const width = across * kPanel.width + (across - 1) * gap + 2 * margin;
  const down = Math.ceil(report.benchmarks.length / across);
  const total = margin + 26 + down * height + (down - 1) * 14 + 12;
  const colors = Object.entries(kColors[scheme]).map(([name, value]) => `--${name}: ${value};`).join(" ");
  const panels = report.benchmarks.map((benchmark, i) =>
    `<g transform="translate(${margin + (i % across) * (kPanel.width + gap)} ${margin + 26 + Math.floor(i / across) * (height + 14)})">` +
    `${renderPanel(report, benchmark)}</g>`);
  return `<svg xmlns="http://www.w3.org/2000/svg" width="${width}" height="${total}" viewBox="0 0 ${width} ${total}" role="img" aria-label="Run times of Loonie and other languages as multiples of C">` +
    `<style>svg { ${colors} }${kStyle}</style><rect width="100%" height="100%" rx="6" fill="var(--paper)"/>` +
    `<text class="note" x="${margin}" y="${margin + 6}">Run time as a multiple of C (clang -O2). Further left is faster, on a logarithmic scale. ${machineOf(report)}.</text>` +
    `${panels.join("\n")}</svg>\n`;
}

// --- The table: every number of the chart ---

export function renderTable(report) {
  const heads = report.columns.map((column) => `<th scope="col">${column.name}</th>`).join("");
  const body = report.benchmarks.map((benchmark) => {
    const cells = rowsOf(report, benchmark).map((row) => {
      const cpu = row.cpu > row.wall * 1.15 ? `<small>CPU ${milliseconds(row.cpu)}</small>` : "";
      return `<td class="${row.id}">${milliseconds(row.wall)}<small>${milliseconds(row.low)} to ${milliseconds(row.high)}</small>${cpu}</td>`;
    });
    return `<tr><th scope="row">${benchmark.name}</th>${cells.join("")}</tr>`;
  });
  return `<table><thead><tr><th scope="col">Milliseconds</th>${heads}</tr></thead><tbody>${body.join("")}</tbody></table>`;
}

function besideC(report) {
  const ratios = report.benchmarks
    .map((benchmark) => ({ name: benchmark.name, ratio: rowsOf(report, benchmark).find((row) => row.id === "native").ratio }))
    .sort((a, b) => a.ratio - b.ratio);
  const close = ratios.filter(({ ratio }) => ratio < 1.5).length;
  const programs = close === ratios.length ? `all ${close} programs` : `${close} of the ${ratios.length} programs`;
  const [second, worst] = ratios.slice(-2);
  return `On an ${report.arch} machine (${processorOf(report)}), Loonie takes ` +
    `${ratios[0].ratio.toFixed(2)} to ${worst.ratio.toFixed(2)} times as long, ` +
    `stays below 1.5 times on ${programs}, and loses most on ${worst.name} and ${second.name}.`;
}

// The machines with charts may have been lucky ones, so this looks at all of them.
export function worstOf(machines) {
  const values = machines.flatMap((report) => report.benchmarks.map((benchmark) => {
    const ratio = Object.fromEntries(rowsOf(report, benchmark).map((row) => [row.id, row.ratio]));
    return { where: `for ${benchmark.name} on ${processorOf(report)}`, besideC: ratio.native, gain: ratio.cpython / ratio.native };
  }));
  const slowest = values.reduce((a, b) => (b.besideC > a.besideC ? b : a));
  const smallest = values.reduce((a, b) => (b.gain < a.gain ? b : a));
  const models = new Set(machines.map(processorOf)).size;
  const python = machines[0].columns.find(({ id }) => id === "cpython").version.match(/\d+\.\d+/)[0];
  return `On ${machines.length} machines with ${models} models of processors (${machines[0].date}), ` +
    `the worst value is ${slowest.besideC.toFixed(2)} times clang -O2, ${slowest.where}, and the smallest gain over ` +
    `CPython ${python} is ${(Math.floor(smallest.gain * 10) / 10).toFixed(1)} times, ${smallest.where}. Two machines of the same model can differ.`;
}

// Loonie's native code next to C in words, on every machine: a loss on one of them must not
// hide behind the other. The website and the README use this.
export function verdict(reports, machines) {
  return ["The measure for native code is C, compiled with clang -O2.", ...reports.map(besideC), worstOf(machines)].join(" ");
}

// The files that are made from the results: path and content.
function* outputs() {
  const reports = loadReports();
  for (const report of reports) {
    for (const scheme of ["light", "dark"]) {
      yield [join(results, `${report.arch}-${scheme}.svg`), renderPicture(report, scheme)];
    }
  }
  const readme = join(results, "../../README.md");
  yield [readme, readFileSync(readme, "utf8")
    .replace(/(<!-- numbers[^>]*-->\n)[^]*?(\n<!-- end -->)/, (_, start, end) => start + verdict(reports, loadMachines()) + end)];
}

function main() {
  const check = process.argv.includes("--check");
  for (const [file, content] of outputs()) {
    if (!check) {
      writeFileSync(file, content);
    } else if (!existsSync(file) || readFileSync(file, "utf8") !== content) {
      console.error(`${file} does not fit the results: run node bench/report.mjs`);
      process.exitCode = 1;
    }
  }
}

if (process.argv[1] === fileURLToPath(import.meta.url)) main();
