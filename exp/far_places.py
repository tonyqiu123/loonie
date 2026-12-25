"""A program with the same machine code in several versions of Loonie: does its time depend on where the
code lies beyond its cache line, or on where the stack starts? Usage: far_places.py PROGRAM VERSION..."""
import importlib.util, json, os, pathlib, re, statistics, subprocess, sys
program, versions = sys.argv[1], sys.argv[2:]
FUNCTION = re.compile(r"^  \.p2align 6\n(?=_?loonie_fn_)", re.M)
CODE = [64 * i for i in range(24)]            # bytes in front of the first function only
STACK = [16 * i for i in range(16)]           # bytes more in the environment
def run(command, stack):
    child = subprocess.Popen(command, stdout=subprocess.PIPE, env={"PATH": "/usr/bin", "PAD": "x" * (1 + stack)})
    out = child.stdout.read()
    _, status, usage = os.wait4(child.pid, 0)
    child.returncode = os.waitstatus_to_exitcode(status)
    assert child.returncode == 0, command
    return (usage.ru_utime + usage.ru_stime) * 1000, out
commands, where = {}, {}
for version in versions:
    spec = importlib.util.spec_from_file_location("places", f"{version}/bench/places.py")
    places = importlib.util.module_from_spec(spec); spec.loader.exec_module(places)
    link = places.link_loonie(f"{version}/build/loonie")
    text = subprocess.run([f"{version}/build/loonie", "--dump-asm", f"exp/{program}.loonie"], capture_output=True, text=True, check=True).stdout
    for shift in CODE:
        file = f"{program}-far-{version}-{shift}"
        pathlib.Path(file + ".s").write_text(FUNCTION.sub(f"  .p2align 6\n  .space {shift}\n" if shift else "  .p2align 6\n", text, count=1))
        subprocess.run([word.format(assembly=file + ".s", output=file) for word in link], check=True)
        commands[version, shift] = ["./" + file]
    names = subprocess.run(["nm", f"{program}-far-{version}-0"], capture_output=True, text=True).stdout
    where[version] = re.search(r"^([0-9a-f]+) . loonie_text$", names, re.M)[1]
print("the code starts at", where, flush=True)
def table(what, keys):
    times, outputs = {k: [] for k in keys}, set()
    for _ in range(5):
        for key in keys:
            taken, out = run(commands[key[0], key[1]], key[2])
            times[key].append(taken); outputs.add(out)
    assert len(outputs) == 1
    for version in versions:
        row = [statistics.median(times[k]) for k in keys if k[0] == version]
        print(f"FAR {program} {what:5} {version:6} mean {statistics.mean(row):7.2f}  least {min(row):7.2f}  most {max(row):7.2f}  |", " ".join(f"{t:.1f}" for t in row), flush=True)
for near in (0,):
    table("code", [(v, s, 0) for v in versions for s in CODE])
    table("stack", [(v, 0, s) for v in versions for s in STACK])
