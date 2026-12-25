"""Every one of the 64 starts for one inner loop behind an unconditional jump, with filler that nobody runs.
Usage: every_start.py COMPILER PROGRAM:LOOP..."""
import importlib.util, json, os, pathlib, statistics, subprocess, sys
import placed
compiler = sys.argv[1]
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
for what in sys.argv[2:]:
    name, k = what.split(":"); k = int(k)
    text = subprocess.run([f"{compiler}/build/loonie", "--dump-asm", f"exp/{name}.loonie"], capture_output=True, text=True, check=True).stdout
    lines = text.split("\n")
    first, last = placed.inner_loops(lines)[k]
    jump = max(i for i in range(first) if lines[i].startswith("  jmp"))
    assert not any(l.startswith("  j") for l in lines[jump + 1:first]), what
    rest = [l for l in lines[jump + 1:first] if not l.startswith(("  .p2align", "  .space"))]
    def code(more): return "\n".join(lines[:jump + 1] + ["  .p2align 6", f"  .space {more}, 0x90", *rest] + lines[first:])
    zero = placed.measure(code(0))[k]
    commands = {}
    for start in range(64):
        made = code((start - zero[0]) % 64)
        assert placed.measure(made)[k][0] % 64 == start
        file = f"e-{name}-{k}-{start}"
        pathlib.Path(file + ".s").write_text(made)
        subprocess.run([word.format(assembly=file + ".s", output=file) for word in link], check=True)
        commands[start] = "./" + file
    times, outputs = {c: [] for c in commands}, set()
    for _ in range(5):
        for key, command in commands.items():
            taken, out = run(command); times[key].append(taken); outputs.add(out)
    assert len(outputs) == 1, name
    print("EVERY", json.dumps({"name": name, "loop": k, "bytes": zero[1], "ms": [round(statistics.median(times[s]), 3) for s in range(64)]}), flush=True)
