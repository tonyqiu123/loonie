// Connects VS Code to `loonie lsp`. Everything about the language is in the server.

const vscode = require("vscode");
const { LanguageClient } = require("vscode-languageclient/node");

let client;

const command = () => vscode.workspace.getConfiguration("loonie").get("path");

async function start() {
  const server = { command: command(), args: ["lsp"] };
  client = new LanguageClient("loonie", "Loonie", server, {
    documentSelector: [{ language: "loonie" }],
  });
  try {
    await client.start();
  } catch {
    const choice = await vscode.window.showErrorMessage(
      `Cannot start "${server.command} lsp". Set loonie.path to the loonie program.`,
      "Open Settings",
    );
    if (choice) vscode.commands.executeCommand("workbench.action.openSettings", "loonie.path");
  }
}

async function restart() {
  await client?.stop().catch(() => {}); // it may never have started
  await start();
}

async function runFile() {
  const document = vscode.window.activeTextEditor?.document;
  if (!document || !(await document.save())) return;
  const task = new vscode.Task(
    { type: "loonie" },
    vscode.TaskScope.Workspace,
    "run",
    "loonie",
    new vscode.ProcessExecution(command(), [document.fileName]),
  );
  task.presentationOptions = { clear: true };
  await vscode.tasks.executeTask(task);
}

exports.activate = async (context) => {
  context.subscriptions.push(
    vscode.commands.registerCommand("loonie.run", runFile),
    vscode.commands.registerCommand("loonie.restart", restart),
    vscode.workspace.onDidChangeConfiguration((event) => {
      if (event.affectsConfiguration("loonie.path")) restart();
    }),
  );
  await start();
};

exports.deactivate = () => client?.stop();
