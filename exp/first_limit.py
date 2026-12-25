"""Lets the environment move the first limit of the collector.  Usage: first_limit.py VERSION..."""
import pathlib, sys
for version in sys.argv[1:]:
    file = pathlib.Path(version) / "src/heap.cpp"
    text = file.read_text()
    old = "  nextCollection_ = limitFor(0);\n"
    assert text.count(old) == 1
    file.write_text(text.replace(old, old + '  if (const char* more = std::getenv("FIRST_LIMIT")) nextCollection_ += std::atoll(more);\n').replace("#include <algorithm>", "#include <algorithm>\n#include <cstdlib>", 1))
