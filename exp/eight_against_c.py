"""Runs v0.7.0's own bench/run.py, but only native code against clang -O2, the same without
vector instructions, gcc -O2 and CPython."""
import json, sys
sys.path.insert(0, "release/bench")
import run
gcc = ["gcc", "-O2", "-ffp-contract=off"]
run.OTHERS = [c for c in run.OTHERS if c.id in ("c", "scalar", "cpython")] + [
    run.Column("gcc", "gcc", " ".join(gcc), "{}.c", ["{output}"],
               assembly=[*gcc, "-S", "{source}", "-o", "-"],
               link=["gcc", "{assembly}", "-o", "{output}", "-lm"], version=["gcc", "--version"])]
sys.argv = ["run.py", "--json", "eight.json"]
run.main()
print("RAW " + json.dumps(json.load(open("eight.json"))))
