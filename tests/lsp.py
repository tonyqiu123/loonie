#!/usr/bin/env python3
"""Talks to `loonie lsp` through its standard input and output, as an editor does.

The answers themselves are tested in tests/unit/lsp_test.cpp. This is about the process:
messages in pieces, more than one at a time, broken ones, and how it ends.

  lsp.py LOONIE
"""
import atexit
import json
import os
import pathlib
import subprocess
import sys
import tempfile
from urllib.parse import urlparse
from urllib.request import url2pathname

import programs

URI = "file:///test.loonie"


def frame(message):
    body = json.dumps(message, ensure_ascii=False).encode()
    return b"Content-Length: %d\r\n\r\n" % len(body) + body


def request(number, method, **params):
    return frame({"jsonrpc": "2.0", "id": number, "method": method, "params": params})


def notification(method, **params):
    return frame({"jsonrpc": "2.0", "method": method, "params": params})


def read(stream):
    length = 0
    while (line := stream.readline().strip()):
        name, value = line.split(b":")
        if name.lower() == b"content-length":
            length = int(value)
    return json.loads(stream.read(length)) if length else None


class Server:
    def __init__(self, command, cache="/nowhere"):
        self.process = programs.start([command, "lsp"], timeout=60, stdin=subprocess.PIPE,
                                      stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                      env={**os.environ, "XDG_CACHE_HOME": str(cache)})
        atexit.register(self.process.kill)

    def send(self, data):
        self.process.stdin.write(data)
        self.process.stdin.flush()

    def receive(self):
        return read(self.process.stdout)

    def answer(self):
        """The next message that is not about errors."""
        while "id" not in (message := self.receive()):
            pass
        return message

    def finish(self):
        self.process.stdin.close()
        return self.process.wait(timeout=10)


def expect(condition, value):
    if not condition:
        sys.exit(f"unexpected answer: {value}")


def imports(server):
    """A name from another file leads there, and an error in that file shows at the import."""
    with tempfile.TemporaryDirectory(prefix="loonie lsp ") as name:
        folder = pathlib.Path(name).resolve()
        (folder / "lib").mkdir()
        library = folder / "lib/units.loonie"
        library.write_text("fn half(x: int) -> int { return x / 2; }\n")
        document = {"uri": (folder / "main.loonie").as_uri(), "languageId": "loonie", "version": 1}
        text = "import lib.units;\nprint(units.half(4));\n"
        server.send(notification("textDocument/didOpen", textDocument={**document, "text": text}))
        answer = server.receive()
        expect(answer["params"]["diagnostics"] == [], answer)
        server.send(request(10, "textDocument/definition", textDocument=document,
                            position={"line": 1, "character": 14}))
        answer = server.receive()
        expect(answer["result"]["uri"] == library.as_uri(), answer)
        expect(answer["result"]["range"]["start"] == {"line": 0, "character": 3}, answer)

        library.write_text("fn half(x: int) -> int {\n  return 0.5;\n}\n")
        server.send(notification("textDocument/didChange", textDocument=document,
                                 contentChanges=[{"text": text}]))
        answer = server.receive()
        [error] = answer["params"]["diagnostics"]
        expect(error["range"]["start"] == {"line": 0, "character": 11}, answer)
        expect(error["message"].startswith("lib/units.loonie:2: "), answer)

        # It is the import of that file, however it is written.
        (folder / "lib/fine.loonie").write_text("fn f() {}\n")
        text = "import lib.fine;\nimport lib.units { half };\nhalf(4);\n"
        server.send(notification("textDocument/didChange", textDocument=document,
                                 contentChanges=[{"text": text}]))
        answer = server.receive()
        [error] = answer["params"]["diagnostics"]
        expect(error["range"]["start"] == {"line": 1, "character": 11}, answer)


def imports_from_a_subfolder(command):
    """An open file is not always the main one. Imports are found up to the open folder."""
    with tempfile.TemporaryDirectory(prefix="loonie lsp ") as name:
        folder = pathlib.Path(name).resolve()
        (folder / "lib").mkdir()
        library = folder / "lib/units.loonie"
        library.write_text("// Units.\n\nfn half(x: int) -> int { return x / 2; }\n")
        document = {"uri": (folder / "lib/more.loonie").as_uri()}
        text = "import lib.units;\nfn quarter(x: int) -> int { return units.half(units.half(x)); }\n"
        server = Server(command)
        server.send(request(1, "initialize", rootUri=folder.as_uri(), capabilities={}))
        server.receive()
        server.send(notification("textDocument/didOpen", textDocument={**document, "text": text}))
        answer = server.receive()
        expect(answer["params"]["diagnostics"] == [], answer)
        on_module = {"textDocument": document, "position": {"line": 1, "character": 37}}
        server.send(request(2, "textDocument/definition", **on_module))
        answer = server.receive()
        expect(answer["result"]["uri"] == library.as_uri(), answer)
        server.send(request(3, "textDocument/hover", **on_module))
        answer = server.receive()
        expect(answer["result"]["contents"]["value"].endswith("```\nUnits.\n"), answer)
        server.finish()


