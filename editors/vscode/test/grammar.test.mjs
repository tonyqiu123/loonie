// The grammar has to agree with the lexer: in every program of the repository, each
// token gets a scope that fits what the compiler says about it.
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { globSync, readFileSync } from "node:fs";
import { createRequire } from "node:module";
import { join, resolve } from "node:path";
import { test } from "node:test";

const require = createRequire(import.meta.url);
const oniguruma = require("vscode-oniguruma");
const { INITIAL, Registry, parseRawGrammar } = require("vscode-textmate");

const root = resolve(import.meta.dirname, "../../..");
const loonie = resolve(process.env.LOONIE ?? join(root, "build/loonie"));
const grammarFile = join(import.meta.dirname, "../syntaxes/loonie.tmLanguage.json");

const scopeOf = {
  keyword: /^(keyword|constant\.language)/,
  name: /^(variable|entity|support)/,
  int: /^constant\.numeric/,
  float: /^constant\.numeric/,
  char: /^string\.quoted\.single|^constant\.character\.escape/,
  string: /^string|^punctuation\.section\.embedded|^constant\.character\.escape/,
};

async function loadGrammar() {
  await oniguruma.loadWASM(readFileSync(require.resolve("vscode-oniguruma/release/onig.wasm")));
  const registry = new Registry({
    onigLib: Promise.resolve({
      createOnigScanner: (patterns) => new oniguruma.OnigScanner(patterns),
      createOnigString: (text) => new oniguruma.OnigString(text),
    }),
    loadGrammar: async () => parseRawGrammar(readFileSync(grammarFile, "utf8"), grammarFile),
  });
  return registry.loadGrammar("source.loonie");
}

// The innermost scope of every character, line by line.
function scopes(grammar, source) {
  let stack = INITIAL;
  return source.split("\n").map((line) => {
    const { tokens, ruleStack } = grammar.tokenizeLine(line, stack);
    stack = ruleStack;
    return Array.from(line, (_, i) => tokens.find((t) => i < t.endIndex).scopes.at(-1));
  });
}

test("the grammar agrees with the lexer", async () => {
  const grammar = await loadGrammar();
  const files = globSync("{examples,bench,std,web/examples,tests/golden/programs}/**/*.loonie", { cwd: root });
  assert.ok(files.length > 30);
  for (const file of files) {
    const source = readFileSync(join(root, file), "utf8");
    // The compiler counts bytes, so other characters would need a conversion.
    if (/[^\x00-\x7f]/.test(source)) continue;
    const { stdout } = spawnSync(loonie, ["explain", join(root, file)], { encoding: "utf8", maxBuffer: 1 << 28 });
    const lines = scopes(grammar, source);
    for (const { at: [line, column], kind, text } of JSON.parse(stdout).stages[0].versions[0].tokens) {
      const wanted = scopeOf[kind];
      const scope = lines[line - 1]?.[column - 1];
      if (wanted) assert.match(scope, wanted, `${file}:${line}:${column}: ${kind} ${text}`);
    }
  }
});
