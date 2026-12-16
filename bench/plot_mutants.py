#!/usr/bin/env python3
"""Draw results/seeded_bugs.png from results/mutation_matrix.csv (written by `make mutants`)."""

import csv
import os
from collections import Counter

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

BUGS = {
    1: "Hazard pointer never re-checked",
    2: "Retired nodes freed at once",
    3: "Value read after hazard cleared",
    4: '"Empty" without lagging-tail check',
    5: "Plain store instead of CAS",
    6: "Relaxed ordering on publish",
    7: "No help for a lagging tail",
    8: "Elimination backoff (a stack trick)",
}
ORACLES = ["checksum", "checksum+poison", "checksum+recycle", "lincheck", "lincheck+poison", "lincheck+recycle"]
LABELS = ["Checksum", "+ poison", "+ recycle", "Checker", "+ poison", "+ recycle"]


def main(path="results/mutation_matrix.csv"):
    hits, runs = Counter(), Counter()
    with open(path, newline="") as f:
        for row in csv.DictReader(f):
            key = (int(row["mutant"]), row["oracle"])
            runs[key] += 1
            hits[key] += row["outcome"] != "pass"
    grid = np.array([[hits[(b, o)] for o in ORACLES] for b in BUGS])
    n = max(runs.values())

    fig, ax = plt.subplots(figsize=(8.6, 4.6))
    ax.imshow(grid, cmap="Blues", vmin=-3, vmax=n, aspect="auto")
    for i in range(grid.shape[0]):
        for j in range(grid.shape[1]):
            v = grid[i, j]
            ax.text(j, i, f"{v}/{n}", ha="center", va="center", fontsize=9,
                    color="white" if v > n * 0.55 else "#1f1f1f")
    ax.set_xticks(range(len(LABELS)), LABELS, fontsize=9)
    ax.set_yticks(range(len(BUGS)), list(BUGS.values()), fontsize=9)
    ax.xaxis.tick_top()
    ax.tick_params(length=0)
    ax.axvline(2.5, color="white", linewidth=4)
    for s in ax.spines.values():
        s.set_visible(False)
    ax.set_title("Seeded bugs caught, out of 20 runs each", fontsize=11, loc="left", pad=28)
    fig.tight_layout()
    out = os.path.join(os.path.dirname(path), "seeded_bugs.png")
    fig.savefig(out, dpi=150)
    print(out)


if __name__ == "__main__":
    main()
