// Tests for the parts of the web page that need neither a browser nor the compiler.
import assert from "node:assert/strict";
import { globSync, readFileSync } from "node:fs";
import { test } from "node:test";

import { diff } from "../../web/site/js/diff.js";
import { renderCode } from "../../web/site/js/editor.js";
import { escapeHtml, highlight, keywords } from "../../web/site/js/highlight.js";
import { renderPipeline, renderVersion } from "../../web/site/js/render.js";
import { cutAt, pack, unpack } from "../../web/site/js/text.js";

const lexer = readFileSync(new URL("../../src/syntax/lexer.h", import.meta.url), "utf8");
const plain = (html) =>
  html.replace(/<[^>]*>/g, "").replace(/&(\w+);/g, (_, n) => ({ amp: "&", lt: "<", gt: ">", quot: '"' })[n]);

test("the keywords are the ones the lexer knows", () => {
  const known = [...lexer.matchAll(/X\(\w+, "([a-z]+)"\)/g)].map((match) => match[1]);
  assert.deepEqual([...keywords].sort(), known.sort());
});

test("highlighting never changes the text", () => {
  for (const source of ['let x = "a<b\\"";  // <i>\n\n', '"open', "a & b -> 1.5e3..n", "fn f(x: int) {}"]) {
    assert.equal(plain(highlight(source)), source);
  }
  for (const file of globSync("docs/**/*.md", { cwd: new URL("../..", import.meta.url) })) {
    const source = readFileSync(new URL(`../../${file}`, import.meta.url), "utf8");
    assert.equal(plain(highlight(source)), source);
  }
  assert.equal(highlight('"<b>"'), '<span class="string">&quot;&lt;b&gt;&quot;</span>');
  assert.equal(highlight('x+`"a\n{b}`+y'), 'x+<span class="string">`&quot;a\n{b}`</span>+y');
});

test("the values in a text are code", () => {
  const show = (source) => highlight(source).replace(/<span class="(\w+)">(.*?)<\/span>/g, (_, name, text) => `${name}(${text})`);
  assert.equal(show("f'{{a{f(1)}b{x}'".replaceAll("'", '"')), "string(f&quot;{{a{)call(f)(number(1))string(}b{)xstring(}&quot;)");
  assert.equal(show("'a' + 0xff + 1_000 + 1.5e3"), "string('a') + number(0xff) + number(1_000) + number(1.5e3)");
});

test("an inline error goes to the end of its line", () => {
  const html = renderCode("a\nb\nc", [{ at: [2, 1, 1], message: "no <b>" }]);
  assert.equal(html, 'a\nb<span class="inline-error">no &lt;b&gt;</span>\nc');
});

test("a diff marks what is gone and what is new", () => {
  const show = (a, b) =>
    diff([...a], [...b], (x) => x).map(({ row, state }) => ({ same: " ", gone: "-", new: "+" })[state] + row).join("");
  assert.equal(show("abc", "abc"), " a b c");
  assert.equal(show("abcd", "axd"), " a-b-c+x d");
  assert.equal(show("", "ab"), "+a+b");
  assert.equal(show("ab", ""), "-a-b");
});

test("positions count bytes in the compiler and characters in the page", () => {
  assert.deepEqual(cutAt('let s = "é"; x', [1, 15, 1]), { before: 'let s = "é"; ', inside: "x" });
  assert.deepEqual(cutAt("\tx = 1;", [1, 2, 1]), { before: "\t", inside: "x" });
  assert.deepEqual(cutAt("", [9, 1, 0]), { before: "", inside: " " });
});

test("a program survives the way into a link and back", async () => {
  const source = 'print("héllo <&>");\n'.repeat(50);
  const packed = await pack(source);
  assert.match(packed, /^[\w-]+$/);
  assert.equal(await unpack(packed), source);
});

test("a listing without registers or positions is drawn too", () => {
  const rows = [{ text: "mov x0, <1>" }, { text: "ret", at: [3, 1, 2] }];
  const stage = { id: "asm", title: "Assembly", unit: "lines", versions: [{ count: 2, functions: [{ name: "f", rows }] }] };
  const html = renderVersion(stage, 0, true);
  assert.ok(html.includes(escapeHtml("mov x0, <1>")));
  assert.ok(!html.includes("undefined") && !html.includes("<svg"));
});

test("functions of the library are folded", () => {
  const rows = [{ text: "ret" }];
  const functions = [{ name: "script", rows }, { name: "[int].equals", imported: true, rows }];
  const html = renderVersion({ id: "ir", title: "SSA form", unit: "instructions", versions: [{ count: 2, functions }] }, 0, true);
  assert.equal(html.match(/<details/g).length, 1);
  assert.match(html, /<summary>\[int\]\.equals/);
});

test("a value is marked wherever it appears", () => {
  const rows = [{ block: "b1", note: "from b0 b1" }, { result: "%12: i64", text: "add", operands: "%1, %12" }];
  const stage = { versions: [{ functions: [{ name: "f", rows }] }] };
  const names = [...renderVersion(stage, 0, true).matchAll(/data-name="([^"]*)"/g)].map((match) => match[1]);
  assert.deepEqual(names, ["b1", "b0", "b1", "%12", "%1", "%12"]);
});

test("passes without work are listed below the last version", () => {
  const version = (text) => ({ title: "p", note: "", count: 1, functions: [{ name: "f", rows: [{ text }] }] });
  const stage = { idle: ["gvn", "dce", "gvn"], versions: [version("a"), version("b")] };
  assert.ok(!renderVersion(stage, 0, true).includes("gvn"));
  assert.match(renderVersion(stage, 1, true), /not shown: gvn, dce\./);
});

test("versions to choose from are not compared", () => {
  const version = (text) => ({ title: text, note: "", count: 1, functions: [{ name: "f", rows: [{ text }] }] });
  const stage = { alternatives: true, versions: [version("arm"), version("x86")] };
  assert.doesNotMatch(renderVersion(stage, 1, true), /arm|class="row new"/);
  assert.match(renderPipeline([{ ...stage, id: "assembly", title: "Assembly" }], null), /arm, x86/);
});

test("a stage the program did not reach cannot be opened", () => {
  const html = renderPipeline([{ id: "tree", title: "Syntax tree", unit: "nodes", versions: [] }], null);
  assert.match(html, /disabled/);
  assert.match(html, /not reached/);
});
