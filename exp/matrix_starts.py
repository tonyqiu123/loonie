"""Every start for the loops that multiply pairs of floats, with filler that nobody runs.
Usage: matrix_starts.py COMPILER PROGRAM..."""
import importlib.util, json, os, pathlib, re, statistics, subprocess, sys
import placed
compiler, names = sys.argv[1], sys.argv[2:]
print(" ".join(subprocess.run("lscpu | grep 'Model name'", shell=True, capture_output=True, text=True).stdout.split()), flush=True)
spec = importlib.util.spec_from_file_location("places", f"{compiler}/bench/places.py")
places = importlib.util.module_from_spec(spec); spec.loader.exec_module(places)
link = places.link_loonie(f"{compiler}/build/loonie")
def run(command):
    child = subprocess.Popen([command], stdout=subprocess.PIPE)
    out = child.stdout.read()
    _, status, usage = os.wait4(child.pid, 0)
    child.returncode = os.waitstatus_to_exitcode(status)
    assert child.returncode == 0, command
    return (usage.ru_utime + usage.ru_stime) * 1000, out
for name in names:
    text = subprocess.run([f"{compiler}/build/loonie", "--dump-asm", f"exp/{name}.loonie"], capture_output=True, text=True, check=True).stdout
    lines = text.split("\n")
    loops = placed.inner_loops(lines)
    commands, sizes = {}, {}
    for k, (first, last) in enumerate(loops):
        if not any("mulpd" in l for l in lines[first:last]): continue
        jump = max(i for i in range(first) if lines[i].startswith("  jmp"))
        if any(l.startswith("  j") for l in lines[jump + 1:first]): print(name, k, "has no gap"); continue
        rest = [l for l in lines[jump + 1:first] if not l.startswith(("  .p2align", "  .space"))]
        def code(more): return "\n".join(lines[:jump + 1] + ["  .p2align 6", f"  .space {more}, 0x90", *rest] + lines[first:])
        zero = placed.measure(code(0))[k]
        sizes[k] = zero[1]
        for start in range(0, 64, 4):
            made = code((start - zero[0]) % 64)
            assert placed.measure(made)[k][0] % 64 == start
            file = f"m-{name}-{k}-{start}"
            pathlib.Path(file + ".s").write_text(made)
            subprocess.run([word.format(assembly=file + ".s", output=file) for word in link], check=True)
            commands[k, start] = "./" + file
    times, outputs = {c: [] for c in commands}, set()
    for _ in range(11):
        for key, command in commands.items():
            taken, out = run(command); times[key].append(taken); outputs.add(out)
    assert len(outputs) == 1, name
    for k in sizes:
        print("START", json.dumps({"name": name, "loop": k, "bytes": sizes[k], "instructions": 0, "ms": [round(statistics.median(times[k, s]), 3) for s in range(0, 64, 4)]}), flush=True)
