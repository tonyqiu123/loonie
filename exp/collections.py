"""How many collections and blocks from the system a program needs.  Usage: collections.py PROGRAM... -- VERSION..."""
import re, subprocess, sys
split = sys.argv.index("--")
for name in sys.argv[1:split]:
    for version in sys.argv[split + 1:]:
        for flags in ([], ["--no-pass", "array-room"]):
            source = f"{version}/examples/{name}.loonie"
            subprocess.run([f"{version}/build/loonie", "build", *flags, source, "-o", "counted"], check=True)
            commands = ["set breakpoint pending on", "set pagination off", "break loonie::Heap::collect", "break aligned_alloc",
                        "ignore 1 1000000", "ignore 2 1000000", "run > /dev/null", "info breakpoints"]
            out = subprocess.run(["gdb", "-batch", *[w for c in commands for w in ("-ex", c)], "./counted"], capture_output=True, text=True)
            hits = re.findall(r"already hit (\d+) time", out.stdout)
            print(f"{name:8} {version:8} {' '.join(flags) or 'with the pass':22} collections, blocks: {hits}")
            if len(hits) < 2: print(out.stdout[-600:], out.stderr[-600:])
