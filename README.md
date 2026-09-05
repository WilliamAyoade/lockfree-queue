# Lock-Free Concurrent Queue

A C11 implementation of the **Michael-Scott lock-free FIFO queue** with hazard-pointer memory reclamation, plus a mutex-backed baseline, stress-test suite, and benchmark harness.

## Build & Run

```bash
make test          # correctness suite (mutex + lockfree)
make tsan          # ThreadSanitizer build + tests (run in a normal terminal)
make bench         # throughput/latency benchmarks → results/benchmark_results.csv
make plot          # generate charts in results/
make asan          # AddressSanitizer build + tests
make clean
```

Requirements: C11 compiler with `pthread` and `<stdatomic.h>`, Python 3 + matplotlib for plotting.

> **Note:** ThreadSanitizer requires running outside restricted/sandboxed environments. In this workspace's sandbox, even a minimal TSan binary segfaults at startup; run `make tsan` locally to verify.

## Algorithm

### Lock-free queue: Michael-Scott MPMC

We use the [Michael-Scott queue](https://www.cs.rochester.edu/~scott/papers/1996_PODC_queues.pdf): a linked list with a dummy sentinel node, atomic `head` and `tail`, enqueue by CAS-appending to `tail->next`, dequeue by CAS-advancing `head`.

**Why Michael-Scott?** It is the standard textbook MPMC lock-free queue, well-studied, and fits the project scope without building a general reclamation library.

### ABA problem: hazard pointers

We use **hazard pointers** (Michael's hazard pointer scheme) for both:

1. **Safe memory reclamation** — dequeued nodes are retired and freed only after no thread holds a hazard on that address.
2. **ABA prevention** — a retired node cannot be reallocated and mistaken for a live node while a thread still observes the old pointer.

Alternatives considered:

| Approach | Why not chosen |
|---|---|
| Tagged/versioned pointers | Requires double-width CAS (not portable in C11 `stdatomic.h` on all targets) |
| Epoch-based reclamation | Viable, but hazard pointers are simpler for a single-queue scope and give per-node protection with clear semantics |

### Memory ordering

| Operation | Ordering | Rationale |
|---|---|---|
| Read `head` / `tail` / `next` | `memory_order_acquire` | Publish/consume chain: see prior writes to node fields before using the pointer |
| CAS on `head` / `tail` / `next` success | `memory_order_release` | Publish structural change before other threads observe the new pointer |
| CAS failure | `memory_order_relaxed` | No publication needed on failed attempt |
| Write node `value` before enqueue | `memory_order_relaxed` | Node not yet reachable until `next` CAS succeeds |
| Read node `value` after head CAS | `memory_order_relaxed` | Node is exclusively owned after successful dequeue CAS |
| Hazard slot publish | `memory_order_release` | Ensure pointer visible before scanning retired list |
| Hazard slot read during scan | `memory_order_acquire` | See published hazards before deciding to free |
| `producers_done` (tests/bench) | release/acquire | Synchronizes producer completion with consumers |

### CAS backoff

Failed CAS loops use exponential backoff via `sched_yield()` (capped) in `src/backoff.h`, avoiding unbounded tight spin.

## Correctness Tests

`test/stress_test.c` runs automatically via `make test`:

- **SPSC** — 100k items, sum verification
- **Empty dequeue** — 8 threads hammer an empty queue (must not crash)
- **MPMC stress** — unique encoded values per producer; consumers verify XOR checksum, sum, and total count (not just count)
- Configurations: 1P/1C, 2P/2C, 4P/4C, 8P/8C, 4P/8C, 8P/4C with ≥250k ops per producer (≥1M total for 4+ producers)

## Benchmark Results

Measured on 8-core macOS, 2M ops per run, 5 runs per config (mean ± stddev).

### Throughput (ops/sec, 1:1 producer:consumer ratio)

| Threads | Mutex | Lock-free |
|---:|---:|---:|
| 1 | 17.8M ± 0.7M | 17.4M ± 0.06M |
| 2 | 14.2M ± 0.3M | **19.2M ± 0.7M** |
| 4 | 13.6M ± 0.2M | **16.6M ± 0.08M** |
| 8 | **11.4M ± 0.4M** | 10.0M ± 0.15M |
| 16 | **11.1M ± 0.6M** | 7.6M ± 0.12M |

### Skewed ratio (4 producers : 1 consumer)

| Implementation | Throughput | Latency |
|---|---:|---:|
| Mutex | **23.9M ± 0.3M ops/s** | 41.8 ± 0.6 ns/op |
| Lock-free | 17.0M ± 1.6M ops/s | 59.5 ± 6.6 ns/op |

Charts: `results/throughput_vs_threads.png`, `results/latency_vs_threads.png`.

### Analysis

**Crossover:** Lock-free wins at **2–4 threads** (~35% higher at 2 threads). Mutex pulls ahead at **8+ threads**.

**Why:**

- At low contention, both implementations are fast; lock-free avoids mutex syscall/cache-line bouncing, but pays CAS + hazard-pointer overhead — roughly a wash at 1 thread.
- At moderate contention (2–4 threads), lock-free threads make progress independently without serializing on one mutex, so throughput rises while mutex throughput drops.
- At high contention (8–16 threads), the lock-free queue suffers from **CAS retry storms** on shared `head`/`tail` and hazard-pointer scan/reclaim overhead. The mutex queue serializes access but has lower per-operation atomic overhead, so it scales better on this benchmark pattern.

**Skewed 4:1:** Mutex wins decisively — a single consumer creates a dequeue bottleneck; lock-free CAS retries and hazard-pointer management add latency without enough parallelism to compensate.

### Limitations

- **Higher single-thread and high-contention overhead** due to CAS loops, hazard-pointer publishing, and retired-node scanning.
- **Hazard-pointer retire path uses a mutex** — reclamation is not fully lock-free (common tradeoff; the hot enqueue/dequeue paths remain lock-free).
- **No bounded queue** — unbounded linked list; memory grows with backlog.

## Layout

```
lockfree-queue/
├── src/           queue implementations
├── test/          stress_test.c
├── bench/         benchmark.c, plot_results.py
├── results/       CSV + charts (generated)
└── Makefile
```

## License

MIT (or your choice — no license file included by default).
