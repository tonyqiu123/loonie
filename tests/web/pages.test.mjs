// The pages that are made from docs/ and from the results of the benchmarks.
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { existsSync } from "node:fs";
import { dirname, join, posix } from "node:path";
import { test } from "node:test";
import { fileURLToPath } from "node:url";

import { kindsVerdict } from "../../bench/kinds.mjs";
import { change } from "../../bench/passes.mjs";
import { besideRounding, renderPicture, renderTable, worstOf } from "../../bench/report.mjs";
import { loadReports, mean, median, medians } from "../../bench/results.mjs";
import { renderMarkdown, slug } from "../../web/markdown.mjs";
import { keepWhole, renderPages } from "../../web/pages.mjs";
import { unpack } from "../../web/site/js/text.js";

const root = join(dirname(fileURLToPath(import.meta.url)), "../..");
const pages = new Map((await renderPages()).map(({ path, html }) => [path, html]));

const markdown = (source) => renderMarkdown(source, {
  link: (target) => target.replace(".md", ".html"),
  code: (language, text, next) => ({ html: `[${language}|${text}|${next?.text ?? ""}]`, used: next?.language === "output" }),
}).html;

test("markdown inside of a paragraph", () => {
  assert.equal(markdown("a `<b> [x](y)` **c**\nd"), "<p>a <code>&lt;b&gt; [x](y)</code> <strong>c</strong> d</p>");
  assert.equal(markdown("[`f` in g](h.md#i)"), '<p><a href="h.html#i"><code>f</code> in g</a></p>');
});

test("markdown blocks", () => {
  assert.equal(markdown("# A `b`\n\n- c\n  d\n- e"), '<h1 id="a-b">A <code>b</code></h1>\n<ul><li>c d</li><li>e</li></ul>');
  assert.equal(markdown("| a |\n|---|\n| `b \\| c` |"),
    '<div class="table"><table><thead><tr><th>a</th></tr></thead><tbody><tr><td><code>b | c</code></td></tr></tbody></table></div>');
  assert.equal(markdown("```x\n1\n```\n\n```output\n2\n```\nend"), "[x|1\n|2\n]\n<p>end</p>");
  assert.equal(markdown("```x\n1\n```\n```y\n2\n```"), "[x|1\n|2\n]\n[y|2\n|]");
  assert.equal(markdown("a\n\n<!-- b -->\n\nc"), "<p>a</p>\n<p>c</p>");
  assert.throws(() => markdown("> quoted"), /does not know/);
});

test("headings get the names that GitHub gives them", () => {
  assert.equal(slug("Methods, and `impl`"), "methods-and-impl");
  assert.equal(slug("E301: a wrong type"), "e301");
});

test("flags and names with a digit do not break at their hyphens", () => {
  const whole = (text) => `<span class="whole">${text}</span>`;
  assert.equal(keepWhole("<p>clang -O2, back-end (-ffp-contract=off)</p>"), `<p>${whole("clang -O2")}, back-end (${whole("-ffp-contract=off")})</p>`);
  assert.equal(keepWhole("a Xeon 6975P-C."), `a Xeon ${whole("6975P-C")}.`);
  assert.equal(keepWhole("<code>run.py --kinds</code>"), `<code>run.py ${whole("--kinds")}</code>`);
  assert.equal(keepWhole('<a title="a -b">c</a> <pre>d -e</pre> <!-- f -->'), '<a title="a -b">c</a> <pre>d -e</pre> <!-- f -->');
});

test("every link inside the website leads somewhere", () => {
  let count = 0;
  for (const [path, html] of pages) {
    for (const [, target] of html.matchAll(/(?:href|src)="([^"]+)"/g)) {
      if (/^https:\/\/github\.com\/tonyqiu123\/loonie\/blob\/main\//.test(target)) {
        const file = target.replace(/^.*?\/blob\/main\//, "").replace(/#.*/, "");
        assert.ok(existsSync(join(root, file)), `${path} links to ${file} on GitHub`);
        ++count;
      }
      if (/^https?:/.test(target)) continue;
      const [file, anchor] = target.split("#");
      const wanted = file ? posix.join(posix.dirname(path), file).replace(/^\.\/$|\/$|^$/, (end) => (end === "/" ? "/index.html" : "index.html")) : path;
      const isPage = pages.has(wanted);
      assert.ok(isPage || wanted === "index.html" || existsSync(join(root, "web/site", wanted)) || existsSync(join(root, "docs", wanted)), `${path} links to ${target}`);
      if (isPage && anchor) assert.ok(pages.get(wanted).includes(`id="${anchor}"`), `${path} links to ${target}`);
      ++count;
    }
  }
  assert.ok(count > 200);
});

test("the examples of the guide open in the playground", async () => {
  const [, packed] = pages.get("guide/enums.html").match(/href="\.\.\/#code=([^"]+)"/);
  assert.match(await unpack(packed), /^enum Shape \{\n/);
});

