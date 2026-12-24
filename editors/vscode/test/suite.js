// Runs inside VS Code, where it does what a user would do. LOONIE is the program.
const assert = require("node:assert/strict");
const { mkdtempSync, writeFileSync } = require("node:fs");
const { tmpdir } = require("node:os");
const { join } = require("node:path");
const vscode = require("vscode");

async function until(what, condition) {
  for (let i = 0; i < 200; ++i) {
    if (await condition()) {
      console.log(`ok      ${what}`);
      return;
    }
    await new Promise((done) => setTimeout(done, 100));
  }
  throw new Error(`waited in vain: ${what}`);
}

exports.run = async () => {
  await vscode.workspace.getConfiguration("loonie").update("path", process.env.LOONIE, true);
  const file = join(mkdtempSync(join(tmpdir(), "loonie-")), "test.loonie");
  writeFileSync(file, "struct P { x: int }\nlet p = P(1);\nprint( p.y );\n");
  const document = await vscode.workspace.openTextDocument(file);
  const editor = await vscode.window.showTextDocument(document);
  assert.equal(document.languageId, "loonie");

  const errors = () => vscode.languages.getDiagnostics(document.uri);
  await until("an unknown field is an error", () => errors()[0]?.code === "E205");
  assert.equal(errors()[0].range.start.line, 2);

  await editor.edit((edit) => edit.replace(new vscode.Range(2, 9, 2, 10), "x"));
  await until("the error is gone after the fix", () => errors().length === 0);

  await vscode.commands.executeCommand("editor.action.formatDocument");
  await until("the file is formatted", () => document.lineAt(2).text === "print(p.x);");

  const symbols = await vscode.commands.executeCommand("vscode.executeDocumentSymbolProvider", document.uri);
  assert.deepEqual(symbols.map((symbol) => symbol.name), ["P", "p"]);
  console.log("ok      the outline has the declarations");
};
