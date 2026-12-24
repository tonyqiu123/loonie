#!/usr/bin/env python3
"""Checks that the docs still fit the code, and that every compile error is documented.

  check_refs.py [LOONIE] [--fix]

A link looks like [`name` src/file.cpp:12](../src/file.cpp#L12), and line 12 of that
file must contain `name`. With --fix, a link that has drifted is moved to the
nearest line that does.

With the path of the compiler, dumps are checked too. A block after a comment such as
<!-- loonie --dump-ir FILE --> must be part of what that command prints. A line with only
... stands for lines that were left out.
"""
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).parent.parent
LINK = re.compile(r"\[`([^`]+)`(\s)([\w./]+):(\d+)\]\(\.\./[\w./]+#L\d+\)")
DUMP = re.compile(r"^<!-- loonie (.*?) -->\n+```\n(.*?)^```$", re.S | re.M)


def undocumented_errors():
    codes = re.findall(r'X\(\w+, "(E\d+)"\)', (ROOT / "src/diagnostics.h").read_text())
    documented = re.findall(r"^## (E\d+): ", (ROOT / "docs/language/errors.md").read_text(), re.M)
    return sorted(set(codes) ^ set(documented))


def contains(output, dump):
    at = 0
    for part in re.split(r"^\.\.\.\n", dump, flags=re.M):
        at = output.find(part, at)
        if at < 0:
            return False
        at += len(part)
    return True


def wrong_dumps(loonie):
    for doc in sorted(ROOT.glob("docs/*.md")):
        for command, dump in DUMP.findall(doc.read_text()):
            result = subprocess.run([loonie, *command.split()], cwd=ROOT, capture_output=True, text=True)
            if not contains(result.stdout + result.stderr, dump):
                yield f"{doc.name}: loonie {command} does not print this:\n{dump}"


def main():
    fix = "--fix" in sys.argv
    compilers = [arg for arg in sys.argv[1:] if arg != "--fix"]
    problems = count = 0
    for doc in sorted(ROOT.glob("docs/*.md")):

        def check(match):
            nonlocal problems, count
            name, gap, file, line = match[1], match[2], match[3], int(match[4])
            count += 1
            source = (ROOT / file).read_text().splitlines()
            found = [i for i, text in enumerate(source, 1) if name in text]
            if line in found:
                return f"[`{name}`{gap}{file}:{line}](../{file}#L{line})"
            problems += 1
            print(f"{doc.name}: {name} is not at {file}:{line}, it is at {found or 'no line'}")
            if found:
                line = min(found, key=lambda i: abs(i - line))
            return f"[`{name}`{gap}{file}:{line}](../{file}#L{line})"

        text = LINK.sub(check, doc.read_text())
        if fix:
            doc.write_text(text)
    print(f"{count} links, {problems} {'moved' if fix else 'wrong'}")
    errors = undocumented_errors()
    for code in errors:
        print(f"{code} is not in both src/diagnostics.h and docs/language/errors.md")
    dumps = [dump for loonie in compilers for dump in wrong_dumps(pathlib.Path(loonie).resolve())]
    print("\n".join(dumps), end="")
    return 1 if errors or dumps or (problems and not fix) else 0


if __name__ == "__main__":
    sys.exit(main())
