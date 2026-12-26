// The table of bench/passes.py for the website: how much longer each program runs without one
// pass of the optimizer.

import { existsSync, readFileSync, readdirSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

import { mean, medians } from "./results.mjs";

const results = join(dirname(fileURLToPath(import.meta.url)), "results/passes");

const kAll = "all passes";
const kAgain = "nothing";
const kNone = "no passes";

// The newest results of each kind of machine, x86-64 first.
export function loadPasses() {
  if (!existsSync(results)) return [];
  const newest = new Map();
  for (const file of readdirSync(results).filter((name) => name.endsWith(".json")).sort()) {
    newest.set(file.slice("2026-12-24-".length, -".json".length), file);
  }
  return [...newest].sort().reverse().map(([arch, file]) =>
    ({ ...JSON.parse(readFileSync(join(results, file), "utf8")), arch, file, ci: true }));
}

// The change in percent, or null if the times at the places overlap. passes.py says why.
export function change(times, without, places) {
  const base = medians(times, places);
  const other = medians(without, places);
  if (Math.min(...base) <= Math.max(...other) && Math.min(...other) <= Math.max(...base)) return null;
  return (mean(other) / mean(base) - 1) * 100;
}

function renderCell(times, name, places) {
  if (!times[name]) return "<td></td>";
  const percent = change(times[kAll], times[name], places);
  if (percent === null) return `<td class="noise">~</td>`;
  const sign = percent < 0 ? "\u2212" : "+";
  return `<td${percent >= 10 ? ` class="much"` : ""}>${sign}${Math.abs(percent).toFixed(0)}%</td>`;
}

// The rows are in the order in which the passes run for the first time.
export function renderPassTable(report) {
  const programs = Object.entries(report.times);
  // There are many columns, so a long name may take two lines.
  const heads = programs.map(([name]) => `<th scope="col">${name.replaceAll("_", "_<wbr>")}</th>`).join("");
  const rows = [...report.passes, kNone, kAgain].map((name) =>
    `<tr><th scope="row">${name}</th>${programs.map(([, times]) => renderCell(times, name, report.places)).join("")}</tr>`);
  return `<table><thead><tr><th scope="col">Without</th>${heads}</tr></thead><tbody>${rows.join("")}</tbody></table>`;
}
