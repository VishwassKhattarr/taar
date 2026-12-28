#!/usr/bin/env python3
"""Checks that the race checker never accepts an unsafe loop.

Makes random parallel loops, and for every loop the compiler accepts, runs the
index arithmetic in Python and looks for two iterations that touch the same
element with at least one write.

usage: tests/fuzz_races.py build/taarc [loops] [seed]
"""
import os, random, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

taarc = sys.argv[1]
total = int(sys.argv[2]) if len(sys.argv) > 2 else 2000
seed = int(sys.argv[3]) if len(sys.argv) > 3 else 1
rng = random.Random(seed)


def leaf(names):
    return rng.choice(names) if rng.random() < 0.7 else str(rng.randint(0, 5))


def index(names):
    kind = rng.random()
    if kind < 0.35:    # number * i + number
        return f"{rng.randint(-1, 4)} * i + {rng.randint(0, 6)}"
    if kind < 0.65:    # block form, often slightly wrong on purpose
        inner = rng.choice([n for n in names if n != "i"] or ["1"])
        return f"i * {rng.choice(['w', 'v', '4', 'w'])} + {inner}"
    text = leaf(names)
    for _ in range(rng.randint(0, 3)):
        text = f"({text} {rng.choice('+-*')} {leaf(names)})"
    return text


def make_loop():
    names = ["i", "w", "v"]
    inner = local = None
    if rng.random() < 0.6:
        inner = (rng.choice(["0", "0", "1", "-1"]), rng.choice(["w", "w", "v", "4", "3", "i", "w + 1"]))
        names.append("x")
    if rng.random() < 0.4:
        local = index(names)
        names.append("k")
    changes = index(names) if local and rng.random() < 0.3 else None
    accesses = [index(names) for _ in range(rng.randint(1, 3))]   # the first one writes
    return inner, local, changes, accesses


def source(loop):
    inner, local, changes, accesses = loop
    body = f"let k = {local};\n" if local else ""
    if changes:
        body += f"k = {changes};\n"
    body += f"a[{accesses[0]}] = {' + '.join(['1'] + [f'a[{x}]' for x in accesses[1:]])};\n"
    if inner:
        body = f"for x in {inner[0]}..{inner[1]} {{\n{body}}}\n"
    return ("fn f(a: [int], w: int, v: int) {\nparallel for i in 0..9 {\n" + body + "}\n}\n"
            "fn main() { let a = [0; 9]; f(a, 1, 1); }\n")


def conflict(loop):
    inner, local, changes, accesses = loop
    for w in range(-2, 7):
        for v in range(-1, 6):
            writers, touched = {}, {}
            for i in range(9):
                env = {"i": i, "w": w, "v": v}
                xs = range(int(inner[0]), eval(inner[1], {}, env)) if inner else [0]
                for x in xs:
                    env["x"] = x
                    if local:
                        env["k"] = eval(local, {}, env)
                        if changes:
                            env["k"] = eval(changes, {}, env)
                    for n, text in enumerate(accesses):
                        at = eval(text, {}, env)
                        touched.setdefault(at, set()).add(i)
                        if n == 0:
                            writers.setdefault(at, set()).add(i)
            for at, who in writers.items():
                if len(touched[at]) > 1:
                    return f"w={w} v={v}: element {at} is shared by iterations {sorted(touched[at])[:4]}"
    return None


def compiles(text):
    with tempfile.NamedTemporaryFile("w", suffix=".taar", delete=False) as f:
        f.write(text)
    r = subprocess.run([taarc, f.name, "--check"], capture_output=True, text=True)
    os.unlink(f.name)
    if r.returncode and "data race" not in r.stderr and "cannot prove" not in r.stderr:
        sys.exit("unexpected compiler output:\n" + text + r.stderr)
    return r.returncode == 0


loops = [make_loop() for _ in range(total)]
with ThreadPoolExecutor(4) as pool:
    accepted = list(pool.map(lambda l: compiles(source(l)), loops))
safe_but_rejected = 0
for loop, ok in zip(loops, accepted):
    problem = conflict(loop)
    if ok and problem:
        sys.exit(f"WRONG: the compiler accepted an unsafe loop\n{source(loop)}\n{problem}")
    safe_but_rejected += not ok and not problem
print(f"{total} loops: {sum(accepted)} accepted, 0 of them unsafe; {safe_but_rejected} safe loops rejected")
