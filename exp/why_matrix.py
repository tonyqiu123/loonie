"""Where does matrix lose against C? Counts events in both.  Usage: why_matrix.py COMPILER"""
import os, pathlib, platform, re, statistics, subprocess, sys
compiler = sys.argv[1]
print(" ".join(subprocess.run("lscpu | grep 'Model name'", shell=True, capture_output=True, text=True).stdout.split()))
arm = platform.machine() == "aarch64"
asm = subprocess.run([f"{compiler}/build/loonie", "--dump-asm", f"{compiler}/bench/matrix.loonie"], capture_output=True, text=True, check=True).stdout
# The inner loop starts at a multiple of 32 or 64 bytes.
work = asm.index("fmul v" if arm else "mulpd")
label = asm.rindex("\n.Lblock", 0, work) + 1
def aligned(bits): return asm[:label] + f"  .p2align {bits}\n" + asm[label:]
programs = {}
def assemble(name, text):
    pathlib.Path(f"w-{name}.s").write_text(text)
    subprocess.run(["clang++", f"w-{name}.s", f"{compiler}/build/libloonie_runtime.a", "-o", f"w-{name}", "-pthread"], check=True)
    programs[name] = f"./w-{name}"
assemble("loonie", asm); assemble("loonie-32", aligned(5)); assemble("loonie-64", aligned(6))
source = pathlib.Path(compiler, "bench/matrix.c").read_text()
old = "double* row = malloc(n * sizeof(double));"
assert source.count(old) == 1 and source.count("free(matrix[i])") == 1
like = source.replace(old, "double* row = (double*)((char*)malloc(n * sizeof(double) + 32) + 32);").replace("free(matrix[i])", "free((char*)matrix[i] - 32)")
never = source.replace("free(matrix[i])", "(void)0")  # new memory for every product, as with a collector
for name, text in (("c", source), ("c-same-rows", like), ("c-never-free", never)):
    pathlib.Path(f"w-{name}.c").write_text(text)
    subprocess.run(["clang", "-O2", f"w-{name}.c", "-o", f"w-{name}"], check=True)
    programs[name] = f"./w-{name}"
def run(command):
    child = subprocess.Popen([command], stdout=subprocess.DEVNULL)
    _, status, usage = os.wait4(child.pid, 0)
    child.returncode = os.waitstatus_to_exitcode(status)
    return (usage.ru_utime + usage.ru_stime) * 1000
times = {name: [] for name in programs}
for _ in range(15):
    for name, command in programs.items(): times[name].append(run(command))
for name, t in times.items(): print(f"{name:14} {statistics.median(t):7.2f} ms")
EVENTS = ["cycles:u", "instructions:u", "branch-misses:u", "page-faults", "cycles:k"] + (
    ["l1d_cache_refill:u", "l2d_cache_refill:u", "l1d_tlb_refill:u", "stall_frontend:u", "stall_backend:u", "unaligned_ldst_spec:u"] if arm else
    ["L1-dcache-load-misses:u", "l2_rqsts.miss:u", "mem_inst_retired.split_loads:u", "mem_inst_retired.split_stores:u", "ld_blocks.store_forward:u", "ld_blocks_partial.address_alias:u", "ld_blocks.address_alias:u"])
for event in EVENTS:
    row = []
    for name, command in programs.items():
        out = subprocess.run(["sudo", "perf", "stat", "-x,", "-r", "3", "-e", event, command], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True).stderr
        count = next((line.split(",")[0] for line in out.splitlines() if "," in line), "?")
        row.append(f"{name} {float(count) / 1e6:.2f}M" if re.fullmatch(r"[\d.]+", count) else f"{name} ?")
    print(f"{event:36} " + "  ".join(row))
