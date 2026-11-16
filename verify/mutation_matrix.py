#!/usr/bin/env python3
"""Build every seeded bug (MUTANT=1..8) and measure which test catches it, and how often.

Oracles, each run RUNS times per mutant (fresh process each time):
  checksum         test/stress_test.c, the project's original suite (count, sum and XOR of dequeued values)
  lincheck         verify/lin_stress.c, the recorded history checked for linearizability
                   (rotates through split and mixed thread configurations at the checksum suite's load)
  +poison          built with -DQUEUE_POISON: freed nodes are overwritten and quarantined (delays reuse)
  +recycle         built with -DQUEUE_RECYCLE: freed node addresses are handed straight back to the next
                   enqueue (hastens reuse, the ABA trigger)
Outcomes: pass, caught (the test reported a failure), crash (killed by a signal), timeout.
The sanitizers are not used: on this machine Apple clang 15's ASan and TSan crash at startup even on an
empty program, so they cannot be an oracle here.

Writes results/mutation_matrix.csv and results/VERIFY_matrix.md.
"""
import csv
import json
import os
import subprocess
import sys
import time
from collections import Counter, defaultdict

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, "build", "mutants")
RUNS = int(sys.argv[1]) if len(sys.argv) > 1 else 10
TIMEOUT = 60

MUTANTS = {
    0: "none (the real queue)",
    1: "hazard pointer published but never re-validated",
    2: "retired nodes freed immediately",
    3: "value read after the hazard is cleared",
    4: "'empty' returned without checking for a lagging tail",
    5: "node linked with a plain store instead of a CAS",
    6: "node published with relaxed ordering",
    7: "dequeuer does not help a lagging tail",
    8: "elimination backoff (a stack trick) applied to the queue",
}

# load matched to the checksum suite's heaviest configurations (8P/8C, 8P/4C at 250k ops per producer)
LIN_CONFIGS = [
    ["split", "8", "8", "250000"],
    ["mixed", "16", "0", "125000"],
    ["split", "8", "4", "250000"],
    ["mixed", "8", "0", "250000"],
    ["split", "4", "8", "250000"],
]

CFLAGS = ["-std=c11", "-O2", "-pthread", "-w"]
QUEUE = [os.path.join(ROOT, "src", "mutex_queue.c"), os.path.join(ROOT, "src", "lockfree_queue.c")]


MODES = {"": [], "+poison": ["-DQUEUE_POISON"], "+recycle": ["-DQUEUE_RECYCLE"]}
ORACLES = [b + m for b in ("checksum", "lincheck") for m in MODES]


def build(m):
    os.makedirs(BUILD, exist_ok=True)
    inc = ["-I" + os.path.join(ROOT, "src"), "-I" + os.path.join(ROOT, "verify")]
    out = {}
    for mode, extra in MODES.items():
        tag = mode.replace("+", "_")
        out["checksum" + mode] = os.path.join(BUILD, f"stress_m{m}{tag}")
        subprocess.run(["cc", *CFLAGS, f"-DMUTANT={m}", *extra, *inc, os.path.join(ROOT, "test", "stress_test.c"),
                        *QUEUE, "-o", out["checksum" + mode]], check=True)
        out["lincheck" + mode] = os.path.join(BUILD, f"lin_m{m}{tag}")
        subprocess.run(["cc", *CFLAGS, f"-DMUTANT={m}", *extra, *inc, os.path.join(ROOT, "verify", "lin_stress.c"),
                        os.path.join(ROOT, "verify", "lincheck.c"), *QUEUE, "-o", out["lincheck" + mode]], check=True)
    return out


def run(cmd):
    t0 = time.time()
    try:
        p = subprocess.run(cmd, capture_output=True, text=True, timeout=TIMEOUT)
    except subprocess.TimeoutExpired:
        return "timeout", TIMEOUT, ""
    dt = time.time() - t0
    if p.returncode == 0:
        outcome = "pass"
    elif p.returncode < 0:
        outcome = "crash"
    else:
        outcome = "caught"
    detail = (p.stdout.strip().splitlines() or [""])[-1] if outcome != "crash" else f"signal {-p.returncode}"
    if outcome == "caught" and "stress_m" in cmd[0]:
        detail = (p.stderr.strip().splitlines() or [""])[0]
    return outcome, dt, detail


def main():
    only = [int(x) for x in sys.argv[2].split(",")] if len(sys.argv) > 2 else None
    csv_path = os.path.join(ROOT, "results", "mutation_matrix.csv")
    rows = []
    if only is not None and os.path.exists(csv_path):  # rerun some mutants, keep the rest
        with open(csv_path) as f:
            rows = [dict(r, mutant=int(r["mutant"]), run=int(r["run"])) for r in csv.DictReader(f)
                    if int(r["mutant"]) not in only]
    for m in (only if only is not None else MUTANTS):
        exe = build(m)
        for i in range(RUNS):
            cfg = LIN_CONFIGS[i % len(LIN_CONFIGS)]
            for orc in ORACLES:
                cmd = [exe[orc]] if orc.startswith("checksum") else [exe[orc], *cfg, "lockfree", str(1000 + i)]
                o, dt, d = run(cmd)
                verdict = ""
                if orc.startswith("lincheck") and o in ("pass", "caught"):
                    try:
                        verdict = json.loads(d)["verdict"]
                    except ValueError:
                        verdict = "?"
                rows.append({"mutant": m, "oracle": orc, "run": i, "outcome": o, "verdict": verdict,
                             "seconds": round(dt, 3), "detail": d[:600]})
        print(f"mutant {m} done", file=sys.stderr, flush=True)

    os.makedirs(os.path.join(ROOT, "results"), exist_ok=True)
    rows.sort(key=lambda r: (int(r["mutant"]), ORACLES.index(r["oracle"]), int(r["run"])))
    with open(csv_path, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        w.writeheader()
        w.writerows(rows)

    agg = defaultdict(Counter)
    verdicts = defaultdict(Counter)
    for r in rows:
        agg[(int(r["mutant"]), r["oracle"])][r["outcome"]] += 1
        if r["verdict"] and r["verdict"] != "ok":
            verdicts[int(r["mutant"])][r["verdict"]] += 1

    def cell(c):
        parts = [f"{c[k]} {k}" for k in ("caught", "crash", "timeout") if c[k]]
        return f"{c['caught'] + c['crash'] + c['timeout']}/{RUNS}" + (f" ({', '.join(parts)})" if parts else "")

    lines = ["| # | Seeded bug | " + " | ".join(ORACLES) + " | Patterns seen (all linearizability runs) |",
             "|---|---|" + "---|" * len(ORACLES) + "---|"]
    for m, name in MUTANTS.items():
        pv = ", ".join(f"{k} x{v}" for k, v in verdicts[m].most_common())
        cells = " | ".join(cell(agg[(m, o)]) for o in ORACLES)
        lines.append(f"| {m} | {name} | {cells} | {pv} |")
    md = "\n".join(lines) + "\n"
    with open(os.path.join(ROOT, "results", "VERIFY_matrix.md"), "w") as f:
        f.write(md)
    print(md)


if __name__ == "__main__":
    main()