def a_program_of_several_files(command):
    """The methods of a type can be in other files than the type. A file is checked as a part of
    the program that it belongs to, with what the editor has not saved yet."""
    with tempfile.TemporaryDirectory(prefix="loonie lsp ") as name:
        folder = pathlib.Path(name).resolve()
        files = {
            "main.loonie": "import lib.stack { Stack };\nimport lib.twice;\nimport lib.more;\n"
                           "print(Stack([1]).twice());\n",
            "lib/stack.loonie": "struct Stack { items: [int] }\n",
            "lib/more.loonie": "import lib.stack { Stack };\n"
                               "impl Stack { fn size(self) -> int { return len(self.items); } }\n",
            "lib/twice.loonie": "import lib.stack { Stack };\n"
                                "impl Stack { fn twice(self) -> int { return self.size() * 2; } }\n",
            # Not the start of the program, although it imports a part of it.
            "a_test.loonie": "import lib.twice;\nimport lib.stack { Stack };\nimport lib.more;\n",
        }
        (folder / "lib").mkdir()
        for path, text in files.items():
            (folder / path).write_text(text)

        server = Server(command)
        server.send(request(1, "initialize", rootUri=folder.as_uri(), capabilities={}))
        server.receive()

        def document(path):
            return {"uri": (folder / path).as_uri()}

        def change(path, text):
            server.send(notification("textDocument/didChange", textDocument=document(path),
                                     contentChanges=[{"text": text}]))
            return server.receive()["params"]

        for path in ["lib/twice.loonie", "lib/more.loonie"]:
            server.send(notification("textDocument/didOpen",
                                     textDocument={**document(path), "text": files[path]}))
            answer = server.receive()["params"]
            expect(answer == {**document(path), "diagnostics": []}, answer)
        server.send(request(2, "textDocument/definition", textDocument=document("lib/twice.loonie"),
                            position={"line": 1, "character": 50}))
        # It was checked before the other file was opened, so its errors come once more.
        expect(server.receive()["params"]["diagnostics"] == [], "stale")
        answer = server.receive()
        expect(answer["result"]["uri"] == document("lib/more.loonie")["uri"], answer)

        # A rename changes every file that has the name, also those that are not open, and the
        # test, which is a program of its own.
        on_struct = {"textDocument": document("lib/twice.loonie"),
                     "position": {"line": 1, "character": 6}}
        server.send(request(4, "textDocument/references", **on_struct,
                            context={"includeDeclaration": True}))
        found = sorted(place["uri"].rsplit("/", 1)[1] for place in server.receive()["result"])
        expect(found == ["a_test.loonie"] + ["main.loonie"] * 2 + ["more.loonie"] * 2 +
               ["stack.loonie"] + ["twice.loonie"] * 2, found)
        server.send(request(5, "textDocument/rename", **on_struct, newName="Pile"))
        answer = server.receive()
        changes = answer["result"]["changes"]
        expect(changes[document("a_test.loonie")["uri"]] ==
               [{"range": {"start": {"line": 1, "character": 19},
                           "end": {"line": 1, "character": 24}}, "newText": "Pile"}], answer)
        expect(sorted(map(len, changes.values())) == [1, 1, 2, 2, 2], answer)
        server.send(request(6, "textDocument/rename", **on_struct, newName="len"))
        expect("error" in server.receive(), "a function has this name")

        # An import with braces leads to its file, too.
        server.send(request(7, "textDocument/definition", textDocument=document("lib/twice.loonie"),
                            position={"line": 0, "character": 13}))
        answer = server.receive()
        expect(answer["result"]["uri"] == document("lib/stack.loonie")["uri"], answer)

        # The method gets another name, and nothing is saved.
        answer = change("lib/more.loonie", files["lib/more.loonie"].replace("size", "count"))
        expect(answer == {**document("lib/more.loonie"), "diagnostics": []}, answer)
        server.send(notification("textDocument/didSave", textDocument=document("lib/more.loonie")))
        answer = server.receive()["params"]
        expect(answer["uri"] == document("lib/twice.loonie")["uri"], answer)
        [error] = answer["diagnostics"]
        expect(error["message"].startswith("Stack has no method 'size'"), error)

        # Without the open file, the one on disk counts again.
        server.send(notification("textDocument/didClose", textDocument=document("lib/more.loonie")))
        answer = server.receive()["params"]
        expect(answer == {**document("lib/more.loonie"), "diagnostics": []}, answer)
        server.send(request(3, "textDocument/documentSymbol",
                            textDocument=document("lib/twice.loonie")))
        answer = server.receive()["params"]
        expect(answer == {**document("lib/twice.loonie"), "diagnostics": []}, answer)
        server.receive()
        server.finish()


