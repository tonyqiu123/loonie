"""Puts one mistake into the compiler in the current folder: plant.py NAME. `none` takes it out."""
import pathlib, subprocess, sys
CANDIDATE, VECTORS = "src/opt/candidate.cpp", "src/opt/vectors.cpp"
PLANTS = {
    # The rounds that should store write the old item, and the others the new one.
    "swapped": (CANDIDATE, "isForYes ? Pick{condition, item, *old} : Pick{condition, *old, item}",
                "isForYes ? Pick{condition, *old, item} : Pick{condition, item, *old}"),
    # The old item brings back what was there before another store of the same round.
    "two-stores": (CANDIDATE, "  if (hasPicks && stores_.size() > 1) return false;\n", ""),
    # The old item comes from another index of the same array.
    "other-index": (CANDIDATE, " && offsetOf(load->args[2]) == offsetOf(store->args[2]) &&\n", " &&\n"),
    # A loop may store to an array that it reads at another index.
    "no-overlaps": (CANDIDATE, "if (other->args[0] == store->args[0]) return false;", "if (other->args[0] == store->args[0]) continue;"),
    # The old item comes from another array.
    "other-array": (CANDIDATE, "load->args[0] == store->args[0] && ", ""),
    # Only for single numbers: the branch goes the wrong way.
    "wrong-way": (VECTORS, "pick->yes == instr.args[3]", "pick->yes != instr.args[3]"),
}
if __name__ == "__main__":
    subprocess.run(["git", "checkout", "-q", "--", "src"], check=True)
    for name in [] if sys.argv[1] == "none" else sys.argv[1:]:
        file, old, new = PLANTS[name]
        text = pathlib.Path(file).read_text()
        assert text.count(old) == 1, (name, text.count(old))
        pathlib.Path(file).write_text(text.replace(old, new))
