// The table of bench/passes.py for the website: how much longer each program runs without one
// pass of the optimizer.

import { existsSync, readFileSync, readdirSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

import { median } from "./report.mjs";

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

// The same as statistics.quantiles() in Python, which passes.py uses.
export function quartiles(times) {
  const sorted = times.toSorted((a, b) => a - b);
  return [1, 2, 3].map((quarter) => {
    const place = (quarter * (sorted.length + 1)) / 4;
    const below = Math.min(Math.max(Math.floor(place), 1), sorted.length - 1);
    return sorted[below - 1] + (sorted[below] - sorted[below - 1]) * (place - below);
  });
}

// The change in percent, or null if it is not larger than the noise.
export function change(times, without) {
  const [low, , high] = quartiles(times);
  const [otherLow, , otherHigh] = quartiles(without);
  if (low <= otherHigh && otherLow <= high) return null;
  return (median(without) / median(times) - 1) * 100;
}

function renderCell(times, name) {
  if (!times[name]) return "<td></td>";
  const percent = change(times[kAll], times[name]);
  if (percent === null) return `<td class="noise">~</td>`;
  const sign = percent < 0 ? "\u2212" : "+";
  return `<td${percent >= 10 ? ` class="much"` : ""}>${sign}${Math.abs(percent).toFixed(0)}%</td>`;
}

// The rows are in the order in which the passes run for the first time.
export function renderPassTable(report) {
  const programs = Object.entries(report.times);
  const heads = programs.map(([name]) => `<th scope="col">${name}</th>`).join("");
  const rows = [...report.passes, kNone, kAgain].map((name) =>
    `<tr><th scope="row">${name}</th>${programs.map(([, times]) => renderCell(times, name)).join("")}</tr>`);
  return `<table><thead><tr><th scope="col">Without</th>${heads}</tr></thead><tbody>${rows.join("")}</tbody></table>`;
}