test("the pictures of the benchmarks fit the results", () => {
  assert.equal(median([3, 1, 2]), 2);
  assert.equal(median([4, 1, 2, 3]), 2.5);
  // Runs 1, 3 and 5 are at the first place, the others at the second.
  assert.deepEqual(medians([1, 20, 9, 21, 2, 28], 2), [2, 21]);
  assert.equal(mean([2, 21]), 11.5);
  const { status, stderr } = spawnSync(process.execPath, [join(root, "bench/report.mjs"), "--check"], { encoding: "utf8" });
  assert.equal(status, 0, stderr);
});

test("C with other flags is in the table and not in the chart", () => {
  const report = loadReports()[0];
  const others = report.columns.filter(({ id }) => id !== "rounded" && id !== "scalar");
  const asC = (times) => ({ ...times, rounded: times.c, scalar: times.c });
  const all = {
    ...report,
    columns: [...others, { id: "rounded", name: "C, rounding every step" }, { id: "scalar", name: "C without vectors" }],
    benchmarks: report.benchmarks.map((b) => ({ ...b, wall: asC(b.wall), cpu: asC(b.cpu) })),
  };
  assert.equal(renderPicture(all, "dark"), renderPicture({ ...report, columns: others }, "dark"));
  assert.match(renderTable(all), /C, rounding every step.*C without vectors/s);
});

test("the worst value is that of the worst machine", () => {
  const machine = (cpu, native, cpython) => ({
    machine: `${cpu}, Linux 7.0`, date: "2026-12-26", places: 1,
    columns: [{ id: "native", name: "" }, { id: "c", name: "" }, { id: "cpython", name: "", version: "Python 3.12.3" }],
    benchmarks: [{ name: "fib", wall: { native: [native], c: [2], cpython: [cpython] }, cpu: { native: [native], c: [2], cpython: [cpython] } }],
  });
  assert.equal(worstOf([machine("A", 1, 90), machine("B", 3, 90), machine("A", 2, 43)]),
    "On 3 machines with 2 models of processors (2026-12-26), the worst value is 1.50 times clang -O2, for fib on B, " +
    "and the smallest gain over CPython 3.12 is 21.5 times, for fib on A. Two machines of the same model can differ.");
});

test("the worst value next to C that rounds is from a machine that measured it", () => {
  const machine = (cpu, native, columns) => ({
    machine: `${cpu}, Linux 7.0`, places: 1,
    columns: ["native", "c", ...columns].map((id) => ({ id, name: "" })),
    benchmarks: [{ name: "matrix", wall: { native: [native], c: [2], rounded: [3] }, cpu: { native: [native], c: [2], rounded: [3] } }],
  });
  assert.match(besideRounding([machine("X", 9, []), machine("V", 3.3, ["rounded"]), machine("N", 3, ["rounded"])]),
    /the worst value on arm64 is 1\.10, for matrix on V\.$/);
});

test("the sentence about the other kinds names every large loss, on its worst machine", () => {
  const machine = (cpu, native) => ({
    machine: `${cpu}, Linux 7.0`, date: "2026-12-26", commit: "1234567", places: 1,
    columns: [{ id: "native", name: "" }, { id: "c", name: "" }],
    benchmarks: Object.entries(native).map(([name, time]) =>
      ({ name, wall: { native: [time], c: [2] }, cpu: { native: [time], c: [2] } })),
  });
  assert.equal(kindsVerdict([machine("A", { life: 2, maze: 3, table: 1 }), machine("B", { life: 4, maze: 1, table: 2 })]),
    "For 3 programs of other kinds, the times next to C are up to 2.00 for life (B), up to 1.50 for maze (A), " +
    "and below 1.5 for the other 1 (2 machines with 2 models, 2026-12-26, commit 1234567).");
  assert.match(kindsVerdict([machine("A", { life: 2, maze: 1 })]), /are up to 1\.00 for life \(A\), and less for the other 1 /);
});

test("a slow place of the C program does not hide a large loss", () => {
  const machine = (c) => ({
    machine: "A, Linux 7.0", date: "2026-12-26", commit: "1234567", places: 4,
    columns: [{ id: "native", name: "" }, { id: "c", name: "" }],
    benchmarks: [{ name: "life", wall: { native: [32, 32, 32, 34], c }, cpu: { native: [32, 32, 32, 34], c } }],
  });
  assert.ok(kindsVerdict([machine([20, 40, 20, 20])]).endsWith("commit 1234567). life is at 1.30 on A only because the C " +
    "program is slow at one of the 4 places in memory. At the other 3, Loonie takes 1.60 to 1.70 times as long."));
  assert.ok(kindsVerdict([machine([25, 25, 25, 25])]).endsWith("commit 1234567)."));
});

test("the table of passes counts like bench/passes.py", () => {
  // On average slower, but the best place without the pass is as fast as the worst one with it.
  assert.equal(change([10, 11, 12, 13], [13, 14, 15, 16], 4), null);
  assert.equal(Math.round(change([10, 10, 10, 10], [11, 11, 11, 15], 4)), 20);
  assert.equal(Math.round(change([20, 20], [10, 10], 2)), -50);
});
