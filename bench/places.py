"""Builds one program at several places in memory.

Where a loop starts decides how the processor loads it and how well it guesses the branches in
it. The same machine code of fib, moved by 16 bytes, takes 3 to 12% longer on some processors.
So a program that was measured at one place only says as much about luck as about the compiler.

A place is the distance to a multiple of 64 bytes, the size of a cache line. Four places are
samples and not all there are: a change in front of a loop also moves the loop.
"""
import pathlib
import platform
import re
import statistics
import subprocess
import sys

PLACES = (0, 16, 32, 48)
START = re.compile(r"^\s*(?:\.text|\.section\s+__TEXT,__text.*)\n", re.M)
FUNCTION = re.compile(r"^  \.p2align 6\n(?=_?loonie_fn_)", re.M)


def build(assembly, link, output, move_functions=False):
    """Returns the paths of the programs, in the order of PLACES. In the command `link`,
    {assembly} and {output} are the files.

    What moves is the start of the code, as if there were something else in front of it. A
    compiler that aligns its functions to 64 bytes has made sure that this changes nothing, and
    that counts. With move_functions, the functions of Loonie move all the same, and with them
    the loops inside."""
    if not START.search(assembly):
        sys.exit(f"{output}: the assembly has no .text")
    programs = []
    for place in PLACES:
        moved = START.sub(lambda line: f"{line[0]}  .p2align 6\n  .space {place}\n", assembly, 1)
        if move_functions:
            moved = FUNCTION.sub(lambda line: f"{line[0]}  .space {place}\n", moved)
        program = f"{output}-{place}"
        source = pathlib.Path(f"{program}.s")
        source.write_text(moved + "\n")
        subprocess.run([word.format(assembly=source, output=program) for word in link], check=True)
        source.unlink()
        programs.append(program)
    return programs


def medians(times):
    """The median at each place, where run i was at place i % 4."""
    return [statistics.median(times[place::len(PLACES)]) for place in range(len(PLACES))]


def typical(times):
    """What the program takes on average over the places. One median of all runs would hide a
    single slow place, and jump between the groups if there are two of each."""
    return statistics.mean(medians(times))


def link_loonie(loonie):
    """What `loonie build` does with its assembly."""
    runtime = pathlib.Path(loonie).resolve().parent / "libloonie_runtime.a"
    command = ["c++", "{assembly}", str(runtime), "-o", "{output}", "-pthread"]
    if platform.system() == "Linux":
        command += ["-static-libstdc++", "-static-libgcc", "-Wl,--gc-sections"]
    return command
