#!/usr/bin/env python3
"""The same work with this package, Go and Rust, taking turns: run.py [IDLE_SECONDS]

Builds the programs (or takes them from the folder in WATCH_BENCH_BIN), makes a tree of
10 files, one of 20,000 files in 1,000 folders and a log of 500,000 lines in a
temporary folder, and prints tables. The CPU time and the memory are those that the
system counts for each program from its start to its end. Needs 150 MB of the disk.
"""
import os, pathlib, re, statistics, subprocess, sys, tempfile, time

HERE = pathlib.Path(__file__).resolve().parent
IDLE = int(sys.argv[1]) if len(sys.argv) > 1 else 20
ROUNDS = 3


def build(to):
    binx = os.environ.get("BINX", "binx")
    run = lambda command, where: subprocess.run(command, cwd=HERE / where, check=True, stdout=subprocess.DEVNULL)
    run([binx, "build", "speed.bx", "-o", to / "binx"], ".")
    run([binx, "build", "--unchecked", "speed.bx", "-o", to / "tuned"], ".")
    run(["go", "build", "-o", to / "go", "."], "go")
    run(["cargo", "build", "--release", "--quiet", "-j", "2", "--target-dir", to / "target"], "rust")
    os.rename(to / "target/release/watchbench", to / "rust")


def tree(top, folders, files):
    for i in range(folders):
        (top / f"{i}").mkdir(parents=True)
        for j in range(files):
            (top / f"{i}/{j}.txt").write_text("14.37")
    return top


def measure(program, *arguments):
    """Its lines, CPU seconds and most megabytes."""
    p = subprocess.Popen([program, *map(str, arguments)], stdout=subprocess.PIPE, text=True)
    memory = 0
    if sys.platform == "linux":
        # Its `ru_maxrss` begins with the memory of this script: it's asked while it runs.
        status = pathlib.Path(f"/proc/{p.pid}/status")
        while found := re.search(r"VmHWM:\s+(\d+)", status.read_text()):
            memory = int(found[1]) / 1024
            time.sleep(0.01)
    lines = p.stdout.read().split("\n")[:-1]
    _, status, used = os.wait4(p.pid, 0)
    if status:
        sys.exit(f"{program} {arguments}: ended with {status}")
    memory = memory or used.ru_maxrss / 1024 / 1024
    return lines, used.ru_utime + used.ru_stime, memory


def table(title, names, rows):
    print(f"\n| {title} | " + " | ".join(names) + " |")
    print("|---" * (len(names) + 1) + "|")
    for what, cells in rows.items():
        print(f"| {what} | " + " | ".join(cells.get(n, "") for n in names) + " |")
    sys.stdout.flush()


with tempfile.TemporaryDirectory() as folder:
    folder = pathlib.Path(folder).resolve()
    programs = pathlib.Path(os.environ.get("WATCH_BENCH_BIN", folder))
    if programs == folder:
        build(programs)
    print("load", *(f"{n:.1f}" for n in os.getloadavg()))
    trees = {"10 files": tree(folder / "small", 2, 5), "20,000 files": tree(folder / "large", 1000, 20)}
    log = folder / "app.log"
    log.write_text("".join(f"{i:07} Montreal: order {i} was paid, 14.37 $ with taxes, thank you\n" for i in range(500_000)))

    names = {"binx": "watch", "tuned": "watch (tuned)", "go": "fsnotify", "rust": "notify"}
    found = {}

    def note(what, who, value):
        found.setdefault(what, {}).setdefault(names[who], []).append(value)

    for size, top in trees.items():
        file = top / "1/1.txt"
        for _ in range(ROUNDS):
            for who in names:
                lines, _, _ = measure(programs / who, "each", top, file)
                note(f"a change is seen, ms ({size})", who, statistics.median(map(int, lines[1:])) / 1000)
                if who != "go":
                    lines, _, _ = measure(programs / who, "joined", top, file)
                    note(f"told after 50 ms of quiet, ms ({size})", who, statistics.median(map(int, lines[1:])) / 1000)
                lines, _, memory = measure(programs / who, "idle", top, 1)
                note(f"to start, ms ({size})", who, int(lines[0].split()[1]) / 1000)
                note(f"most memory, MB ({size})", who, memory)
        for who in names:
            # Without what it takes to start.
            for mode in ["idle"] if who != "rust" else ["idle", "idle-joined"]:
                base = min(measure(programs / who, mode, top, 0)[1] for _ in range(5))
                used = min(measure(programs / who, mode, top, IDLE)[1] for _ in range(2))
                joined = ", joined" if mode == "idle-joined" else ""
                note(f"CPU of an idle hour, s ({size}{joined})", who, max(used - base, 0) * 3600 / IDLE)
    for _ in range(ROUNDS):
        for who in names:
            empty = pathlib.Path(tempfile.mkdtemp(dir=folder))
            lines, _, _ = measure(programs / who, "burst", empty, 5000)
            told = lines[1].split()
            if told[0] == "lost":
                note("5,000 new files: how many were never told", who, int(told[1]))
            else:
                note("5,000 new files, until all are told, ms", who, int(told[0]) / 1000)
            if who != "rust":
                lines, used, memory = measure(programs / who, "tail", log)
                assert lines[0].split()[0] == "500000", lines
                note("tail: 500,000 lines, CPU ms", who, used * 1000)
                note("tail: most memory, MB", who, memory)
    print("load", *(f"{n:.1f}" for n in os.getloadavg()))
    table("best of the rounds", names.values(),
          {what: {n: f"{min(v):.1f}" for n, v in cells.items()} for what, cells in found.items()})
