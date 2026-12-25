"""Moves one inner loop at a time through its cache line, with all others at a good place.
Usage: loop_starts.py VERSION PROGRAM..."""
import importlib.util, json, os, pathlib, re, statistics, subprocess, sys
import placed
version, names = sys.argv[1], sys.argv[2:]
print(" ".join(subprocess.run("lscpu | grep 'Model name'", shell=True, capture_output=True, text=True).stdout.split()), flush=True)
spec = importlib.util.spec_from_file_location("places", f"{version}/bench/places.py")
places = importlib.util.module_from_spec(spec); spec.loader.exec_module(places)
link = places.link_loonie(f"{version}/build/loonie")
def run(command):
    child = subprocess.Popen(command, stdout=subprocess.PIPE)
    out = child.stdout.read()
    _, status, usage = os.wait4(child.pid, 0)
    child.returncode = os.waitstatus_to_exitcode(status)
    assert child.returncode == 0, command
    return (usage.ru_utime + usage.ru_stime) * 1000, out
for name in names:
    text = subprocess.run([f"{version}/build/loonie", "--dump-asm", f"exp/{name}.loonie"], capture_output=True, text=True, check=True).stdout
    loops = [(start % 64, length, len(codes)) for start, length, codes in placed.measure(text)]
    commands = {}
    for k in range(min(len(loops), 5)):
        for start in range(0, 64, 4):
            code = placed.place(text, "few", (k, f"at{start}"))
            where = placed.measure(code)[k][0] % 64
            assert where == start, (name, k, start, where)
            file = f"{name}-start-{k}-{start}"
            pathlib.Path(file + ".s").write_text(code)
            subprocess.run([word.format(assembly=file + ".s", output=file) for word in link], check=True)
            commands[k, start] = ["./" + file]
    times, outputs = {c: [] for c in commands}, set()
    for _ in range(5):
        for key, command in commands.items():
            taken, out = run(command)
            times[key].append(taken); outputs.add(out)
    assert len(outputs) == 1, name
    for k in range(min(len(loops), 5)):
        row = [round(statistics.median(times[k, s]), 3) for s in range(0, 64, 4)]
        print("START", json.dumps({"name": name, "loop": k, "bytes": loops[k][1], "instructions": loops[k][2], "ms": row}), flush=True)
    for k, start in commands:
        for file in (f"{name}-start-{k}-{start}", f"{name}-start-{k}-{start}.s"): os.remove(file)
