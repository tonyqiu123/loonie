# Loonie for VS Code

Errors while you type, an outline of the file, formatting and colors for
[Loonie](https://github.com/tonyqiu123/loonie).

Types on hover, go to definition, find references, rename and completion are not in v0.2.0.
They are planned for v0.3.0.

1. Build Loonie, or download a release.
2. Set `loonie.path` to the program, unless it is in your `PATH`.
3. Open a `.loonie` file. The play button at the top right runs it.

The extension is a thin client: it starts `loonie lsp`, which is part of the compiler,
so the editor and the compiler never disagree. Other editors can use the same server.

To build the extension from the source, run `npm ci` and `npm run package` in this
folder, and then `code --install-extension loonie.vsix`.
