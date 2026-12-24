// Runs the WebAssembly build in Node: every golden program has to print the same as
// the native build, and every example of the page has to work.
//
//   LOONIE_WASM=build-web node --test tests/web/
import assert from "node:assert/strict";
import { existsSync, globSync, readFileSync } from "node:fs";
import { basename, dirname, join } from "node:path";
import { test } from "node:test";
import { fileURLToPath } from "node:url";

import { loadExamples, renderPage, wasmCompiler } from "../../web/build.mjs";

const kDefaultHeapMegabytes = 1024; // of the command line; one error message shows it
const directory = process.env.LOONIE_WASM;
const root = fileURLToPath(new URL("../..", import.meta.url));

const read = (name) => readFileSync(join(root, name), "utf8");

// The page has one file and no keyboard input. Returns what a program needs besides that,
// which can be a file in its folder that it imports.
function needs(program) {
  if (existsSync(join(root, program.replace(/\.loonie$/, ".in")))) return "it reads input";
  const folders = [...read(program).matchAll(/^import (\w+)\./gm)].map((match) => match[1]);
  const hasImport = folders.some((folder) => existsSync(join(root, dirname(program), folder)));
  return hasImport && "it has more than one file";
}

if (!directory) {
  test("the WebAssembly build", { skip: "LOONIE_WASM is not set" }, () => {});
} else {
  const compiler = await wasmCompiler(directory);

  for (const program of globSync(["tests/golden/*/*.loonie", "examples/*.loonie"], { cwd: root }).sort()) {
    test(program, { skip: needs(program) }, () => {
      const { output, exitCode } = compiler.run(read(program), basename(program), kDefaultHeapMegabytes);
      const actual = output + (exitCode ? `exit code ${exitCode}\n` : "");
      assert.equal(actual, read(program.replace(/\.loonie$/, ".out")));
    });
  }

  for (const example of loadExamples()) {
    test(`page with "${example.title}"`, () => {
      const page = renderPage(compiler, example, { stage: example.stage });
      assert.ok(page.output.length > 0);
      assert.ok(page.stage.includes('class="row'));
      const { exitCode } = compiler.run(example.source, "example.loonie");
      assert.equal(exitCode, { "type-error": 65, "stack-trace": 70 }[example.id] ?? 0);
    });
  }
}
