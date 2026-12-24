#!/usr/bin/env python3
"""Checks the source links in the docs, and that every compile error is documented.

A link looks like [`name` src/file.cpp:12](../src/file.cpp#L12), and line 12 of that
file must contain `name`. With --fix, a link that has drifted is moved to the
nearest line that does.
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).parent.parent
LINK = re.compile(r"\[`([^`]+)` (src/[\w./]+):(\d+)\]\(\.\./src/[\w./]+#L\d+\)")


def undocumented_errors():
    codes = re.findall(r'X\(\w+, "(E\d+)"\)', (ROOT / "src/diagnostics.h").read_text())
    documented = re.findall(r"^## (E\d+): ", (ROOT / "docs/language/errors.md").read_text(), re.M)
    return sorted(set(codes) ^ set(documented))


def main():
    fix = "--fix" in sys.argv
    problems = count = 0
    for doc in sorted(ROOT.glob("docs/*.md")):

        def check(match):
            nonlocal problems, count
            name, file, line = match[1], match[2], int(match[3])
            count += 1
            source = (ROOT / file).read_text().splitlines()
            found = [i for i, text in enumerate(source, 1) if name in text]
            if line in found:
                return f"[`{name}` {file}:{line}](../{file}#L{line})"
            problems += 1
            print(f"{doc.name}: {name} is not at {file}:{line}, it is at {found or 'no line'}")
            if found:
                line = min(found, key=lambda i: abs(i - line))
            return f"[`{name}` {file}:{line}](../{file}#L{line})"

        text = LINK.sub(check, doc.read_text())
        if fix:
            doc.write_text(text)
    print(f"{count} links, {problems} {'moved' if fix else 'wrong'}")
    errors = undocumented_errors()
    for code in errors:
        print(f"{code} is not in both src/diagnostics.h and docs/language/errors.md")
    return 1 if errors or (problems and not fix) else 0


if __name__ == "__main__":
    sys.exit(main())
