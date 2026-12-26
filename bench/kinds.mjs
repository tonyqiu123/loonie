// The programs in bench/kinds next to C, on every machine that measured them: the table of the
// website, and the sentence for the README.

import { readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

import { medians, processorOf, rowsOf } from "./results.mjs";

const here = dirname(fileURLToPath(import.meta.url));

// From here on, a loss is a large one.
const kLarge = 1.5;

// One entry per program: { name, worst: { ratio, on }, onProcessor: processor -> ratio, before }.
// The largest loss comes first. Machines of one model differ, so the highest value counts.
export function compareKinds(machines) {
  const programs = new Map();
  for (const report of machines) {
    const on = processorOf(report);
    for (const benchmark of report.benchmarks) {
      const { name } = benchmark;
      const ratio = Object.fromEntries(rowsOf(report, benchmark).map((row) => [row.id, row.ratio]));
      if (!programs.has(name)) programs.set(name, { name, worst: { ratio: 0 }, onProcessor: new Map(), before: 0 });
      const program = programs.get(name);
      if (ratio.native > program.worst.ratio) program.worst = { ratio: ratio.native, on };
      program.onProcessor.set(on, Math.max(ratio.native, program.onProcessor.get(on) ?? 0));
      program.before = Math.max(ratio.before ?? 0, program.before);
    }
  }
  return [...programs.values()].sort((a, b) => b.worst.ratio - a.worst.ratio);
}

// What a program does is in its first line.
const aboutOf = (name) => readFileSync(join(here, `kinds/${name}.loonie`), "utf8").match(/^\/\/ (.*)\n/)[1];

export function renderKindsTable(machines) {
  const programs = compareKinds(machines);
  const processors = [...programs[0].onProcessor.keys()].sort();
  const older = machines[0].columns.find(({ id }) => id === "before");
  const heads = [...processors, ...(older ? [`Highest with ${older.version.replace("loonie ", "v")}`] : [])];
  const cell = (ratio) => `<td${ratio >= kLarge ? ' class="much"' : ""}>${ratio.toFixed(2)}</td>`;
  const rows = programs.map(({ name, onProcessor, before }) => {
    const ratios = [...processors.map((processor) => onProcessor.get(processor)), ...(older ? [before] : [])];
    return `<tr><th scope="row">${name}<small>${aboutOf(name)}</small></th>${ratios.map(cell).join("")}</tr>`;
  });
  return `<table><thead><tr><th scope="col">Times clang -O2</th>${heads.map((name) => `<th scope="col">${name}</th>`).join("")}</tr></thead>` +
    `<tbody>${rows.join("")}</tbody></table>`;
}

// How many times as long as C Loonie takes at each place in memory but the one where C is slowest.
function besideFastC(report, { wall }) {
  const c = medians(wall.c, report.places);
  const slowest = c.indexOf(Math.max(...c));
  return medians(wall.native, report.places).map((time, place) => time / c[place])
    .filter((_, place) => place !== slowest);
}

// One bad place for the C program can make a large loss look small, because the number is a mean over
// all places. So this names the programs that have such a loss everywhere else.
function hiddenLosses(machines, programs) {
  return programs.flatMap(({ name, onProcessor }) => [...onProcessor].flatMap(([on, ratio]) => {
    const others = machines.filter((report) => processorOf(report) === on).map((report) =>
      besideFastC(report, report.benchmarks.find((benchmark) => benchmark.name === name)));
    const hidden = others.filter((ratios) => ratios.length && Math.min(...ratios) >= kLarge).flat();
    if (ratio >= kLarge || !hidden.length) return [];
    const { places } = machines[0];
    return `${name} is at ${ratio.toFixed(2)} on ${on} only because the C program is slow at one of the ${places} ` +
      `places in memory. At the other ${places - 1}, Loonie takes ${Math.min(...hidden).toFixed(2)} to ` +
      `${Math.max(...hidden).toFixed(2)} times as long.`;
  }));
}

export function kindsVerdict(machines) {
  const programs = compareKinds(machines);
  const large = programs.filter(({ worst }) => worst.ratio >= kLarge);
  const named = large.length ? large : programs.slice(0, 1);
  const losses = named.map(({ name, worst }) => `up to ${worst.ratio.toFixed(2)} for ${name} (${worst.on})`);
  const others = `${large.length ? `below ${kLarge}` : "less"} for the other ${programs.length - named.length}`;
  const models = new Set(machines.map(processorOf)).size;
  return [`For ${programs.length} programs of other kinds, the times next to C are ${losses.join(", ")}, and ${others} ` +
    `(${machines.length} machines with ${models} models, ${machines[0].date}, commit ${machines[0].commit}).`,
    ...hiddenLosses(machines, programs)].join(" ");
}
