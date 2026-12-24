# Loonie for VS Code

Errors while you type, types on hover, go to definition, find references, rename, completion,
an outline of the file, formatting and colors for
[Loonie](https://github.com/tonyqiu123/loonie).

Hover, definition, references, rename and completion are newer than v0.2.0. Until v0.3.0 is
released, they need a Loonie that you build yourself.

1. Build Loonie, or download a [release](https://github.com/tonyqiu123/loonie/releases).
2. Install the extension: `code --install-extension loonie-vscode.vsix`. Releases have this file
   from v0.3.0 on. Until then, build it as described below.
3. Set `loonie.path` to the program, unless it is in your `PATH`.
4. Open a `.loonie` file. The play button at the top right runs it.

The extension is a thin client: it starts `loonie lsp`, which is part of the compiler,
so the editor and the compiler never disagree. Other editors can use the same server.

To build the extension from the source, run `npm ci` and `npm run package` in this
folder, and then `code --install-extension loonie.vsix`.
