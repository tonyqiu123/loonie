"""Cuts a program down while COMPILER, called with FLAGS, still prints MESSAGE.
PROGRAM MESSAGE COMPILER FLAGS..."""
import pathlib, re, subprocess, sys, time
program, message, *command = sys.argv[1:]
path = pathlib.Path("reducing.loonie")
tests = 0
def fails(tokens):
    global tests
    tests += 1
    path.write_text("".join(tokens), encoding="latin-1")
    try:
        done = subprocess.run([*command, str(path)], capture_output=True, timeout=20)
    except subprocess.TimeoutExpired:
        return False
    return message.encode() in done.stderr
text = pathlib.Path(program).read_text(encoding="latin-1")
tokens = re.findall(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|//[^\n]*|\w+|\s+|.', text)
assert fails(tokens), "it does not fail"
end = time.monotonic() + 1500
def balanced(tokens):
    """The ranges of every pair of brackets, the largest first."""
    open_, pairs = [], []
    for i, token in enumerate(tokens):
        if token in "({[" and len(token) == 1: open_.append(i)
        elif token in ")}]" and len(token) == 1 and open_: pairs.append((open_.pop(), i))
    return sorted(pairs, key=lambda p: p[0] - p[1])
changed = True
while changed and time.monotonic() < end:
    changed = False
    size = max(len(tokens) // 2, 1)
    while size and time.monotonic() < end:  # chunks, from large to small
        i = 0
        while i < len(tokens):
            shorter = tokens[:i] + tokens[i + size:]
            if fails(shorter): tokens = shorter; changed = True
            else: i += size
        size //= 2
    again = True
    while again and time.monotonic() < end:  # what is in brackets, or the brackets alone
        again = False
        for a, b in balanced(tokens):
            for shorter in (tokens[:a] + tokens[b + 1:], tokens[:a + 1] + tokens[b:], tokens[:a] + tokens[a + 1:b] + tokens[b + 1:]):
                if len(shorter) < len(tokens) and fails(shorter):
                    tokens = shorter; changed = again = True; break
            if again: break
assert fails(tokens)
pathlib.Path("reduced.loonie").write_text("".join(tokens), encoding="latin-1")
print(f"{tests} tests, {len(tokens)} tokens")