def the_library(command):
    """Names of the library lead to a copy on disk, and the editor can open it."""
    with tempfile.TemporaryDirectory(prefix="loonie lsp ") as name:
        folder = pathlib.Path(name).resolve()
        server = Server(command, cache=folder / "cache")
        server.send(request(1, "initialize", rootUri=folder.as_uri(), capabilities={}))
        server.receive()
        document = {"uri": (folder / "main.loonie").as_uri()}
        text = "import std.math;\nprint([1].map(fn(x) => x), math.gcd(4, 6));\n"
        server.send(notification("textDocument/didOpen", textDocument={**document, "text": text}))
        server.receive()
        for character, file, line in [(10, "prelude/arrays", "  fn map<"), (32, "math", "fn gcd(")]:
            server.send(request(2, "textDocument/definition", textDocument=document,
                                position={"line": 1, "character": character}))
            answer = server.answer()["result"]
            path = pathlib.Path(url2pathname(urlparse(answer["uri"]).path))
            expect(path.is_relative_to(folder / "cache"), answer)
            expect(str(path).endswith(f"/std/{file}.loonie"), answer)
            library = path.read_text()
            expect(library.split("\n")[answer["range"]["start"]["line"]].startswith(line), answer)

            # It has functions that only the library can declare, and is still without errors.
            opened = {"uri": answer["uri"]}
            server.send(notification("textDocument/didOpen",
                                     textDocument={**opened, "text": library}))
            expect(server.receive()["params"] == {**opened, "diagnostics": []}, opened)
            server.send(notification("textDocument/didChange", textDocument=opened,
                                     contentChanges=[{"text": library + "fn f() -> int {}\n"}]))
            [error] = server.receive()["params"]["diagnostics"]
            expect(error["range"]["start"]["line"] == library.count("\n"), error)
            server.send(notification("textDocument/didClose", textDocument=opened))
            server.receive()
        server.finish()


def main():
    # Somebody who tries it by hand should not be left waiting.
    usage = programs.run([sys.argv[1], "lsp", "--help"], timeout=10, text=True)
    expect(usage.returncode == 0 and usage.stdout.startswith("usage: loonie lsp"), usage)

    server = Server(sys.argv[1])
    server.send(request(1, "initialize", capabilities={}))
    answer = server.receive()
    expect(answer["id"] == 1 and answer["result"]["capabilities"]["hoverProvider"], answer)
    server.send(notification("initialized"))

    # In pieces, in the middle of the header, of the text, and of a character.
    text = 'print("\u00e9\U0001f986" + 1);\n'
    opened = notification("textDocument/didOpen", textDocument={"uri": URI, "text": text})
    half = opened.index("\U0001f986".encode()) + 2
    for piece in (opened[:9], opened[9:half], opened[half:]):
        server.send(piece)
    answer = server.receive()
    [error] = answer["params"]["diagnostics"]
    expect(error["code"] == "E302" and error["range"]["start"]["character"] == 12, answer)

    # Two at once, the first of which nobody can read.
    server.send(b"Content-Length: 3\r\n\r\n{x}" + request(2, "textDocument/formatting",
                                                       textDocument={"uri": URI}))
    answer = server.receive()
    expect(answer["id"] == 2 and answer["result"] is None, answer)

    imports(server)
    imports_from_a_subfolder(sys.argv[1])
    a_program_of_several_files(sys.argv[1])
    the_library(sys.argv[1])

    server.send(request(3, "shutdown") + notification("exit"))
    answer = server.receive()
    expect(answer == {"jsonrpc": "2.0", "id": 3, "result": None}, answer)
    expect(server.finish() == 0, "the exit code after a shutdown")

    # An editor that crashed says nothing. The server must not stay.
    expect(Server(sys.argv[1]).finish() == 1, "the exit code without a shutdown")
    print("ok")


if __name__ == "__main__":
    main()
