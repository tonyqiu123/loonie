# Loonie for VS Code

Errors while you type, types on hover, go to definition, find references, rename, completion,
an outline of the file, formatting and colors for
[Loonie](https://github.com/tonyqiu123/loonie).

Hover, definition, references, rename and completion need Loonie v0.3.0 or newer. Newer
versions than v0.3.0 also find and rename what is in the other files of the program, and open
the files of the standard library.

1. Build Loonie, or download a [release](https://github.com/tonyqiu123/loonie/releases).
2. Install the extension: `code --install-extension loonie-vscode.vsix`, with the file from the
   release.
3. Set `loonie.path` to the program, unless it is in your `PATH`.
4. Open a `.loonie` file. The play button at the top right runs it.

The extension is a thin client: it starts `loonie lsp`, which is part of the compiler,
so the editor and the compiler never disagree. Other editors can use the same server.

To build the extension from the source, run `npm ci` and `npm run package` in this
folder, and then `code --install-extension loonie.vsix`.
