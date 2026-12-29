#!/usr/bin/env python3
"""The same work with this package, Go and Rust, taking turns: run.py [IDLE_SECONDS] [idle|starts]

With `idle`, only the hours of nothing; with `starts`, only how long they take to start.

Builds the programs (or takes them from the folder in WATCH_BENCH_BIN), makes a tree of
10 files, one of 20,000 files in 1,000 folders and a log of 500,000 lines in a
temporary folder, and prints tables. The CPU time and the memory are those that the
system counts for each program from its start to its end. Needs 150 MB of the disk.
"""
import concurrent.futures, ctypes, os, pathlib, re, statistics, subprocess, sys, tempfile, time

HERE = pathlib.Path(__file__).resolve().parent
IDLE = int(sys.argv[1]) if len(sys.argv) > 1 else 40
ROUNDS = 3
STARTS = 21  # a start is short, and the system's own work disturbs it: many turns
ONLY_IDLE = "idle" in sys.argv
ONLY_STARTS = "starts" in sys.argv
SETTLED = 12  # seconds after which a program does only what it always does

# Two jobs. "light": say which files change. "full": also follow what is renamed, for
# which a program learns at its start what is there. fsnotify has only the first.
JOBS = {
    "light": {"binx": "light", "tuned": "light", "go": "idle", "rust": "idle"},
    "full": {"binx": "idle", "tuned": "idle", "rust": "idle-joined"},
}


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


def cpu_seconds(pid):
    """What a running program has used so far, to the microsecond."""
    if sys.platform == "linux":
        threads = pathlib.Path(f"/proc/{pid}/task").iterdir()
        return sum(int((t / "schedstat").read_text().split()[0]) for t in threads) / 1e9
    # proc_pid_rusage: 16 bytes of an id, then the time in the program and in the system.
    used = (ctypes.c_uint64 * 64)()
    if ctypes.CDLL(None).proc_pid_rusage(pid, 0, used):
        sys.exit(f"process {pid} can't be asked")
    tick = (ctypes.c_uint32 * 2)()
    ctypes.CDLL(None).mach_timebase_info(tick)
    return (used[2] + used[3]) * tick[0] / tick[1] / 1e9


def idle_hour(program, mode, top):
    """CPU seconds in an hour of nothing. One program is asked twice: two runs differ
    more in what they take to start than in all they do afterwards."""
    p = subprocess.Popen([program, mode, top, str(SETTLED + IDLE + 5)], stdout=subprocess.DEVNULL)
    time.sleep(SETTLED)
    before = cpu_seconds(p.pid)
    time.sleep(IDLE)
    used = cpu_seconds(p.pid) - before
    if p.wait():
        sys.exit(f"{program} {mode}: ended with {p.returncode}")
    return used * 3600 / IDLE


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
        for _ in range(0 if ONLY_IDLE or ONLY_STARTS else ROUNDS):
            for who in names:
                lines, _, _ = measure(programs / who, "each", top, file)
                note(f"a change is seen, ms ({size})", who, statistics.median(map(int, lines[1:])) / 1000)
                if who != "go":
                    lines, _, _ = measure(programs / who, "joined", top, file)
                    note(f"told after 50 ms of quiet, ms ({size})", who, statistics.median(map(int, lines[1:])) / 1000)
                for job, modes in JOBS.items():
                    if who in modes:
                        _, _, memory = measure(programs / who, modes[who], top, 1)
                        note(f"{job}: most memory, MB ({size})", who, memory)
        # The starts, in turns, and each turn begins with another program.
        starts = [(job, who, mode) for job, modes in JOBS.items() for who, mode in modes.items()]
        for turn in range(0 if ONLY_IDLE else STARTS):
            for job, who, mode in starts[turn % len(starts):] + starts[:turn % len(starts)]:
                lines, _, _ = measure(programs / who, mode, top, 0)
                note(f"{job}: to start, ms ({size})", who, int(lines[0].split()[1]) / 1000)
        if ONLY_STARTS:
            continue
        # An hour of nothing. All at the same time, since they do nothing.
        every = [(job, who, mode) for job, modes in JOBS.items() for who, mode in modes.items()]
        with concurrent.futures.ThreadPoolExecutor(len(every)) as pool:
            hours = list(pool.map(lambda of: idle_hour(programs / of[1], of[2], top), every))
        for (job, who, _), used in zip(every, hours):
            note(f"{job}: CPU of an idle hour, s ({size})", who, used)
    for _ in range(0 if ONLY_IDLE or ONLY_STARTS else ROUNDS):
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
          {what: {n: f"{min(v):.1f}" if min(v) >= 1 else f"{min(v):.2f}" for n, v in cells.items()} for what, cells in found.items()})
