"""How the time of a program depends on where its loops start: every program is built at SHIFTS places
and measured in turns. Usage: loop_map.py VERSION [--steps=4] [--only=a,b]
Prints JSON: the times, and every loop without a loop inside with its place and its instructions."""
import importlib.util, json, os, pathlib, re, statistics, subprocess, sys
version = [a for a in sys.argv[1:] if not a.startswith("--")][0]
option = lambda name, default: next((a.split("=")[1] for a in sys.argv if a.startswith(f"--{name}=")), default)
SHIFTS = range(0, 64, int(option("steps", 4)))
only = option("only", "").split(",") if option("only", "") else None
FUNCTION = re.compile(r"^  \.p2align 6\n(?=_?loonie_fn_)", re.M)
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
def symbols(file):
    out = {}
    for line in subprocess.run(["nm", file], capture_output=True, text=True, check=True).stdout.splitlines():
        words = line.split()
        if len(words) == 3: out[words[2]] = int(words[0], 16)
    return out
def loops(file):
    """The innermost loops of the program itself: start, end, and the instructions."""
    names = symbols(file)
    text = subprocess.run(["objdump", "-d", "--no-show-raw-insn", "-M", "intel" if os.uname().machine == "x86_64" else "no-aliases",
                           f"--start-address={names['loonie_text']}", f"--stop-address={names['loonie_text_end']}", file],
                          capture_output=True, text=True, check=True).stdout
    code = [(int(m[1], 16), " ".join(m[2].split())) for m in re.finditer(r"^ *([0-9a-f]+):\t(.*)$", text, re.M)]
    ends = {code[i][0]: code[i + 1][0] if i + 1 < len(code) else names["loonie_text_end"] for i in range(len(code))}
    back = {}
    for at, what in code:
        jump = re.match(r"(?:j\w+|b\.\w+|b|cbn?z|tbn?z) (?:.*,)?\s*([0-9a-f]+) <", what)
        if jump and names["loonie_text"] <= int(jump[1], 16) <= at: back[int(jump[1], 16)] = max(at, back.get(int(jump[1], 16), 0))
    found = []
    for start, last in sorted(back.items()):
        if any(start < s and e <= last for s, e in back.items()): continue
        found.append({"start": start % 4096, "bytes": ends[last] - start, "code": [[at - start, what] for at, what in code if start <= at <= last]})
    return found
examples = pathlib.Path(version + "/examples")
main = pathlib.Path(version + "/selfhost/main.loonie")
programs = {p.stem: (p, []) for p in sorted(pathlib.Path("exp").glob("*.loonie"))}
programs |= {n: (examples / f"{n}.loonie", []) for n in ("chess", "json", "lisp", "raytracer")}
programs["compiler"] = main, ["save-bytecode", str(main)]
if only: programs = {n: p for n, p in programs.items() if n in only}
for name, (source, arguments) in programs.items():
    text = subprocess.run([f"{version}/build/loonie", "--dump-asm", source], capture_output=True, text=True, check=True).stdout
    commands = {}
    for shift in SHIFTS:
        file = f"{name}-map-{shift}"
        pathlib.Path(file + ".s").write_text(FUNCTION.sub(f"  .p2align 6\n  .space {shift}\n" if shift else "  .p2align 6\n", text))
        subprocess.run([word.format(assembly=file + ".s", output=file) for word in link], check=True)
        commands[shift] = ["./" + file, *arguments]
    repeat = max(1, round(40 / run(commands[0])[0]))
    times, outputs = {shift: [] for shift in SHIFTS}, set()
    for _ in range(7):
        for shift, command in commands.items():
            total = 0
            for _ in range(repeat):
                taken, out = run(command)
                total += taken
                outputs.add(out)
            times[shift].append(total / repeat)
    assert len(outputs) == 1, name
    medians = {shift: round(statistics.median(t), 3) for shift, t in times.items()}
    spread = max(medians.values()) / min(medians.values()) - 1
    print("MAP", json.dumps({"name": name, "ms": medians, "spread": round(spread, 3), "loops": loops(f"{name}-map-0") if name != "compiler" else []}), flush=True)
    for shift in SHIFTS:
        for file in (f"{name}-map-{shift}", f"{name}-map-{shift}.s"): os.remove(file)
