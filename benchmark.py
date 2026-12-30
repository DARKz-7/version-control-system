"""Times 120 add + commit cycles with a 10 MB+ file in the repository."""
import os, subprocess, sys, tempfile, time

exe = os.path.abspath("minivcs.exe" if os.name == "nt" else "minivcs")
times = {}

def run(*args):
    start = time.perf_counter()
    result = subprocess.run([exe, *args], capture_output=True, text=True, check=True)
    times.setdefault(args[0], []).append(time.perf_counter() - start)
    return result.stdout

with tempfile.TemporaryDirectory() as folder:
    os.chdir(folder)
    run("init")
    with open("big.bin", "wb") as f:
        f.write(os.urandom(11 * 1024 * 1024))
    run("add", "big.bin")
    for i in range(120):
        with open("notes.txt", "w") as f:
            f.write(f"version {i}\n")
        run("add", "notes.txt")
        run("commit", "-m", f"commit {i}")
    log = run("log")
    oldest = [l.split()[1] for l in log.splitlines() if l.startswith("commit ")][-1]
    run("revert", oldest)
    os.chdir(os.path.dirname(folder))

for name, values in times.items():
    print(f"{name:7} runs={len(values):3}  avg={sum(values)/len(values):.3f}s  max={max(values):.3f}s")
