#!/usr/bin/env python3
"""Plot benchmark results comparing mutex and lock-free queue throughput."""

import csv
import os
import sys

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt


def load_results(path):
    rows = []
    with open(path, newline="") as f:
        reader = csv.DictReader(f)
        for row in reader:
            row["producers"] = int(row["producers"])
            row["consumers"] = int(row["consumers"])
            row["throughput_mean"] = float(row["throughput_mean"])
            row["throughput_stddev"] = float(row["throughput_stddev"])
            row["latency_ns_mean"] = float(row["latency_ns_mean"])
            row["latency_ns_stddev"] = float(row["latency_ns_stddev"])
            rows.append(row)
    return rows


def filter_balanced(rows):
    return [r for r in rows if r["producers"] == r["consumers"]]


def plot_throughput(rows, out_path):
    balanced = filter_balanced(rows)
    impls = sorted({r["implementation"] for r in balanced})

    fig, ax = plt.subplots(figsize=(8, 5))
    for impl in impls:
        subset = sorted(
            [r for r in balanced if r["implementation"] == impl],
            key=lambda r: r["producers"],
        )
        xs = [r["producers"] for r in subset]
        ys = [r["throughput_mean"] / 1e6 for r in subset]
        yerr = [r["throughput_stddev"] / 1e6 for r in subset]
        ax.errorbar(xs, ys, yerr=yerr, marker="o", capsize=4, label={"lockfree": "lock-free", "mutex": "mutex"}.get(impl, impl))

    ax.set_xlabel("Thread count (producers = consumers)")
    ax.set_ylabel("Throughput (million ops/sec)")
    ax.set_title("Queue throughput vs thread count (1:1 ratio)")
    ax.set_xticks(sorted({r["producers"] for r in balanced}))
    ax.legend()
    ax.grid(True, alpha=0.3)
    fig.tight_layout()
    fig.savefig(out_path, dpi=150)
    plt.close(fig)


def plot_latency(rows, out_path):
    balanced = filter_balanced(rows)
    impls = sorted({r["implementation"] for r in balanced})

    fig, ax = plt.subplots(figsize=(8, 5))
    for impl in impls:
        subset = sorted(
            [r for r in balanced if r["implementation"] == impl],
            key=lambda r: r["producers"],
        )
        xs = [r["producers"] for r in subset]
        ys = [r["latency_ns_mean"] for r in subset]
        yerr = [r["latency_ns_stddev"] for r in subset]
        ax.errorbar(xs, ys, yerr=yerr, marker="o", capsize=4, label={"lockfree": "lock-free", "mutex": "mutex"}.get(impl, impl))

    ax.set_xlabel("Thread count (producers = consumers)")
    ax.set_ylabel("Average latency (ns/op)")
    ax.set_title("Queue latency vs thread count (1:1 ratio)")
    ax.set_xticks(sorted({r["producers"] for r in balanced}))
    ax.legend()
    ax.grid(True, alpha=0.3)
    fig.tight_layout()
    fig.savefig(out_path, dpi=150)
    plt.close(fig)


def main():
    csv_path = sys.argv[1] if len(sys.argv) > 1 else "results/benchmark_results.csv"
    out_dir = os.path.dirname(csv_path) or "results"

    rows = load_results(csv_path)
    plot_throughput(rows, os.path.join(out_dir, "throughput_vs_threads.png"))
    plot_latency(rows, os.path.join(out_dir, "latency_vs_threads.png"))
    print(f"Wrote charts to {out_dir}/")


if __name__ == "__main__":
    main()
