"""The size of compiled programs and the time that `loonie build` takes. build_cost.py VERSION..."""
import json, os, pathlib, statistics, subprocess, sys, time
versions = sys.argv[1:]
print(" ".join(subprocess.run("lscpu | grep 'Model name'", shell=True, capture_output=True, text=True).stdout.split()), flush=True)
base = versions[0]
main = f"{base}/selfhost/main.loonie"
programs = {"hello": "exp/hello.loonie", "compiler": main}
programs |= {n: f"{base}/bench/{n}.loonie" for n in ("fib", "sieve", "nbody", "matrix", "binary_trees", "strings", "maximum", "spectral_norm")}
programs |= {n: f"{base}/examples/{n}.loonie" for n in ("chess", "lisp", "json")}
pathlib.Path("exp/hello.loonie").write_text('print("hello");\n')
raw = {}
for name, source in programs.items():
    line = f"{name:13}"
    for _ in range(15):
        for v in versions:
            start = time.perf_counter()
            subprocess.run([f"{v}/build/loonie", "build", source, "-o", f"p-{v}"], check=True)
            raw.setdefault(f"{name}|{v}|whole build", []).append((time.perf_counter() - start) * 1000)
            start = time.perf_counter()
            subprocess.run([f"{v}/build/loonie", "--dump-asm", source], check=True, stdout=subprocess.DEVNULL)
            raw.setdefault(f"{name}|{v}|without assembler and linker", []).append((time.perf_counter() - start) * 1000)
    for v in versions:
        text = int(subprocess.run(["size", f"p-{v}"], capture_output=True, text=True, check=True).stdout.splitlines()[1].split()[0])
        whole, own = (statistics.median(raw[f"{name}|{v}|{k}"]) for k in ("whole build", "without assembler and linker"))
        line += f" | {v:4} file {os.path.getsize(f'p-{v}') / 1024:7.1f} KB, code {text / 1024:7.1f} KB, build {whole:6.1f} ms, own part {own:6.1f} ms"
    print(line, flush=True)
print("RAW " + json.dumps(raw))
