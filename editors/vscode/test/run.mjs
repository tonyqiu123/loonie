// Starts a real VS Code with the extension and runs suite.js inside it.
import { mkdtempSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { runTests } from "@vscode/test-electron";

await runTests({
  extensionDevelopmentPath: resolve(import.meta.dirname, ".."),
  extensionTestsPath: join(import.meta.dirname, "suite.js"),
  launchArgs: ["--disable-extensions", "--user-data-dir", mkdtempSync(join(tmpdir(), "vscode-"))],
});
