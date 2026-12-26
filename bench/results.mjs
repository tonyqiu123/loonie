// What bench/run.py has measured: finding the files, and the numbers in them.

import { readFileSync, readdirSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

export const results = join(dirname(fileURLToPath(import.meta.url)), "results");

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
  return ofOneCommit([...loadReports(), ...loadFolder("machines")]);
}

// The programs in bench/kinds.
export const loadKinds = () => ofOneCommit(loadFolder("kinds"));

const loadFolder = (name) => jsonFiles(join(results, name))
  .map((file) => JSON.parse(readFileSync(join(results, name, file), "utf8")));

function ofOneCommit(machines) {
  const commits = new Set(machines.map(({ commit }) => commit));
  if (commits.size > 1) throw new Error(`the results are from different commits: ${[...commits].join(", ")}`);
  return machines;
}

// "INTEL(R) XEON(R) PLATINUM 8573C, Linux 7.0" shouts, others add "CPU @ 2.80GHz" or "64-Core
// Processor". Older results do not tell the name of an arm64 processor.
export function processorOf(report) {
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
